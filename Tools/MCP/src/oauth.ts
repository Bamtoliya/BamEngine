import crypto from "node:crypto";
import { IncomingMessage, ServerResponse } from "node:http";

export interface OAuthProviderConfig {
  mcpPath: string;
  password: string;
  publicUrl?: string;
  staticClientId?: string;
  staticClientSecret?: string;
  accessTokenTtlMs?: number;
  refreshTokenTtlMs?: number;
  codeTtlMs?: number;
}

interface RegisteredClient {
  clientId: string;
  clientSecret?: string;
  clientName: string;
  redirectUris: string[];
  tokenEndpointAuthMethod: "none" | "client_secret_post" | "client_secret_basic";
  isStatic: boolean;
}

interface AuthCodeEntry {
  code: string;
  clientId: string;
  redirectUri: string;
  codeChallenge: string;
  scope: string;
  expiresAt: number;
}

interface TokenEntry {
  token: string;
  clientId: string;
  scope: string;
  expiresAt: number;
}

const MAX_DYNAMIC_CLIENTS = 128;
const MAX_BODY_BYTES = 64 * 1024;
const DEFAULT_SCOPE = "mcp";

function timingSafeStringEqual(a: string, b: string): boolean {
  const hashA = crypto.createHash("sha256").update(a, "utf8").digest();
  const hashB = crypto.createHash("sha256").update(b, "utf8").digest();
  return crypto.timingSafeEqual(hashA, hashB);
}

function escapeHtml(value: string): string {
  return value
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&#39;");
}

function computePkceS256(verifier: string): string {
  return crypto.createHash("sha256").update(verifier, "ascii").digest("base64url");
}

function isAllowedRedirectUri(rawUri: string): boolean {
  try {
    const parsed = new URL(rawUri);
    if (parsed.protocol === "https:") return true;
    if (parsed.protocol === "http:") {
      const host = parsed.hostname.toLowerCase();
      return host === "localhost" || host === "127.0.0.1" || host === "::1" || host === "[::1]";
    }
    return false;
  } catch {
    return false;
  }
}

function writeJson(res: ServerResponse, statusCode: number, payload: unknown, extraHeaders: Record<string, string> = {}): void {
  if (res.headersSent) return;
  const body = JSON.stringify(payload);
  res.writeHead(statusCode, {
    "Content-Type": "application/json",
    "Content-Length": Buffer.byteLength(body),
    "Cache-Control": "no-store",
    "Pragma": "no-cache",
    ...extraHeaders,
  });
  res.end(body);
}

function writeHtml(res: ServerResponse, statusCode: number, html: string): void {
  if (res.headersSent) return;
  res.writeHead(statusCode, {
    "Content-Type": "text/html; charset=utf-8",
    "Content-Length": Buffer.byteLength(html),
    "Cache-Control": "no-store",
    "Content-Security-Policy": "default-src 'none'; style-src 'unsafe-inline'; form-action 'self' https: http://127.0.0.1:* http://localhost:*; frame-ancestors 'none'",
    "X-Frame-Options": "DENY",
  });
  res.end(html);
}

function readBodyText(req: IncomingMessage): Promise<string> {
  return new Promise((resolve, reject) => {
    const chunks: Buffer[] = [];
    let totalBytes = 0;
    req.on("data", (chunk: Buffer) => {
      totalBytes += chunk.length;
      if (totalBytes > MAX_BODY_BYTES) {
        reject(new Error("Request body too large"));
        req.destroy();
        return;
      }
      chunks.push(chunk);
    });
    req.on("end", () => resolve(Buffer.concat(chunks).toString("utf8")));
    req.on("error", reject);
  });
}

function setCorsHeaders(res: ServerResponse): void {
  res.setHeader("Access-Control-Allow-Origin", "*");
  res.setHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  res.setHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
}

function parseBasicAuth(authHeader: string | undefined): { clientId: string; clientSecret: string } | null {
  if (!authHeader || !authHeader.startsWith("Basic ")) return null;
  try {
    const decoded = Buffer.from(authHeader.slice("Basic ".length).trim(), "base64").toString("utf8");
    const sep = decoded.indexOf(":");
    if (sep < 0) return null;
    return {
      clientId: decodeURIComponent(decoded.slice(0, sep)),
      clientSecret: decodeURIComponent(decoded.slice(sep + 1)),
    };
  } catch {
    return null;
  }
}

