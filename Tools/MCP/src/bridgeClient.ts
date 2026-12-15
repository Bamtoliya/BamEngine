import fs from "node:fs/promises";
import path from "node:path";

export interface BridgeDiscoveryInfo {
  protocolVersion?: number;
  pid: number;
  port: number;
  token: string;
  projectRoot?: string;
  startedAt?: string;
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
}

export class EditorBridgeClient implements IBridgeClient {
  private readonly projectRoot: string;
  private readonly defaultTimeoutMs: number;
  private nextRequestId = 1;

  constructor(projectRoot: string, defaultTimeoutMs = 20000) {
    this.projectRoot = projectRoot;
    this.defaultTimeoutMs = defaultTimeoutMs;
  }

  getDiscoveryPath(): string {
    return path.join(this.projectRoot, ".bam", "editor-bridge.json");
  }

  async readDiscoveryFile(): Promise<BridgeDiscoveryInfo | null> {
    try {
      const raw = await fs.readFile(this.getDiscoveryPath(), "utf8");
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
        projectRoot: parsed.projectRoot,
        startedAt: parsed.startedAt,
      };
    } catch {
      return null;
    }
  }

  // 계약 6.2: 응답이 없으면 stale 파일로 간주하고 null 반환(임의로 파일을 삭제하지 않음).
  async checkLive(): Promise<BridgeDiscoveryInfo | null> {
    const info = await this.readDiscoveryFile();
    if (!info) return null;

    try {
      await this.sendRawRpc(info, "bridge.ping", {}, 1500);
      return info;
    } catch {
      return null;
    }
  }

  async callRpc<T = Record<string, unknown>>(
    method: string,
    params: Record<string, unknown> = {},
    timeoutMs = this.defaultTimeoutMs
  ): Promise<T> {
    const info = await this.readDiscoveryFile();
    if (!info) {
      throw new BridgeRpcError(-32000, "BRIDGE_OFFLINE", "Editor bridge discovery file not found.");
    }
    return this.sendRawRpc<T>(info, method, params, timeoutMs);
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
