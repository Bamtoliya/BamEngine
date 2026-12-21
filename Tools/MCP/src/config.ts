import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

export type McpTransportMode = "stdio" | "http";

export interface McpRuntimeConfig {
  projectRoot: string;
  engineRoot: string;
  bamToolPath: string | null;
  clientPath: string | null;
  bridgeTimeoutMs: number;
  cliTimeoutMs: number;
  transport?: McpTransportMode;
  httpHost?: string;
  httpPort?: number;
  httpPath?: string;
  httpAuthToken?: string;
  allowUnauthenticatedRemote?: boolean;
  httpSessionTtlMs?: number;
  httpMaxSessions?: number;
  httpOAuthEnabled?: boolean;
  httpOAuthPassword?: string;
  httpPublicUrl?: string;
  httpOAuthClientId?: string;
  httpOAuthClientSecret?: string;
  httpOAuthAccessTtlMs?: number;
  httpOAuthRefreshTtlMs?: number;
}

function firstExistingPath(candidates: string[]): string | null {
  for (const candidate of candidates) {
    if (candidate && fs.existsSync(candidate)) {
      return path.resolve(candidate);
    }
  }
  return null;
}

function defaultEngineRoot(): string {
  // dist/src/config.js -> Tools/MCP -> Tools -> <EngineRoot>
  const currentFile = fileURLToPath(import.meta.url);
  const currentDir = path.dirname(currentFile);
  const candidates = [
    path.resolve(currentDir, "../../.."),
    path.resolve(currentDir, "../../../.."),
    process.cwd(),
  ];
  for (const dir of candidates) {
    if (fs.existsSync(path.join(dir, "Engine")) && fs.existsSync(path.join(dir, "CMakeLists.txt"))) {
      return dir;
    }
  }
  return process.cwd();
}

function findBinary(name: string, explicitPath: string | undefined, engineRoot: string, projectRoot: string): string | null {
  const exeName = process.platform === "win32" ? `${name}.exe` : name;
  const candidates: string[] = [];
  if (explicitPath) candidates.push(explicitPath);

  const buildConfigs = [
    "out/build/x64-ninja-debug/bin",
    "out/build/x64-ninja-release/bin",
    "out/build/x64-debug/bin",
    "out/build/x64-release/bin",
    "build/bin/Debug",
    "build/bin/Release",
    "bin",
  ];

  for (const rel of buildConfigs) {
    candidates.push(path.join(engineRoot, rel, exeName));
    if (projectRoot !== engineRoot) {
      candidates.push(path.join(projectRoot, rel, exeName));
    }
  }

  return firstExistingPath(candidates);
}

function isLoopbackHost(host: string): boolean {
  const normalized = host.trim().toLowerCase();
  return normalized === "127.0.0.1" || normalized === "localhost" || normalized === "::1" || normalized === "[::1]";
}

function normalizeHttpPath(rawPath: string): string {
  const trimmed = rawPath.trim();
  if (!trimmed || trimmed === "/") return "/mcp";
  const withLeadingSlash = trimmed.startsWith("/") ? trimmed : `/${trimmed}`;
  return withLeadingSlash.endsWith("/") ? withLeadingSlash.slice(0, -1) : withLeadingSlash;
}

