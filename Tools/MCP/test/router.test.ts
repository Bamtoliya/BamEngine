import assert from "node:assert/strict";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { EditorBridgeClient } from "../src/bridgeClient.js";
import { McpRuntimeConfig } from "../src/config.js";
import { OfflineCliClient } from "../src/offlineClient.js";
import { BamToolRouter } from "../src/router.js";

// 1x1 transparent PNG
const TINY_PNG = Buffer.from(
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNkYAAAAAYAAjCB0C8AAAAASUVORK5CYII=",
  "base64"
);

async function makeTempProject(): Promise<string> {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), "bam-mcp-test-"));
  await fs.mkdir(path.join(dir, "Config"), { recursive: true });
  await fs.mkdir(path.join(dir, "Assets", "Scenes"), { recursive: true });
  await fs.mkdir(path.join(dir, "Logs"), { recursive: true });

  await fs.writeFile(
    path.join(dir, "Config", "engine-schema.json"),
    JSON.stringify({
      schemaVersion: 1,
      module: "BamEngine",
      enums: [{ name: "ELightType", qualifiedName: "Engine::ELightType", values: [{ name: "Directional", value: 0 }] }],
      types: [
        {
          name: "TransformComponent",
          qualifiedName: "Engine::TransformComponent",
          isComponent: true,
          properties: [{ name: "position", type: "glm::vec3" }],
        },
        {
          name: "LightComponent",
          qualifiedName: "Engine::LightComponent",
          isComponent: true,
          properties: [{ name: "intensity", type: "float" }],
        },
      ],
    }),
    "utf8"
  );

  await fs.writeFile(path.join(dir, "Assets", "Scenes", "Demo.bamscene.json"), "{}", "utf8");
  await fs.writeFile(
    path.join(dir, "Logs", "Editor.log"),
    "[2026-12-15 10:00:00.000][INFO][Editor][Startup][Thread:1] Booted\n" +
      "[2026-12-15 10:00:01.000][ERROR][Engine][Scene][Thread:1] Missing texture\n",
    "utf8"
  );
  return dir;
}

function makeConfig(projectRoot: string): McpRuntimeConfig {
  return {
    projectRoot,
    engineRoot: projectRoot,
    bamToolPath: null,
    clientPath: null,
    bridgeTimeoutMs: 5000,
    cliTimeoutMs: 5000,
  };
}

test("routes to live Editor bridge when discovery file and ping succeed", async () => {
  const projectRoot = await makeTempProject();
  const token = "test-secret-token-64chars-0123456789abcdef0123456789abcdef012345";
  const shotPath = path.join(projectRoot, "Saved", "Screenshots", "live_shot.png");
  await fs.mkdir(path.dirname(shotPath), { recursive: true });
  await fs.writeFile(shotPath, TINY_PNG);

  const receivedMethods: string[] = [];

  const server = http.createServer((req, res) => {
    if (req.headers.authorization !== `Bearer ${token}`) {
      res.writeHead(401, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: null, error: { code: -32001, message: "Unauthorized", data: { code: "UNAUTHORIZED" } } }));
      return;
    }

    let body = "";
    req.setEncoding("utf8");
    req.on("data", (chunk) => {
      body += chunk;
    });
    req.on("end", () => {
      const rpc = JSON.parse(body) as { id: number; method: string; params?: Record<string, unknown> };
      receivedMethods.push(rpc.method);

      let result: Record<string, unknown> = { ok: true };
      if (rpc.method === "bridge.ping") {
        result = { ok: true, protocolVersion: 1, port: 0 };
      } else if (rpc.method === "editor.get_state") {
        result = { sceneName: "LiveScene", scenePath: "C:\\P\\Assets\\Live.bamscene.json", sceneLoading: false, dirty: false, playState: "Edit", canUndo: false };
      } else if (rpc.method === "scene.create_entity") {
        result = { ok: true, entityId: 99, canUndo: true };
      } else if (rpc.method === "scene.open") {
        result = { ok: true, path: "c:\\p\\assets\\live.bamscene.json", sceneLoading: true };
      } else if (rpc.method === "viewport.set_camera") {
        result = { ok: true, ...rpc.params };
      } else if (rpc.method === "viewport.capture") {
        result = { ok: true, view: rpc.params?.view ?? "scene", path: shotPath, width: 1, height: 1, bytes: TINY_PNG.length };
      }

      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: rpc.id, result }));
    });
  });

  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
  const address = server.address();
  assert.ok(address && typeof address === "object");

  try {
    await fs.mkdir(path.join(projectRoot, ".bam"), { recursive: true });
    await fs.writeFile(
      path.join(projectRoot, ".bam", "editor-bridge.json"),
      JSON.stringify({ protocolVersion: 1, pid: process.pid, port: address.port, token, projectRoot }),
      "utf8"
    );

    const config = makeConfig(projectRoot);
    const router = new BamToolRouter({
      config,
      bridge: new EditorBridgeClient(projectRoot, 5000),
      offline: new OfflineCliClient(config),
    });

    const state = await router.getEditorState();
    assert.equal(state.isError, undefined);
    assert.equal(state.data.mode, "editor-live");
    assert.equal(state.data.connected, true);
    assert.equal(state.data.sceneName, "LiveScene");

    const created = await router.createEntity({ name: "BridgeHero" });
    assert.equal(created.data.mode, "editor-live");
    assert.equal(created.data.entityId, 99);
    assert.equal(created.data.canUndo, true);

    const opened = await router.openScene({ path: "Project://Live.bamscene.json" });
    assert.equal(opened.isError, undefined);
    assert.equal(opened.data.sceneName, "LiveScene");

    const camera = await router.setViewportCamera({ entityId: 7, offset: [0, 2, -8] });
    assert.equal(camera.isError, undefined);
    assert.deepEqual(camera.data.offset, [0, 2, -8]);

    const capture = await router.captureViewport({ view: "scene" });
    assert.equal(capture.data.mode, "editor-live");
    assert.equal(capture.imageMimeType, "image/png");
    assert.equal(capture.imageBase64, TINY_PNG.toString("base64"));

    assert.ok(receivedMethods.includes("bridge.ping"));
    assert.ok(receivedMethods.includes("editor.get_state"));
    assert.ok(receivedMethods.includes("scene.create_entity"));
    assert.ok(receivedMethods.includes("viewport.capture"));
  } finally {
    await new Promise<void>((resolve) => server.close(() => resolve()));
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});

