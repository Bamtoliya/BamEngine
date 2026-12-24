#!/usr/bin/env node
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { z } from "zod";
import { EditorBridgeClient } from "./bridgeClient.js";
import { loadConfig } from "./config.js";
import { DynamicToolSync, DynamicToolSyncOptions } from "./dynamicTools.js";
import { startStreamableHttpServer } from "./httpServer.js";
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

const STATIC_CORE_TOOL_NAMES: readonly string[] = [
  "get_component_schema",
  "list_assets",
  "read_asset",
  "write_asset",
  "validate_asset",
  "reload_asset",
  "reimport_asset",
  "import_assets",
  "get_import_status",
  "list_projects",
  "select_project",
  "check_shader",
  "compile_shader_graph",
  "get_editor_state",
  "get_scene_hierarchy",
  "inspect_entity",
  "get_recent_logs",
  "create_entity",
  "delete_entity",
  "reparent_entity",
  "add_component",
  "patch_component",
  "remove_component",
  "batch_scene_ops",
  "instantiate_prefab",
  "instantiate_model",
  "save_scene",
  "open_scene",
  "validate_scene",
  "capture_viewport",
  "get_viewport_camera",
  "set_viewport_camera",
  "get_viewport_debug_options",
  "set_viewport_debug_options",
  "get_viewport_render_settings",
  "set_viewport_render_settings",
  "get_post_process_settings",
  "set_post_process_settings",
  "get_editor_stats",
  "raycast_scene",
  "get_entity_bounds",
  "control_pie",
  "inject_pie_input",
  "set_time_scale",
  "create_prefab",
  "duplicate_entity",
  "select_entities",
  "undo_redo",
  "terrain_get_info",
  "terrain_sample_height",
  "terrain_sculpt",
  "terrain_paint_layer",
  "start_perf_capture",
  "get_perf_capture",
  "get_runtime_info",
  "get_render_graph_stats",
  "exec_console",
  "list_cvars",
  "readback_render_target",
  "inspect_lighting_buffer",
  "list_editor_commands",
  "invoke_editor_command",
];

