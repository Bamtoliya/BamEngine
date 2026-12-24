import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { z } from "zod";
import { BamToolRouter } from "../router.js";
import { toMcpToolResult, vec2 } from "./common.js";

export function registerRuntimeAndMetaTools(server: McpServer, router: BamToolRouter): void {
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
}
