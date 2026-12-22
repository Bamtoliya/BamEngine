import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";

export interface BridgeDiscoveryInfo {
  protocolVersion?: number;
  pid: number;
  port: number;
  token: string;
  projectRoot?: string;
  startedAt?: string;
  startedAtUtc?: string;
  discoveryFile?: string;
  commandsRevision?: number;
}

export interface BridgeDiscoveryOptions {
  autoDiscover?: boolean;
  registryDir?: string;
  projectSearchDirs?: string[];
  onProjectRootChanged?: (newProjectRoot: string, previousProjectRoot: string) => void;
}

export class BridgeRpcError extends Error {
  readonly rpcCode: number;
  readonly appCode: string;
  readonly data?: Record<string, unknown>;

  constructor(rpcCode: number, appCode: string, message: string, data?: Record<string, unknown>) {
    super(message);
    this.name = "BridgeRpcError";
    this.rpcCode = rpcCode;
    this.appCode = appCode;
    this.data = data;
  }
}

export interface IBridgeClient {
  checkLive(): Promise<BridgeDiscoveryInfo | null>;
  callRpc<T = Record<string, unknown>>(method: string, params?: Record<string, unknown>, timeoutMs?: number): Promise<T>;
  getProjectRoot?(): string;
  setProjectRoot?(projectRoot: string, lockSelection?: boolean): void;
  unlockProjectSelection?(): void;
  isProjectLocked?(): boolean;
  discoverLiveBridges?(): Promise<BridgeDiscoveryInfo[]>;
}

function defaultGlobalRegistryDirs(): string[] {
  const dirs: string[] = [];
  if (process.env.LOCALAPPDATA) {
    dirs.push(path.join(process.env.LOCALAPPDATA, "BamEngine", "bridges"));
  }
  const home = os.homedir();
  if (home) {
    dirs.push(path.join(home, ".bam", "bridges"));
  }
  return Array.from(new Set(dirs.map((d) => path.resolve(d))));
}

function normalizePathKey(p: string): string {
  const resolved = path.resolve(p);
  return process.platform === "win32" ? resolved.toLowerCase() : resolved;
}

function getStartedTimestamp(info: BridgeDiscoveryInfo): number {
  const raw = info.startedAtUtc ?? info.startedAt;
  if (!raw) return 0;
  const parsed = Date.parse(raw);
  return Number.isFinite(parsed) ? parsed : 0;
}

export class EditorBridgeClient implements IBridgeClient {
  private projectRoot: string;
  private readonly defaultTimeoutMs: number;
  private readonly autoDiscover: boolean;
  private readonly registryDirs: string[];
  private readonly projectSearchDirs: string[];
  private readonly onProjectRootChanged?: (newProjectRoot: string, previousProjectRoot: string) => void;
  private projectLocked = false;
  private nextRequestId = 1;

  constructor(projectRoot: string, defaultTimeoutMs = 20000, options: BridgeDiscoveryOptions = {}) {
    this.projectRoot = path.resolve(projectRoot);
    this.defaultTimeoutMs = defaultTimeoutMs;
    this.autoDiscover = options.autoDiscover ?? false;
    this.registryDirs = options.registryDir
      ? [path.resolve(options.registryDir)]
      : defaultGlobalRegistryDirs();
    this.projectSearchDirs = (options.projectSearchDirs ?? []).map((d) => path.resolve(d));
    this.onProjectRootChanged = options.onProjectRootChanged;
  }

  getProjectRoot(): string {
    return this.projectRoot;
  }

  setProjectRoot(projectRoot: string, lockSelection = true): void {
    const resolved = path.resolve(projectRoot);
    const prev = this.projectRoot;
    this.projectRoot = resolved;
    this.projectLocked = lockSelection;
    if (normalizePathKey(prev) !== normalizePathKey(resolved)) {
      this.onProjectRootChanged?.(resolved, prev);
    }
  }

  unlockProjectSelection(): void {
    this.projectLocked = false;
  }