export class SingleUserOAuthProvider {
  private readonly mcpPath: string;
  private readonly password: string;
  private readonly publicUrl?: string;
  private readonly accessTokenTtlMs: number;
  private readonly refreshTokenTtlMs: number;
  private readonly codeTtlMs: number;

  private readonly clients = new Map<string, RegisteredClient>();
  private readonly authCodes = new Map<string, AuthCodeEntry>();
  private readonly accessTokens = new Map<string, TokenEntry>();
  private readonly refreshTokens = new Map<string, TokenEntry>();

  constructor(config: OAuthProviderConfig) {
    this.mcpPath = config.mcpPath;
    this.password = config.password;
    this.publicUrl = config.publicUrl ? config.publicUrl.replace(/\/+$/, "") : undefined;
    this.accessTokenTtlMs = Math.max(1000, config.accessTokenTtlMs ?? 60 * 60 * 1000);
    this.refreshTokenTtlMs = Math.max(1000, config.refreshTokenTtlMs ?? 30 * 24 * 60 * 60 * 1000);
    this.codeTtlMs = Math.max(1000, config.codeTtlMs ?? 2 * 60 * 1000);

    if (config.staticClientId) {
      this.clients.set(config.staticClientId, {
        clientId: config.staticClientId,
        clientSecret: config.staticClientSecret,
        clientName: "Pre-registered Client",
        redirectUris: [],
        tokenEndpointAuthMethod: config.staticClientSecret ? "client_secret_post" : "none",
        isStatic: true,
      });
    }
  }

  resolveOrigin(req: IncomingMessage): string {
    if (this.publicUrl) return this.publicUrl;
    const forwardedProto = req.headers["x-forwarded-proto"];
    const protoRaw = Array.isArray(forwardedProto) ? forwardedProto[0] : forwardedProto;
    const proto = protoRaw ? protoRaw.split(",")[0].trim() : "http";

    const forwardedHost = req.headers["x-forwarded-host"];
    const hostRaw = Array.isArray(forwardedHost) ? forwardedHost[0] : forwardedHost;
    const host = (hostRaw ? hostRaw.split(",")[0].trim() : req.headers.host) ?? "127.0.0.1";
    return `${proto}://${host}`;
  }

  getWwwAuthenticateHeader(req: IncomingMessage): string {
    const origin = this.resolveOrigin(req);
    const metadataUrl = `${origin}/.well-known/oauth-protected-resource${this.mcpPath}`;
    return `Bearer realm="bamengine-mcp", resource_metadata="${metadataUrl}"`;
  }

  verifyAccessToken(authHeader: string | undefined): boolean {
    if (!authHeader || !authHeader.startsWith("Bearer ")) return false;
    const token = authHeader.slice("Bearer ".length).trim();
    if (!token) return false;
    const entry = this.accessTokens.get(token);
    if (!entry) return false;
    if (Date.now() > entry.expiresAt) {
      this.accessTokens.delete(token);
      return false;
    }
    return true;
  }

  pruneExpired(now: number = Date.now()): void {
    for (const [k, v] of this.authCodes) {
      if (now > v.expiresAt) this.authCodes.delete(k);
    }
    for (const [k, v] of this.accessTokens) {
      if (now > v.expiresAt) this.accessTokens.delete(k);
    }
    for (const [k, v] of this.refreshTokens) {
      if (now > v.expiresAt) this.refreshTokens.delete(k);
    }
  }

