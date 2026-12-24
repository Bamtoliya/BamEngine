#!/usr/bin/env node
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { EditorBridgeClient } from "./bridgeClient.js";
import { loadConfig } from "./config.js";
import { DynamicToolSync, DynamicToolSyncOptions } from "./dynamicTools.js";
import { startStreamableHttpServer } from "./httpServer.js";
import { OfflineCliClient } from "./offlineClient.js";
import { BamToolRouter } from "./router.js";
import { registerAssetAndShaderTools } from "./tools/assets.js";
import { registerRuntimeAndMetaTools } from "./tools/runtime.js";
import { registerSceneTools } from "./tools/scene.js";
import { registerViewportAndTerrainTools } from "./tools/viewport.js";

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
  "get_screen_effects",
  "control_screen_effect",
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

  registerAssetAndShaderTools(server, router);
  registerSceneTools(server, router);
  registerViewportAndTerrainTools(server, router);
  registerRuntimeAndMetaTools(server, router);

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
  const exposureMode = config.toolMode ?? "adaptive";

  if (config.transport === "http") {
    const handle = await startStreamableHttpServer(config, () => {
      const { server, dynamicSync } = createBamMcpServerWithSync(router, {
        pollIntervalMs: 2500,
        exposureMode,
      });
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
        `(auth=${authLabel}, toolMode=${exposureMode}, project=${config.projectRoot})`
    );
    const shutdown = () => {
      void handle.close().finally(() => process.exit(0));
    };
    process.once("SIGINT", shutdown);
    process.once("SIGTERM", shutdown);
    return;
  }

  const { server, dynamicSync } = createBamMcpServerWithSync(router, {
    pollIntervalMs: 2500,
    exposureMode,
  });
  await dynamicSync.syncNow();
  const transport = new StdioServerTransport();
  await server.connect(transport);
  console.error(
    `[bamengine-mcp] started (transport=stdio, toolMode=${exposureMode}, project=${config.projectRoot}, ` +
      `bamTool=${config.bamToolPath ?? "none"}, client=${config.clientPath ?? "none"})`
  );
}

if (isExecutedDirectly(import.meta.url)) {
  main().catch((err) => {
    console.error("[bamengine-mcp] fatal:", err);
    process.exit(1);
  });
}
