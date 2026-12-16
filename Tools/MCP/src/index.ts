#!/usr/bin/env node
import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { z } from "zod";
import { EditorBridgeClient } from "./bridgeClient.js";
import { loadConfig } from "./config.js";
import { OfflineCliClient } from "./offlineClient.js";
import { BamToolRouter, ToolResponsePayload } from "./router.js";

function toMcpToolResult(payload: ToolResponsePayload) {
  const content: Array<
    | { type: "text"; text: string }
    | { type: "image"; data: string; mimeType: string }
  > = [
    {
      type: "text",
      text: JSON.stringify(payload.data, null, 2),
    },
  ];

  if (payload.imageBase64) {
    content.push({
      type: "image",
      data: payload.imageBase64,
      mimeType: payload.imageMimeType ?? "image/png",
    });
  }

  return {
    content,
    isError: payload.isError ?? false,
  };
}

async function main() {
  const config = loadConfig();
  const bridge = new EditorBridgeClient(config.projectRoot, config.bridgeTimeoutMs);
  const offline = new OfflineCliClient({
    projectRoot: config.projectRoot,
    engineRoot: config.engineRoot,
    bamToolPath: config.bamToolPath,
    clientPath: config.clientPath,
    cliTimeoutMs: config.cliTimeoutMs,
  });
  const router = new BamToolRouter({ config, bridge, offline });

  const server = new McpServer({
    name: "bamengine-mcp",
    version: "0.1.0",
  });

  server.tool(
    "get_component_schema",
    "Look up BamEngine reflected component/type/enum schemas from engine-schema.json (summary if no filter is passed).",
    {
      component: z.string().optional().describe("Exact component name or qualified name (e.g. Engine::TransformComponent)."),
      type: z.string().optional().describe("Exact type or enum name."),
      query: z.string().optional().describe("Case-insensitive substring search across qualified type names."),
    },
    async (args) => toMcpToolResult(await router.getComponentSchema(args))
  );

  server.tool(
    "list_assets",
    "List project assets under Assets/ as Project:// URIs.",
    {
      subdir: z.string().optional().describe("Relative subdirectory inside Assets/."),
      extension: z.string().optional().describe("File extension filter (e.g. .bamscene.json, .bamprefab.json)."),
      query: z.string().optional().describe("Case-insensitive substring filter."),
      limit: z.number().int().min(1).max(1000).optional().describe("Max number of entries to return (default 200)."),
    },
    async (args) => toMcpToolResult(await router.listAssets(args))
  );

  server.tool(
    "read_asset",
    "Read a UTF-8 text or JSON asset file inside the project's Assets/ directory (max 2 MB).",
    {
      path: z.string().describe("Asset path as Project:// URI or Assets-relative path (e.g. Project://Materials/Default.bammat.json)."),
    },
    async (args) => toMcpToolResult(await router.readAsset(args))
  );

  server.tool(
    "write_asset",
    "Write a UTF-8 text or JSON asset file inside the project's Assets/ directory (validates JSON for .json paths; atomic write).",
    {
      path: z.string().describe("Asset path as Project:// URI or Assets-relative path (e.g. Project://Materials/NewMat.bammat.json)."),
      content: z.string().describe("Full UTF-8 text content to write."),
      overwrite: z.boolean().optional().describe("Overwrite existing file if it exists (default: true)."),
    },
    async (args) => toMcpToolResult(await router.writeAsset(args))
  );

  server.tool(
    "validate_asset",
    "Validate an asset file inside Assets/ (checks existence, asset kind, and JSON syntax for .json assets).",
    {
      path: z.string().describe("Asset path as Project:// URI or Assets-relative path (e.g. Project://Materials/Default.bammat.json)."),
    },
    async (args) => toMcpToolResult(await router.validateAsset(args))
  );

  server.tool(
    "reload_asset",
    "Immediately hot-reload a modified asset or .hlsl shader in the running BamEngine Editor (live Editor only).",
    {
      path: z.string().describe("Asset path as Project:// URI or Assets-relative path (e.g. Project://Materials/Default.bammat.json)."),
    },
    async (args) => toMcpToolResult(await router.reloadAsset(args))
  );

  server.tool(
    "reimport_asset",
    "Reimport an asset or .bamimport.json sidecar's companion source asset in the running BamEngine Editor (live Editor only).",
    {
      path: z.string().describe("Asset or .bamimport.json sidecar path as Project:// URI or Assets-relative path (e.g. Project://Textures/Hero.png.bamimport.json)."),
    },
    async (args) => toMcpToolResult(await router.reimportAsset(args))
  );

  server.tool(
    "check_shader",
    "Recompile a .hlsl/.hlsli shader or validate a .bamshader.json asset in the running BamEngine Editor and return structured diagnostics (live Editor only).",
    {
      path: z.string().describe("Shader path (.hlsl, .hlsli, or .bamshader.json) as Project:// URI or Assets-relative path (e.g. Project://Shaders/Custom.hlsl)."),
    },
    async (args) => toMcpToolResult(await router.checkShader(args))
  );

  server.tool(
    "get_editor_state",
    "Get live BamEngine Editor state (scene, dirty flag, PIE state, Undo availability) or offline connection status.",
    {},
    async () => toMcpToolResult(await router.getEditorState())
  );

  server.tool(
    "get_scene_hierarchy",
    "List entities, parent/child links, and attached component names in the active Editor scene or an offline scene file.",
    {
      scenePath: z.string().optional().describe("Required when Editor is offline (e.g. Project://Scenes/Main.bamscene.json)."),
      parentId: z.number().int().nonnegative().optional().describe("Optional parent entity ID filter (live Editor)."),
      nameContains: z.string().optional().describe("Optional entity name substring filter (live Editor)."),
    },
    async (args) => toMcpToolResult(await router.getSceneHierarchy(args))
  );

  server.tool(
    "inspect_entity",
    "Inspect full serialized component data for a specific entity ID.",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID."),
      scenePath: z.string().optional().describe("Required when Editor is offline."),
    },
    async (args) => toMcpToolResult(await router.inspectEntity(args))
  );

  server.tool(
    "get_recent_logs",
    "Fetch recent engine/editor log entries (from live Editor ring buffer or Logs/*.log when offline).",
    {
      limit: z.number().int().min(1).max(500).optional().describe("Max log entries (default 100)."),
      minLevel: z.enum(["Trace", "Info", "Warn", "Error", "Fatal"]).optional().describe("Minimum log severity."),
    },
    async (args) => toMcpToolResult(await router.getRecentLogs(args))
  );

  server.tool(
    "create_entity",
    "Create a new entity (Undo-backed in live Editor, or via BamTool patch-scene offline).",
    {
      name: z.string().optional().describe("Display name for the new entity."),
      parentId: z.number().int().nonnegative().optional().describe("Optional parent entity ID (0 or omitted for root)."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.createEntity(args))
  );

  server.tool(
    "delete_entity",
    "Delete an entity by persistent ID (Undo-backed in live Editor, or via BamTool patch-scene offline).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID to delete."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.deleteEntity(args))
  );

  server.tool(
    "reparent_entity",
    "Change an entity's parent (0 or omitted detaches to root; rejects hierarchy cycles).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID to reparent."),
      newParentId: z.number().int().nonnegative().optional().describe("New parent entity ID (0 for root)."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.reparentEntity(args))
  );

  server.tool(
    "add_component",
    "Attach a reflected component to an entity with optional initial property values.",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID."),
      type: z.string().describe("Registered component qualified name (e.g. Engine::LightComponent)."),
      data: z.record(z.unknown()).optional().describe("Optional initial property map (validated against reflection schema)."),
      enabled: z.boolean().optional().describe("Optional initial enabled state."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.addComponent(args))
  );

  server.tool(
    "patch_component",
    "Update specific properties or enabled state on an existing component (Fail-Loud on unknown properties).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID."),
      type: z.string().describe("Registered component qualified name (e.g. Engine::TransformComponent)."),
      patch: z.record(z.unknown()).optional().describe("Partial property map to merge into the component."),
      enabled: z.boolean().optional().describe("Optional component enabled toggle."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.patchComponent(args))
  );

  server.tool(
    "remove_component",
    "Remove a reflected component from an entity (Undo-backed in live Editor, or via BamTool patch-scene offline).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID."),
      type: z.string().describe("Registered component qualified name (e.g. Engine::LightComponent)."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.removeComponent(args))
  );

  server.tool(
    "batch_scene_ops",
    "Execute multiple scene mutation ops atomically (single Undo step in live Editor via scene.batch, or via BamTool patch-scene offline).",
    {
      ops: z.array(z.record(z.unknown())).min(1).describe("Non-empty list of scene patch operation objects (each with an 'op' field)."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.batchSceneOps(args))
  );

  server.tool(
    "instantiate_prefab",
    "Instantiate a .bamprefab.json asset into the scene.",
    {
      uri: z.string().describe("Prefab virtual URI (e.g. Project://Prefabs/Player.bamprefab.json)."),
      parentId: z.number().int().nonnegative().optional().describe("Optional parent entity ID."),
      scenePath: z.string().optional().describe("Target scene path when Editor is offline."),
      dryRun: z.boolean().optional().describe("Offline mode only: validate patch without writing to disk."),
    },
    async (args) => toMcpToolResult(await router.instantiatePrefab(args))
  );

  server.tool(
    "save_scene",
    "Save the active Editor scene document (optional project-relative path for Save As).",
    {
      path: z.string().optional().describe("Optional relative save path inside the project root."),
    },
    async (args) => toMcpToolResult(await router.saveScene(args))
  );

  server.tool(
    "open_scene",
    "Open a scene in the live Editor and wait until it finishes loading. Fails with SCENE_DIRTY if the active scene has unsaved changes.",
    {
      path: z.string().describe("Project:// URI (Assets-relative, e.g. Project://Samples/Lab.bamscene.json) or project-root-relative .bamscene.json path."),
    },
    async (args) => toMcpToolResult(await router.openScene(args))
  );

  server.tool(
    "validate_scene",
    "Validate the active Editor scene or an offline scene file for archive/schema/missing-resource errors.",
    {
      scenePath: z.string().optional().describe("Scene file path (if omitted and Editor is live, validates active scene)."),
      strict: z.boolean().optional().describe("Offline BamTool only: fail on first missing resource instead of lenient scan."),
    },
    async (args) => toMcpToolResult(await router.validateScene(args))
  );

  server.tool(
    "capture_viewport",
    "Capture a PNG screenshot from the live Editor viewport or via offline Client CLI, returning metadata and PNG image.",
    {
      view: z.enum(["scene", "game"]).optional().describe("Live Editor viewport target (default: scene)."),
      path: z.string().optional().describe("Optional project-relative output PNG path."),
      scenePath: z.string().optional().describe("Offline Client fallback: scene URI/path to load."),
      frames: z.number().int().min(1).max(300).optional().describe("Offline Client fallback: frames to render before capture."),
      width: z.number().int().min(64).max(3840).optional().describe("Offline Client fallback: capture width."),
      height: z.number().int().min(64).max(2160).optional().describe("Offline Client fallback: capture height."),
      includeImage: z.boolean().optional().describe("Include base64 PNG image block in MCP response (default: true)."),
    },
    async (args) => toMcpToolResult(await router.captureViewport(args))
  );

  const vec3 = z.array(z.number()).length(3);
  server.tool(
    "set_viewport_camera",
    "Move the live Editor scene-viewport camera to look at a world point or entity (works during PIE; use capture_viewport view=scene afterwards).",
    {
      target: vec3.optional().describe("World point to look at [x, y, z]."),
      entityId: z.number().int().positive().optional().describe("Look at this entity's current world position (overrides target)."),
      position: vec3.optional().describe("Absolute camera position [x, y, z]."),
      offset: vec3.optional().describe("Camera position relative to the target (used when position is omitted; default [0, 7, 7])."),
    },
    async (args) => toMcpToolResult(await router.setViewportCamera(args))
  );

  server.tool(
    "control_pie",
    "Control Play In Editor state (live Editor only): play, stop, pause, resume, step.",
    {
      action: z.enum(["play", "stop", "pause", "resume", "step"]).describe("PIE control action."),
    },
    async (args) => toMcpToolResult(await router.controlPie(args))
  );

  server.tool(
    "create_prefab",
    "Save an entity (and its subtree) from the active Editor scene as a .bamprefab.json asset inside Assets/ (live Editor only).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID of the prefab root."),
      path: z.string().describe("Target prefab path as Project:// URI or Assets-relative .bamprefab.json path."),
    },
    async (args) => toMcpToolResult(await router.createPrefab(args))
  );

  server.tool(
    "duplicate_entity",
    "Duplicate an entity (and its subtree) in the active Editor scene with full Undo support (live Editor only).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID to duplicate."),
      name: z.string().optional().describe("Optional display name for the duplicated root entity."),
      parentId: z.number().int().nonnegative().optional().describe("Optional parent entity ID (0 for root; omitted keeps the source entity's parent)."),
    },
    async (args) => toMcpToolResult(await router.duplicateEntity(args))
  );

  server.tool(
    "select_entities",
    "Replace the live Editor entity selection by persistent IDs (pass an empty array to clear selection; live Editor only).",
    {
      entityIds: z.array(z.number().int().positive()).describe("Persistent entity IDs to select (empty array clears selection)."),
    },
    async (args) => toMcpToolResult(await router.selectEntities(args))
  );

  server.tool(
    "undo_redo",
    "Undo or redo scene edits in the live Editor via SceneEditHistory (live Editor only).",
    {
      action: z.enum(["undo", "redo"]).describe("History direction: 'undo' or 'redo'."),
      steps: z.number().int().min(1).max(50).optional().describe("Number of undo/redo steps to apply (default 1, clamped 1..50)."),
    },
    async (args) => toMcpToolResult(await router.undoRedo(args))
  );

  server.tool(
    "terrain_get_info",
    "Inspect TerrainComponent and LandscapeComponent entities in the active Editor scene (dimensions, resolution, height scale, tiles, layers, foliage; live Editor only).",
    {
      entityId: z.number().int().positive().optional().describe("Optional persistent entity ID filter."),
    },
    async (args) => toMcpToolResult(await router.terrainGetInfo(args))
  );

  server.tool(
    "terrain_sample_height",
    "Sample ground surface world height, normalized height, terrain attribute, and tile entity ID at a world XZ coordinate (live Editor only).",
    {
      worldX: z.number().describe("World X coordinate."),
      worldZ: z.number().describe("World Z coordinate."),
    },
    async (args) => toMcpToolResult(await router.terrainSampleHeight(args))
  );

  server.tool(
    "terrain_sculpt",
    "Sculpt a TerrainComponent heightmap at a world position using a brush with Undo support and automatic tile seam sync (live Editor only).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID with TerrainComponent."),
      mode: z.enum(["raise", "lower", "smooth", "flatten", "noise", "terrace", "erode", "pinch", "clay"]).describe("Terrain brush mode."),
      worldPos: vec3.describe("Brush center world position [x, y, z]."),
      radius: z.number().positive().describe("Brush radius (> 0)."),
      strength: z.number().optional().describe("Brush strength (default 5.0)."),
      falloff: z.number().min(0).max(1).optional().describe("Brush edge falloff in [0, 1] (default 0.5)."),
      targetHeight: z.number().optional().describe("Target normalized height for flatten mode (default 0.0)."),
      dt: z.number().positive().optional().describe("Simulated brush step duration in seconds (default 0.1)."),
    },
    async (args) => toMcpToolResult(await router.terrainSculpt(args))
  );

  server.tool(
    "terrain_paint_layer",
    "Paint a splat texture layer (0..7) on a TerrainComponent at a world position with Undo support (live Editor only).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID with TerrainComponent."),
      layerIndex: z.number().int().min(0).max(7).describe("Target splat layer index (0..7)."),
      worldPos: vec3.describe("Brush center world position [x, y, z]."),
      radius: z.number().positive().describe("Brush radius (> 0)."),
      intensity: z.number().positive().optional().describe("Paint intensity (> 0, default 1.0)."),
      falloff: z.number().min(0).max(1).optional().describe("Brush edge falloff in [0, 1] (default 0.5)."),
    },
    async (args) => toMcpToolResult(await router.terrainPaintLayer(args))
  );

  const transport = new StdioServerTransport();
  await server.connect(transport);
  console.error(
    `[bamengine-mcp] started (project=${config.projectRoot}, bamTool=${config.bamToolPath ?? "none"}, client=${config.clientPath ?? "none"})`
  );
}

main().catch((err) => {
  console.error("[bamengine-mcp] fatal:", err);
  process.exit(1);
});
