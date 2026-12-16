import fs from "node:fs/promises";
import { BridgeRpcError, IBridgeClient } from "./bridgeClient.js";
import { McpRuntimeConfig } from "./config.js";
import { IOfflineClient } from "./offlineClient.js";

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

export class BamToolRouter {
  private readonly config: McpRuntimeConfig;
  private readonly bridge: IBridgeClient;
  private readonly offline: IOfflineClient;

  constructor(deps: { config: McpRuntimeConfig; bridge: IBridgeClient; offline: IOfflineClient }) {
    this.config = deps.config;
    this.bridge = deps.bridge;
    this.offline = deps.offline;
  }

  private async isEditorLive(): Promise<boolean> {
    const info = await this.bridge.checkLive();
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

  async getEditorState(): Promise<ToolResponsePayload> {
    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc("editor.get_state", {});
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
    scenePath?: string;
    frames?: number;
    width?: number;
    height?: number;
    includeImage?: boolean;
  }): Promise<ToolResponsePayload> {
    const includeImage = params.includeImage !== false;

    if (await this.isEditorLive()) {
      try {
        const result = await this.bridge.callRpc<Record<string, unknown>>("viewport.capture", {
          view: params.view ?? "scene",
          ...(params.path ? { path: params.path } : {}),
        });
        const imageBase64 =
          includeImage && typeof result.path === "string"
            ? (await fs.readFile(result.path)).toString("base64")
            : undefined;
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
      const imageBase64 =
        includeImage && typeof result.path === "string"
          ? (await fs.readFile(result.path)).toString("base64")
          : undefined;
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

  async setViewportCamera(params: { target?: number[]; entityId?: number; position?: number[]; offset?: number[] }): Promise<ToolResponsePayload> {
    return this.callLiveOnly("viewport.set_camera", params, "set_viewport_camera");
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
