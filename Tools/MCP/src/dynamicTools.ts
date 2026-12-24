import { McpServer, RegisteredTool } from "@modelcontextprotocol/sdk/server/mcp.js";
import { z } from "zod";
import { BamToolRouter, methodToMcpToolName, ToolResponsePayload } from "./router.js";

export type DynamicToolExposureMode = "full" | "adaptive";

export interface DynamicBridgeCommandEntry {
  method: string;
  mcpToolName?: string;
  summary?: string;
  inputSchema?: unknown;
  ownerPluginId?: string;
  targetPanelId?: string;
  panelOpen?: boolean;
  origin?: string;
  readOnly?: boolean;
  supportsUndo?: boolean;
  enabled?: boolean;
}

export interface DynamicToolSyncOptions {
  pollIntervalMs?: number;
  removeOnOffline?: boolean;
  reservedToolNames?: Iterable<string>;
  exposureMode?: DynamicToolExposureMode;
}

export interface DynamicToolSyncResult {
  connected: boolean;
  revision: number;
  changed: boolean;
  registeredCount: number;
  added: string[];
  updated: string[];
  removed: string[];
}

function isPlainRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null && !Array.isArray(value);
}

function applySchemaDescription<T extends z.ZodTypeAny>(schema: T, raw: Record<string, unknown>): T {
  if (typeof raw.description === "string" && raw.description.trim().length > 0) {
    return schema.describe(raw.description.trim()) as T;
  }
  return schema;
}

export function jsonSchemaPropertyToZod(rawSchema: unknown, depth = 0): z.ZodTypeAny {
  if (depth > 8 || !isPlainRecord(rawSchema)) {
    return z.unknown();
  }

  if (Array.isArray(rawSchema.enum) && rawSchema.enum.length > 0) {
    const allStrings = rawSchema.enum.every((item): item is string => typeof item === "string" && item.length > 0);
    if (allStrings) {
      const values = rawSchema.enum as [string, ...string[]];
      return applySchemaDescription(z.enum(values), rawSchema);
    }
  }

  const rawType = typeof rawSchema.type === "string" ? rawSchema.type.toLowerCase() : "";
  switch (rawType) {
    case "string": {
      let str = z.string();
      if (typeof rawSchema.minLength === "number" && Number.isFinite(rawSchema.minLength)) {
        str = str.min(Math.max(0, Math.trunc(rawSchema.minLength)));
      }
      if (typeof rawSchema.maxLength === "number" && Number.isFinite(rawSchema.maxLength)) {
        str = str.max(Math.max(0, Math.trunc(rawSchema.maxLength)));
      }
      return applySchemaDescription(str, rawSchema);
    }

    case "integer":
    case "number": {
      let num = rawType === "integer" ? z.number().int() : z.number();
      if (typeof rawSchema.minimum === "number" && Number.isFinite(rawSchema.minimum)) {
        num = num.min(rawSchema.minimum);
      }
      if (typeof rawSchema.maximum === "number" && Number.isFinite(rawSchema.maximum)) {
        num = num.max(rawSchema.maximum);
      }
      if (typeof rawSchema.exclusiveMinimum === "number" && Number.isFinite(rawSchema.exclusiveMinimum)) {
        num = num.gt(rawSchema.exclusiveMinimum);
      }
      if (typeof rawSchema.exclusiveMaximum === "number" && Number.isFinite(rawSchema.exclusiveMaximum)) {
        num = num.lt(rawSchema.exclusiveMaximum);
      }
      return applySchemaDescription(num, rawSchema);
    }

    case "boolean":
      return applySchemaDescription(z.boolean(), rawSchema);

    case "array": {
      const itemSchema = jsonSchemaPropertyToZod(rawSchema.items, depth + 1);
      let arr = z.array(itemSchema);
      if (typeof rawSchema.minItems === "number" && Number.isFinite(rawSchema.minItems)) {
        arr = arr.min(Math.max(0, Math.trunc(rawSchema.minItems)));
      }
      if (typeof rawSchema.maxItems === "number" && Number.isFinite(rawSchema.maxItems)) {
        arr = arr.max(Math.max(0, Math.trunc(rawSchema.maxItems)));
      }
      return applySchemaDescription(arr, rawSchema);
    }

    case "object":
      return applySchemaDescription(jsonSchemaToMcpInputSchema(rawSchema, depth + 1), rawSchema);

    default:
      return applySchemaDescription(z.unknown(), rawSchema);
  }
}

