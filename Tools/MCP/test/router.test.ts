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
  const receivedModelPlacements: unknown[] = [];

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
      } else if (rpc.method === "scene.instantiate_model") {
        receivedModelPlacements.push(rpc.params?.placement);
        result = { ok: true, entityId: 100, canUndo: true };
      } else if (rpc.method === "scene.remove_component") {
        result = { ok: true, entityId: rpc.params?.entityId, type: rpc.params?.type, canUndo: true };
      } else if (rpc.method === "scene.batch") {
        result = { ok: true, appliedCount: Array.isArray(rpc.params?.ops) ? rpc.params.ops.length : 0, canUndo: true };
      } else if (rpc.method === "scene.open") {
        result = { ok: true, path: "c:\\p\\assets\\live.bamscene.json", sceneLoading: true };
      } else if (rpc.method === "viewport.get_camera") {
        result = {
          ok: true,
          position: [0, 4, -8],
          forward: [0, -0.447, 0.894],
          rotation: [26.565, 0, 0],
          projection: "perspective",
          fov: 60,
          nearPlane: 0.1,
          farPlane: 1000,
          speed: 100,
        };
      } else if (rpc.method === "viewport.set_camera") {
        result = { ok: true, ...rpc.params };
      } else if (rpc.method === "viewport.get_debug_options") {
        result = {
          ok: true,
          grid: true,
          colliders: false,
          gameplayGizmos: true,
          navGrid: false,
          navMesh: false,
          realtime: true,
          showFinalComposed: true,
          selectedRenderTarget: "",
          availableRenderTargets: ["Scene Viewport_Albedo", "Scene Viewport_Normal"],
          channelView: "rgba",
        };
      } else if (rpc.method === "viewport.set_debug_options") {
        result = {
          ok: true,
          grid: rpc.params?.grid ?? true,
          colliders: rpc.params?.colliders ?? false,
          gameplayGizmos: rpc.params?.gameplayGizmos ?? true,
          navGrid: rpc.params?.navGrid ?? false,
          navMesh: rpc.params?.navMesh ?? false,
          realtime: rpc.params?.realtime ?? true,
          showFinalComposed: rpc.params?.showFinalComposed ?? false,
          selectedRenderTarget: rpc.params?.previewRenderTarget ?? "",
          availableRenderTargets: ["Scene Viewport_Albedo", "Scene Viewport_Normal"],
          channelView: rpc.params?.channelView ?? "rgba",
        };
      } else if (rpc.method === "viewport.get_render_settings" || rpc.method === "viewport.set_render_settings") {
        result = {
          ok: true,
          upscalerBackend: rpc.params?.upscalerBackend ?? "nativeTSR",
          upscalingQuality: rpc.params?.upscalingQuality ?? "native",
        };
      } else if (rpc.method === "viewport.get_post_process" || rpc.method === "viewport.set_post_process") {
        result = {
          ok: true,
          Effects: [{ Name: rpc.params?.effectName ?? "Bloom", Enabled: rpc.params?.enabled ?? false }],
        };
      } else if (rpc.method === "editor.get_stats") {
        result = {
          ok: true,
          fps: 60,
          deltaTime: 0.0166,
          totalTime: 12.5,
          fixedStep: 0.0166667,
          targetFps: 60,
          timeScale: 1.0,
          playState: "Edit",
          entityCount: 12,
          metricsAvailable: true,
          renderSucceeded: true,
          drawCalls: 4,
          indexedDrawCalls: 36,
          totalDrawCalls: 40,
          submittedVertices: 12000,
          submittedIndices: 36000,
          totalCpuTimeMs: 2.1,
          totalGpuTimeMs: 4.5,
        };
      } else if (rpc.method === "scene.raycast") {
        result = {
          ok: true,
          hit: true,
          count: 1,
          hits: [
            {
              entityId: 42,
              entityName: "Floor",
              distance: 5.0,
              point: [0, 0, 0],
              normal: [0, 1, 0],
            },
          ],
          ...rpc.params,
        };
      } else if (rpc.method === "scene.get_bounds") {
        result = {
          ok: true,
          entityId: rpc.params?.entityId,
          hasBounds: true,
          worldPosition: [1, 2, 3],
          min: [0, 1, 2],
          max: [2, 3, 4],
          center: [1, 2, 3],
          extents: [1, 1, 1],
        };
      } else if (rpc.method === "pie.inject_input") {
        result = {
          ok: true,
          virtualInputEnabled: rpc.params?.enabled ?? true,
          gameplayInputEnabled: rpc.params?.gameplayInput ?? true,
          keysApplied: Array.isArray(rpc.params?.keys) ? rpc.params.keys.length : 0,
          mouseButtonsApplied: Array.isArray(rpc.params?.mouseButtons) ? rpc.params.mouseButtons.length : 0,
          ...rpc.params,
        };
      } else if (rpc.method === "pie.set_time_scale") {
        result = { ok: true, timeScale: rpc.params?.scale };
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
    const modelUri = "Project://Models/Test.bammodel";
    const expandedModel = await router.instantiateModel({ uri: modelUri });
    const compactModel = await router.instantiateModel({ uri: modelUri, placement: "compact" });
    const explicitExpandedModel = await router.instantiateModel({ uri: modelUri, placement: "expanded" });
    for (const model of [expandedModel, compactModel, explicitExpandedModel]) {
      assert.equal(model.data.mode, "editor-live");
      assert.equal(model.data.entityId, 100);
    }
    assert.deepEqual(receivedModelPlacements, [undefined, "compact", "expanded"]);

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

    const gotCamera = await router.getViewportCamera();
    assert.equal(gotCamera.isError, undefined);
    assert.equal(gotCamera.data.mode, "editor-live");
    assert.equal(gotCamera.data.projection, "perspective");
    assert.equal(gotCamera.data.fov, 60);

    const extCamera = await router.setViewportCamera({
      position: [1, 5, -10],
      rotation: [15, 45, 0],
      projection: "orthographic",
      fov: 75,
      speed: 25,
      nearPlane: 0.2,
      farPlane: 2000,
    });
    assert.equal(extCamera.isError, undefined);
    assert.deepEqual(extCamera.data.position, [1, 5, -10]);
    assert.deepEqual(extCamera.data.rotation, [15, 45, 0]);
    assert.equal(extCamera.data.projection, "orthographic");
    assert.equal(extCamera.data.fov, 75);
    assert.equal(extCamera.data.speed, 25);
    assert.equal(extCamera.data.nearPlane, 0.2);
    assert.equal(extCamera.data.farPlane, 2000);

    const debugOpts = await router.getViewportDebugOptions();
    assert.equal(debugOpts.isError, undefined);
    assert.equal(debugOpts.data.mode, "editor-live");
    assert.equal(debugOpts.data.grid, true);
    assert.equal(debugOpts.data.channelView, "rgba");

    const updatedDebugOpts = await router.setViewportDebugOptions({
      colliders: true,
      grid: false,
      previewRenderTarget: "Scene Viewport_Normal",
      channelView: "r",
    });
    assert.equal(updatedDebugOpts.isError, undefined);
    assert.equal(updatedDebugOpts.data.colliders, true);
    assert.equal(updatedDebugOpts.data.grid, false);
    assert.equal(updatedDebugOpts.data.selectedRenderTarget, "Scene Viewport_Normal");
    assert.equal(updatedDebugOpts.data.channelView, "r");

    const stats = await router.getEditorStats();
    assert.equal(stats.isError, undefined);
    assert.equal(stats.data.mode, "editor-live");
    assert.equal(stats.data.fps, 60);
    assert.equal(stats.data.totalDrawCalls, 40);

    const ray = await router.raycastScene({ origin: [0, 5, 0], direction: [0, -1, 0], maxDistance: 50, all: true });
    assert.equal(ray.isError, undefined);
    assert.equal(ray.data.mode, "editor-live");
    assert.equal(ray.data.hit, true);
    assert.equal(ray.data.count, 1);
    assert.equal(ray.data.maxDistance, 50);
    assert.equal(ray.data.all, true);

    const bounds = await router.getEntityBounds({ entityId: 42 });
    assert.equal(bounds.isError, undefined);
    assert.equal(bounds.data.mode, "editor-live");
    assert.equal(bounds.data.entityId, 42);
    assert.equal(bounds.data.hasBounds, true);
    assert.deepEqual(bounds.data.center, [1, 2, 3]);

    const injected = await router.injectPieInput({
      enabled: true,
      gameplayInput: true,
      keys: [{ key: "W", pressed: true }],
      mouseButtons: [{ button: "left", pressed: true }],
      mouseDelta: [10, -5],
      mouseScroll: [0, 1],
    });
    assert.equal(injected.isError, undefined);
    assert.equal(injected.data.mode, "editor-live");
    assert.equal(injected.data.virtualInputEnabled, true);
    assert.equal(injected.data.keysApplied, 1);
    assert.equal(injected.data.mouseButtonsApplied, 1);
    assert.deepEqual(injected.data.mouseDelta, [10, -5]);

    const timeScale = await router.setTimeScale({ scale: 0.25 });
    assert.equal(timeScale.isError, undefined);
    assert.equal(timeScale.data.mode, "editor-live");
    assert.equal(timeScale.data.timeScale, 0.25);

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
    assert.ok(receivedMethods.includes("viewport.get_camera"));
    assert.ok(receivedMethods.includes("viewport.set_camera"));
    const renderSettings = await router.getViewportRenderSettings();
    assert.equal(renderSettings.data.ok, true);
    const updatedRender = await router.setViewportRenderSettings({ upscalerBackend: "fsr", upscalingQuality: "quality" });
    assert.equal(updatedRender.data.upscalerBackend, "fsr");
    const postProcess = await router.getPostProcessSettings();
    assert.equal(postProcess.data.ok, true);
    const updatedPost = await router.setPostProcessSettings({ effectName: "Bloom", enabled: true });
    assert.equal(updatedPost.data.ok, true);

    assert.ok(receivedMethods.includes("viewport.get_debug_options"));
    assert.ok(receivedMethods.includes("viewport.set_debug_options"));
    assert.ok(receivedMethods.includes("viewport.get_render_settings"));
    assert.ok(receivedMethods.includes("viewport.set_render_settings"));
    assert.ok(receivedMethods.includes("viewport.get_post_process"));
    assert.ok(receivedMethods.includes("viewport.set_post_process"));
    assert.ok(receivedMethods.includes("editor.get_stats"));
    assert.ok(receivedMethods.includes("scene.raycast"));
    assert.ok(receivedMethods.includes("scene.get_bounds"));
    assert.ok(receivedMethods.includes("pie.inject_input"));
    assert.ok(receivedMethods.includes("pie.set_time_scale"));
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

    // Offline Phase H debugging tools return EDITOR_OFFLINE
    const getCamErr = await router.getViewportCamera();
    assert.equal(getCamErr.isError, true);
    assert.equal((getCamErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const setCamErr = await router.setViewportCamera({ position: [0, 2, -5], rotation: [10, 0, 0], fov: 65 });
    assert.equal(setCamErr.isError, true);
    assert.equal((setCamErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const getDebugErr = await router.getViewportDebugOptions();
    assert.equal(getDebugErr.isError, true);
    assert.equal((getDebugErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const setDebugErr = await router.setViewportDebugOptions({ colliders: true });
    assert.equal(setDebugErr.isError, true);
    assert.equal((setDebugErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const statsErr = await router.getEditorStats();
    assert.equal(statsErr.isError, true);
    assert.equal((statsErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const rayErr = await router.raycastScene({ origin: [0, 5, 0], direction: [0, -1, 0] });
    assert.equal(rayErr.isError, true);
    assert.equal((rayErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const boundsErr = await router.getEntityBounds({ entityId: 1 });
    assert.equal(boundsErr.isError, true);
    assert.equal((boundsErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const inputErr = await router.injectPieInput({ enabled: true, keys: [{ key: "W", pressed: true }] });
    assert.equal(inputErr.isError, true);
    assert.equal((inputErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const timeScaleErr = await router.setTimeScale({ scale: 0.5 });
    assert.equal(timeScaleErr.isError, true);
    assert.equal((timeScaleErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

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

    // Offline telemetry tools return EDITOR_OFFLINE
    const startPerfErr = await router.startPerfCapture({ targetFrames: 120, label: "offline" });
    assert.equal(startPerfErr.isError, true);
    assert.equal((startPerfErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const getPerfErr = await router.getPerfCapture({});
    assert.equal(getPerfErr.isError, true);
    assert.equal((getPerfErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const runtimeErr = await router.getRuntimeInfo();
    assert.equal(runtimeErr.isError, true);
    assert.equal((runtimeErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const rgErr = await router.getRenderGraphStats({});
    assert.equal(rgErr.isError, true);
    assert.equal((rgErr.data.error as { code: string }).code, "EDITOR_OFFLINE");

    const consoleErr = await router.execConsole({ command: "help" });
    assert.equal(consoleErr.isError, true);
    assert.equal((consoleErr.data.error as { code: string }).code, "EDITOR_OFFLINE");
  } finally {
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});

test("routes telemetry RPC tools to live Editor bridge", async () => {
  const projectRoot = await makeTempProject();
  const token = "test-telemetry-token-0123456789abcdef0123456789abcdef0123456789";
  const received: Array<{ method: string; params: Record<string, unknown> }> = [];

  const server = http.createServer((req, res) => {
    if (req.headers.authorization !== `Bearer ${token}`) {
      res.writeHead(401, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: null, error: { code: -32001, message: "Unauthorized", data: { code: "UNAUTHORIZED" } } }));
      return;
    }

    let body = "";
    req.setEncoding("utf8");
    req.on("data", (chunk) => { body += chunk; });
    req.on("end", () => {
      const rpc = JSON.parse(body) as { id: number; method: string; params?: Record<string, unknown> };
      received.push({ method: rpc.method, params: rpc.params ?? {} });

      let result: Record<string, unknown> = { ok: true };
      if (rpc.method === "bridge.ping") {
        result = { ok: true, protocolVersion: 1, port: 0 };
      } else if (rpc.method === "telemetry.start_perf_capture") {
        result = { ok: true, recording: true, targetFrames: 300, label: "r0" };
      } else if (rpc.method === "telemetry.get_perf_capture") {
        result = { ok: true, recording: false, recordedFrames: 300, targetFrames: 300, vramPeakMB: 1420, summary: [{ name: "DeltaMs", mean: 8.2, p50: 8.1, p95: 9.4, max: 11.0 }] };
      } else if (rpc.method === "telemetry.get_runtime_info") {
        result = { ok: true, rhi: "DirectX12", buildConfig: "Release", adapter: "RTX", gpuDrivenEnabled: false, gpuDrivenSupported: true, gpuDrivenCvar: false, gpuDrivenActive: false };
      } else if (rpc.method === "telemetry.get_render_graph_stats") {
        result = {
          ok: true,
          detailed: Boolean(rpc.params?.detailed),
          snapshotAvailable: true,
          passCount: 12,
          executedPassCount: 10,
          culledPassCount: 2,
          aliasedGroups: rpc.params?.detailed ? [{ heapIndex: 0, offsetBytes: 0, sizeBytes: 15073280, resources: [{ name: "Lighting.HdrColor", firstPass: 3, lastPass: 5 }] }] : undefined,
          barriersTruncated: false,
        };
      } else if (rpc.method === "telemetry.exec_console") {
        result = { ok: true, resultCode: "Ok", outputLines: ["r.GpuDriven = 1"], suggestions: [] };
      } else if (rpc.method === "telemetry.list_cvars") {
        result = {
          ok: true,
          prefix: rpc.params?.prefix ?? "",
          totalMatched: 2,
          truncated: false,
          cvars: [
            { name: "r.dx12serializeframe", value: "false", defaultValue: "false", type: "bool", flags: ["Cheat"], help: "Serialize DX12 frame fence" },
            { name: "r.gpudriven", value: "false", defaultValue: "false", type: "bool", flags: [], help: "Enable GPU-driven culling" },
          ],
        };
      } else if (rpc.method === "telemetry.readback_render_target") {
        result = {
          ok: true,
          renderTarget: rpc.params?.renderTarget ?? "Scene View_Lighting_HdrColor",
          frames: rpc.params?.frames ?? 1,
          samples: [{ sampleIndex: 0, frameIndex: 101, minRgb: [0.1, 0.1, 0.1], maxRgb: [0.8, 0.8, 0.9], meanRgb: [0.2, 0.22, 0.25], meanLuma: 0.218, blueRatio: 0.373, deltaFromPrevLuma: 0, nanInfCount: 0 }],
          maxLumaSpike: 0.0,
          maxBlueRatioDelta: 0.0,
          totalNanInfCount: 0,
        };
      } else if (rpc.method === "telemetry.inspect_lighting_buffer") {
        result = {
          ok: true,
          frameIndex: 101,
          slotIndex: 0,
          frameResourceCount: 3,
          lightCount: 2,
          directionalLightIndex: 0,
          shadowOwnerIndices: [0],
          headerValid: true,
          paddingZero: true,
        };
      } else if (rpc.method === "viewport.capture") {
        result = {
          ok: true,
          view: rpc.params?.view ?? "scene",
          renderTarget: rpc.params?.renderTarget ?? "Scene View_PostProcess",
          path: path.join(projectRoot, "Saved", "Screenshots", "nonexistent_on_client.png"),
          width: 1920,
          height: 1080,
          bytes: 4522692,
          waitedFrames: rpc.params?.waitForFrames ?? 0,
          mimeType: "image/png",
          thumbnailWidth: rpc.params?.thumbnailWidth ?? 640,
          thumbnailHeight: 360,
          truncated: false,
          inlineBase64: TINY_PNG.toString("base64"),
        };
      }

      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: rpc.id, result }));
    });
  });

  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", () => resolve()));
  const addr = server.address();
  const port = typeof addr === "object" && addr ? addr.port : 0;

  await fs.mkdir(path.join(projectRoot, ".bam"), { recursive: true });
  await fs.writeFile(
    path.join(projectRoot, ".bam", "editor-bridge.json"),
    JSON.stringify({ protocolVersion: 1, pid: process.pid, port, token, projectRoot }),
    "utf8"
  );

  try {
    const config = makeConfig(projectRoot);
    const router = new BamToolRouter({
      config,
      bridge: new EditorBridgeClient(projectRoot, 5000),
      offline: new OfflineCliClient(config),
    });

    const startRes = await router.startPerfCapture({ targetFrames: 300, label: "r0", stopIfRunning: true });
    assert.equal(startRes.isError, undefined);
    assert.equal(startRes.data.recording, true);

    const getRes = await router.getPerfCapture({ stop: false });
    assert.equal(getRes.isError, undefined);
    assert.equal(getRes.data.vramPeakMB, 1420);

    const rtRes = await router.getRuntimeInfo();
    assert.equal(rtRes.isError, undefined);
    assert.equal(rtRes.data.rhi, "DirectX12");
    assert.equal(rtRes.data.gpuDrivenSupported, true);
    assert.equal(rtRes.data.gpuDrivenCvar, false);
    assert.equal(rtRes.data.gpuDrivenActive, false);

    const rgRes = await router.getRenderGraphStats({ view: "Scene View", detailed: true, maxBarriers: 128 });
    assert.equal(rgRes.isError, undefined);
    assert.equal(rgRes.data.executedPassCount, 10);
    assert.equal(rgRes.data.detailed, true);
    assert.ok(Array.isArray(rgRes.data.aliasedGroups) && rgRes.data.aliasedGroups.length === 1);

    const conRes = await router.execConsole({ command: "r.GpuDriven", recordHistory: false });
    assert.equal(conRes.isError, undefined);
    assert.equal(conRes.data.resultCode, "Ok");

    const cvarRes = await router.listCvars({ prefix: "r.", limit: 50 });
    assert.equal(cvarRes.isError, undefined);
    assert.equal(cvarRes.data.totalMatched, 2);

    const roiRes = await router.readbackRenderTarget({ renderTarget: "Scene View_Lighting_HdrColor", roi: { x: 800, y: 400, w: 32, h: 32 }, frames: 4 });
    assert.equal(roiRes.isError, undefined);
    assert.equal(roiRes.data.frames, 4);
    assert.equal(roiRes.data.maxLumaSpike, 0.0);

    const lbRes = await router.inspectLightingBuffer({ maxLights: 8 });
    assert.equal(lbRes.isError, undefined);
    assert.equal(lbRes.data.headerValid, true);
    assert.deepEqual(lbRes.data.shadowOwnerIndices, [0]);

    const capRes = await router.captureViewport({
      view: "scene",
      renderTarget: "Scene View_Lighting_HdrColor",
      waitForFrames: 2,
      thumbnailWidth: 640,
      includeImage: true,
    });
    assert.equal(capRes.isError, undefined);
    assert.equal(capRes.imageBase64, TINY_PNG.toString("base64"));
    assert.equal(capRes.data.inlineBase64, TINY_PNG.toString("base64"));
    assert.equal(capRes.data.waitedFrames, 2);

    const methods = received.map((r) => r.method);
    assert.ok(methods.includes("telemetry.start_perf_capture"));
    assert.ok(methods.includes("telemetry.get_perf_capture"));
    assert.ok(methods.includes("telemetry.get_runtime_info"));
    assert.ok(methods.includes("telemetry.get_render_graph_stats"));
    assert.ok(methods.includes("telemetry.exec_console"));
    assert.ok(methods.includes("telemetry.list_cvars"));
    assert.ok(methods.includes("telemetry.readback_render_target"));
    assert.ok(methods.includes("telemetry.inspect_lighting_buffer"));
    assert.ok(methods.includes("viewport.capture"));
  } finally {
    await new Promise<void>((resolve) => server.close(() => resolve()));
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});

test("auto-discovers live Editor from global registry and switches active project", async () => {
  const defaultProject = await makeTempProject();
  const demoProject = await makeTempProject();
  const registryDir = await fs.mkdtemp(path.join(os.tmpdir(), "bam-mcp-reg-"));
  const token = "autodiscover-token-0123456789abcdef0123456789abcdef0123456789ab";

  await fs.writeFile(path.join(demoProject, "DemoProject.bamproject"), "{}", "utf8");
  await fs.writeFile(path.join(demoProject, "Assets", "Scenes", "DemoOnly.bamscene.json"), "{}", "utf8");

  const server = http.createServer((req, res) => {
    if (req.headers.authorization !== `Bearer ${token}`) {
      res.writeHead(401, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: null, error: { code: -32001, message: "Unauthorized" } }));
      return;
    }
    let body = "";
    req.setEncoding("utf8");
    req.on("data", (chunk) => { body += chunk; });
    req.on("end", () => {
      const rpc = JSON.parse(body) as { id: number; method: string };
      let result: Record<string, unknown> = { ok: true };
      if (rpc.method === "bridge.ping") {
        result = { ok: true, protocolVersion: 1, pid: process.pid, port, projectRoot: demoProject };
      } else if (rpc.method === "editor.get_state") {
        result = { projectRoot: demoProject, projectName: path.basename(demoProject), sceneName: "DemoOnly" };
      }
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: rpc.id, result }));
    });
  });

  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", () => resolve()));
  const addr = server.address();
  const port = typeof addr === "object" && addr ? addr.port : 0;

  await fs.mkdir(path.join(demoProject, ".bam"), { recursive: true });
  const discoveryJson = JSON.stringify({
    protocolVersion: 1,
    pid: process.pid,
    port,
    token,
    projectRoot: demoProject,
    startedAtUtc: new Date().toISOString(),
  });
  await fs.writeFile(path.join(demoProject, ".bam", "editor-bridge.json"), discoveryJson, "utf8");
  await fs.writeFile(path.join(registryDir, `bridge-${process.pid}.json`), discoveryJson, "utf8");

  try {
    const config: McpRuntimeConfig = {
      ...makeConfig(defaultProject),
      autoDiscover: true,
      registryDir,
      projectSearchDirs: [path.dirname(demoProject)],
    };
    const offline = new OfflineCliClient(config);
    const bridge = new EditorBridgeClient(defaultProject, 5000, {
      autoDiscover: true,
      registryDir,
      projectSearchDirs: config.projectSearchDirs,
      onProjectRootChanged: (newRoot) => {
        config.projectRoot = newRoot;
        offline.setProjectRoot(newRoot);
      },
    });
    const router = new BamToolRouter({ config, bridge, offline });

    // Even though MCP started with defaultProject, get_editor_state auto-discovers live demoProject
    const state = await router.getEditorState();
    assert.equal(state.isError, undefined);
    assert.equal(state.data.mode, "editor-live");
    assert.equal(state.data.connected, true);
    assert.equal(state.data.projectRoot, demoProject);
    assert.equal(offline.getProjectRoot(), demoProject);

    // Offline asset read also reflects the switched projectRoot
    const readRes = await router.readAsset({ path: "Project://Scenes/DemoOnly.bamscene.json" });
    assert.equal(readRes.isError, undefined);
    assert.equal(readRes.data.content, "{}");

    // list_projects reports both liveEditors and knownProjects
    const listRes = await router.listProjects();
    assert.equal(listRes.isError, undefined);
    assert.equal(listRes.data.activeProjectRoot, demoProject);
    const liveEditors = listRes.data.liveEditors as Array<{ projectRoot: string }>;
    assert.equal(liveEditors.length, 1);
    assert.equal(liveEditors[0].projectRoot, demoProject);

    // select_project pins to defaultProject (offline) and rejects non-project dirs
    const pinRes = await router.selectProject({ projectRoot: defaultProject });
    assert.equal(pinRes.isError, undefined);
    assert.equal(pinRes.data.projectRoot, defaultProject);
    assert.equal(pinRes.data.connected, false);
    assert.equal(pinRes.data.projectLocked, true);

    const autoRes = await router.selectProject({ projectRoot: "auto" });
    assert.equal(autoRes.isError, undefined);
    assert.equal(autoRes.data.projectRoot, demoProject);
    assert.equal(autoRes.data.connected, true);
    assert.equal(autoRes.data.projectLocked, false);
  } finally {
    await new Promise<void>((resolve) => server.close(() => resolve()));
    await fs.rm(defaultProject, { recursive: true, force: true });
    await fs.rm(demoProject, { recursive: true, force: true });
    await fs.rm(registryDir, { recursive: true, force: true });
  }
});

test("import_assets supports batch import with async polling and get_import_status", async () => {
  const projectRoot = await makeTempProject();
  const token = "import-token-0123456789abcdef0123456789abcdef0123456789abcdef01";
  let statusPolls = 0;
  let lastImportParams: Record<string, unknown> | undefined;

  const server = http.createServer((req, res) => {
    if (req.headers.authorization !== `Bearer ${token}`) {
      res.writeHead(401, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: null, error: { code: -32001, message: "Unauthorized" } }));
      return;
    }
    let body = "";
    req.setEncoding("utf8");
    req.on("data", (chunk) => { body += chunk; });
    req.on("end", () => {
      const rpc = JSON.parse(body) as { id: number; method: string; params?: Record<string, unknown> };
      let result: Record<string, unknown> = { ok: true };
      if (rpc.method === "bridge.ping") {
        result = { ok: true, protocolVersion: 1, port, projectRoot };
      } else if (rpc.method === "assets.import") {
        lastImportParams = rpc.params;
        result = {
          ok: true,
          jobId: "import-1",
          status: "running",
          total: 2,
          queued: 1,
          running: 1,
          succeeded: 0,
          failed: 0,
          items: [
            { sourcePath: "I:/Assets/a.gltf", destDir: "Project://Models", kind: "model", status: "running" },
            { sourcePath: "I:/Assets/b.gltf", destDir: "Project://Models", kind: "model", status: "queued" },
          ],
        };
      } else if (rpc.method === "assets.import_status") {
        statusPolls++;
        const done = statusPolls >= 2;
        result = {
          ok: true,
          jobId: "import-1",
          status: done ? "completed" : "running",
          total: 2,
          queued: 0,
          running: done ? 0 : 1,
          succeeded: done ? 2 : 1,
          failed: 0,
          items: [
            { sourcePath: "I:/Assets/a.gltf", destDir: "Project://Models", kind: "model", status: "succeeded", createdAssetCount: 1, createdAssets: ["Project://Models/a/a.bammodel"] },
            { sourcePath: "I:/Assets/b.gltf", destDir: "Project://Models", kind: "model", status: done ? "succeeded" : "running", ...(done ? { createdAssetCount: 1, createdAssets: ["Project://Models/b/b.bammodel"] } : {}) },
          ],
        };
      }
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: rpc.id, result }));
    });
  });

  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", () => resolve()));
  const addr = server.address();
  const port = typeof addr === "object" && addr ? addr.port : 0;

  await fs.mkdir(path.join(projectRoot, ".bam"), { recursive: true });
  await fs.writeFile(
    path.join(projectRoot, ".bam", "editor-bridge.json"),
    JSON.stringify({ protocolVersion: 1, pid: process.pid, port, token, projectRoot }),
    "utf8"
  );

  try {
    const config = makeConfig(projectRoot);
    const router = new BamToolRouter({
      config,
      bridge: new EditorBridgeClient(projectRoot, 5000),
      offline: new OfflineCliClient(config),
    });

    const importRes = await router.importAssets({
      items: [
        { sourcePath: "I:/Assets/a.gltf", destDir: "Project://Models" },
        { sourcePath: "I:/Assets/b.gltf", destDir: "Project://Models" },
      ],
      modelOptions: { dccPreset: "blender", generateLods: true },
      waitForCompletion: true,
      waitTimeoutMs: 5000,
    });
    assert.equal(importRes.isError, undefined);
    assert.equal(importRes.data.status, "completed");
    assert.equal(importRes.data.succeeded, 2);
    assert.equal(statusPolls, 2);
    assert.ok(Array.isArray(lastImportParams?.items));

    const statusRes = await router.getImportStatus({ jobId: "import-1" });
    assert.equal(statusRes.isError, undefined);
    assert.equal(statusRes.data.jobId, "import-1");
  } finally {
    await new Promise<void>((resolve) => server.close(() => resolve()));
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});

test("BamToolRouter routes live screen-effect inspection and control RPCs", async () => {
  const projectRoot = await makeTempProject();
  const token = "screen-fx-token";
  const receivedControlParams: Array<Record<string, unknown>> = [];

  const server = http.createServer((req, res) => {
    const chunks: Buffer[] = [];
    req.on("data", (c) => chunks.push(c));
    req.on("end", () => {
      const rpc = JSON.parse(Buffer.concat(chunks).toString("utf8"));
      let result: unknown = { ok: true };
      if (rpc.method === "viewport.get_screen_effects") {
        result = { ok: true, hasActiveEffects: true, activeCount: 1, maxPasses: 4, effects: [{ mode: "SpeedLines", intensity: 0.8 }] };
      } else if (rpc.method === "viewport.control_screen_effect") {
        receivedControlParams.push((rpc.params ?? {}) as Record<string, unknown>);
        result = { ok: true, action: rpc.params?.action, channelKey: rpc.params?.channelKey, hasActiveEffects: true, activeCount: 1, effects: [] };
      }
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ jsonrpc: "2.0", id: rpc.id, result }));
    });
  });

  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", () => resolve()));
  const addr = server.address();
  const port = typeof addr === "object" && addr ? addr.port : 0;

  await fs.mkdir(path.join(projectRoot, ".bam"), { recursive: true });
  await fs.writeFile(
    path.join(projectRoot, ".bam", "editor-bridge.json"),
    JSON.stringify({ protocolVersion: 1, pid: process.pid, port, token, projectRoot }),
    "utf8"
  );

  try {
    const config = makeConfig(projectRoot);
    const router = new BamToolRouter({
      config,
      bridge: new EditorBridgeClient(projectRoot, 5000),
      offline: new OfflineCliClient(config),
    });

    const getRes = await router.getScreenEffects();
    assert.equal(getRes.isError, undefined);
    assert.equal(getRes.data.activeCount, 1);

    const ctrlRes = await router.controlScreenEffect({
      action: "set_channel",
      channelKey: "DashWind",
      effectType: "SpeedLines",
      intensity: 0.9,
      density: 56,
      blurStrength: 0.2,
    });
    assert.equal(ctrlRes.isError, undefined);
    assert.equal(receivedControlParams.length, 1);
    const lastControlParams = receivedControlParams[0];
    assert.equal(lastControlParams?.action, "set_channel");
    assert.equal(lastControlParams?.channelKey, "DashWind");
    assert.equal(lastControlParams?.effectType, "SpeedLines");
    assert.equal(lastControlParams?.density, 56);
  } finally {
    await new Promise<void>((resolve) => server.close(() => resolve()));
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});