  isProjectLocked(): boolean {
    return this.projectLocked;
  }

  getDiscoveryPath(root: string = this.projectRoot): string {
    return path.join(root, ".bam", "editor-bridge.json");
  }

  private async readDiscoveryAt(filePath: string): Promise<BridgeDiscoveryInfo | null> {
    try {
      const raw = await fs.readFile(filePath, "utf8");
      const parsed = JSON.parse(raw) as Partial<BridgeDiscoveryInfo>;
      if (typeof parsed.port !== "number" || parsed.port <= 0 || parsed.port > 65535) {
        return null;
      }
      if (typeof parsed.token !== "string" || parsed.token.length === 0) {
        return null;
      }
      return {
        protocolVersion: parsed.protocolVersion,
        pid: typeof parsed.pid === "number" ? parsed.pid : 0,
        port: parsed.port,
        token: parsed.token,
        projectRoot: typeof parsed.projectRoot === "string" && parsed.projectRoot.length > 0
          ? path.resolve(parsed.projectRoot)
          : undefined,
        startedAt: parsed.startedAt,
        startedAtUtc: parsed.startedAtUtc,
        discoveryFile: filePath,
      };
    } catch {
      return null;
    }
  }

  async readDiscoveryFile(): Promise<BridgeDiscoveryInfo | null> {
    return this.readDiscoveryAt(this.getDiscoveryPath());
  }

  private async collectCandidateDiscoveryFiles(): Promise<string[]> {
    const files: string[] = [];
    const seen = new Set<string>();
    const pushUnique = (filePath: string) => {
      const key = normalizePathKey(filePath);
      if (!seen.has(key)) {
        seen.add(key);
        files.push(filePath);
      }
    };

    pushUnique(this.getDiscoveryPath(this.projectRoot));

    for (const regDir of this.registryDirs) {
      try {
        const entries = await fs.readdir(regDir, { withFileTypes: true });
        for (const entry of entries) {
          if (entry.isFile() && entry.name.toLowerCase().endsWith(".json")) {
            pushUnique(path.join(regDir, entry.name));
          }
        }
      } catch {
        // Ignore missing or unreadable registry directories.
      }
    }

    for (const searchDir of this.projectSearchDirs) {
      pushUnique(path.join(searchDir, ".bam", "editor-bridge.json"));
      try {
        const entries = await fs.readdir(searchDir, { withFileTypes: true });
        for (const entry of entries) {
          if (entry.isDirectory() && !entry.name.startsWith(".")) {
            pushUnique(path.join(searchDir, entry.name, ".bam", "editor-bridge.json"));
          }
        }
      } catch {
        // Ignore missing search directories.
      }
    }

    return files;
  }

  private async pingDiscovery(info: BridgeDiscoveryInfo): Promise<BridgeDiscoveryInfo | null> {
    try {
      const pong = await this.sendRawRpc<Record<string, unknown>>(info, "bridge.ping", {}, 1500);
      const liveRoot = typeof pong.projectRoot === "string" && pong.projectRoot.length > 0
        ? path.resolve(pong.projectRoot)
        : info.projectRoot;
      const commandsRevision = typeof pong.commandsRevision === "number"
        ? pong.commandsRevision
        : info.commandsRevision;
      return {
        ...info,
        projectRoot: liveRoot,
        commandsRevision,
      };
    } catch {
      return null;
    }
  }

  async discoverLiveBridges(): Promise<BridgeDiscoveryInfo[]> {
    const files = await this.collectCandidateDiscoveryFiles();
    const candidates: BridgeDiscoveryInfo[] = [];
    const seenPortToken = new Set<string>();

    for (const file of files) {
      const parsed = await this.readDiscoveryAt(file);
      if (!parsed) continue;
      const dedupKey = `${parsed.port}:${parsed.token}`;
      if (seenPortToken.has(dedupKey)) continue;
      seenPortToken.add(dedupKey);
      candidates.push(parsed);
    }

    const pinged = await Promise.all(candidates.map((c) => this.pingDiscovery(c)));
    const live = pinged.filter((item): item is BridgeDiscoveryInfo => item !== null);
    live.sort((a, b) => getStartedTimestamp(b) - getStartedTimestamp(a));
    return live;
  }