/**
 * Converts a JSON Schema object descriptor into a Zod input schema suitable for both
 * standalone validation (falling back to z.record(z.unknown()) when schema properties are omitted)
 * and McpServer.registerTool object normalization.
 */
export function jsonSchemaToZodSchema(rawSchema: unknown): z.ZodType<Record<string, unknown>> {
  if (!isPlainRecord(rawSchema)) {
    return z.record(z.unknown());
  }
  const properties = isPlainRecord(rawSchema.properties) ? rawSchema.properties : null;
  if (!properties || Object.keys(properties).length === 0) {
    return rawSchema.additionalProperties === false ? z.object({}).strict() : z.record(z.unknown());
  }
  return jsonSchemaToMcpInputSchema(rawSchema, 0);
}

export function jsonSchemaToMcpInputSchema(
  rawSchema: unknown,
  depth = 0
): z.ZodType<Record<string, unknown>> {
  if (depth > 8 || !isPlainRecord(rawSchema)) {
    return z.object({}).passthrough();
  }

  const properties = isPlainRecord(rawSchema.properties) ? rawSchema.properties : null;
  if (!properties || Object.keys(properties).length === 0) {
    return rawSchema.additionalProperties === false ? z.object({}).strict() : z.object({}).passthrough();
  }

  const requiredSet = new Set<string>(
    Array.isArray(rawSchema.required)
      ? rawSchema.required.filter((item): item is string => typeof item === "string")
      : []
  );

  const shape: Record<string, z.ZodTypeAny> = {};
  for (const [key, propDef] of Object.entries(properties)) {
    const base = jsonSchemaPropertyToZod(propDef, depth + 1);
    shape[key] = requiredSet.has(key) ? base : base.optional();
  }

  const obj = z.object(shape);
  return rawSchema.additionalProperties === false ? obj.strict() : obj.passthrough();
}

