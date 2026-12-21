import crypto from "node:crypto";
import http, { IncomingMessage, ServerResponse } from "node:http";
import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { StreamableHTTPServerTransport } from "@modelcontextprotocol/sdk/server/streamableHttp.js";
import { McpRuntimeConfig } from "./config.js";
import { SingleUserOAuthProvider } from "./oauth.js";

interface SessionEntry {
  server: McpServer;
  transport: StreamableHTTPServerTransport;
  lastActiveAt: number;
}

export interface HttpMcpServerHandle {
  host: string;
  port: number;
  path: string;
  activeSessionCount: () => number;
  close: () => Promise<void>;
}

function writeJsonRpcError(res: ServerResponse, statusCode: number, code: number, message: string): void {
  if (res.headersSent) return;
  const body = JSON.stringify({ jsonrpc: "2.0", error: { code, message }, id: null });
  res.writeHead(statusCode, { "Content-Type": "application/json", "Content-Length": Buffer.byteLength(body) });
  res.end(body);
}

function verifyBearerToken(authHeader: string | undefined, expectedToken: string): boolean {
  if (!authHeader || !authHeader.startsWith("Bearer ")) return false;
  const provided = authHeader.slice("Bearer ".length).trim();
  const providedHash = crypto.createHash("sha256").update(provided, "utf8").digest();
  const expectedHash = crypto.createHash("sha256").update(expectedToken, "utf8").digest();
  return crypto.timingSafeEqual(providedHash, expectedHash);
}