  async handleRequest(req: IncomingMessage, res: ServerResponse, pathname: string): Promise<boolean> {
    const protectedMetaPath = "/.well-known/oauth-protected-resource";
    const protectedMetaWithSuffix = `${protectedMetaPath}${this.mcpPath}`;
    const authMetaPath = "/.well-known/oauth-authorization-server";
    const oidcMetaPath = "/.well-known/openid-configuration";

    const isOAuthRoute =
      pathname === protectedMetaPath ||
      pathname === protectedMetaWithSuffix ||
      pathname === authMetaPath ||
      pathname === oidcMetaPath ||
      pathname === "/oauth/register" ||
      pathname === "/oauth/authorize" ||
      pathname === "/oauth/token" ||
      pathname === "/oauth/revoke";

    if (!isOAuthRoute) return false;

    if (req.method === "OPTIONS") {
      setCorsHeaders(res);
      res.writeHead(204);
      res.end();
      return true;
    }

    this.pruneExpired();
    const origin = this.resolveOrigin(req);
    console.error(`[bamengine-mcp:oauth] ${req.method} ${pathname} (origin=${origin})`);

    if (pathname === protectedMetaPath || pathname === protectedMetaWithSuffix) {
      if (req.method !== "GET") {
        writeJson(res, 405, { error: "method_not_allowed" });
        return true;
      }
      setCorsHeaders(res);
      writeJson(res, 200, {
        resource: `${origin}${this.mcpPath}`,
        authorization_servers: [origin],
        bearer_methods_supported: ["header"],
        scopes_supported: [DEFAULT_SCOPE],
      });
      return true;
    }

    if (pathname === authMetaPath || pathname === oidcMetaPath) {
      if (req.method !== "GET") {
        writeJson(res, 405, { error: "method_not_allowed" });
        return true;
      }
      setCorsHeaders(res);
      writeJson(res, 200, {
        issuer: origin,
        authorization_endpoint: `${origin}/oauth/authorize`,
        token_endpoint: `${origin}/oauth/token`,
        registration_endpoint: `${origin}/oauth/register`,
        revocation_endpoint: `${origin}/oauth/revoke`,
        response_types_supported: ["code"],
        grant_types_supported: ["authorization_code", "refresh_token"],
        code_challenge_methods_supported: ["S256"],
        token_endpoint_auth_methods_supported: ["none", "client_secret_post", "client_secret_basic"],
        authorization_response_iss_parameter_supported: true,
        scopes_supported: [DEFAULT_SCOPE],
      });
      return true;
    }

    if (pathname === "/oauth/register") {
      await this.handleRegister(req, res);
      return true;
    }
    if (pathname === "/oauth/authorize") {
      await this.handleAuthorize(req, res);
      return true;
    }
    if (pathname === "/oauth/token") {
      await this.handleToken(req, res);
      return true;
    }
    if (pathname === "/oauth/revoke") {
      await this.handleRevoke(req, res);
      return true;
    }

    return false;
  }

  private async handleRegister(req: IncomingMessage, res: ServerResponse): Promise<void> {
    setCorsHeaders(res);
    if (req.method !== "POST") {
      writeJson(res, 405, { error: "method_not_allowed" });
      return;
    }

    let body: Record<string, unknown>;
    try {
      const raw = await readBodyText(req);
      body = JSON.parse(raw) as Record<string, unknown>;
    } catch {
      writeJson(res, 400, { error: "invalid_client_metadata", error_description: "Invalid JSON body" });
      return;
    }

    const redirectUris = Array.isArray(body.redirect_uris)
      ? body.redirect_uris.filter((u): u is string => typeof u === "string" && isAllowedRedirectUri(u))
      : [];
    if (redirectUris.length === 0) {
      writeJson(res, 400, {
        error: "invalid_redirect_uri",
        error_description: "At least one valid https:// or loopback http:// redirect_uri is required",
      });
      return;
    }

    const requestedAuthMethod = body.token_endpoint_auth_method;
    const tokenEndpointAuthMethod: RegisteredClient["tokenEndpointAuthMethod"] =
      requestedAuthMethod === "client_secret_post" || requestedAuthMethod === "client_secret_basic"
        ? requestedAuthMethod
        : "none";

    const clientId = `bam_${crypto.randomBytes(16).toString("base64url")}`;
    const clientSecret =
      tokenEndpointAuthMethod === "none" ? undefined : crypto.randomBytes(24).toString("base64url");
    const clientName = typeof body.client_name === "string" && body.client_name.trim()
      ? body.client_name.trim().slice(0, 100)
      : "MCP Client";

    // Evict oldest dynamic client when capped
    if (this.clients.size >= MAX_DYNAMIC_CLIENTS) {
      for (const [id, client] of this.clients) {
        if (!client.isStatic) {
          this.clients.delete(id);
          break;
        }
      }
    }

    this.clients.set(clientId, {
      clientId,
      clientSecret,
      clientName,
      redirectUris,
      tokenEndpointAuthMethod,
      isStatic: false,
    });

    const response: Record<string, unknown> = {
      client_id: clientId,
      client_id_issued_at: Math.floor(Date.now() / 1000),
      client_name: clientName,
      redirect_uris: redirectUris,
      grant_types: ["authorization_code", "refresh_token"],
      response_types: ["code"],
      token_endpoint_auth_method: tokenEndpointAuthMethod,
    };
    if (clientSecret) {
      response.client_secret = clientSecret;
      response.client_secret_expires_at = 0;
    }
    writeJson(res, 201, response);
  }