export function loadConfig(argv: string[] = process.argv.slice(2), env: NodeJS.ProcessEnv = process.env): McpRuntimeConfig {
  const argMap = new Map<string, string>();
  const flagSet = new Set<string>();
  for (let i = 0; i < argv.length; ++i) {
    const token = argv[i];
    if (token.startsWith("--")) {
      const key = token.slice(2);
      if (i + 1 < argv.length && !argv[i + 1].startsWith("--")) {
        argMap.set(key, argv[i + 1]);
        ++i;
      } else {
        flagSet.add(key);
      }
    }
  }

  const engineRoot = path.resolve(argMap.get("engine-root") ?? env.BAM_ENGINE_ROOT ?? defaultEngineRoot());
  const projectRoot = path.resolve(argMap.get("project") ?? env.BAM_PROJECT_ROOT ?? engineRoot);

  const bamToolPath = findBinary("BamTool", argMap.get("bamtool") ?? env.BAM_TOOL_PATH, engineRoot, projectRoot);
  const clientPath = findBinary("Client", argMap.get("client") ?? env.BAM_CLIENT_PATH, engineRoot, projectRoot);

  const rawTransport = (argMap.get("transport") ?? env.BAM_MCP_TRANSPORT ?? "stdio").trim().toLowerCase();
  if (rawTransport !== "stdio" && rawTransport !== "http") {
    throw new Error(`Unsupported MCP transport "${rawTransport}". Expected "stdio" or "http".`);
  }

  const httpHost = (argMap.get("host") ?? env.BAM_MCP_HOST ?? "127.0.0.1").trim();
  const rawPort = argMap.get("port") ?? env.BAM_MCP_PORT;
  const httpPort = rawPort !== undefined ? Number(rawPort) : 3333;
  if (!Number.isInteger(httpPort) || httpPort < 0 || httpPort > 65535) {
    throw new Error(`Invalid HTTP port "${rawPort}". Expected integer 0..65535.`);
  }

  const httpPath = normalizeHttpPath(argMap.get("http-path") ?? env.BAM_MCP_PATH ?? "/mcp");
  const rawToken = argMap.get("auth-token") ?? env.BAM_MCP_AUTH_TOKEN;
  const httpAuthToken = rawToken && rawToken.trim().length > 0 ? rawToken.trim() : undefined;
  const rawOAuthPassword = argMap.get("oauth-password") ?? env.BAM_MCP_OAUTH_PASSWORD;
  const httpOAuthPassword = rawOAuthPassword && rawOAuthPassword.length > 0 ? rawOAuthPassword : undefined;
  const httpOAuthEnabled =
    flagSet.has("oauth") ||
    env.BAM_MCP_OAUTH === "1" ||
    env.BAM_MCP_OAUTH === "true" ||
    httpOAuthPassword !== undefined;
  const rawPublicUrl = argMap.get("public-url") ?? env.BAM_MCP_PUBLIC_URL;
  const httpPublicUrl = rawPublicUrl && rawPublicUrl.trim().length > 0 ? rawPublicUrl.trim() : undefined;
  const rawClientId = argMap.get("oauth-client-id") ?? env.BAM_MCP_OAUTH_CLIENT_ID;
  const httpOAuthClientId = rawClientId && rawClientId.trim().length > 0 ? rawClientId.trim() : undefined;
  const rawClientSecret = argMap.get("oauth-client-secret") ?? env.BAM_MCP_OAUTH_CLIENT_SECRET;
  const httpOAuthClientSecret =
    rawClientSecret && rawClientSecret.length > 0 ? rawClientSecret : undefined;

  if (rawTransport === "http" && httpOAuthEnabled && !httpOAuthPassword) {
    throw new Error(
      `OAuth mode requires an owner password. Set --oauth-password or BAM_MCP_OAUTH_PASSWORD.`
    );
  }

  const allowUnauthenticatedRemote =
    flagSet.has("allow-unauthenticated-remote") ||
    env.BAM_MCP_ALLOW_UNAUTHENTICATED_REMOTE === "1" ||
    env.BAM_MCP_ALLOW_UNAUTHENTICATED_REMOTE === "true";

  const hasAuth = Boolean(httpAuthToken || httpOAuthEnabled);
  if (rawTransport === "http" && !isLoopbackHost(httpHost) && !hasAuth && !allowUnauthenticatedRemote) {
    throw new Error(
      `Refusing to bind HTTP MCP server to non-loopback host "${httpHost}" without authentication. ` +
        `Set --auth-token / BAM_MCP_AUTH_TOKEN, --oauth-password / BAM_MCP_OAUTH_PASSWORD, bind to 127.0.0.1, or pass --allow-unauthenticated-remote.`
    );
  }

  return {
    projectRoot,
    engineRoot,
    bamToolPath,
    clientPath,
    bridgeTimeoutMs: Number(env.BAM_BRIDGE_TIMEOUT_MS ?? 20000),
    cliTimeoutMs: Number(env.BAM_CLI_TIMEOUT_MS ?? 60000),
    transport: rawTransport,
    httpHost,
    httpPort,
    httpPath,
    httpAuthToken,
    allowUnauthenticatedRemote,
    httpSessionTtlMs: Number(env.BAM_MCP_SESSION_TTL_MS ?? 30 * 60 * 1000),
    httpMaxSessions: Number(env.BAM_MCP_MAX_SESSIONS ?? 32),
    httpOAuthEnabled,
    httpOAuthPassword,
    httpPublicUrl,
    httpOAuthClientId,
    httpOAuthClientSecret,
    httpOAuthAccessTtlMs: env.BAM_MCP_OAUTH_ACCESS_TTL_MS ? Number(env.BAM_MCP_OAUTH_ACCESS_TTL_MS) : undefined,
    httpOAuthRefreshTtlMs: env.BAM_MCP_OAUTH_REFRESH_TTL_MS ? Number(env.BAM_MCP_OAUTH_REFRESH_TTL_MS) : undefined,
  };
}