test("falls back to offline-cli on stale discovery file without deleting it", async () => {
  const projectRoot = await makeTempProject();
  const discoveryPath = path.join(projectRoot, ".bam", "editor-bridge.json");

  try {
    // Bind and immediately close a port so it is guaranteed unreachable.
    const tmpServer = http.createServer();
    await new Promise<void>((resolve) => tmpServer.listen(0, "127.0.0.1", resolve));
    const deadPort = (tmpServer.address() as { port: number }).port;
    await new Promise<void>((resolve) => tmpServer.close(() => resolve()));

    await fs.mkdir(path.dirname(discoveryPath), { recursive: true });
    await fs.writeFile(
      discoveryPath,
      JSON.stringify({ protocolVersion: 1, pid: 999999, port: deadPort, token: "stale-token" }),
      "utf8"
    );

    const config = makeConfig(projectRoot);
    const router = new BamToolRouter({
      config,
      bridge: new EditorBridgeClient(projectRoot, 1000),
      offline: new OfflineCliClient(config),
    });

    const state = await router.getEditorState();
    assert.equal(state.data.mode, "offline-cli");
    assert.equal(state.data.connected, false);

    // Contract 6.2: stale discovery file must NOT be deleted by MCP server.
    await assert.doesNotReject(() => fs.access(discoveryPath));

    // Offline schema lookup
    const summary = await router.getComponentSchema({});
    assert.equal(summary.data.mode, "offline-cli");
    assert.equal(summary.data.componentCount, 2);

    const exact = await router.getComponentSchema({ component: "TransformComponent" });
    assert.equal(exact.data.mode, "offline-cli");
    assert.equal((exact.data.type as { qualifiedName: string }).qualifiedName, "Engine::TransformComponent");

    // Offline assets list + path traversal rejection
    const assets = await router.listAssets({ extension: ".bamscene.json" });
    assert.equal(assets.data.mode, "offline-cli");
    assert.equal(assets.data.count, 1);

    const escaped = await router.listAssets({ subdir: "../../outside" });
    assert.equal(escaped.isError, true);
    assert.equal((escaped.data.error as { code: string }).code, "PATH_OUTSIDE_PROJECT");

    // Offline log tail with level filter
    const logs = await router.getRecentLogs({ minLevel: "Error" });
    assert.equal(logs.data.mode, "offline-cli");
    assert.equal(logs.data.count, 1);

    // Offline missing scenePath returns structured error instead of crashing
    const hierarchyErr = await router.getSceneHierarchy({});
    assert.equal(hierarchyErr.isError, true);
    assert.equal((hierarchyErr.data.error as { code: string }).code, "MISSING_SCENE_PATH");

    // Offline control_pie returns EDITOR_OFFLINE
    const pieErr = await router.controlPie({ action: "play" });
    assert.equal(pieErr.isError, true);
    assert.equal((pieErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const openErr = await router.openScene({ path: "Project://Scenes/Main.bamscene.json" });
    assert.equal((openErr.data.error as { code: string }).code, "EDITOR_OFFLINE");
  } finally {
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});