  private isValidClientRedirect(client: RegisteredClient, redirectUri: string): boolean {
    if (!isAllowedRedirectUri(redirectUri)) return false;
    if (client.isStatic && client.redirectUris.length === 0) return true;
    return client.redirectUris.includes(redirectUri);
  }

  private renderAuthorizePage(params: {
    clientName: string;
    clientId: string;
    redirectUri: string;
    codeChallenge: string;
    codeChallengeMethod: string;
    state: string;
    scope: string;
    errorMessage?: string;
  }): string {
    let redirectHost = params.redirectUri;
    try {
      redirectHost = new URL(params.redirectUri).host;
    } catch {
      // keep raw
    }
    const errBlock = params.errorMessage
      ? `<p style="color:#c62828;font-weight:600;margin:0 0 12px">${escapeHtml(params.errorMessage)}</p>`
      : "";

    return `<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width,initial-scale=1" />
  <title>Authorize BamEngine MCP</title>
  <style>
    body { font-family: system-ui, -apple-system, sans-serif; background:#f5f6f8; color:#1c1e21; margin:0; padding:32px 16px; display:flex; justify-content:center; }
    .card { background:#fff; max-width:420px; width:100%; border-radius:12px; padding:24px; box-shadow:0 4px 18px rgba(0,0,0,0.08); }
    h1 { font-size:20px; margin:0 0 8px; }
    p { font-size:14px; line-height:1.5; margin:0 0 12px; color:#4a5058; }
    .meta { background:#f0f2f5; border-radius:8px; padding:10px 12px; font-size:13px; margin:0 0 16px; word-break:break-all; }
    label { display:block; font-size:13px; font-weight:600; margin-bottom:6px; }
    input[type=password] { width:100%; box-sizing:border-box; padding:10px 12px; border:1px solid #cbd2d9; border-radius:8px; font-size:14px; margin-bottom:16px; }
    .actions { display:flex; gap:10px; }
    button { flex:1; padding:10px 14px; border-radius:8px; border:0; font-size:14px; font-weight:600; cursor:pointer; }
    .approve { background:#1a73e8; color:#fff; }
    .deny { background:#e4e7eb; color:#1c1e21; }
  </style>
</head>
<body>
  <main class="card">
    <h1>Authorize BamEngine MCP</h1>
    <p><strong>${escapeHtml(params.clientName)}</strong> is requesting access to your local BamEngine MCP server.</p>
    <div class="meta">
      <div><strong>Redirect:</strong> ${escapeHtml(redirectHost)}</div>
      <div><strong>Scope:</strong> ${escapeHtml(params.scope)}</div>
    </div>
    ${errBlock}
    <form method="POST" action="/oauth/authorize">
      <input type="hidden" name="response_type" value="code" />
      <input type="hidden" name="client_id" value="${escapeHtml(params.clientId)}" />
      <input type="hidden" name="redirect_uri" value="${escapeHtml(params.redirectUri)}" />
      <input type="hidden" name="code_challenge" value="${escapeHtml(params.codeChallenge)}" />
      <input type="hidden" name="code_challenge_method" value="${escapeHtml(params.codeChallengeMethod)}" />
      <input type="hidden" name="state" value="${escapeHtml(params.state)}" />
      <input type="hidden" name="scope" value="${escapeHtml(params.scope)}" />
      <label for="password">Owner Password</label>
      <input id="password" name="password" type="password" autocomplete="current-password" required autofocus />
      <div class="actions">
        <button class="deny" type="submit" name="action" value="deny" formnovalidate>Deny</button>
        <button class="approve" type="submit" name="action" value="approve">Approve</button>
      </div>
    </form>
  </main>
</body>
</html>`;
  }

