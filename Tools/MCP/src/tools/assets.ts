import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { z } from "zod";
import { BamToolRouter } from "../router.js";
import { toMcpToolResult } from "./common.js";

export function registerAssetAndShaderTools(server: McpServer, router: BamToolRouter): void {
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
}
