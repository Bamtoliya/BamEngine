import fs from "node:fs/promises";
import path from "node:path";
import { BridgeRpcError, IBridgeClient } from "./bridgeClient.js";
import { McpRuntimeConfig } from "./config.js";
import { IOfflineClient, resolveInsideAssets } from "./offlineClient.js";

export type ExecutionMode = "editor-live" | "offline-cli";

export interface ToolResponsePayload {
  isError?: boolean;
  data: Record<string, unknown>;
  imageBase64?: string;
  imageMimeType?: string;
}

function makeOk(mode: ExecutionMode, data: Record<string, unknown>, extra?: { imageBase64?: string; imageMimeType?: string }): ToolResponsePayload {
  return {
    data: { mode, ...data },
    imageBase64: extra?.imageBase64,
    imageMimeType: extra?.imageMimeType,
  };
}

function makeError(mode: ExecutionMode, code: string, message: string, extra?: Record<string, unknown>): ToolResponsePayload {
  return {
    isError: true,
    data: {
      mode,
      ok: false,
      error: {
        code,
        message,
        ...(extra ?? {}),
      },
    },
  };
}

function fromException(mode: ExecutionMode, err: unknown): ToolResponsePayload {
  if (err instanceof BridgeRpcError) {
    return makeError(mode, err.appCode, err.message, err.data);
  }
  const msg = err instanceof Error ? err.message : String(err);
  const colonIdx = msg.indexOf(":");
  if (colonIdx > 0 && /^[A-Z0-9_]+$/.test(msg.slice(0, colonIdx))) {
    return makeError(mode, msg.slice(0, colonIdx), msg.slice(colonIdx + 1).trim());
  }
  return makeError(mode, "TOOL_EXECUTION_FAILED", msg);
}

function classifyAssetKind(relativePath: string): string {
  const lower = relativePath.toLowerCase();
  if (lower.endsWith(".bammatinst.json") || lower.endsWith(".bammatinst")) return "material_instance";
  if (lower.endsWith(".bammat.json") || lower.endsWith(".bammat")) return "material";
  if (lower.endsWith(".bamshader.json") || lower.endsWith(".bamshader")) return "shader_asset";
  if (lower.endsWith(".bamsprite.json") || lower.endsWith(".bamsprite")) return "sprite";
  if (lower.endsWith(".bameffect.json") || lower.endsWith(".bameffect")) return "effect";
  if (lower.endsWith(".bamvfx.json") || lower.endsWith(".bamvfx")) return "vfx";
  if (lower.endsWith(".bamtimeline.json") || lower.endsWith(".bamtimeline") ||
      lower.endsWith(".actiontimeline.json") || lower.endsWith(".actiontimeline")) return "timeline";
  if (lower.endsWith(".bamgraph.json") || lower.endsWith(".bamgraph")) return "graph";
  if (lower.endsWith(".bamterrainlayer.json") || lower.endsWith(".bamterrainlayer")) return "terrain_layer";
  if (lower.endsWith(".bamfoliage.json") || lower.endsWith(".bamfoliage")) return "foliage_type";
  if (lower.endsWith(".bamphysmat.json") || lower.endsWith(".bamphysmat")) return "physics_material";
  if (lower.endsWith(".bamprefab.json") || lower.endsWith(".bamprefab")) return "prefab";
  if (lower.endsWith(".bamscene.json") || lower.endsWith(".bamscene")) return "scene";
  if (lower.endsWith(".bammesh.json") || lower.endsWith(".bammesh")) return "mesh";
  if (lower.endsWith(".hlsl") || lower.endsWith(".hlsli")) return "shader";
  if (lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".jpeg") ||
      lower.endsWith(".tga") || lower.endsWith(".bmp") || lower.endsWith(".dds") || lower.endsWith(".bamtex")) return "texture";
  if (lower.endsWith(".csv")) return "localization";
  if (lower.endsWith(".json")) return "json";
  return "unknown";
}

export type LiveBridgeObserver = (state: { connected: boolean; pid?: number; port?: number; commandsRevision?: number }) => void;

export function methodToMcpToolName(method: string): string {
  return method
    .replace(/[^a-zA-Z0-9]+/g, "_")
    .replace(/^_+|_+$/g, "")
    .toLowerCase();
}

export class BamToolRouter {
  private readonly config: McpRuntimeConfig;
  private readonly bridge: IBridgeClient;
  private readonly offline: IOfflineClient;
  private readonly liveObservers = new Set<LiveBridgeObserver>();

  constructor(deps: { config: McpRuntimeConfig; bridge: IBridgeClient; offline: IOfflineClient }) {
    this.config = deps.config;
    this.bridge = deps.bridge;
    this.offline = deps.offline;
  }

  getBridgeClient(): IBridgeClient {
    return this.bridge;
  }

  getProjectRoot(): string {
    return this.config.projectRoot;
  }

  addLiveObserver(observer: LiveBridgeObserver): () => void {
    this.liveObservers.add(observer);
    return () => {
      this.liveObservers.delete(observer);
    };
  }

  private notifyLiveObservers(state: { connected: boolean; pid?: number; port?: number; commandsRevision?: number }): void {
    for (const observer of this.liveObservers) {
      try {
        observer(state);
      } catch {
        // Observer callbacks must never break tool routing.
      }
    }
  }

  private syncProjectRoot(projectRoot: string): void {
    const resolved = path.resolve(projectRoot);
    this.config.projectRoot = resolved;
    this.offline.setProjectRoot?.(resolved);
  }

  private async isEditorLive(): Promise<boolean> {
    const info = await this.bridge.checkLive();
    if (info?.projectRoot) {
      this.syncProjectRoot(info.projectRoot);
    }
    this.notifyLiveObservers(
      info
        ? { connected: true, pid: info.pid, port: info.port, commandsRevision: info.commandsRevision }
        : { connected: false }
    );
    return info !== null;
  }