  private async handleAuthorize(req: IncomingMessage, res: ServerResponse): Promise<void> {
    if (req.method === "GET") {
      const reqUrl = new URL(req.url ?? "/", `http://${req.headers.host ?? "localhost"}`);
      const q = reqUrl.searchParams;
      const responseType = q.get("response_type") ?? "";
      const clientId = q.get("client_id") ?? "";
      const redirectUri = q.get("redirect_uri") ?? "";
      const codeChallenge = q.get("code_challenge") ?? "";
      const codeChallengeMethod = q.get("code_challenge_method") ?? "";
      const state = q.get("state") ?? "";
      const scope = q.get("scope") ?? DEFAULT_SCOPE;

      const client = this.clients.get(clientId);
      if (!client) {
        writeJson(res, 400, { error: "invalid_client", error_description: "Unknown client_id" });
        return;
      }
      if (!this.isValidClientRedirect(client, redirectUri)) {
        writeJson(res, 400, { error: "invalid_redirect_uri", error_description: "Unregistered redirect_uri" });
        return;
      }
      if (responseType !== "code") {
        this.redirectWithError(res, redirectUri, "unsupported_response_type", "Expected response_type=code", state);
        return;
      }
      if (!codeChallenge || codeChallengeMethod !== "S256") {
        this.redirectWithError(res, redirectUri, "invalid_request", "PKCE S256 code_challenge is required", state);
        return;
      }

      writeHtml(
        res,
        200,
        this.renderAuthorizePage({
          clientName: client.clientName,
          clientId,
          redirectUri,
          codeChallenge,
          codeChallengeMethod,
          state,
          scope,
        })
      );
      return;
    }

    if (req.method === "POST") {
      let raw: string;
      try {
        raw = await readBodyText(req);
      } catch {
        writeJson(res, 400, { error: "invalid_request", error_description: "Invalid form body" });
        return;
      }
      const form = new URLSearchParams(raw);
      const clientId = form.get("client_id") ?? "";
      const redirectUri = form.get("redirect_uri") ?? "";
      const codeChallenge = form.get("code_challenge") ?? "";
      const codeChallengeMethod = form.get("code_challenge_method") ?? "";
      const state = form.get("state") ?? "";
      const scope = form.get("scope") ?? DEFAULT_SCOPE;
      const action = form.get("action") ?? "approve";
      const password = form.get("password") ?? "";

      const client = this.clients.get(clientId);
      if (!client || !this.isValidClientRedirect(client, redirectUri)) {
        writeJson(res, 400, { error: "invalid_request", error_description: "Invalid client or redirect_uri" });
        return;
      }
      if (action === "deny") {
        this.redirectWithError(res, redirectUri, "access_denied", "Authorization denied by owner", state);
        return;
      }
      if (!codeChallenge || codeChallengeMethod !== "S256") {
        this.redirectWithError(res, redirectUri, "invalid_request", "PKCE S256 code_challenge is required", state);
        return;
      }
      if (!timingSafeStringEqual(password, this.password)) {
        writeHtml(
          res,
          401,
          this.renderAuthorizePage({
            clientName: client.clientName,
            clientId,
            redirectUri,
            codeChallenge,
            codeChallengeMethod,
            state,
            scope,
            errorMessage: "Incorrect password. Please try again.",
          })
        );
        return;
      }

      const code = crypto.randomBytes(24).toString("base64url");
      this.authCodes.set(code, {
        code,
        clientId,
        redirectUri,
        codeChallenge,
        scope,
        expiresAt: Date.now() + this.codeTtlMs,
      });

      const target = new URL(redirectUri);
      target.searchParams.set("code", code);
      if (state) target.searchParams.set("state", state);
      target.searchParams.set("iss", this.resolveOrigin(req));
      res.writeHead(302, { Location: target.toString(), "Cache-Control": "no-store" });
      res.end();
      return;
    }

    writeJson(res, 405, { error: "method_not_allowed" });
  }

  private redirectWithError(
    res: ServerResponse,
    redirectUri: string,
    error: string,
    description: string,
    state: string
  ): void {
    const target = new URL(redirectUri);
    target.searchParams.set("error", error);
    target.searchParams.set("error_description", description);
    if (state) target.searchParams.set("state", state);
    res.writeHead(302, { Location: target.toString(), "Cache-Control": "no-store" });
    res.end();
  }