export function createBamMcpServerWithSync(
  router: BamToolRouter,
  dynamicOptions: DynamicToolSyncOptions = {}
): { server: McpServer; dynamicSync: DynamicToolSync } {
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
    "Reimport an asset, model (.gltf/.glb/.fbx/.obj), or .bamimport.json sidecar's companion source asset in the running BamEngine Editor (live Editor only).",
    {
      path: z.string().describe("Asset or .bamimport.json sidecar path as Project:// URI or Assets-relative path (e.g. Project://Textures/Hero.png.bamimport.json)."),
    },
    async (args) => toMcpToolResult(await router.reimportAsset(args))
  );

  const modelImportOptionsSchema = z.object({
    dccPreset: z.enum(["custom", "blender", "unreal", "unity"]).optional().describe("DCC coordinate/scale preset (default: custom)."),
    uniformScale: z.number().positive().optional().describe("Uniform mesh scale multiplier (default: 1.0, unreal preset: 0.01)."),
    rotationOffset: z.array(z.number()).length(3).optional().describe("Euler rotation offset [x, y, z] in degrees."),
    flipPitch: z.boolean().optional(),
    flipHeading: z.boolean().optional(),
    overwrite: z.boolean().optional().describe("Overwrite existing imported outputs (default: true)."),
    overwriteMaterials: z.boolean().optional().describe("Overwrite existing generated materials (default: false)."),
    bakeTexturesToDds: z.boolean().optional().describe("Bake model textures to BC7/BC5/BC4 DDS/.bamtex (default: true)."),
    generateLods: z.boolean().optional().describe("Generate automatic mesh LODs (default: true)."),
    lodCount: z.number().int().min(1).max(4).optional().describe("Number of LOD levels (1..4, default: 3)."),
    createModelSubfolder: z.boolean().optional().describe("Create per-model subfolder under destDir (default: true)."),
    copySourceToSubfolder: z.boolean().optional().describe("Copy source model file into model subfolder (default: true)."),
    useMeshSubfolder: z.boolean().optional(),
    useMaterialSubfolder: z.boolean().optional(),
    useTextureSubfolder: z.boolean().optional(),
    useAnimationSubfolder: z.boolean().optional(),
    importMeshes: z.boolean().optional(),
    importSkeleton: z.boolean().optional(),
    importAnimations: z.boolean().optional(),
    importMaterials: z.boolean().optional(),
  });

  server.tool(
    "import_assets",
    "Import one or multiple external/project assets (3D models .gltf/.glb/.fbx/.obj, textures .png/.jpg/.tga/.bmp, animations, shaders, or direct-copy .hdr/.ogg/.wav/.ttf) into the running BamEngine Editor's Assets/ directory via AssetManager (live Editor only).",
    {
      sourcePath: z.string().optional().describe("Single source file path (absolute filesystem path or Project:// URI)."),
      sourcePaths: z.array(z.string().min(1)).max(256).optional().describe("Multiple source file paths sharing destDir/modelOptions."),
      items: z.array(z.object({
        sourcePath: z.string().min(1).describe("Source file path (absolute path or Project:// URI)."),
        destDir: z.string().optional().describe("Optional destination directory inside Assets/ (e.g. Project://Models/Nature)."),
        overwrite: z.boolean().optional().describe("Overwrite existing outputs (default: true)."),
        modelOptions: modelImportOptionsSchema.optional().describe("Per-item model import options override."),
      })).max(256).optional().describe("Batch import items with per-item destination and options."),
      destDir: z.string().optional().describe("Shared destination directory inside Assets/ (e.g. Project://Models/IntelSponza). Defaults by asset type if omitted."),
      overwrite: z.boolean().optional().describe("Shared overwrite flag (default: true)."),
      modelOptions: modelImportOptionsSchema.optional().describe("Shared model import options for 3D models."),
      waitForCompletion: z.boolean().optional().describe("Wait for async import completion by polling status (default: true). Set false to return jobId immediately."),
      waitTimeoutMs: z.number().int().min(1000).max(600000).optional().describe("Max time to wait in ms when waitForCompletion is true (default: 120000, max: 600000)."),
    },
    async (args) => toMcpToolResult(await router.importAssets(args))
  );

  server.tool(
    "get_import_status",
    "Check progress and created Project:// asset URIs for an async import_assets job (or list recent import jobs) in the running BamEngine Editor (live Editor only).",
    {
      jobId: z.string().optional().describe("Job ID returned by import_assets (omit to list all recent import jobs)."),
    },
    async (args) => toMcpToolResult(await router.getImportStatus(args))
  );

  server.tool(
    "list_projects",
    "List currently running BamEngine Editor instances (auto-discovered via global bridge registry and project search paths) and known BamEngine projects.",
    {},
    async () => toMcpToolResult(await router.listProjects())
  );

  server.tool(
    "select_project",
    "Switch the active BamEngine project targeted by this MCP server at runtime (pass a project directory path, or 'auto' to re-enable live Editor auto-discovery).",
    {
      projectRoot: z.string().min(1).describe("Absolute path to a BamEngine project directory (containing .bamproject or Assets/), or 'auto'."),
    },
    async (args) => toMcpToolResult(await router.selectProject(args))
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
    "compile_shader_graph",
    "Compile a .bamgraph.json ShaderGraph via Engine::ShaderGraphCompiler into VS/PS HLSL & .bamshader.json, optionally assigning per-node texture slots and syncing/saving a target .bammat.json material (live Editor only).",
    {
      graphPath: z.string().describe("ShaderGraph file path as Project:// URI or Assets-relative path (e.g. Project://Materials/Nature/NatureRockMossWet.bamgraph.json)."),
      materialPath: z.string().optional().describe("Optional target .bammat.json material to link, sync texture slots/layout/shaders, save, and hot-reload."),
      textureSlots: z.record(z.string()).optional().describe("Optional slot-to-texture URI map applied to the target material (e.g. { '0': 'Project://...diff.bamtex', '1': 'Project://...nor.bamtex', '2': 'Project://...PBR.bamtex' })."),
      nodeSlots: z.array(z.object({
        nodeId: z.number().int().positive(),
        slot: z.number().int().min(0).max(7).optional(),
        pin: z.string().optional(),
        name: z.string().optional(),
        defaultTexture: z.string().optional(),
      })).optional().describe("Optional per-node texture slot / name / defaultTexture overrides written back to the .bamgraph.json before compilation."),
    },
    async (args) => toMcpToolResult(await router.compileShaderGraph(args))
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
    "instantiate_model",
    "Instantiate an imported .bammodel in the live Editor scene with Undo. Use compact for one ModelRenderer entity, or expanded for the legacy linked hierarchy (default for compatibility).",
    {
      uri: z.string().describe("Model virtual URI (e.g. Project://Models/IntelSponza/NewSponza_Main_glTF_003/NewSponza_Main_glTF_003.bammodel)."),
      name: z.string().optional().describe("Optional root entity name override."),
      parentId: z.number().int().nonnegative().optional().describe("Optional parent entity ID."),
      position: z.array(z.number()).length(3).optional().describe("Optional root world/local position [x, y, z]."),
      eulerRotation: z.array(z.number()).length(3).optional().describe("Optional root Euler rotation [x, y, z] in degrees."),
      scale: z.array(z.number()).length(3).optional().describe("Optional root scale [x, y, z]."),
      placement: z.enum(["compact", "expanded"]).optional().describe("compact = single ModelRenderer root; expanded = linked entity hierarchy (default)."),
    },
    async (args) => toMcpToolResult(await router.instantiateModel(args))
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
    "Capture a PNG screenshot from the live Editor viewport (or specific renderTarget) or via offline Client CLI, returning metadata and a size-guarded inline PNG thumbnail.",
    {
      view: z.enum(["scene", "game"]).optional().describe("Live Editor viewport target (default: scene)."),
      path: z.string().optional().describe("Optional project-relative output PNG path."),
      renderTarget: z.string().optional().describe("Live Editor only: optional named RenderTarget (e.g. 'Scene View_Lighting_HdrColor') to capture instead of the viewport's displayed target."),
      waitForFrames: z.number().int().min(0).max(16).optional().describe("Live Editor only: render N unthrottled frames [0..16] before capturing."),
      thumbnailWidth: z.number().int().min(64).max(960).optional().describe("Live Editor only: resized inline PNG thumbnail max width in pixels [64..960] (default: 640, max base64 4 MB)."),
      scenePath: z.string().optional().describe("Offline Client fallback: scene URI/path to load."),
      frames: z.number().int().min(1).max(300).optional().describe("Offline Client fallback: frames to render before capture."),
      width: z.number().int().min(64).max(3840).optional().describe("Offline Client fallback: capture width."),
      height: z.number().int().min(64).max(2160).optional().describe("Offline Client fallback: capture height."),
      includeImage: z.boolean().optional().describe("Include base64 PNG image/thumbnail payload in MCP response (default: true)."),
    },
    async (args) => toMcpToolResult(await router.captureViewport(args))
  );

  const vec2 = z.array(z.number()).length(2);
  const vec3 = z.array(z.number()).length(3);

  server.tool(
    "get_viewport_camera",
    "Get the live Editor scene-viewport camera state (position, forward, rotation, projection, fov, clip planes, speed; live Editor only).",
    {},
    async () => toMcpToolResult(await router.getViewportCamera())
  );

  server.tool(
    "set_viewport_camera",
    "Control the live Editor scene-viewport camera: look at a target/entity, or set position, rotation, projection, fov, speed, and clip planes (works during PIE; live Editor only).",
    {
      target: vec3.optional().describe("World point to look at [x, y, z]."),
      entityId: z.number().int().positive().optional().describe("Look at this entity's current world position (overrides target)."),
      position: vec3.optional().describe("Absolute camera position [x, y, z]."),
      offset: vec3.optional().describe("Camera position relative to the target (used when target/entityId is set and position is omitted; default [0, 7, 7])."),
      rotation: vec3.optional().describe("Camera control rotation [pitch, yaw, roll] in degrees (used when target/entityId is omitted)."),
      projection: z.enum(["perspective", "orthographic"]).optional().describe("Camera projection mode."),
      fov: z.number().min(1).max(170).optional().describe("Vertical field of view in degrees (1..170)."),
      speed: z.number().positive().optional().describe("Editor camera fly speed (> 0)."),
      nearPlane: z.number().positive().optional().describe("Near clip plane distance (> 0)."),
      farPlane: z.number().positive().optional().describe("Far clip plane distance (> nearPlane)."),
    },
    async (args) => toMcpToolResult(await router.setViewportCamera(args))
  );

  server.tool(
    "get_viewport_debug_options",
    "Inspect live Editor Scene Viewport debug overlays, realtime mode, render target preview, and channel filter (live Editor only).",
    {},
    async () => toMcpToolResult(await router.getViewportDebugOptions())
  );

  server.tool(
    "set_viewport_debug_options",
    "Partially update live Editor Scene Viewport debug overlays, realtime mode, render target preview, and channel view (live Editor only).",
    {
      grid: z.boolean().optional().describe("Show/hide viewport grid."),
      colliders: z.boolean().optional().describe("Show/hide physics collider wireframe overlay."),
      gameplayGizmos: z.boolean().optional().describe("Show/hide gameplay gizmos overlay."),
      navGrid: z.boolean().optional().describe("Show/hide NavGrid overlay."),
      navMesh: z.boolean().optional().describe("Show/hide NavMesh overlay."),
      realtime: z.boolean().optional().describe("Toggle realtime viewport updates."),
      showFinalComposed: z.boolean().optional().describe("Show final composed output (true) or preview RT (false)."),
      previewRenderTarget: z.string().optional().describe("Render target name to preview (empty string restores final composed output)."),
      channelView: z.enum(["rgba", "rgb", "r", "g", "b", "a"]).optional().describe("Channel filter mask for render target inspection."),
    },
    async (args) => toMcpToolResult(await router.setViewportDebugOptions(args))
  );

  server.tool(
    "get_viewport_render_settings",
    "Inspect live Editor Scene Viewport render passes, raytracing, Probe GI, AO, AA, and Temporal Upscaling (FSR/NativeTSR) settings (live Editor only).",
    {},
    async () => toMcpToolResult(await router.getViewportRenderSettings())
  );

  server.tool(
    "set_viewport_render_settings",
    "Partially update live Editor Scene Viewport render pass toggles, raytracing, Probe GI, AO, AA, and FSR/NativeTSR upscaling settings (live Editor only).",
    {
      renderPasses: z.record(z.boolean()).optional().describe("Map of render pass name -> enabled boolean."),
      raytracedShadow: z.enum(["inherit", "on", "off"]).optional().describe("Raytraced shadow override mode."),
      raytracedReflection: z.enum(["inherit", "on", "off"]).optional().describe("Raytraced reflection override mode."),
      probeGI: z.enum(["inherit", "on", "off"]).optional().describe("Probe GI override mode."),
      probeGIDebugView: z.boolean().optional().describe("Toggle Probe GI debug view."),
      ambientOcclusion: z.enum(["inherit", "off", "screenSpace", "raytraced"]).optional().describe("Ambient occlusion mode."),
      antiAliasing: z.enum(["inherit", "taa", "off", "fxaa"]).optional().describe("Anti-aliasing mode."),
      upscalerBackend: z.enum(["off", "nativeTSR", "fsr", "dlss"]).optional().describe("Temporal upscaler backend."),
      upscalingQuality: z.enum(["native", "quality", "balanced", "performance", "ultraPerformance", "custom"]).optional().describe("Upscaling quality preset."),
      upscalingSharpness: z.number().min(0).max(1).optional().describe("Upscaling sharpness [0..1]."),
      dynamicResolution: z.boolean().optional().describe("Enable/disable dynamic resolution."),
      dynamicResolutionTargetFps: z.number().min(30).max(240).optional().describe("Dynamic resolution target FPS [30..240]."),
      orderIndependentTransparency: z.boolean().optional().describe("Toggle OIT preview."),
      subsurfaceScattering: z.boolean().optional().describe("Toggle screen-space subsurface scattering."),
      subsurfaceWidth: z.number().min(0).max(0.2).optional().describe("Subsurface scattering width in meters [0..0.2]."),
    },
    async (args) => toMcpToolResult(await router.setViewportRenderSettings(args))
  );

  server.tool(
    "get_post_process_settings",
    "Inspect live Editor Scene Viewport post-process effect chain states and parameters (live Editor only).",
    {},
    async () => toMcpToolResult(await router.getPostProcessSettings())
  );

  server.tool(
    "set_post_process_settings",
    "Partially update live Editor Scene Viewport post-process effects (single effectName + enabled/parameters, or effects array) (live Editor only).",
    {
      effectName: z.string().optional().describe("Target post-process effect name (e.g. 'Tone Mapping (ACES)', 'Bloom', 'Sharpen')."),
      enabled: z.boolean().optional().describe("Enable or disable the target effect."),
      parameters: z.record(z.unknown()).optional().describe("Partial parameter map to merge into the target effect."),
      effects: z.array(z.object({
        effectName: z.string(),
        enabled: z.boolean().optional(),
        parameters: z.record(z.unknown()).optional(),
      })).optional().describe("Batch list of post-process effect patches."),
    },
    async (args) => toMcpToolResult(await router.setPostProcessSettings(args))
  );

  server.tool(
    "get_editor_stats",
    "Get live Editor frame timing (FPS, deltaTime, totalTime, fixedStep, targetFps, timeScale), PIE state, entity count, and RHI frame metrics (live Editor only).",
    {},
    async () => toMcpToolResult(await router.getEditorStats())
  );

  server.tool(
    "raycast_scene",
    "Cast a 3D physics ray in the active Editor scene and return closest or all hits (live Editor only).",
    {
      origin: vec3.describe("Ray origin [x, y, z]."),
      direction: vec3.describe("Ray direction [x, y, z] (non-zero; normalized automatically)."),
      maxDistance: z.number().positive().optional().describe("Maximum ray distance (> 0, default 1000.0)."),
      all: z.boolean().optional().describe("Return all hits along the ray instead of only the closest hit (default false)."),
    },
    async (args) => toMcpToolResult(await router.raycastScene(args))
  );

  server.tool(
    "get_entity_bounds",
    "Compute the world-space AABB (min, max, center, extents) of an entity from its mesh renderer and/or collider components (live Editor only).",
    {
      entityId: z.number().int().positive().describe("Persistent entity ID."),
    },
    async (args) => toMcpToolResult(await router.getEntityBounds(args))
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
    "inject_pie_input",
    "Inject virtual keyboard/mouse input during Play In Editor (Play or Pause state; live Editor only).",
    {
      enabled: z.boolean().optional().describe("Enable or disable virtual input mode."),
      gameplayInput: z.boolean().optional().describe("Enable or disable virtual gameplay input routing."),
      clear: z.boolean().optional().describe("Clear all held virtual keys, mouse buttons, delta, and scroll before applying new events."),
      keys: z.array(z.object({
        key: z.string().describe("Engine key name (e.g. 'W', 'Space', 'LShift', 'Escape')."),
        pressed: z.boolean().describe("Key pressed state."),
      })).optional().describe("Virtual key state updates."),
      mouseButtons: z.array(z.object({
        button: z.enum(["left", "right", "middle", "x1", "x2"]).describe("Mouse button name."),
        pressed: z.boolean().describe("Button pressed state."),
      })).optional().describe("Virtual mouse button state updates."),
      mouseDelta: vec2.optional().describe("Virtual mouse movement delta [dx, dy] added for the next frame."),
      mouseScroll: vec2.optional().describe("Virtual mouse scroll delta [sx, sy] added for the next frame."),
    },
    async (args) => toMcpToolResult(await router.injectPieInput(args))
  );

  server.tool(
    "set_time_scale",
    "Set the engine TimeManager time scale in [0.0, 10.0] (live Editor only).",
    {
      scale: z.number().min(0).max(10).describe("Time scale multiplier (0.0 = frozen, 1.0 = normal, up to 10.0)."),
    },
    async (args) => toMcpToolResult(await router.setTimeScale(args))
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

  server.tool(
    "start_perf_capture",
    "Start a multi-frame performance capture (mean/p50/p95/max CPU/GPU/Frame ms, VRAM Peak, CSV export) in the live Editor.",
    {
      targetFrames: z.number().int().min(1).max(20000).optional().describe("Number of rendered scene frames to capture (default 300)."),
      label: z.string().optional().describe("Capture file label prefix (default 'mcp_capture')."),
      stopIfRunning: z.boolean().optional().describe("Stop any active capture before starting a new one (default true)."),
    },
    async (args) => toMcpToolResult(await router.startPerfCapture(args))
  );

  server.tool(
    "get_perf_capture",
    "Read status or completed summary (mean/p50/p95/max Frame/CPU/GPU/Pass ms, vramPeakMB, csvPath) of the MCP performance capture.",
    {
      stop: z.boolean().optional().describe("If true, stop an in-progress capture immediately and finalize its summary/CSV."),
    },
    async (args) => toMcpToolResult(await router.getPerfCapture(args))
  );

  server.tool(
    "get_runtime_info",
    "Query active RHI backend (DX12/Vulkan), GPU adapter, capabilities, gpuDrivenSupported/gpuDrivenCvar/gpuDrivenActive state, build config (Debug/Release), VRAM & process RAM MB, resource/undo counts, and last scene load timing.",
    {},
    async () => toMcpToolResult(await router.getRuntimeInfo())
  );

  server.tool(
    "get_render_graph_stats",
    "Inspect compiled RenderGraph passes, culling, barrier counts, transient texture/buffer pooling savings, per-pass CPU/GPU timings, and optional detailed aliasedGroups + DX12 before->after barriers.",
    {
      view: z.string().optional().describe("Optional active viewport view name (defaults to the first active deferred view)."),
      detailed: z.boolean().optional().describe("If true, include aliasedGroups (exact texture names, sizes, [firstPass, lastPass]) and per-pass DX12 barriers (before -> after)."),
      maxBarriers: z.number().int().min(1).max(4096).optional().describe("Maximum detailed barrier entries to return before truncation (default: 256)."),
    },
    async (args) => toMcpToolResult(await router.getRenderGraphStats(args))
  );

  server.tool(
    "exec_console",
    "Execute an engine/editor console command or CVar query/mutation via ConsoleRegistry (destructive exit/crash commands are blocked).",
    {
      command: z.string().min(1).describe("Console command or CVar line to execute."),
      recordHistory: z.boolean().optional().describe("Whether to record the command in the editor console history (default false)."),
    },
    async (args) => toMcpToolResult(await router.execConsole(args))
  );

  server.tool(
    "list_cvars",
    "List registered ConsoleRegistry CVars filtered by prefix and/or substring (name or description), returning name, current value, defaultValue, type, flags, and help text (live Editor only).",
    {
      prefix: z.string().optional().describe("Case-insensitive CVar name prefix filter (e.g. 'r.')."),
      contains: z.string().optional().describe("Case-insensitive substring filter matched against CVar name and help description."),
      limit: z.number().int().min(1).max(500).optional().describe("Maximum CVars to return (default: 200, max: 500)."),
    },
    async (args) => toMcpToolResult(await router.listCvars(args))
  );

  server.tool(
    "readback_render_target",
    "Read back a bounded pixel ROI (max 64x64) from a live Editor render target across 1..16 unthrottled frames, returning per-frame RGB/luminance/blue-ratio stats and frame-to-frame spike deltas (live Editor only).",
    {
      renderTarget: z.string().optional().describe("Target RenderTarget name (e.g. 'Scene View_Lighting_HdrColor'); defaults to active Scene Viewport display target."),
      roi: z.object({
        x: z.number().int().nonnegative().optional().describe("ROI top-left X in pixels."),
        y: z.number().int().nonnegative().optional().describe("ROI top-left Y in pixels."),
        w: z.number().int().min(1).max(64).optional().describe("ROI width in pixels [1..64] (default: 32)."),
        h: z.number().int().min(1).max(64).optional().describe("ROI height in pixels [1..64] (default: 32)."),
      }).optional().describe("Bounded pixel ROI (max 64x64; defaults to centered 32x32)."),
      frames: z.number().int().min(1).max(16).optional().describe("Number of consecutive unthrottled frames to sample [1..16] (default: 1, max 1 MB total ROI budget)."),
    },
    async (args) => toMcpToolResult(await router.readbackRenderTarget(args))
  );

  server.tool(
    "inspect_lighting_buffer",
    "Inspect live LightManager GPU LightBuffer upload-heap slots, LightBufferHeader validity/padding, active light entries, and shadowOwnerIndices (live Editor only).",
    {
      maxLights: z.number().int().min(1).max(128).optional().describe("Maximum active GPULight entries to decode from the active slot (default: 16, max: 128)."),
    },
    async (args) => toMcpToolResult(await router.inspectLightingBuffer(args))
  );

  server.tool(
    "list_editor_commands",
    "Discover dynamically registered Editor UI, Resource Editor panel (timeline.*, vfx.*, particle.*, animator.*), and active Plugin MCP commands with their JSON Schemas and commandsRevision (falls back to plugin.json provides.mcpCommands when offline).",
    {
      prefix: z.string().optional().describe("Optional method prefix filter (e.g. 'editor.ui.', 'timeline.', 'avatar.', 'vfx.', 'particle.', 'animator.')."),
      ownerPluginId: z.string().optional().describe("Optional owning plugin ID filter (e.g. 'com.bam.timeline', 'com.bam.avatar')."),
      includeDisabled: z.boolean().optional().describe("Include commands whose owning plugin is currently disabled in the project (default false)."),
      readOnlyOnly: z.boolean().optional().describe("Return only read-only inspection/sampling commands (default false)."),
    },
    async (args) => toMcpToolResult(await router.listEditorCommands(args))
  );

  server.tool(
    "invoke_editor_command",
    "Invoke any dynamically registered Editor UI (editor.ui.*), domain panel (timeline.*, vfx.*, particle.*, animator.*), or Plugin MCP command on the live Editor main thread with native Undo/preview support.",
    {
      method: z.string().min(3).describe("Registered bridge command method name (e.g. 'editor.ui.open_asset', 'timeline.edit_timing_pin', 'avatar.apply_pose_preset')."),
      params: z.record(z.unknown()).optional().describe("JSON object parameters matching the command's inputSchema from list_editor_commands."),
    },
    async (args) => toMcpToolResult(await router.invokeEditorCommand(args))
  );

  const dynamicSync = new DynamicToolSync(server, router, {
    ...dynamicOptions,
    reservedToolNames: [...STATIC_CORE_TOOL_NAMES, ...(dynamicOptions.reservedToolNames ?? [])],
  });

  const origClose = server.close.bind(server);
  server.close = async () => {
    dynamicSync.stop();
    await origClose();
  };

  return { server, dynamicSync };
}