  async getComponentSchema(params: { component?: string; type?: string; query?: string }): Promise<ToolResponsePayload> {
    const live = await this.isEditorLive();
    if (live) {
      try {
        const result = await this.bridge.callRpc("schema.get", params);
        return makeOk("editor-live", result);
      } catch (err) {
        if (err instanceof BridgeRpcError && err.appCode === "TYPE_NOT_FOUND") {
          return fromException("editor-live", err);
        }
        // Fallback to local engine-schema.json if bridge schema lookup fails
      }
    }

    try {
      const result = await this.offline.getComponentSchema(params);
      return makeOk("offline-cli", result);
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async listAssets(params: { subdir?: string; extension?: string; query?: string; limit?: number }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc("assets.list", params);
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }
    try {
      const result = await this.offline.listAssets(params);
      return makeOk("offline-cli", result);
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async readAsset(params: { path: string }): Promise<ToolResponsePayload> {
    try {
      await this.isEditorLive();
      const result = await this.offline.readAsset(params.path);
      return makeOk("offline-cli", result);
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async writeAsset(params: { path: string; content: string; overwrite?: boolean }): Promise<ToolResponsePayload> {
    try {
      const live = await this.isEditorLive();
      const result = await this.offline.writeAsset(params.path, params.content, params.overwrite);
      return makeOk("offline-cli", {
        ...result,
        ...(live ? { note: "File written to disk. Call reload_asset to apply changes immediately in the live Editor." } : {}),
      });
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async reloadAsset(params: { path: string }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("assets.reload", { path: params.path }, "reload_asset");
  }

  async reimportAsset(params: { path: string }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("assets.reimport", { path: params.path }, "reimport_asset");
  }

  async importAssets(params: {
    sourcePath?: string;
    sourcePaths?: string[];
    items?: Array<{
      sourcePath: string;
      destDir?: string;
      overwrite?: boolean;
      modelOptions?: Record<string, unknown>;
    }>;
    destDir?: string;
    overwrite?: boolean;
    modelOptions?: Record<string, unknown>;
    waitForCompletion?: boolean;
    waitTimeoutMs?: number;
  }): Promise<ToolResponsePayload> {
    if (!(await this.isEditorLive())) {
      return makeError("offline-cli", "EDITOR_OFFLINE",
        "import_assets requires a running BamEngine Editor with AI Agent Bridge enabled.");
    }

    const payload: Record<string, unknown> = {};
    if (params.sourcePath !== undefined) payload.sourcePath = params.sourcePath;
    if (params.sourcePaths !== undefined) payload.sourcePaths = params.sourcePaths;
    if (params.items !== undefined) payload.items = params.items;
    if (params.destDir !== undefined) payload.destDir = params.destDir;
    if (params.overwrite !== undefined) payload.overwrite = params.overwrite;
    if (params.modelOptions !== undefined) payload.modelOptions = params.modelOptions;

    try {
      let current = await this.bridge.callRpc<Record<string, unknown>>("assets.import", payload);
      const shouldWait = params.waitForCompletion !== false;
      const jobId = typeof current.jobId === "string" ? current.jobId : null;

      if (shouldWait && jobId && current.status === "running") {
        const timeoutMs = Math.min(Math.max(params.waitTimeoutMs ?? 120000, 1000), 600000);
        const deadline = Date.now() + timeoutMs;
        while (current.status === "running" && Date.now() < deadline) {
          await new Promise((resolve) => setTimeout(resolve, 400));
          current = await this.bridge.callRpc<Record<string, unknown>>("assets.import_status", { jobId });
        }
        if (current.status === "running") {
          return makeOk("editor-live", {
            ...current,
            timedOut: true,
            note: "Import is still running in the Editor. Call get_import_status with jobId to check completion.",
          });
        }
      }

      return makeOk("editor-live", current);
    } catch (err) {
      return fromException("editor-live", err);
    }
  }

  async getImportStatus(params: { jobId?: string }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.jobId !== undefined) payload.jobId = params.jobId;
    return this.callLiveOnly("assets.import_status", payload, "get_import_status");
  }

  async listProjects(): Promise<ToolResponsePayload> {
    const liveBridges = (await this.bridge.discoverLiveBridges?.()) ?? [];
    const activeInfo = await this.bridge.checkLive();
    if (activeInfo?.projectRoot) {
      this.syncProjectRoot(activeInfo.projectRoot);
    }

    const activeKey = process.platform === "win32"
      ? path.resolve(this.config.projectRoot).toLowerCase()
      : path.resolve(this.config.projectRoot);

    const liveByRoot = new Map<string, typeof liveBridges[number]>();
    for (const item of liveBridges) {
      if (item.projectRoot) {
        const key = process.platform === "win32" ? item.projectRoot.toLowerCase() : item.projectRoot;
        liveByRoot.set(key, item);
      }
    }

    const candidateRoots = new Set<string>();
    candidateRoots.add(path.resolve(this.config.projectRoot));
    candidateRoots.add(path.resolve(this.config.engineRoot));
    for (const item of liveBridges) {
      if (item.projectRoot) candidateRoots.add(path.resolve(item.projectRoot));
    }

    for (const searchDir of this.config.projectSearchDirs ?? []) {
      try {
        const entries = await fs.readdir(searchDir, { withFileTypes: true });
        for (const entry of entries) {
          if (entry.isDirectory() && !entry.name.startsWith(".")) {
            candidateRoots.add(path.resolve(searchDir, entry.name));
          }
        }
      } catch {
        // Ignore unreadable search dirs.
      }
    }

    const knownProjects: Array<Record<string, unknown>> = [];
    for (const root of Array.from(candidateRoots).sort()) {
      try {
        const entries = await fs.readdir(root, { withFileTypes: true });
        const bamProjectEntry = entries.find((e) => e.isFile() && e.name.toLowerCase().endsWith(".bamproject"));
        const hasAssets = entries.some((e) => e.isDirectory() && e.name.toLowerCase() === "assets");
        if (!bamProjectEntry && !hasAssets) continue;

        const key = process.platform === "win32" ? root.toLowerCase() : root;
        const live = liveByRoot.get(key);
        knownProjects.push({
          name: path.basename(root),
          projectRoot: root,
          projectFile: bamProjectEntry ? path.join(root, bamProjectEntry.name) : null,
          hasAssets,
          isActive: key === activeKey,
          isLive: live !== undefined,
          ...(live ? { bridgePort: live.port, pid: live.pid } : {}),
        });
      } catch {
        // Ignore unreadable candidate roots.
      }
    }

    const mode = activeInfo ? "editor-live" : "offline-cli";
    return makeOk(mode, {
      ok: true,
      activeProjectRoot: this.config.projectRoot,
      engineRoot: this.config.engineRoot,
      connected: activeInfo !== null,
      autoDiscover: this.config.autoDiscover ?? false,
      projectLocked: this.bridge.isProjectLocked?.() ?? false,
      liveEditors: liveBridges.map((b) => ({
        projectRoot: b.projectRoot ?? null,
        projectName: b.projectRoot ? path.basename(b.projectRoot) : null,
        pid: b.pid,
        port: b.port,
        startedAtUtc: b.startedAtUtc ?? b.startedAt ?? null,
      })),
      knownProjects,
    });
  }

  async selectProject(params: { projectRoot: string }): Promise<ToolResponsePayload> {
    const requested = params.projectRoot.trim();
    if (!requested) {
      return makeError("offline-cli", "MISSING_FIELD", "select_project requires non-empty 'projectRoot'.");
    }

    if (requested.toLowerCase() === "auto") {
      this.bridge.unlockProjectSelection?.();
      const liveInfo = await this.bridge.checkLive();
      if (liveInfo?.projectRoot) {
        this.syncProjectRoot(liveInfo.projectRoot);
      }
      const mode = liveInfo ? "editor-live" : "offline-cli";
      return makeOk(mode, {
        ok: true,
        projectRoot: this.config.projectRoot,
        projectName: path.basename(this.config.projectRoot),
        connected: liveInfo !== null,
        projectLocked: false,
        ...(liveInfo ? { bridgePort: liveInfo.port, pid: liveInfo.pid } : {}),
      });
    }

    const resolved = path.resolve(requested);
    try {
      const stat = await fs.stat(resolved);
      if (!stat.isDirectory()) {
        return makeError("offline-cli", "INVALID_PROJECT_ROOT", `'${resolved}' is not a directory.`);
      }
      const entries = await fs.readdir(resolved, { withFileTypes: true });
      const hasBamProject = entries.some((e) => e.isFile() && e.name.toLowerCase().endsWith(".bamproject"));
      const hasAssets = entries.some((e) => e.isDirectory() && e.name.toLowerCase() === "assets");
      if (!hasBamProject && !hasAssets) {
        return makeError("offline-cli", "INVALID_PROJECT_ROOT",
          `'${resolved}' does not look like a BamEngine project (missing .bamproject and Assets/).`);
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      return makeError("offline-cli", "PROJECT_NOT_FOUND", `Cannot access project directory '${resolved}': ${msg}`);
    }

    this.bridge.setProjectRoot?.(resolved, true);
    this.syncProjectRoot(resolved);

    const liveInfo = await this.bridge.checkLive();
    const mode = liveInfo ? "editor-live" : "offline-cli";
    return makeOk(mode, {
      ok: true,
      projectRoot: resolved,
      projectName: path.basename(resolved),
      connected: liveInfo !== null,
      projectLocked: true,
      ...(liveInfo ? { bridgePort: liveInfo.port, pid: liveInfo.pid } : {}),
    });
  }

  async checkShader(params: { path: string }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("shader.check", { path: params.path }, "check_shader");
  }

  async compileShaderGraph(params: {
    graphPath: string;
    materialPath?: string;
    textureSlots?: Record<string, string>;
    nodeSlots?: Array<{ nodeId: number; slot?: number; pin?: string; name?: string; defaultTexture?: string }>;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { graphPath: params.graphPath };
    if (params.materialPath !== undefined) payload.materialPath = params.materialPath;
    if (params.textureSlots !== undefined) payload.textureSlots = params.textureSlots;
    if (params.nodeSlots !== undefined) payload.nodeSlots = params.nodeSlots;
    return this.callLiveOnly("shader.compile_graph", payload, "compile_shader_graph");
  }

  async validateAsset(params: { path: string }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc("assets.validate", { path: params.path });
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    try {
      const { fullPath, relativePath, uri } = resolveInsideAssets(this.config.projectRoot, params.path);
      let stat: Awaited<ReturnType<typeof fs.stat>>;
      try {
        stat = await fs.stat(fullPath);
      } catch (err) {
        if ((err as NodeJS.ErrnoException).code === "ENOENT") {
          return makeError("offline-cli", "ASSET_NOT_FOUND", `Asset '${uri}' does not exist.`);
        }
        throw err;
      }
      if (!stat.isFile()) {
        return makeError("offline-cli", "ASSET_NOT_FOUND", `'${uri}' is not a regular file.`);
      }

      const kind = classifyAssetKind(relativePath);
      const diagnostics: Array<{ severity: string; code: string; message: string }> = [];
      let valid = true;

      if (relativePath.toLowerCase().endsWith(".json")) {
        const content = await fs.readFile(fullPath, "utf8");
        try {
          JSON.parse(content);
        } catch (err) {
          valid = false;
          diagnostics.push({
            severity: "error",
            code: "INVALID_JSON",
            message: err instanceof Error ? err.message : String(err),
          });
        }
      }

      return makeOk("offline-cli", {
        ok: true,
        valid,
        path: uri,
        kind,
        sizeBytes: stat.size,
        diagnostics,
      });
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async getEditorState(): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc<Record<string, unknown>>("editor.get_state", {});
        if (typeof result.commandsRevision === "number") {
          this.notifyLiveObservers({ connected: true, commandsRevision: result.commandsRevision });
        }
        return makeOk("editor-live", { connected: true, ...result });
      } catch (err) {
        return fromException("editor-live", err);
      }
    }
    return makeOk("offline-cli", {
      connected: false,
      projectRoot: this.config.projectRoot,
      bamToolAvailable: this.config.bamToolPath !== null,
      clientAvailable: this.config.clientPath !== null,
    });
  }

  async getSceneHierarchy(params: { scenePath?: string; parentId?: number; nameContains?: string }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc("scene.get_hierarchy", {
          ...(params.parentId !== undefined ? { parentId: params.parentId } : {}),
          ...(params.nameContains ? { nameContains: params.nameContains } : {}),
        });
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    if (!params.scenePath) {
      return makeError("offline-cli", "MISSING_SCENE_PATH",
        "Editor is not running. Provide 'scenePath' (e.g. 'Project://Scenes/MyScene.bamscene.json') for offline inspection.");
    }
    try {
      const result = await this.offline.inspectScene(params.scenePath, undefined, false);
      return makeOk("offline-cli", result);
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async inspectEntity(params: { entityId: number; scenePath?: string }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc("scene.inspect_entity", { entityId: params.entityId });
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    if (!params.scenePath) {
      return makeError("offline-cli", "MISSING_SCENE_PATH",
        "Editor is not running. Provide 'scenePath' to inspect an entity offline.");
    }
    try {
      const result = await this.offline.inspectScene(params.scenePath, params.entityId, true);
      const isOk = result.ok !== false;
      return isOk ? makeOk("offline-cli", result) : { isError: true, data: { mode: "offline-cli", ...result } };
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async getRecentLogs(params: { limit?: number; minLevel?: string }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc("editor.get_logs", params);
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }
    try {
      const result = await this.offline.getRecentLogs(params);
      return makeOk("offline-cli", result);
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  private async runSceneMutation(
    liveMethod: string,
    liveParams: Record<string, unknown>,
    offlineOp: Record<string, unknown>,
    scenePath?: string,
    dryRun?: boolean
  ): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      // The bridge has no dry run and always edits the open scene.
      if (dryRun || scenePath) {
        return makeError("editor-live", "UNSUPPORTED_IN_LIVE_MODE", "dryRun and scenePath are offline-only. Omit them to edit the scene open in the Editor, or close the Editor.");
      }
      try {
        const result = await this.bridge.callRpc(liveMethod, liveParams);
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    if (!scenePath) {
      return makeError("offline-cli", "MISSING_SCENE_PATH",
        "Editor is not running. Provide 'scenePath' to patch a scene file offline via BamTool.");
    }
    try {
      const result = await this.offline.patchScene(scenePath, [offlineOp], Boolean(dryRun));
      const isOk = result.ok !== false;
      return isOk ? makeOk("offline-cli", result) : { isError: true, data: { mode: "offline-cli", ...result } };
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async createEntity(params: { name?: string; parentId?: number; scenePath?: string; dryRun?: boolean }): Promise<ToolResponsePayload> {
    const op: Record<string, unknown> = { op: "create_entity" };
    if (params.name !== undefined) op.name = params.name;
    if (params.parentId !== undefined) op.parentId = params.parentId;
    return this.runSceneMutation(
      "scene.create_entity",
      {
        ...(params.name !== undefined ? { name: params.name } : {}),
        ...(params.parentId !== undefined ? { parentId: params.parentId } : {}),
      },
      op,
      params.scenePath,
      params.dryRun
    );
  }

  async deleteEntity(params: { entityId: number; scenePath?: string; dryRun?: boolean }): Promise<ToolResponsePayload> {
    return this.runSceneMutation(
      "scene.delete_entity",
      { entityId: params.entityId },
      { op: "delete_entity", entityId: params.entityId },
      params.scenePath,
      params.dryRun
    );
  }

  async reparentEntity(params: { entityId: number; newParentId?: number; scenePath?: string; dryRun?: boolean }): Promise<ToolResponsePayload> {
    const payload = { entityId: params.entityId, newParentId: params.newParentId ?? 0 };
    return this.runSceneMutation(
      "scene.reparent_entity",
      payload,
      { op: "reparent_entity", ...payload },
      params.scenePath,
      params.dryRun
    );
  }

  async addComponent(params: {
    entityId: number;
    type: string;
    data?: Record<string, unknown>;
    enabled?: boolean;
    scenePath?: string;
    dryRun?: boolean;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { entityId: params.entityId, type: params.type };
    if (params.data !== undefined) payload.data = params.data;
    if (params.enabled !== undefined) payload.enabled = params.enabled;
    return this.runSceneMutation(
      "scene.add_component",
      payload,
      { op: "add_component", ...payload },
      params.scenePath,
      params.dryRun
    );
  }

  async patchComponent(params: {
    entityId: number;
    type: string;
    patch?: Record<string, unknown>;
    enabled?: boolean;
    scenePath?: string;
    dryRun?: boolean;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { entityId: params.entityId, type: params.type };
    if (params.patch !== undefined) payload.patch = params.patch;
    if (params.enabled !== undefined) payload.enabled = params.enabled;
    return this.runSceneMutation(
      "scene.patch_component",
      payload,
      { op: "patch_component", ...payload },
      params.scenePath,
      params.dryRun
    );
  }

  async removeComponent(params: {
    entityId: number;
    type: string;
    scenePath?: string;
    dryRun?: boolean;
  }): Promise<ToolResponsePayload> {
    const payload = { entityId: params.entityId, type: params.type };
    return this.runSceneMutation(
      "scene.remove_component",
      payload,
      { op: "remove_component", ...payload },
      params.scenePath,
      params.dryRun
    );
  }

  async batchSceneOps(params: {
    ops: Record<string, unknown>[];
    scenePath?: string;
    dryRun?: boolean;
  }): Promise<ToolResponsePayload> {
    const live = await this.isEditorLive();
    const mode: ExecutionMode = live ? "editor-live" : "offline-cli";
    if (!Array.isArray(params.ops) || params.ops.length === 0) {
      return makeError(mode, "INVALID_OPS", "'ops' must be a non-empty array of scene operation objects.");
    }

    if (live) {
      if (params.dryRun || params.scenePath) {
        return makeError(
          "editor-live",
          "UNSUPPORTED_IN_LIVE_MODE",
          "dryRun and scenePath are offline-only. Omit them to edit the scene open in the Editor, or close the Editor."
        );
      }
      try {
        const result = await this.bridge.callRpc("scene.batch", { ops: params.ops });
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    if (!params.scenePath) {
      return makeError(
        "offline-cli",
        "MISSING_SCENE_PATH",
        "Editor is not running. Provide 'scenePath' to patch a scene file offline via BamTool."
      );
    }
    try {
      const result = await this.offline.patchScene(params.scenePath, params.ops, Boolean(params.dryRun));
      const isOk = result.ok !== false;
      return isOk ? makeOk("offline-cli", result) : { isError: true, data: { mode: "offline-cli", ...result } };
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async instantiatePrefab(params: { uri: string; parentId?: number; scenePath?: string; dryRun?: boolean }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { uri: params.uri };
    if (params.parentId !== undefined) payload.parentId = params.parentId;
    return this.runSceneMutation(
      "scene.instantiate_prefab",
      payload,
      { op: "instantiate_prefab", ...payload },
      params.scenePath,
      params.dryRun
    );
  }

  async instantiateModel(params: {
    uri: string;
    name?: string;
    parentId?: number;
    position?: number[];
    eulerRotation?: number[];
    scale?: number[];
    placement?: "compact" | "expanded";
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { uri: params.uri };
    if (params.name !== undefined) payload.name = params.name;
    if (params.parentId !== undefined) payload.parentId = params.parentId;
    if (params.position !== undefined) payload.position = params.position;
    if (params.eulerRotation !== undefined) payload.eulerRotation = params.eulerRotation;
    if (params.scale !== undefined) payload.scale = params.scale;
    if (params.placement !== undefined) payload.placement = params.placement;
    return this.callLiveOnly("scene.instantiate_model", payload, "instantiate_model");
  }

  async saveScene(params: { path?: string }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc("scene.save", params.path ? { path: params.path } : {});
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }
    return makeOk("offline-cli", {
      ok: true,
      saved: false,
      message: "Editor is offline. Offline mutation tools (create_entity, patch_component, etc.) write directly to the target scene file unless dryRun=true.",
    });
  }

  async validateScene(params: { scenePath?: string; strict?: boolean }): Promise<ToolResponsePayload> {
    if (!params.scenePath && (await this.isEditorLive())) {
      try {
        const result = await this.bridge.callRpc("scene.validate", {});
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    if (!params.scenePath) {
      return makeError("offline-cli", "MISSING_SCENE_PATH",
        "Editor is not running. Provide 'scenePath' to validate a scene file via BamTool.");
    }
    try {
      const result = await this.offline.validateScene(params.scenePath, Boolean(params.strict));
      const isOk = result.ok !== false;
      return isOk ? makeOk("offline-cli", result) : { isError: true, data: { mode: "offline-cli", ...result } };
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async captureViewport(params: {
    view?: "scene" | "game";
    path?: string;
    renderTarget?: string;
    waitForFrames?: number;
    thumbnailWidth?: number;
    scenePath?: string;
    frames?: number;
    width?: number;
    height?: number;
    includeImage?: boolean;
  }): Promise<ToolResponsePayload> {
    const includeImage = params.includeImage !== false;

    if (await this.isEditorLive()) {
      try {
        const rpcPayload: Record<string, unknown> = {
          view: params.view ?? "scene",
          includeImage,
        };
        if (params.path) rpcPayload.path = params.path;
        if (params.renderTarget) rpcPayload.renderTarget = params.renderTarget;
        if (params.waitForFrames !== undefined) rpcPayload.waitForFrames = params.waitForFrames;
        if (params.thumbnailWidth !== undefined) rpcPayload.thumbnailWidth = params.thumbnailWidth;

        const result = await this.bridge.callRpc<Record<string, unknown>>("viewport.capture", rpcPayload);
        let imageBase64 =
          includeImage && typeof result.inlineBase64 === "string" && result.inlineBase64.length > 0
            ? result.inlineBase64
            : undefined;

        if (includeImage && !imageBase64 && typeof result.path === "string" && result.truncated !== true) {
          const stat = await fs.stat(result.path);
          if (stat.size <= 3 * 1024 * 1024) {
            imageBase64 = (await fs.readFile(result.path)).toString("base64");
            result.inlineBase64 = imageBase64;
            if (!result.mimeType) result.mimeType = "image/png";
          } else {
            result.truncated = true;
          }
        }
        return makeOk("editor-live", result, imageBase64 ? { imageBase64, imageMimeType: "image/png" } : undefined);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    try {
      const result = await this.offline.captureViewport({
        scenePath: params.scenePath,
        outputPath: params.path,
        frames: params.frames,
        width: params.width,
        height: params.height,
      });
      let imageBase64: string | undefined;
      if (includeImage && typeof result.path === "string") {
        const stat = await fs.stat(result.path);
        if (stat.size <= 3 * 1024 * 1024) {
          imageBase64 = (await fs.readFile(result.path)).toString("base64");
          result.inlineBase64 = imageBase64;
          result.mimeType = "image/png";
        } else {
          result.truncated = true;
        }
      }
      return makeOk("offline-cli", result, imageBase64 ? { imageBase64, imageMimeType: "image/png" } : undefined);
    } catch (err) {
      return fromException("offline-cli", err);
    }
  }

  async controlPie(params: { action: "play" | "stop" | "pause" | "resume" | "step" }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("pie.control", { action: params.action }, "control_pie");
  }

  async openScene(params: { path: string }): Promise<ToolResponsePayload> {
    const opened = await this.callLiveOnly("scene.open", { path: params.path }, "open_scene");
    if (opened.isError) return opened;

    // The Editor loads scenes asynchronously; wait so the next tool call sees the new scene.
    const openedPath = String(opened.data.path).toLowerCase();
    try {
      for (let waited = 0; waited < 60000; waited += 250) {
        const state = await this.bridge.callRpc<Record<string, unknown>>("editor.get_state", {});
        if (state.sceneLoading !== true && String(state.scenePath).toLowerCase() === openedPath) {
          return makeOk("editor-live", { ok: true, sceneName: state.sceneName, scenePath: state.scenePath, sceneLoading: false });
        }
        await new Promise((resolve) => setTimeout(resolve, 250));
      }
    } catch (err) {
      return fromException("editor-live", err);
    }
    return makeError("editor-live", "SCENE_LOAD_TIMEOUT", "The scene did not become active within 60 s; check get_recent_logs and get_editor_state.");
  }

  async getViewportCamera(): Promise<ToolResponsePayload> {
    return this.callLiveOnly("viewport.get_camera", {}, "get_viewport_camera");
  }

  async setViewportCamera(params: {
    target?: number[];
    entityId?: number;
    position?: number[];
    offset?: number[];
    rotation?: number[];
    projection?: "perspective" | "orthographic";
    fov?: number;
    speed?: number;
    nearPlane?: number;
    farPlane?: number;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.target !== undefined) payload.target = params.target;
    if (params.entityId !== undefined) payload.entityId = params.entityId;
    if (params.position !== undefined) payload.position = params.position;
    if (params.offset !== undefined) payload.offset = params.offset;
    if (params.rotation !== undefined) payload.rotation = params.rotation;
    if (params.projection !== undefined) payload.projection = params.projection;
    if (params.fov !== undefined) payload.fov = params.fov;
    if (params.speed !== undefined) payload.speed = params.speed;
    if (params.nearPlane !== undefined) payload.nearPlane = params.nearPlane;
    if (params.farPlane !== undefined) payload.farPlane = params.farPlane;
    return this.callLiveOnly("viewport.set_camera", payload, "set_viewport_camera");
  }

  async getViewportDebugOptions(): Promise<ToolResponsePayload> {
    return this.callLiveOnly("viewport.get_debug_options", {}, "get_viewport_debug_options");
  }

  async setViewportDebugOptions(params: {
    grid?: boolean;
    colliders?: boolean;
    gameplayGizmos?: boolean;
    navGrid?: boolean;
    navMesh?: boolean;
    realtime?: boolean;
    showFinalComposed?: boolean;
    previewRenderTarget?: string;
    channelView?: "rgba" | "rgb" | "r" | "g" | "b" | "a";
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.grid !== undefined) payload.grid = params.grid;
    if (params.colliders !== undefined) payload.colliders = params.colliders;
    if (params.gameplayGizmos !== undefined) payload.gameplayGizmos = params.gameplayGizmos;
    if (params.navGrid !== undefined) payload.navGrid = params.navGrid;
    if (params.navMesh !== undefined) payload.navMesh = params.navMesh;
    if (params.realtime !== undefined) payload.realtime = params.realtime;
    if (params.showFinalComposed !== undefined) payload.showFinalComposed = params.showFinalComposed;
    if (params.previewRenderTarget !== undefined) payload.previewRenderTarget = params.previewRenderTarget;
    if (params.channelView !== undefined) payload.channelView = params.channelView;
    return this.callLiveOnly("viewport.set_debug_options", payload, "set_viewport_debug_options");
  }

  async getViewportRenderSettings(): Promise<ToolResponsePayload> {
    return this.callLiveOnly("viewport.get_render_settings", {}, "get_viewport_render_settings");
  }

  async setViewportRenderSettings(params: {
    renderPasses?: Record<string, boolean>;
    raytracedShadow?: "inherit" | "on" | "off";
    raytracedReflection?: "inherit" | "on" | "off";
    probeGI?: "inherit" | "on" | "off";
    probeGIDebugView?: boolean;
    ambientOcclusion?: "inherit" | "off" | "screenSpace" | "raytraced";
    antiAliasing?: "inherit" | "taa" | "off" | "fxaa";
    upscalerBackend?: "off" | "nativeTSR" | "fsr" | "dlss";
    upscalingQuality?: "native" | "quality" | "balanced" | "performance" | "ultraPerformance" | "custom";
    upscalingSharpness?: number;
    dynamicResolution?: boolean;
    dynamicResolutionTargetFps?: number;
    orderIndependentTransparency?: boolean;
    subsurfaceScattering?: boolean;
    subsurfaceWidth?: number;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.renderPasses !== undefined) payload.renderPasses = params.renderPasses;
    if (params.raytracedShadow !== undefined) payload.raytracedShadow = params.raytracedShadow;
    if (params.raytracedReflection !== undefined) payload.raytracedReflection = params.raytracedReflection;
    if (params.probeGI !== undefined) payload.probeGI = params.probeGI;
    if (params.probeGIDebugView !== undefined) payload.probeGIDebugView = params.probeGIDebugView;
    if (params.ambientOcclusion !== undefined) payload.ambientOcclusion = params.ambientOcclusion;
    if (params.antiAliasing !== undefined) payload.antiAliasing = params.antiAliasing;
    if (params.upscalerBackend !== undefined) payload.upscalerBackend = params.upscalerBackend;
    if (params.upscalingQuality !== undefined) payload.upscalingQuality = params.upscalingQuality;
    if (params.upscalingSharpness !== undefined) payload.upscalingSharpness = params.upscalingSharpness;
    if (params.dynamicResolution !== undefined) payload.dynamicResolution = params.dynamicResolution;
    if (params.dynamicResolutionTargetFps !== undefined) payload.dynamicResolutionTargetFps = params.dynamicResolutionTargetFps;
    if (params.orderIndependentTransparency !== undefined) payload.orderIndependentTransparency = params.orderIndependentTransparency;
    if (params.subsurfaceScattering !== undefined) payload.subsurfaceScattering = params.subsurfaceScattering;
    if (params.subsurfaceWidth !== undefined) payload.subsurfaceWidth = params.subsurfaceWidth;
    return this.callLiveOnly("viewport.set_render_settings", payload, "set_viewport_render_settings");
  }

  async getPostProcessSettings(): Promise<ToolResponsePayload> {
    return this.callLiveOnly("viewport.get_post_process", {}, "get_post_process_settings");
  }

  async setPostProcessSettings(params: {
    effectName?: string;
    enabled?: boolean;
    parameters?: Record<string, unknown>;
    effects?: Array<{
      effectName: string;
      enabled?: boolean;
      parameters?: Record<string, unknown>;
    }>;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.effectName !== undefined) payload.effectName = params.effectName;
    if (params.enabled !== undefined) payload.enabled = params.enabled;
    if (params.parameters !== undefined) payload.parameters = params.parameters;
    if (params.effects !== undefined) payload.effects = params.effects;
    return this.callLiveOnly("viewport.set_post_process", payload, "set_post_process_settings");
  }

  async getScreenEffects(): Promise<ToolResponsePayload> {
    return this.callLiveOnly("viewport.get_screen_effects", {}, "get_screen_effects");
  }

  async controlScreenEffect(params: {
    action: "play_one_shot" | "stop_one_shot" | "set_channel" | "clear_channel" | "clear_all";
    effectType?: "SpeedLines" | "RadialBlur" | "VignetteFlash" | "ColorFlash" | "CustomMaterial";
    customMaterial?: string;
    channelKey?: string;
    handle?: number;
    intensity?: number;
    duration?: number;
    fadeIn?: number;
    fadeOut?: number;
    fadeOutTime?: number;
    blendSpeed?: number;
    color?: number[];
    centerUV?: number[];
    direction?: number[];
    innerRadius?: number;
    outerRadius?: number;
    density?: number;
    speed?: number;
    blurStrength?: number;
    priority?: number;
    worldOrigin?: number[];
    attenuationRadius?: number;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { action: params.action };
    if (params.effectType !== undefined) payload.effectType = params.effectType;
    if (params.customMaterial !== undefined) payload.customMaterial = params.customMaterial;
    if (params.channelKey !== undefined) payload.channelKey = params.channelKey;
    if (params.handle !== undefined) payload.handle = params.handle;
    if (params.intensity !== undefined) payload.intensity = params.intensity;
    if (params.duration !== undefined) payload.duration = params.duration;
    if (params.fadeIn !== undefined) payload.fadeIn = params.fadeIn;
    if (params.fadeOut !== undefined) payload.fadeOut = params.fadeOut;
    if (params.fadeOutTime !== undefined) payload.fadeOutTime = params.fadeOutTime;
    if (params.blendSpeed !== undefined) payload.blendSpeed = params.blendSpeed;
    if (params.color !== undefined) payload.color = params.color;
    if (params.centerUV !== undefined) payload.centerUV = params.centerUV;
    if (params.direction !== undefined) payload.direction = params.direction;
    if (params.innerRadius !== undefined) payload.innerRadius = params.innerRadius;
    if (params.outerRadius !== undefined) payload.outerRadius = params.outerRadius;
    if (params.density !== undefined) payload.density = params.density;
    if (params.speed !== undefined) payload.speed = params.speed;
    if (params.blurStrength !== undefined) payload.blurStrength = params.blurStrength;
    if (params.priority !== undefined) payload.priority = params.priority;
    if (params.worldOrigin !== undefined) payload.worldOrigin = params.worldOrigin;
    if (params.attenuationRadius !== undefined) payload.attenuationRadius = params.attenuationRadius;
    return this.callLiveOnly("viewport.control_screen_effect", payload, "control_screen_effect");
  }

  async getEditorStats(): Promise<ToolResponsePayload> {
    return this.callLiveOnly("editor.get_stats", {}, "get_editor_stats");
  }

  async raycastScene(params: {
    origin: number[];
    direction: number[];
    maxDistance?: number;
    all?: boolean;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {
      origin: params.origin,
      direction: params.direction,
    };
    if (params.maxDistance !== undefined) payload.maxDistance = params.maxDistance;
    if (params.all !== undefined) payload.all = params.all;
    return this.callLiveOnly("scene.raycast", payload, "raycast_scene");
  }

  async getEntityBounds(params: { entityId: number }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("scene.get_bounds", { entityId: params.entityId }, "get_entity_bounds");
  }

  async injectPieInput(params: {
    enabled?: boolean;
    gameplayInput?: boolean;
    clear?: boolean;
    keys?: Array<{ key: string; pressed: boolean }>;
    mouseButtons?: Array<{ button: "left" | "right" | "middle" | "x1" | "x2"; pressed: boolean }>;
    mouseDelta?: number[];
    mouseScroll?: number[];
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.enabled !== undefined) payload.enabled = params.enabled;
    if (params.gameplayInput !== undefined) payload.gameplayInput = params.gameplayInput;
    if (params.clear !== undefined) payload.clear = params.clear;
    if (params.keys !== undefined) payload.keys = params.keys;
    if (params.mouseButtons !== undefined) payload.mouseButtons = params.mouseButtons;
    if (params.mouseDelta !== undefined) payload.mouseDelta = params.mouseDelta;
    if (params.mouseScroll !== undefined) payload.mouseScroll = params.mouseScroll;
    return this.callLiveOnly("pie.inject_input", payload, "inject_pie_input");
  }

  async setTimeScale(params: { scale: number }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("pie.set_time_scale", { scale: params.scale }, "set_time_scale");
  }

  async createPrefab(params: { entityId: number; path: string }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("prefab.create", { entityId: params.entityId, path: params.path }, "create_prefab");
  }

  async duplicateEntity(params: { entityId: number; name?: string; parentId?: number }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { entityId: params.entityId };
    if (params.name !== undefined) payload.name = params.name;
    if (params.parentId !== undefined) payload.parentId = params.parentId;
    return this.callLiveOnly("scene.duplicate_entity", payload, "duplicate_entity");
  }

  async selectEntities(params: { entityIds: number[] }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("editor.select_entities", { entityIds: params.entityIds }, "select_entities");
  }

  async undoRedo(params: { action: "undo" | "redo"; steps?: number }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { action: params.action };
    if (params.steps !== undefined) payload.steps = params.steps;
    return this.callLiveOnly("editor.undo_redo", payload, "undo_redo");
  }

  async terrainGetInfo(params: { entityId?: number }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.entityId !== undefined) payload.entityId = params.entityId;
    return this.callLiveOnly("terrain.get_info", payload, "terrain_get_info");
  }

  async terrainSampleHeight(params: { worldX: number; worldZ: number }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("terrain.sample_height", { worldX: params.worldX, worldZ: params.worldZ }, "terrain_sample_height");
  }

  async terrainSculpt(params: {
    entityId: number;
    mode: "raise" | "lower" | "smooth" | "flatten" | "noise" | "terrace" | "erode" | "pinch" | "clay";
    worldPos: number[];
    radius: number;
    strength?: number;
    falloff?: number;
    targetHeight?: number;
    dt?: number;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {
      entityId: params.entityId,
      mode: params.mode,
      worldPos: params.worldPos,
      radius: params.radius,
    };
    if (params.strength !== undefined) payload.strength = params.strength;
    if (params.falloff !== undefined) payload.falloff = params.falloff;
    if (params.targetHeight !== undefined) payload.targetHeight = params.targetHeight;
    if (params.dt !== undefined) payload.dt = params.dt;
    return this.callLiveOnly("terrain.sculpt", payload, "terrain_sculpt");
  }

  async terrainPaintLayer(params: {
    entityId: number;
    layerIndex: number;
    worldPos: number[];
    radius: number;
    intensity?: number;
    falloff?: number;
  }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {
      entityId: params.entityId,
      layerIndex: params.layerIndex,
      worldPos: params.worldPos,
      radius: params.radius,
    };
    if (params.intensity !== undefined) payload.intensity = params.intensity;
    if (params.falloff !== undefined) payload.falloff = params.falloff;
    return this.callLiveOnly("terrain.paint_layer", payload, "terrain_paint_layer");
  }

  async startPerfCapture(params: { targetFrames?: number; label?: string; stopIfRunning?: boolean }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.targetFrames !== undefined) payload.targetFrames = params.targetFrames;
    if (params.label !== undefined) payload.label = params.label;
    if (params.stopIfRunning !== undefined) payload.stopIfRunning = params.stopIfRunning;
    return this.callLiveOnly("telemetry.start_perf_capture", payload, "start_perf_capture");
  }

  async getPerfCapture(params: { stop?: boolean }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.stop !== undefined) payload.stop = params.stop;
    return this.callLiveOnly("telemetry.get_perf_capture", payload, "get_perf_capture");
  }

  async getRuntimeInfo(): Promise<ToolResponsePayload> {
    return this.callLiveOnly("telemetry.get_runtime_info", {}, "get_runtime_info");
  }

  async getRenderGraphStats(params: { view?: string; detailed?: boolean; maxBarriers?: number }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.view !== undefined) payload.view = params.view;
    if (params.detailed !== undefined) payload.detailed = params.detailed;
    if (params.maxBarriers !== undefined) payload.maxBarriers = params.maxBarriers;
    return this.callLiveOnly("telemetry.get_render_graph_stats", payload, "get_render_graph_stats");
  }

  async execConsole(params: { command: string; recordHistory?: boolean }): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = { command: params.command };
    if (params.recordHistory !== undefined) payload.recordHistory = params.recordHistory;
    return this.callLiveOnly("telemetry.exec_console", payload, "exec_console");
  }

  async listCvars(params: { prefix?: string; contains?: string; limit?: number } = {}): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.prefix !== undefined) payload.prefix = params.prefix;
    if (params.contains !== undefined) payload.contains = params.contains;
    if (params.limit !== undefined) payload.limit = params.limit;
    return this.callLiveOnly("telemetry.list_cvars", payload, "list_cvars");
  }

  async readbackRenderTarget(params: {
    renderTarget?: string;
    roi?: { x?: number; y?: number; w?: number; h?: number };
    frames?: number;
  } = {}): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.renderTarget !== undefined) payload.renderTarget = params.renderTarget;
    if (params.roi !== undefined) payload.roi = params.roi;
    if (params.frames !== undefined) payload.frames = params.frames;
    return this.callLiveOnly("telemetry.readback_render_target", payload, "readback_render_target");
  }

  async inspectLightingBuffer(params: { maxLights?: number } = {}): Promise<ToolResponsePayload> {
    const payload: Record<string, unknown> = {};
    if (params.maxLights !== undefined) payload.maxLights = params.maxLights;
    return this.callLiveOnly("telemetry.inspect_lighting_buffer", payload, "inspect_lighting_buffer");
  }

  private async readProjectEnabledPlugins(): Promise<Set<string> | null> {
    try {
      const entries = await fs.readdir(this.config.projectRoot, { withFileTypes: true });
      const projectFile = entries.find((e) => e.isFile() && e.name.toLowerCase().endsWith(".bamproject"));
      if (!projectFile) return null;
      const raw = await fs.readFile(path.join(this.config.projectRoot, projectFile.name), "utf8");
      const parsed = JSON.parse(raw.replace(/^\uFEFF/, "")) as { enabledPlugins?: unknown };
      if (!Array.isArray(parsed.enabledPlugins)) return null;
      return new Set(parsed.enabledPlugins.filter((v): v is string => typeof v === "string" && v.length > 0));
    } catch {
      return null;
    }
  }

  private async discoverOfflineManifestCommands(params: {
    prefix?: string;
    ownerPluginId?: string;
    includeDisabled?: boolean;
    readOnlyOnly?: boolean;
  }): Promise<Array<Record<string, unknown>>> {
    const enabledSet = await this.readProjectEnabledPlugins();
    const candidatePluginRoots = Array.from(
      new Set([
        path.join(path.resolve(this.config.projectRoot), "Plugins"),
        path.join(path.resolve(this.config.engineRoot), "Plugins"),
        path.join(path.resolve(this.config.engineRoot), "Projects", "Plugins"),
      ])
    );

    const seenPluginIds = new Set<string>();
    const commands: Array<Record<string, unknown>> = [];
    const prefixLower = params.prefix?.toLowerCase() ?? "";
    const includeDisabled = Boolean(params.includeDisabled);

    for (const pluginRoot of candidatePluginRoots) {
      let dirs: Array<{ name: string; isDirectory: () => boolean }> = [];
      try {
        dirs = await fs.readdir(pluginRoot, { withFileTypes: true });
      } catch {
        continue;
      }

      for (const dir of dirs) {
        if (!dir.isDirectory() || dir.name.startsWith(".")) continue;
        const pkgDir = path.join(pluginRoot, dir.name);
        let manifestRaw: string | null = null;
        for (const manifestName of ["plugin.json", ".bamplugin.json"]) {
          try {
            manifestRaw = await fs.readFile(path.join(pkgDir, manifestName), "utf8");
            break;
          } catch {
            // try next candidate filename
          }
        }
        if (!manifestRaw) continue;

        try {
          const doc = JSON.parse(manifestRaw.replace(/^\uFEFF/, "")) as {
            id?: unknown;
            name?: unknown;
            provides?: { mcpCommands?: unknown; panels?: unknown };
          };
          const pluginId = typeof doc.id === "string" ? doc.id.trim() : "";
          if (!pluginId || seenPluginIds.has(pluginId)) continue;
          seenPluginIds.add(pluginId);

          if (params.ownerPluginId && pluginId !== params.ownerPluginId) continue;
          const enabled = enabledSet ? enabledSet.has(pluginId) : true;
          if (!enabled && !includeDisabled) continue;

          const mcpCommands = Array.isArray(doc.provides?.mcpCommands)
            ? doc.provides!.mcpCommands.filter((c): c is string => typeof c === "string" && c.trim().length > 0)
            : [];
          const firstPanel =
            Array.isArray(doc.provides?.panels) && typeof doc.provides?.panels[0] === "string"
              ? (doc.provides!.panels[0] as string)
              : "";
          const pluginDisplayName = typeof doc.name === "string" && doc.name.length > 0 ? doc.name : pluginId;

          for (const rawMethod of mcpCommands) {
            const method = rawMethod.trim();
            const methodLower = method.toLowerCase();
            if (prefixLower && !methodLower.startsWith(prefixLower)) continue;
            const inferredReadOnly = /(^|\.)(get_|list_|sample_|inspect_|is_|has_)/.test(methodLower);
            if (params.readOnlyOnly && !inferredReadOnly) continue;

            commands.push({
              method,
              mcpToolName: methodToMcpToolName(method),
              summary: `${pluginDisplayName} plugin command (${method}) declared in plugin.json.`,
              inputSchema: { type: "object" },
              ownerPluginId: pluginId,
              targetPanelId: firstPanel,
              origin: pluginId.startsWith("com.bam.") ? "builtin" : "custom",
              readOnly: inferredReadOnly,
              supportsUndo: false,
              enabled,
              source: "plugin.json",
            });
          }
        } catch {
          // Ignore malformed manifest files during offline fallback scan.
        }
      }
    }

    commands.sort((a, b) => String(a.method).localeCompare(String(b.method)));
    return commands;
  }

  async listEditorCommands(params: {
    prefix?: string;
    ownerPluginId?: string;
    includeDisabled?: boolean;
    readOnlyOnly?: boolean;
  }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      const payload: Record<string, unknown> = {};
      if (params.prefix !== undefined) payload.prefix = params.prefix;
      if (params.ownerPluginId !== undefined) payload.ownerPluginId = params.ownerPluginId;
      if (params.includeDisabled !== undefined) payload.includeDisabled = params.includeDisabled;
      if (params.readOnlyOnly !== undefined) payload.readOnlyOnly = params.readOnlyOnly;
      try {
        const result = await this.bridge.callRpc<Record<string, unknown>>("bridge.list_commands", payload);
        if (typeof result.commandsRevision === "number") {
          this.notifyLiveObservers({ connected: true, commandsRevision: result.commandsRevision });
        }
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    const commands = await this.discoverOfflineManifestCommands(params);
    return makeOk("offline-cli", {
      ok: true,
      connected: false,
      commandsRevision: 0,
      count: commands.length,
      commands,
      note: "Editor is offline; returning static provides.mcpCommands declared in plugin.json manifests.",
    });
  }

  async invokeEditorCommand(params: {
    method: string;
    params?: Record<string, unknown>;
  }): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc<Record<string, unknown>>("bridge.invoke", {
          method: params.method,
          params: params.params ?? {},
        });
        const inlineBase64 =
          typeof result.base64Png === "string" && result.base64Png.length > 0 ? result.base64Png : undefined;
        return makeOk(
          "editor-live",
          result,
          inlineBase64 ? { imageBase64: inlineBase64, imageMimeType: "image/png" } : undefined
        );
      } catch (err) {
        return fromException("editor-live", err);
      }
    }

    return makeError(
      "offline-cli",
      "EDITOR_NOT_RUNNING",
      `Command '${params.method}' requires a running BamEngine Editor with AI Agent Bridge enabled.`
    );
  }

  private async callLiveOnly(method: string, params: Record<string, unknown>, toolName: string): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc(method, params);
        return makeOk("editor-live", result);
      } catch (err) {
        return fromException("editor-live", err);
      }
    }
    return makeError("offline-cli", "EDITOR_OFFLINE",
      `${toolName} requires a running BamEngine Editor with AI Agent Bridge enabled.`);
  }
}