  private async handleToken(req: IncomingMessage, res: ServerResponse): Promise<void> {
    setCorsHeaders(res);
    if (req.method !== "POST") {
      writeJson(res, 405, { error: "method_not_allowed" });
      return;
    }

    let params: URLSearchParams;
    try {
      const raw = await readBodyText(req);
      const contentType = (req.headers["content-type"] ?? "").toLowerCase();
      if (contentType.includes("application/json")) {
        const parsed = JSON.parse(raw) as Record<string, unknown>;
        params = new URLSearchParams();
        for (const [k, v] of Object.entries(parsed)) {
          if (typeof v === "string") params.set(k, v);
        }
      } else {
        params = new URLSearchParams(raw);
      }
    } catch {
      writeJson(res, 400, { error: "invalid_request", error_description: "Unable to parse token request body" });
      return;
    }

    const basic = parseBasicAuth(req.headers.authorization);
    const clientId = basic?.clientId ?? params.get("client_id") ?? "";
    const clientSecret = basic?.clientSecret ?? params.get("client_secret") ?? undefined;
    const grantType = params.get("grant_type") ?? "";

    const client = this.clients.get(clientId);
    if (!client) {
      console.error(`[bamengine-mcp:oauth] token failed: unknown client_id (auth_hdr=${basic ? "basic" : "none"})`);
      writeJson(res, 401, { error: "invalid_client", error_description: "Unknown client_id" });
      return;
    }
    if (client.clientSecret) {
      if (!clientSecret || !timingSafeStringEqual(clientSecret, client.clientSecret)) {
        console.error(`[bamengine-mcp:oauth] token failed: invalid client_secret (auth_hdr=${basic ? "basic" : "none"})`);
        writeJson(res, 401, { error: "invalid_client", error_description: "Invalid client_secret" });
        return;
      }
    }

    if (grantType === "authorization_code") {
      const code = params.get("code") ?? "";
      const redirectUri = params.get("redirect_uri") ?? "";
      const codeVerifier = params.get("code_verifier") ?? "";

      const entry = this.authCodes.get(code);
      this.authCodes.delete(code); // single-use
      if (!entry || Date.now() > entry.expiresAt) {
        console.error(`[bamengine-mcp:oauth] token failed: code invalid or expired`);
        writeJson(res, 400, { error: "invalid_grant", error_description: "Authorization code is invalid or expired" });
        return;
      }
      if (entry.clientId !== clientId || entry.redirectUri !== redirectUri) {
        console.error(`[bamengine-mcp:oauth] token failed: client or redirect_uri mismatch (expected=${entry.redirectUri}, got=${redirectUri})`);
        writeJson(res, 400, { error: "invalid_grant", error_description: "Client or redirect_uri mismatch" });
        return;
      }
      if (!codeVerifier || !timingSafeStringEqual(computePkceS256(codeVerifier), entry.codeChallenge)) {
        console.error(`[bamengine-mcp:oauth] token failed: PKCE verification failed (has_verifier=${Boolean(codeVerifier)})`);
        writeJson(res, 400, { error: "invalid_grant", error_description: "PKCE code_verifier verification failed" });
        return;
      }

      const issued = this.issueTokenPair(clientId, entry.scope);
      console.error(`[bamengine-mcp:oauth] token issued (grant=authorization_code)`);
      writeJson(res, 200, issued);
      return;
    }

    if (grantType === "refresh_token") {
      const refreshToken = params.get("refresh_token") ?? "";
      const entry = this.refreshTokens.get(refreshToken);
      if (!entry || Date.now() > entry.expiresAt || entry.clientId !== clientId) {
        this.refreshTokens.delete(refreshToken);
        writeJson(res, 400, { error: "invalid_grant", error_description: "Refresh token is invalid or expired" });
        return;
      }
      this.refreshTokens.delete(refreshToken); // rotate
      const issued = this.issueTokenPair(clientId, entry.scope);
      writeJson(res, 200, issued);
      return;
    }

    writeJson(res, 400, { error: "unsupported_grant_type", error_description: `Unsupported grant_type: ${grantType}` });
  }

  private async handleRevoke(req: IncomingMessage, res: ServerResponse): Promise<void> {
    setCorsHeaders(res);
    if (req.method !== "POST") {
      writeJson(res, 405, { error: "method_not_allowed" });
      return;
    }
    try {
      const raw = await readBodyText(req);
      const params = new URLSearchParams(raw);
      const token = params.get("token") ?? "";
      if (token) {
        this.accessTokens.delete(token);
        this.refreshTokens.delete(token);
      }
    } catch {
      // RFC 7009 recommends returning 200 even if token is invalid/missing
    }
    res.writeHead(200, { "Cache-Control": "no-store" });
    res.end();
  }

  private issueTokenPair(clientId: string, scope: string): Record<string, unknown> {
    const now = Date.now();
    const accessToken = crypto.randomBytes(32).toString("base64url");
    const refreshToken = crypto.randomBytes(32).toString("base64url");
    this.accessTokens.set(accessToken, {
      token: accessToken,
      clientId,
      scope,
      expiresAt: now + this.accessTokenTtlMs,
    });
    this.refreshTokens.set(refreshToken, {
      token: refreshToken,
      clientId,
      scope,
      expiresAt: now + this.refreshTokenTtlMs,
    });
    return {
      access_token: accessToken,
      token_type: "Bearer",
      expires_in: Math.floor(this.accessTokenTtlMs / 1000),
      refresh_token: refreshToken,
      scope,
    };
  }
}
