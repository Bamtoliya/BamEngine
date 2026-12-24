import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { z } from "zod";
import { BamToolRouter } from "../router.js";
import { toMcpToolResult, vec2, vec3, vec4 } from "./common.js";

export function registerViewportAndTerrainTools(server: McpServer, router: BamToolRouter): void {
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
    "get_screen_effects",
    "Inspect active runtime screen-space VFX (SpeedLines, RadialBlur, VignetteFlash, ColorFlash, CustomMaterial) in the current live scene (live Editor only).",
    {},
    async () => toMcpToolResult(await router.getScreenEffects())
  );

  server.tool(
    "control_screen_effect",
    "Trigger, update, or clear runtime screen-space VFX in the current live scene without modifying saved PostProcess presets (live Editor only).",
    {
      action: z.enum(["play_one_shot", "stop_one_shot", "set_channel", "clear_channel", "clear_all"]).describe("Runtime screen-effect operation."),
      effectType: z.enum(["SpeedLines", "RadialBlur", "VignetteFlash", "ColorFlash", "CustomMaterial"]).optional().describe("Screen-space effect mode (default: SpeedLines)."),
      customMaterial: z.string().optional().describe("PostProcess domain material URI/path when effectType is CustomMaterial."),
      channelKey: z.string().optional().describe("Sustained channel identifier for set_channel / clear_channel (e.g. 'DashWind')."),
      handle: z.number().int().positive().optional().describe("One-shot handle returned by play_one_shot (for stop_one_shot)."),
      intensity: z.number().min(0).optional().describe("Peak intensity (play_one_shot) or target intensity (set_channel)."),
      duration: z.number().positive().optional().describe("One-shot duration in seconds."),
      fadeIn: z.number().min(0).optional().describe("One-shot fade-in time in seconds."),
      fadeOut: z.number().min(0).optional().describe("One-shot fade-out time in seconds."),
      fadeOutTime: z.number().min(0).optional().describe("Channel fade-out duration in seconds for clear_channel."),
      blendSpeed: z.number().min(0).optional().describe("Channel intensity blend rate per second (0 = immediate)."),
      color: vec4.optional().describe("RGBA tint/opacity [r, g, b, a]."),
      centerUV: vec2.optional().describe("Radial center in screen UV [u, v] (default [0.5, 0.5])."),
      direction: vec2.optional().describe("Directional UV bias [x, y]."),
      innerRadius: z.number().min(0).max(1.5).optional().describe("Inner clear radius [0..1.5]."),
      outerRadius: z.number().min(0.05).max(2).optional().describe("Outer full-effect radius [0.05..2.0]."),
      density: z.number().min(4).max(160).optional().describe("Speed line angular density [4..160]."),
      speed: z.number().min(0).max(60).optional().describe("Animation / pulse speed [0..60]."),
      blurStrength: z.number().min(0).max(1).optional().describe("Radial blur / chromatic accent strength [0..1]."),
      priority: z.number().int().optional().describe("Composition order (lower runs first)."),
      worldOrigin: vec3.optional().describe("Optional world origin [x, y, z] for distance attenuation."),
      attenuationRadius: z.number().min(0).optional().describe("World attenuation radius in meters (> 0 enables falloff)."),
    },
    async (args) => toMcpToolResult(await router.controlScreenEffect(args))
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
}