export function formatMcpToolPayload(payload: ToolResponsePayload) {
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

interface RegisteredDynamicEntry {
  method: string;
  fingerprint: string;
  handle: RegisteredTool;
}

export class DynamicToolSync {
  private readonly server: McpServer;
  private readonly router: BamToolRouter;
  private readonly removeOnOffline: boolean;
  private readonly exposureMode: DynamicToolExposureMode;
  private readonly reservedNames: Set<string>;
  private readonly registered = new Map<string, RegisteredDynamicEntry>();
  private lastRevision = 0;
  private lastSessionKey = "";
  private pollTimer: NodeJS.Timeout | null = null;
  private unsubscribeObserver: (() => void) | null = null;
  private inFlightSync: Promise<DynamicToolSyncResult> | null = null;
  private stopped = false;

  constructor(server: McpServer, router: BamToolRouter, options: DynamicToolSyncOptions = {}) {
    this.server = server;
    this.router = router;
    this.removeOnOffline = options.removeOnOffline ?? true;
    this.exposureMode = options.exposureMode ?? "full";
    this.reservedNames = new Set(options.reservedToolNames ?? []);

    this.unsubscribeObserver = this.router.addLiveObserver((state) => {
      if (this.stopped) return;
      if (!state.connected) {
        if (this.removeOnOffline && this.registered.size > 0) {
          void this.syncNow();
        }
        return;
      }
      const nextSession =
        typeof state.pid === "number" && typeof state.port === "number"
          ? `${state.pid}:${state.port}`
          : this.lastSessionKey;
      const revisionChanged =
        typeof state.commandsRevision === "number" && state.commandsRevision !== this.lastRevision;
      const sessionChanged = nextSession.length > 0 && nextSession !== this.lastSessionKey;
      if (this.lastRevision === 0 || revisionChanged || sessionChanged) {
        void this.syncNow();
      }
    });

    const intervalMs = options.pollIntervalMs ?? 0;
    if (intervalMs > 0) {
      this.startPolling(intervalMs);
    }
  }

  getLastRevision(): number {
    return this.lastRevision;
  }

  getRegisteredToolNames(): string[] {
    return Array.from(this.registered.keys()).sort();
  }

  startPolling(intervalMs = 2500): void {
    this.stopPolling();
    if (this.stopped || intervalMs <= 0) return;
    this.pollTimer = setInterval(() => {
      void this.syncNow();
    }, Math.max(100, intervalMs));
    this.pollTimer.unref();
  }

  stopPolling(): void {
    if (this.pollTimer) {
      clearInterval(this.pollTimer);
      this.pollTimer = null;
    }
  }

  stop(): void {
    this.stopped = true;
    this.stopPolling();
    if (this.unsubscribeObserver) {
      this.unsubscribeObserver();
      this.unsubscribeObserver = null;
    }
  }

  async syncNow(force = false): Promise<DynamicToolSyncResult> {
    if (this.inFlightSync) {
      return this.inFlightSync;
    }
    this.inFlightSync = this.performSync(force).finally(() => {
      this.inFlightSync = null;
    });
    return this.inFlightSync;
  }

  private resolveSafeToolName(entry: DynamicBridgeCommandEntry, usedInPass: Set<string>): string {
    const raw =
      typeof entry.mcpToolName === "string" && entry.mcpToolName.trim().length > 0
        ? entry.mcpToolName.trim()
        : methodToMcpToolName(entry.method);
    const sanitized = raw.replace(/[^a-zA-Z0-9_-]/g, "_") || "editor_command";
    let candidate = this.reservedNames.has(sanitized) ? `cmd_${sanitized}` : sanitized;
    let suffix = 2;
    while (usedInPass.has(candidate) || this.reservedNames.has(candidate)) {
      candidate = `cmd_${sanitized}_${suffix++}`;
    }
    usedInPass.add(candidate);
    return candidate;
  }

  private buildToolDescription(entry: DynamicBridgeCommandEntry): string {
    const base =
      typeof entry.summary === "string" && entry.summary.trim().length > 0
        ? entry.summary.trim()
        : `Invoke live Editor command '${entry.method}'.`;
    const tags: string[] = [`RPC: ${entry.method}`];
    if (entry.ownerPluginId) tags.push(`plugin: ${entry.ownerPluginId}`);
    if (entry.targetPanelId) tags.push(`panel: ${entry.targetPanelId}`);
    if (entry.supportsUndo) tags.push("undoable");
    return `${base} [${tags.join(", ")}]`;
  }

  private registerSingleDynamicTool(toolName: string, entry: DynamicBridgeCommandEntry, fingerprint: string): void {
    const inputSchema = jsonSchemaToMcpInputSchema(entry.inputSchema);
    const description = this.buildToolDescription(entry);
    const method = entry.method;
    const readOnly = Boolean(entry.readOnly);

    const handle = this.server.registerTool(
      toolName,
      {
        description,
        inputSchema,
        annotations: {
          readOnlyHint: readOnly,
          destructiveHint: false,
          openWorldHint: false,
        },
      },
      async (args: Record<string, unknown>) => {
        const payload = await this.router.invokeEditorCommand({
          method,
          params: isPlainRecord(args) ? args : {},
        });
        return formatMcpToolPayload(payload);
      }
    );

    this.registered.set(toolName, { method, fingerprint, handle });
  }

  private clearAllRegistered(): string[] {
    const removed: string[] = [];
    for (const [name, item] of this.registered.entries()) {
      item.handle.remove();
      removed.push(name);
    }
    this.registered.clear();
    return removed.sort();
  }

  private async performSync(force: boolean): Promise<DynamicToolSyncResult> {
    if (this.stopped) {
      return {
        connected: false,
        revision: this.lastRevision,
        changed: false,
        registeredCount: this.registered.size,
        added: [],
        updated: [],
        removed: [],
      };
    }

    const bridge = this.router.getBridgeClient();
    const liveInfo = await bridge.checkLive();
    if (!liveInfo) {
      const removed = this.removeOnOffline && this.registered.size > 0 ? this.clearAllRegistered() : [];
      this.lastRevision = 0;
      this.lastSessionKey = "";
      return {
        connected: false,
        revision: 0,
        changed: removed.length > 0,
        registeredCount: this.registered.size,
        added: [],
        updated: [],
        removed,
      };
    }

    const sessionKey = `${liveInfo.pid}:${liveInfo.port}`;
    if (
      !force &&
      sessionKey === this.lastSessionKey &&
      typeof liveInfo.commandsRevision === "number" &&
      liveInfo.commandsRevision > 0 &&
      liveInfo.commandsRevision === this.lastRevision
    ) {
      return {
        connected: true,
        revision: this.lastRevision,
        changed: false,
        registeredCount: this.registered.size,
        added: [],
        updated: [],
        removed: [],
      };
    }

    let listResponse: Record<string, unknown>;
    try {
      listResponse = await bridge.callRpc<Record<string, unknown>>("bridge.list_commands", {
        includeDisabled: false,
      });
    } catch {
      return {
        connected: false,
        revision: this.lastRevision,
        changed: false,
        registeredCount: this.registered.size,
        added: [],
        updated: [],
        removed: [],
      };
    }

    const revision =
      typeof listResponse.commandsRevision === "number"
        ? listResponse.commandsRevision
        : liveInfo.commandsRevision ?? this.lastRevision;

    const rawCommands = Array.isArray(listResponse.commands) ? listResponse.commands : [];
    const desired = new Map<string, { entry: DynamicBridgeCommandEntry; fingerprint: string }>();
    const usedNames = new Set<string>();

    for (const raw of rawCommands) {
      if (!isPlainRecord(raw) || typeof raw.method !== "string" || raw.method.trim().length === 0) {
        continue;
      }
      if (raw.enabled === false) {
        continue;
      }
      const entry: DynamicBridgeCommandEntry = {
        method: raw.method.trim(),
        mcpToolName: typeof raw.mcpToolName === "string" ? raw.mcpToolName : undefined,
        summary: typeof raw.summary === "string" ? raw.summary : undefined,
        inputSchema: raw.inputSchema,
        ownerPluginId: typeof raw.ownerPluginId === "string" ? raw.ownerPluginId : undefined,
        targetPanelId: typeof raw.targetPanelId === "string" ? raw.targetPanelId : undefined,
        panelOpen: typeof raw.panelOpen === "boolean" ? raw.panelOpen : undefined,
        origin: typeof raw.origin === "string" ? raw.origin : undefined,
        readOnly: Boolean(raw.readOnly),
        supportsUndo: Boolean(raw.supportsUndo),
        enabled: true,
      };
      // adaptive 모드에서는 패널 종속 명령 중 현재 닫혀 있는 패널의 명령은 1급 도구로 펼치지 않는다.
      // (필요 시 list_editor_commands / invoke_editor_command로 언제든 조회·호출 가능)
      if (
        this.exposureMode === "adaptive" &&
        entry.targetPanelId &&
        entry.targetPanelId.trim().length > 0 &&
        entry.panelOpen === false
      ) {
        continue;
      }
      const toolName = this.resolveSafeToolName(entry, usedNames);
      const fingerprint = JSON.stringify({
        method: entry.method,
        summary: entry.summary ?? "",
        inputSchema: entry.inputSchema ?? null,
        ownerPluginId: entry.ownerPluginId ?? "",
        targetPanelId: entry.targetPanelId ?? "",
        readOnly: entry.readOnly ?? false,
        supportsUndo: entry.supportsUndo ?? false,
      });
      desired.set(toolName, { entry, fingerprint });
    }

    const added: string[] = [];
    const updated: string[] = [];
    const removed: string[] = [];

    for (const [existingName, existingItem] of Array.from(this.registered.entries())) {
      if (!desired.has(existingName)) {
        existingItem.handle.remove();
        this.registered.delete(existingName);
        removed.push(existingName);
      }
    }

    for (const [toolName, next] of desired.entries()) {
      const current = this.registered.get(toolName);
      if (!current) {
        this.registerSingleDynamicTool(toolName, next.entry, next.fingerprint);
        added.push(toolName);
      } else if (current.fingerprint !== next.fingerprint) {
        current.handle.remove();
        this.registered.delete(toolName);
        this.registerSingleDynamicTool(toolName, next.entry, next.fingerprint);
        updated.push(toolName);
      }
    }

    this.lastRevision = revision;
    this.lastSessionKey = sessionKey;

    const changed = added.length > 0 || updated.length > 0 || removed.length > 0;
    return {
      connected: true,
      revision,
      changed,
      registeredCount: this.registered.size,
      added: added.sort(),
      updated: updated.sort(),
      removed: removed.sort(),
    };
  }
}
