import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { z } from "zod";
import { BamToolRouter } from "../router.js";
import { toMcpToolResult, vec3 } from "./common.js";

export function registerSceneTools(server: McpServer, router: BamToolRouter): void {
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
      position: vec3.optional().describe("Optional root world/local position [x, y, z]."),
      eulerRotation: vec3.optional().describe("Optional root Euler rotation [x, y, z] in degrees."),
      scale: vec3.optional().describe("Optional root scale [x, y, z]."),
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
}