export async function startStreamableHttpServer(
  config: McpRuntimeConfig,
  createServer: () => McpServer
): Promise<HttpMcpServerHandle> {
  const host = config.httpHost ?? "127.0.0.1";
  const requestedPort = config.httpPort ?? 3333;
  const endpointPath = config.httpPath ?? "/mcp";
  const authToken = config.httpAuthToken;
  const googleOAuth =
    config.httpGoogleOAuthClientId &&
    config.httpGoogleOAuthClientSecret &&
    config.httpGoogleOAuthAllowedEmails &&
    config.httpGoogleOAuthAllowedEmails.length > 0
      ? {
          clientId: config.httpGoogleOAuthClientId,
          clientSecret: config.httpGoogleOAuthClientSecret,
          allowedEmails: config.httpGoogleOAuthAllowedEmails,
        }
      : undefined;
  const oauthProvider =
    config.httpOAuthEnabled && (config.httpOAuthPassword || googleOAuth)
      ? new SingleUserOAuthProvider({
          mcpPath: endpointPath,
          password: config.httpOAuthPassword,
          google: googleOAuth,
          publicUrl: config.httpPublicUrl,
          staticClientId: config.httpOAuthClientId,
          staticClientSecret: config.httpOAuthClientSecret,
          clientsFilePath: config.httpOAuthClientsFile,
          accessTokenTtlMs: config.httpOAuthAccessTtlMs,
          refreshTokenTtlMs: config.httpOAuthRefreshTtlMs,
        })
      : null;
  const requiresAuth = Boolean(authToken || oauthProvider);
  const sessionTtlMs = Math.max(50, config.httpSessionTtlMs ?? 30 * 60 * 1000);
  const maxSessions = Math.max(1, config.httpMaxSessions ?? 32);

  const sessions = new Map<string, SessionEntry>();

  async function evictExpiredSessions(now: number = Date.now()): Promise<void> {
    oauthProvider?.pruneExpired(now);
    const expired: SessionEntry[] = [];
    for (const [id, entry] of sessions) {
      if (now - entry.lastActiveAt > sessionTtlMs) {
        sessions.delete(id);
        expired.push(entry);
      }
    }
    await Promise.allSettled(expired.map((entry) => entry.server.close()));
  }

  const reaperIntervalMs = Math.max(25, Math.min(60_000, Math.floor(sessionTtlMs / 2)));
  const reaperTimer = setInterval(() => {
    void evictExpiredSessions();
  }, reaperIntervalMs);
  reaperTimer.unref();

  async function handleMcpRequest(req: IncomingMessage, res: ServerResponse): Promise<void> {
    const reqUrl = new URL(req.url ?? "/", `http://${req.headers.host ?? "localhost"}`);

    if (oauthProvider) {
      const handled = await oauthProvider.handleRequest(req, res, reqUrl.pathname);
      if (handled) return;
    }

    const authKind = req.headers.authorization?.startsWith("Bearer ")
      ? "bearer"
      : req.headers.authorization
        ? "other"
        : "none";
    const hasSession = Boolean(req.headers["mcp-session-id"]);
    res.once("finish", () => {
      console.error(
        `[bamengine-mcp:http] ${req.method} ${reqUrl.pathname} -> ${res.statusCode} ` +
          `(auth=${authKind}, session=${hasSession ? "yes" : "no"})`
      );
    });

    if (requiresAuth) {
      const okStatic = authToken ? verifyBearerToken(req.headers.authorization, authToken) : false;
      const okOAuth = oauthProvider ? oauthProvider.verifyAccessToken(req.headers.authorization) : false;
      if (!okStatic && !okOAuth) {
        const wwwAuth = oauthProvider
          ? oauthProvider.getWwwAuthenticateHeader(req)
          : 'Bearer realm="bamengine-mcp"';
        res.setHeader("WWW-Authenticate", wwwAuth);
        writeJsonRpcError(res, 401, -32001, "Unauthorized: Missing or invalid Bearer token");
        return;
      }
    }

    if (reqUrl.pathname !== endpointPath) {
      writeJsonRpcError(res, 404, -32000, `Not Found: Use ${endpointPath}`);
      return;
    }

    const rawSessionHeader = req.headers["mcp-session-id"];
    if (Array.isArray(rawSessionHeader)) {
      writeJsonRpcError(res, 400, -32000, "Bad Request: Duplicate Mcp-Session-Id header");
      return;
    }

    await evictExpiredSessions();

    if (rawSessionHeader) {
      const entry = sessions.get(rawSessionHeader);
      if (!entry) {
        writeJsonRpcError(res, 404, -32001, "Session not found");
        return;
      }
      entry.lastActiveAt = Date.now();
      await entry.transport.handleRequest(req, res);
      return;
    }

    if (req.method !== "POST") {
      writeJsonRpcError(res, 400, -32000, "Bad Request: Mcp-Session-Id header is required");
      return;
    }

    if (sessions.size >= maxSessions) {
      writeJsonRpcError(res, 503, -32000, `Too many active MCP sessions (limit=${maxSessions})`);
      return;
    }

    const mcpServer = createServer();
    const transport = new StreamableHTTPServerTransport({
      sessionIdGenerator: () => crypto.randomUUID(),
      onsessioninitialized: (sessionId) => {
        sessions.set(sessionId, { server: mcpServer, transport, lastActiveAt: Date.now() });
      },
      onsessionclosed: (sessionId) => {
        sessions.delete(sessionId);
      },
    });

    try {
      await mcpServer.connect(transport);
      await transport.handleRequest(req, res);
    } finally {
      if (!transport.sessionId) {
        await mcpServer.close().catch(() => {});
      }
    }
  }

  const FETCH_RESTRICTED_PORTS = new Set([
    1719, 1720, 1723, 2049, 3659, 4045, 4190, 5060, 5061, 6000, 6566,
    6665, 6666, 6667, 6668, 6669, 6679, 6697, 10080,
  ]);

  const createNodeServer = () =>
    http.createServer((req, res) => {
      handleMcpRequest(req, res).catch((err) => {
        console.error("[bamengine-mcp] HTTP request error:", err);
        writeJsonRpcError(res, 500, -32603, "Internal server error");
      });
    });

  let httpServer = createNodeServer();
  let actualPort = requestedPort;
  for (let attempt = 0; attempt < 8; ++attempt) {
    await new Promise<void>((resolve, reject) => {
      httpServer.once("error", reject);
      httpServer.listen(requestedPort, host, () => {
        httpServer.off("error", reject);
        resolve();
      });
    });
    const address = httpServer.address();
    actualPort = typeof address === "object" && address ? address.port : requestedPort;
    if (requestedPort !== 0 || !FETCH_RESTRICTED_PORTS.has(actualPort)) break;
    await new Promise<void>((resolve) => httpServer.close(() => resolve()));
    httpServer = createNodeServer();
  }

  let closingPromise: Promise<void> | null = null;
  async function close(): Promise<void> {
    if (closingPromise) return closingPromise;
    closingPromise = (async () => {
      clearInterval(reaperTimer);
      const activeEntries = Array.from(sessions.values());
      sessions.clear();
      await Promise.allSettled(activeEntries.map((entry) => entry.server.close()));
      await new Promise<void>((resolve) => {
        httpServer.close(() => resolve());
        httpServer.closeAllConnections?.();
      });
    })();
    return closingPromise;
  }

  return { host, port: actualPort, path: endpointPath, activeSessionCount: () => sessions.size, close };
}