  // 계약 6.2: 응답이 없으면 stale 파일로 간주하고 null 반환(임의로 파일을 삭제하지 않음).
  async checkLive(): Promise<BridgeDiscoveryInfo | null> {
    const current = await this.readDiscoveryFile();
    if (current) {
      const liveCurrent = await this.pingDiscovery(current);
      if (liveCurrent) {
        return liveCurrent;
      }
    }

    if (!this.autoDiscover || this.projectLocked) {
      return null;
    }

    const discovered = await this.discoverLiveBridges();
    if (discovered.length === 0) {
      return null;
    }

    const chosen = discovered[0];
    if (chosen.projectRoot && normalizePathKey(chosen.projectRoot) !== normalizePathKey(this.projectRoot)) {
      const prev = this.projectRoot;
      this.projectRoot = chosen.projectRoot;
      this.onProjectRootChanged?.(chosen.projectRoot, prev);
    }
    return chosen;
  }

  async callRpc<T = Record<string, unknown>>(
    method: string,
    params: Record<string, unknown> = {},
    timeoutMs = this.defaultTimeoutMs
  ): Promise<T> {
    let info = await this.readDiscoveryFile();
    if (!info && this.autoDiscover && !this.projectLocked) {
      info = await this.checkLive();
    }
    if (!info) {
      throw new BridgeRpcError(-32000, "BRIDGE_OFFLINE", "Editor bridge discovery file not found.");
    }
    try {
      return await this.sendRawRpc<T>(info, method, params, timeoutMs);
    } catch (err) {
      if (this.autoDiscover && !this.projectLocked && !(err instanceof BridgeRpcError)) {
        const rediscovered = await this.checkLive();
        if (rediscovered && (rediscovered.port !== info.port || rediscovered.token !== info.token)) {
          return this.sendRawRpc<T>(rediscovered, method, params, timeoutMs);
        }
      }
      throw err;
    }
  }

  private async sendRawRpc<T>(
    info: BridgeDiscoveryInfo,
    method: string,
    params: Record<string, unknown>,
    timeoutMs: number
  ): Promise<T> {
    const id = this.nextRequestId++;
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), timeoutMs);

    try {
      const response = await fetch(`http://127.0.0.1:${info.port}/rpc`, {
        method: "POST",
        headers: {
          "Content-Type": "application/json",
          Authorization: `Bearer ${info.token}`,
        },
        body: JSON.stringify({
          jsonrpc: "2.0",
          id,
          method,
          params,
        }),
        signal: controller.signal,
      });

      const bodyText = await response.text();
      let payload: Record<string, unknown>;
      try {
        payload = JSON.parse(bodyText) as Record<string, unknown>;
      } catch {
        throw new BridgeRpcError(-32700, "INVALID_BRIDGE_RESPONSE",
          `Bridge returned non-JSON HTTP ${response.status}: ${bodyText.slice(0, 200)}`);
      }

      if (payload.error && typeof payload.error === "object") {
        const err = payload.error as {
          code?: number;
          message?: string;
          data?: Record<string, unknown>;
        };
        const appCode = typeof err.data?.code === "string" ? err.data.code : "BRIDGE_RPC_ERROR";
        throw new BridgeRpcError(
          typeof err.code === "number" ? err.code : -32000,
          appCode,
          typeof err.message === "string" ? err.message : "Bridge RPC call failed.",
          err.data
        );
      }

      if (!response.ok) {
        throw new BridgeRpcError(-32000, `HTTP_${response.status}`, `Bridge HTTP error ${response.status}`);
      }

      return (payload.result ?? {}) as T;
    } finally {
      clearTimeout(timer);
    }
  }
}
