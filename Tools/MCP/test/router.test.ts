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
      } else if (rpc.method === "scene.remove_component") {
        result = { ok: true, entityId: rpc.params?.entityId, type: rpc.params?.type, canUndo: true };
      } else if (rpc.method === "scene.batch") {
        result = { ok: true, appliedCount: Array.isArray(rpc.params?.ops) ? rpc.params.ops.length : 0, canUndo: true };
      } else if (rpc.method === "scene.open") {
        result = { ok: true, path: "c:\\p\\assets\\live.bamscene.json", sceneLoading: true };
      } else if (rpc.method === "viewport.set_camera") {
        result = { ok: true, ...rpc.params };
      } else if (rpc.method === "viewport.capture") {
        result = { ok: true, view: rpc.params?.view ?? "scene", path: shotPath, width: 1, height: 1, bytes: TINY_PNG.length };
      } else if (rpc.method === "assets.reload") {
        result = { ok: true, path: rpc.params?.path, kind: "material", reloaded: true };
      } else if (rpc.method === "assets.reimport") {
        result = { ok: true, path: rpc.params?.path, targetPath: "C:\\P\\Assets\\Textures\\Hero.png", kind: "texture", reimported: true };
      } else if (rpc.method === "assets.validate") {
        result = { ok: true, valid: true, path: rpc.params?.path, kind: "material", sizeBytes: 42, diagnostics: [] };
      } else if (rpc.method === "shader.check") {
        result = { ok: true, valid: true, path: rpc.params?.path, kind: "hlsl", errorCount: 0, warningCount: 0, diagnostics: [] };
      } else if (rpc.method === "prefab.create") {
        result = { ok: true, entityId: rpc.params?.entityId, path: "C:\\P\\Assets\\Prefabs\\Hero.bamprefab.json", uri: "Project://Prefabs/Hero.bamprefab.json" };
      } else if (rpc.method === "scene.duplicate_entity") {
        result = { ok: true, sourceEntityId: rpc.params?.entityId, entityId: 100, canUndo: true };
      } else if (rpc.method === "editor.select_entities") {
        result = { ok: true, selectedIds: rpc.params?.entityIds ?? [], missingIds: [] };
      } else if (rpc.method === "editor.undo_redo") {
        result = { ok: true, action: rpc.params?.action, appliedSteps: rpc.params?.steps ?? 1, canUndo: false, canRedo: true };
      } else if (rpc.method === "terrain.get_info") {
        result = {
          ok: true,
          terrainCount: 1,
          terrains: [
            {
              entityId: rpc.params?.entityId ?? 50,
              name: "MainTerrain",
              width: 128,
              length: 128,
              maxHeight: 30,
              resolution: 128,
              tileX: 0,
              tileZ: 0,
              layerCount: 4,
              foliageLayerCount: 2,
              isLandscapeTile: false,
            },
          ],
          landscapeCount: 0,
          landscapes: [],
        };
      } else if (rpc.method === "terrain.sample_height") {
        result = {
          ok: true,
          hit: true,
          worldX: rpc.params?.worldX,
          worldZ: rpc.params?.worldZ,
          worldY: 12.5,
          normHeight: 0.4167,
          attribute: "None",
          tileEntityId: 50,
        };
      } else if (rpc.method === "terrain.sculpt") {
        result = {
          ok: true,
          entityId: rpc.params?.entityId,
          mode: rpc.params?.mode,
          applied: true,
          seamsSynced: 2,
          canUndo: true,
        };
      } else if (rpc.method === "terrain.paint_layer") {
        result = {
          ok: true,
          entityId: rpc.params?.entityId,
          layerIndex: rpc.params?.layerIndex,
          applied: true,
          canUndo: true,
        };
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

    const removed = await router.removeComponent({ entityId: 99, type: "Engine::LightComponent" });
    assert.equal(removed.isError, undefined);
    assert.equal(removed.data.mode, "editor-live");
    assert.equal(removed.data.entityId, 99);
    assert.equal(removed.data.type, "Engine::LightComponent");

    const batched = await router.batchSceneOps({
      ops: [
        { op: "create_entity", name: "BatchNode" },
        { op: "remove_component", entityId: 99, type: "Engine::LightComponent" },
      ],
    });
    assert.equal(batched.isError, undefined);
    assert.equal(batched.data.mode, "editor-live");
    assert.equal(batched.data.appliedCount, 2);

    const sentBefore = receivedMethods.filter((m) => m.startsWith("scene.")).length;
    for (const args of [{ dryRun: true }, { scenePath: "Project://Scenes/Other.bamscene.json" }]) {
      const rejected = await router.deleteEntity({ entityId: 99, ...args });
      assert.equal(rejected.isError, true);
      assert.equal((rejected.data.error as { code: string }).code, "UNSUPPORTED_IN_LIVE_MODE");

      const batchRejected = await router.batchSceneOps({ ops: [{ op: "create_entity" }], ...args });
      assert.equal(batchRejected.isError, true);
      assert.equal((batchRejected.data.error as { code: string }).code, "UNSUPPORTED_IN_LIVE_MODE");
    }
    assert.equal(receivedMethods.filter((m) => m.startsWith("scene.")).length, sentBefore);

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

    const reloaded = await router.reloadAsset({ path: "Project://Materials/Default.bammat.json" });
    assert.equal(reloaded.isError, undefined);
    assert.equal(reloaded.data.mode, "editor-live");
    assert.equal(reloaded.data.ok, true);
    assert.equal(reloaded.data.reloaded, true);
    assert.equal(reloaded.data.kind, "material");

    const reimported = await router.reimportAsset({ path: "Project://Textures/Hero.png.bamimport.json" });
    assert.equal(reimported.isError, undefined);
    assert.equal(reimported.data.mode, "editor-live");
    assert.equal(reimported.data.ok, true);
    assert.equal(reimported.data.reimported, true);
    assert.equal(reimported.data.kind, "texture");
    assert.equal(reimported.data.targetPath, "C:\\P\\Assets\\Textures\\Hero.png");

    const validated = await router.validateAsset({ path: "Project://Materials/Default.bammat.json" });
    assert.equal(validated.isError, undefined);
    assert.equal(validated.data.mode, "editor-live");
    assert.equal(validated.data.ok, true);
    assert.equal(validated.data.valid, true);
    assert.equal(validated.data.kind, "material");

    const shaderChecked = await router.checkShader({ path: "Project://Shaders/Custom.hlsl" });
    assert.equal(shaderChecked.isError, undefined);
    assert.equal(shaderChecked.data.mode, "editor-live");
    assert.equal(shaderChecked.data.ok, true);
    assert.equal(shaderChecked.data.valid, true);
    assert.equal(shaderChecked.data.kind, "hlsl");
    assert.equal(shaderChecked.data.errorCount, 0);
    assert.equal(shaderChecked.data.warningCount, 0);
    assert.deepEqual(shaderChecked.data.diagnostics, []);

    const prefab = await router.createPrefab({ entityId: 99, path: "Project://Prefabs/Hero.bamprefab.json" });
    assert.equal(prefab.isError, undefined);
    assert.equal(prefab.data.mode, "editor-live");
    assert.equal(prefab.data.ok, true);
    assert.equal(prefab.data.entityId, 99);
    assert.equal(prefab.data.uri, "Project://Prefabs/Hero.bamprefab.json");

    const duplicated = await router.duplicateEntity({ entityId: 99, name: "BridgeHeroCopy", parentId: 0 });
    assert.equal(duplicated.isError, undefined);
    assert.equal(duplicated.data.mode, "editor-live");
    assert.equal(duplicated.data.ok, true);
    assert.equal(duplicated.data.sourceEntityId, 99);
    assert.equal(duplicated.data.entityId, 100);
    assert.equal(duplicated.data.canUndo, true);

    const selected = await router.selectEntities({ entityIds: [99, 100] });
    assert.equal(selected.isError, undefined);
    assert.equal(selected.data.mode, "editor-live");
    assert.equal(selected.data.ok, true);
    assert.deepEqual(selected.data.selectedIds, [99, 100]);
    assert.deepEqual(selected.data.missingIds, []);

    const undone = await router.undoRedo({ action: "undo", steps: 2 });
    assert.equal(undone.isError, undefined);
    assert.equal(undone.data.mode, "editor-live");
    assert.equal(undone.data.ok, true);
    assert.equal(undone.data.action, "undo");
    assert.equal(undone.data.appliedSteps, 2);
    assert.equal(undone.data.canUndo, false);
    assert.equal(undone.data.canRedo, true);

    const terrainInfo = await router.terrainGetInfo({ entityId: 50 });
    assert.equal(terrainInfo.isError, undefined);
    assert.equal(terrainInfo.data.mode, "editor-live");
    assert.equal(terrainInfo.data.ok, true);
    assert.equal(terrainInfo.data.terrainCount, 1);

    const sampled = await router.terrainSampleHeight({ worldX: 10.5, worldZ: -4.25 });
    assert.equal(sampled.isError, undefined);
    assert.equal(sampled.data.mode, "editor-live");
    assert.equal(sampled.data.ok, true);
    assert.equal(sampled.data.hit, true);
    assert.equal(sampled.data.worldY, 12.5);
    assert.equal(sampled.data.tileEntityId, 50);

    const sculpted = await router.terrainSculpt({
      entityId: 50,
      mode: "raise",
      worldPos: [10, 0, -4],
      radius: 8,
      strength: 3,
      falloff: 0.4,
      dt: 0.1,
    });
    assert.equal(sculpted.isError, undefined);
    assert.equal(sculpted.data.ok, true);
    assert.equal(sculpted.data.entityId, 50);
    assert.equal(sculpted.data.mode, "raise");
    assert.equal(sculpted.data.applied, true);
    assert.equal(sculpted.data.seamsSynced, 2);
    assert.equal(sculpted.data.canUndo, true);

    const painted = await router.terrainPaintLayer({
      entityId: 50,
      layerIndex: 2,
      worldPos: [10, 0, -4],
      radius: 6,
      intensity: 0.8,
      falloff: 0.5,
    });
    assert.equal(painted.isError, undefined);
    assert.equal(painted.data.mode, "editor-live");
    assert.equal(painted.data.ok, true);
    assert.equal(painted.data.entityId, 50);
    assert.equal(painted.data.layerIndex, 2);
    assert.equal(painted.data.applied, true);
    assert.equal(painted.data.canUndo, true);

    assert.ok(receivedMethods.includes("bridge.ping"));
    assert.ok(receivedMethods.includes("editor.get_state"));
    assert.ok(receivedMethods.includes("scene.create_entity"));
    assert.ok(receivedMethods.includes("scene.remove_component"));
    assert.ok(receivedMethods.includes("scene.batch"));
    assert.ok(receivedMethods.includes("viewport.capture"));
    assert.ok(receivedMethods.includes("assets.reload"));
    assert.ok(receivedMethods.includes("assets.reimport"));
    assert.ok(receivedMethods.includes("assets.validate"));
    assert.ok(receivedMethods.includes("shader.check"));
    assert.ok(receivedMethods.includes("prefab.create"));
    assert.ok(receivedMethods.includes("scene.duplicate_entity"));
    assert.ok(receivedMethods.includes("editor.select_entities"));
    assert.ok(receivedMethods.includes("editor.undo_redo"));
    assert.ok(receivedMethods.includes("terrain.get_info"));
    assert.ok(receivedMethods.includes("terrain.sample_height"));
    assert.ok(receivedMethods.includes("terrain.sculpt"));
    assert.ok(receivedMethods.includes("terrain.paint_layer"));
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

    const batchMissingScene = await router.batchSceneOps({ ops: [{ op: "create_entity", name: "OfflineNode" }] });
    assert.equal(batchMissingScene.isError, true);
    assert.equal((batchMissingScene.data.error as { code: string }).code, "MISSING_SCENE_PATH");

    // Read asset inside Assets/ and reject path traversal
    const readDemo = await router.readAsset({ path: "Project://Scenes/Demo.bamscene.json" });
    assert.equal(readDemo.isError, undefined);
    assert.equal(readDemo.data.mode, "offline-cli");
    assert.equal(readDemo.data.ok, true);
    assert.equal(readDemo.data.uri, "Project://Scenes/Demo.bamscene.json");
    assert.equal(readDemo.data.content, "{}");

    const readEscaped = await router.readAsset({ path: "../../secret.json" });
    assert.equal(readEscaped.isError, true);
    assert.equal((readEscaped.data.error as { code: string }).code, "PATH_OUTSIDE_PROJECT");

    // Write asset: create new .bammat.json, reject invalid JSON, reject overwrite when overwrite=false
    const matJson = JSON.stringify({ shader: "Project://Shaders/PBR.bamshader.json", roughness: 0.5 }, null, 2);
    const written = await router.writeAsset({ path: "Project://Materials/NewMat.bammat.json", content: matJson });
    assert.equal(written.isError, undefined);
    assert.equal(written.data.mode, "offline-cli");
    assert.equal(written.data.ok, true);
    assert.equal(written.data.uri, "Project://Materials/NewMat.bammat.json");
    assert.equal(written.data.created, true);

    const readBack = await router.readAsset({ path: "Project://Materials/NewMat.bammat.json" });
    assert.equal(readBack.isError, undefined);
    assert.equal(readBack.data.content, matJson);

    const invalidJson = await router.writeAsset({ path: "Project://Materials/Broken.bammat.json", content: "{bad json" });
    assert.equal(invalidJson.isError, true);
    assert.equal((invalidJson.data.error as { code: string }).code, "INVALID_JSON");

    const noOverwrite = await router.writeAsset({
      path: "Project://Materials/NewMat.bammat.json",
      content: "{}",
      overwrite: false,
    });
    assert.equal(noOverwrite.isError, true);
    assert.equal((noOverwrite.data.error as { code: string }).code, "ASSET_ALREADY_EXISTS");

    // Offline control_pie returns EDITOR_OFFLINE
    const pieErr = await router.controlPie({ action: "play" });
    assert.equal(pieErr.isError, true);
    assert.equal((pieErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const openErr = await router.openScene({ path: "Project://Scenes/Main.bamscene.json" });
    assert.equal((openErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    // Offline reload_asset, reimport_asset, check_shader return EDITOR_OFFLINE
    const reloadErr = await router.reloadAsset({ path: "Project://Materials/NewMat.bammat.json" });
    assert.equal(reloadErr.isError, true);
    assert.equal((reloadErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const reimportErr = await router.reimportAsset({ path: "Project://Textures/Hero.png.bamimport.json" });
    assert.equal(reimportErr.isError, true);
    assert.equal((reimportErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const checkShaderErr = await router.checkShader({ path: "Project://Shaders/Custom.hlsl" });
    assert.equal(checkShaderErr.isError, true);
    assert.equal((checkShaderErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    // Offline create_prefab, duplicate_entity, select_entities, undo_redo return EDITOR_OFFLINE
    const prefabErr = await router.createPrefab({ entityId: 1, path: "Project://Prefabs/Hero.bamprefab.json" });
    assert.equal(prefabErr.isError, true);
    assert.equal((prefabErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const dupErr = await router.duplicateEntity({ entityId: 1 });
    assert.equal(dupErr.isError, true);
    assert.equal((dupErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const selectErr = await router.selectEntities({ entityIds: [1] });
    assert.equal(selectErr.isError, true);
    assert.equal((selectErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const undoErr = await router.undoRedo({ action: "undo" });
    assert.equal(undoErr.isError, true);
    assert.equal((undoErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    // Offline terrain tools return EDITOR_OFFLINE
    const terrainInfoErr = await router.terrainGetInfo({});
    assert.equal(terrainInfoErr.isError, true);
    assert.equal((terrainInfoErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const terrainSampleErr = await router.terrainSampleHeight({ worldX: 0, worldZ: 0 });
    assert.equal(terrainSampleErr.isError, true);
    assert.equal((terrainSampleErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const terrainSculptErr = await router.terrainSculpt({ entityId: 1, mode: "raise", worldPos: [0, 0, 0], radius: 5 });
    assert.equal(terrainSculptErr.isError, true);
    assert.equal((terrainSculptErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const terrainPaintErr = await router.terrainPaintLayer({ entityId: 1, layerIndex: 0, worldPos: [0, 0, 0], radius: 5 });
    assert.equal(terrainPaintErr.isError, true);
    assert.equal((terrainPaintErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    // Offline validate_asset: valid .bammat.json, broken JSON diagnostic, and path traversal rejection
    const validMat = await router.validateAsset({ path: "Project://Materials/NewMat.bammat.json" });
    assert.equal(validMat.isError, undefined);
    assert.equal(validMat.data.mode, "offline-cli");
    assert.equal(validMat.data.ok, true);
    assert.equal(validMat.data.valid, true);
    assert.equal(validMat.data.kind, "material");
    assert.deepEqual(validMat.data.diagnostics, []);

    const brokenMatPath = path.join(projectRoot, "Assets", "Materials", "Broken.bammat.json");
    await fs.writeFile(brokenMatPath, "{broken json", "utf8");
    const brokenMat = await router.validateAsset({ path: "Project://Materials/Broken.bammat.json" });
    assert.equal(brokenMat.isError, undefined);
    assert.equal(brokenMat.data.mode, "offline-cli");
    assert.equal(brokenMat.data.ok, true);
    assert.equal(brokenMat.data.valid, false);
    assert.equal(brokenMat.data.kind, "material");
    const brokenDiags = brokenMat.data.diagnostics as Array<{ severity: string; code: string; message: string }>;
    assert.equal(brokenDiags.length, 1);
    assert.equal(brokenDiags[0].code, "INVALID_JSON");

    const validateEscaped = await router.validateAsset({ path: "../../secret.json" });
    assert.equal(validateEscaped.isError, true);
    assert.equal((validateEscaped.data.error as { code: string }).code, "PATH_OUTSIDE_PROJECT");
  } finally {
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});