export function createBamMcpServer(
  router: BamToolRouter,
  dynamicOptions: DynamicToolSyncOptions = {}
): McpServer {
  return createBamMcpServerWithSync(router, dynamicOptions).server;
}

function isExecutedDirectly(metaUrl: string): boolean {
  const entryArg = process.argv[1];
  if (!entryArg) return false;
  try {
    return fs.realpathSync(entryArg) === fs.realpathSync(fileURLToPath(metaUrl));
  } catch {
    return path.resolve(entryArg) === path.resolve(fileURLToPath(metaUrl));
  }
}

async function main() {
  const config = loadConfig();
  const offline = new OfflineCliClient({
    projectRoot: config.projectRoot,
    engineRoot: config.engineRoot,
    bamToolPath: config.bamToolPath,
    clientPath: config.clientPath,
    cliTimeoutMs: config.cliTimeoutMs,
  });
  const bridge = new EditorBridgeClient(config.projectRoot, config.bridgeTimeoutMs, {
    autoDiscover: config.autoDiscover ?? true,
    registryDir: config.registryDir,
    projectSearchDirs: config.projectSearchDirs,
    onProjectRootChanged: (newRoot, prevRoot) => {
      config.projectRoot = newRoot;
      offline.setProjectRoot(newRoot);
      console.error(`[bamengine-mcp] switched active project: ${prevRoot} -> ${newRoot}`);
    },
  });
  const router = new BamToolRouter({ config, bridge, offline });

  if (config.transport === "http") {
    const handle = await startStreamableHttpServer(config, () => {
      const { server, dynamicSync } = createBamMcpServerWithSync(router, { pollIntervalMs: 2500 });
      void dynamicSync.syncNow();
      return server;
    });
    const hasGoogleOAuth = Boolean(config.httpGoogleOAuthClientId);
    const oauthModeLabel = hasGoogleOAuth ? "google-oauth" : "oauth";
    const authLabel =
      config.httpOAuthEnabled && config.httpAuthToken
        ? `${oauthModeLabel}+bearer-auth`
        : config.httpOAuthEnabled
          ? oauthModeLabel
          : config.httpAuthToken
            ? "bearer-auth"
            : "no-auth(loopback)";
    console.error(
      `[bamengine-mcp] HTTP listening on http://${handle.host}:${handle.port}${handle.path} ` +
        `(auth=${authLabel}, project=${config.projectRoot})`
    );
    const shutdown = () => {
      void handle.close().finally(() => process.exit(0));
    };
    process.once("SIGINT", shutdown);
    process.once("SIGTERM", shutdown);
    return;
  }

  const { server, dynamicSync } = createBamMcpServerWithSync(router, { pollIntervalMs: 2500 });
  await dynamicSync.syncNow();
  const transport = new StdioServerTransport();
  await server.connect(transport);
  console.error(
    `[bamengine-mcp] started (transport=stdio, project=${config.projectRoot}, ` +
      `bamTool=${config.bamToolPath ?? "none"}, client=${config.clientPath ?? "none"})`
  );
}

if (isExecutedDirectly(import.meta.url)) {
  main().catch((err) => {
    console.error("[bamengine-mcp] fatal:", err);
    process.exit(1);
  });
}
