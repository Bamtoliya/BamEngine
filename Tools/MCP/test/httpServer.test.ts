import assert from "node:assert/strict";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { Client } from "@modelcontextprotocol/sdk/client/index.js";
import { StreamableHTTPClientTransport } from "@modelcontextprotocol/sdk/client/streamableHttp.js";
import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { z } from "zod";
import { IBridgeClient } from "../src/bridgeClient.js";
import { loadConfig, McpRuntimeConfig } from "../src/config.js";
import { startStreamableHttpServer } from "../src/httpServer.js";
import { createBamMcpServer } from "../src/index.js";
import { OfflineCliClient } from "../src/offlineClient.js";
import { BamToolRouter } from "../src/router.js";

const MCP_ACCEPT_HEADER = "application/json, text/event-stream";
const MCP_PROTOCOL_VERSION = "2025-03-26";

function makeInitializeBody(id: number = 1): string {
  return JSON.stringify({
    jsonrpc: "2.0",
    id,
    method: "initialize",
    params: {
      protocolVersion: MCP_PROTOCOL_VERSION,
      capabilities: {},
      clientInfo: { name: "bam-http-test", version: "1.0.0" },
    },
  });
}

function makeHttpConfig(projectRoot: string, overrides: Partial<McpRuntimeConfig> = {}): McpRuntimeConfig {
  return {
    projectRoot,
    engineRoot: projectRoot,
    bamToolPath: null,
    clientPath: null,
    bridgeTimeoutMs: 2000,
    cliTimeoutMs: 2000,
    transport: "http",
    httpHost: "127.0.0.1",
    httpPort: 0,
    httpPath: "/mcp",
    ...overrides,
  };
}

function createMinimalTestMcpServer(): McpServer {
  const server = new McpServer({ name: "bam-test-http", version: "0.1.0" });
  server.tool("echo_ping", "Simple test tool", { msg: z.string() }, async ({ msg }) => ({
    content: [{ type: "text", text: `pong:${msg}` }],
  }));
  return server;
}

async function makeTempProject(): Promise<string> {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), "bam-mcp-http-test-"));
  await fs.mkdir(path.join(dir, "Config"), { recursive: true });
  await fs.writeFile(
    path.join(dir, "Config", "engine-schema.json"),
    JSON.stringify({
      schemaVersion: 1,
      module: "BamEngine",
      enums: [],
      types: [
        {
          name: "TransformComponent",
          qualifiedName: "Engine::TransformComponent",
          isComponent: true,
          properties: [{ name: "position", type: "glm::vec3" }],
        },
      ],
    }),
    "utf8"
  );
  return dir;
}

test("loadConfig validates transport options and rejects unauthenticated non-loopback HTTP binding", () => {
  const defaultCfg = loadConfig([], {});
  assert.equal(defaultCfg.transport, "stdio");
  assert.equal(defaultCfg.httpHost, "127.0.0.1");
  assert.equal(defaultCfg.httpPort, 3333);
  assert.equal(defaultCfg.httpPath, "/mcp");

  const httpCfg = loadConfig(["--transport", "http", "--port", "4040", "--http-path", "custom/mcp/"], {});
  assert.equal(httpCfg.transport, "http");
  assert.equal(httpCfg.httpPort, 4040);
  assert.equal(httpCfg.httpPath, "/custom/mcp");

  assert.throws(() => loadConfig(["--transport", "sse"], {}), /Unsupported MCP transport/);
  assert.throws(() => loadConfig(["--port", "70000"], {}), /Invalid HTTP port/);
  assert.throws(
    () => loadConfig(["--transport", "http", "--host", "0.0.0.0"], {}),
    /Refusing to bind HTTP MCP server to non-loopback host/
  );

  const authedRemoteCfg = loadConfig(["--transport", "http", "--host", "0.0.0.0", "--auth-token", "secret-123"], {});
  assert.equal(authedRemoteCfg.httpHost, "0.0.0.0");
  assert.equal(authedRemoteCfg.httpAuthToken, "secret-123");
});

test("Streamable HTTP initializes session and executes BamEngine MCP tools end-to-end", async () => {
  const projectRoot = await makeTempProject();
  const token = "bam-e2e-bearer-token-987654";
  const config = makeHttpConfig(projectRoot, { httpAuthToken: token });

  const offline = new OfflineCliClient({
    projectRoot: config.projectRoot,
    engineRoot: config.engineRoot,
    bamToolPath: null,
    clientPath: null,
    cliTimeoutMs: config.cliTimeoutMs,
  });
  const bridge: IBridgeClient = {
    checkLive: async () => null,
    callRpc: async () => {
      throw new Error("offline");
    },
  };
  const router = new BamToolRouter({ config, bridge, offline });

  const handle = await startStreamableHttpServer(config, () => createBamMcpServer(router));
  const endpointUrl = new URL(`http://${handle.host}:${handle.port}${handle.path}`);
  const clientTransport = new StreamableHTTPClientTransport(endpointUrl, {
    requestInit: { headers: { Authorization: `Bearer ${token}` } },
  });
  const client = new Client({ name: "bam-sdk-client", version: "1.0.0" });

  try {
    await client.connect(clientTransport);
    assert.ok(clientTransport.sessionId, "Expected server to assign an Mcp-Session-Id");
    assert.equal(handle.activeSessionCount(), 1);

    const toolsList = await client.listTools();
    assert.ok(toolsList.tools.some((t) => t.name === "get_component_schema"));
    assert.ok(toolsList.tools.some((t) => t.name === "exec_console"));

    const schemaResult = await client.callTool({
      name: "get_component_schema",
      arguments: { component: "TransformComponent" },
    });
    assert.ok(Array.isArray(schemaResult.content));
    const firstBlock = schemaResult.content[0];
    assert.equal(firstBlock?.type, "text");
    if (firstBlock?.type === "text") {
      const parsed = JSON.parse(firstBlock.text) as { mode: string };
      assert.equal(parsed.mode, "offline-cli");
    }

    await clientTransport.terminateSession();
    assert.equal(handle.activeSessionCount(), 0);
  } finally {
    await client.close().catch(() => {});
    await handle.close();
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});

test("Streamable HTTP returns 401 Unauthorized when Bearer token is missing or invalid", async () => {
  const handle = await startStreamableHttpServer(
    makeHttpConfig(process.cwd(), { httpAuthToken: "expected-secret-token" }),
    createMinimalTestMcpServer
  );
  const url = `http://${handle.host}:${handle.port}${handle.path}`;

  try {
    const noAuthResp = await fetch(url, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(),
    });
    assert.equal(noAuthResp.status, 401);
    assert.match(noAuthResp.headers.get("www-authenticate") ?? "", /^Bearer /);

    const wrongSchemeResp = await fetch(url, {
      method: "POST",
      headers: {
        Authorization: "Basic ZXh0OmZha2U=",
        "Content-Type": "application/json",
        Accept: MCP_ACCEPT_HEADER,
      },
      body: makeInitializeBody(),
    });
    assert.equal(wrongSchemeResp.status, 401);

    const wrongTokenResp = await fetch(url, {
      method: "POST",
      headers: {
        Authorization: "Bearer wrong-token-value",
        "Content-Type": "application/json",
        Accept: MCP_ACCEPT_HEADER,
      },
      body: makeInitializeBody(),
    });
    assert.equal(wrongTokenResp.status, 401);
    assert.equal(handle.activeSessionCount(), 0);
  } finally {
    await handle.close();
  }
});

test("Streamable HTTP returns 400 when Mcp-Session-Id is missing and 404 after DELETE or TTL expiry", async () => {
  const handle = await startStreamableHttpServer(
    makeHttpConfig(process.cwd(), { httpSessionTtlMs: 80 }),
    createMinimalTestMcpServer
  );
  const baseUrl = `http://${handle.host}:${handle.port}`;
  const mcpUrl = `${baseUrl}${handle.path}`;

  try {
    const wrongPathResp = await fetch(`${baseUrl}/wrong-path`, { method: "POST" });
    assert.equal(wrongPathResp.status, 404);

    const getWithoutSession = await fetch(mcpUrl, { method: "GET", headers: { Accept: "text/event-stream" } });
    assert.equal(getWithoutSession.status, 400);

    const deleteWithoutSession = await fetch(mcpUrl, { method: "DELETE" });
    assert.equal(deleteWithoutSession.status, 400);

    const nonInitPostWithoutSession = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: JSON.stringify({ jsonrpc: "2.0", id: 2, method: "tools/list" }),
    });
    assert.equal(nonInitPostWithoutSession.status, 400);
    assert.equal(handle.activeSessionCount(), 0);

    // 1) Initialize session A, DELETE it, and confirm subsequent POST/GET return 404
    const initRespA = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(10),
    });
    assert.equal(initRespA.status, 200);
    const sessionA = initRespA.headers.get("mcp-session-id");
    assert.ok(sessionA);
    await initRespA.text();
    assert.equal(handle.activeSessionCount(), 1);

    const deleteRespA = await fetch(mcpUrl, {
      method: "DELETE",
      headers: { "mcp-session-id": sessionA, "mcp-protocol-version": MCP_PROTOCOL_VERSION },
    });
    assert.equal(deleteRespA.status, 200);
    assert.equal(handle.activeSessionCount(), 0);

    const postAfterDelete = await fetch(mcpUrl, {
      method: "POST",
      headers: {
        "Content-Type": "application/json",
        Accept: MCP_ACCEPT_HEADER,
        "mcp-session-id": sessionA,
        "mcp-protocol-version": MCP_PROTOCOL_VERSION,
      },
      body: JSON.stringify({ jsonrpc: "2.0", id: 11, method: "tools/list" }),
    });
    assert.equal(postAfterDelete.status, 404);

    // 2) Initialize session B, wait past httpSessionTtlMs (80ms), and confirm automatic eviction -> 404
    const initRespB = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(20),
    });
    assert.equal(initRespB.status, 200);
    const sessionB = initRespB.headers.get("mcp-session-id");
    assert.ok(sessionB);
    await initRespB.text();

    await new Promise((resolve) => setTimeout(resolve, 160));

    const postAfterExpiry = await fetch(mcpUrl, {
      method: "POST",
      headers: {
        "Content-Type": "application/json",
        Accept: MCP_ACCEPT_HEADER,
        "mcp-session-id": sessionB,
        "mcp-protocol-version": MCP_PROTOCOL_VERSION,
      },
      body: JSON.stringify({ jsonrpc: "2.0", id: 21, method: "tools/list" }),
    });
    assert.equal(postAfterExpiry.status, 404);
    assert.equal(handle.activeSessionCount(), 0);
  } finally {
    await handle.close();
  }
});

test("Streamable HTTP enforces httpMaxSessions with 503 and frees capacity after session termination", async () => {
  const handle = await startStreamableHttpServer(
    makeHttpConfig(process.cwd(), { httpMaxSessions: 2 }),
    createMinimalTestMcpServer
  );
  const mcpUrl = `http://${handle.host}:${handle.port}${handle.path}`;

  try {
    const init1 = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(1),
    });
    assert.equal(init1.status, 200);
    const sid1 = init1.headers.get("mcp-session-id");
    assert.ok(sid1);
    await init1.text();

    const init2 = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(2),
    });
    assert.equal(init2.status, 200);
    const sid2 = init2.headers.get("mcp-session-id");
    assert.ok(sid2);
    await init2.text();
    assert.equal(handle.activeSessionCount(), 2);

    // 3rd concurrent session exceeds limit=2 -> 503 Service Unavailable
    const init3 = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(3),
    });
    assert.equal(init3.status, 503);
    const errPayload = (await init3.json()) as { error?: { message?: string } };
    assert.match(errPayload.error?.message ?? "", /Too many active MCP sessions/);
    assert.equal(handle.activeSessionCount(), 2);

    // Closing session 1 frees a slot so a new session can initialize with 200
    const del1 = await fetch(mcpUrl, {
      method: "DELETE",
      headers: { "mcp-session-id": sid1, "mcp-protocol-version": MCP_PROTOCOL_VERSION },
    });
    assert.equal(del1.status, 200);
    assert.equal(handle.activeSessionCount(), 1);

    const init4 = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(4),
    });
    assert.equal(init4.status, 200);
    await init4.text();
    assert.equal(handle.activeSessionCount(), 2);
  } finally {
    await handle.close();
  }
});

test("OAuth 2.1 + PKCE S256 full flow works with DCR, consent password, token rotation, and revoke", async () => {
  assert.throws(
    () => loadConfig(["--transport", "http", "--oauth"], {}),
    /OAuth mode requires either --oauth-password/
  );
  const oauthRemoteCfg = loadConfig(
    ["--transport", "http", "--host", "0.0.0.0", "--oauth-password", "pw-123"],
    {}
  );
  assert.equal(oauthRemoteCfg.httpOAuthEnabled, true);
  assert.equal(oauthRemoteCfg.httpOAuthPassword, "pw-123");

  const ownerPassword = "bam-owner-secret-password";
  const handle = await startStreamableHttpServer(
    makeHttpConfig(process.cwd(), {
      httpOAuthEnabled: true,
      httpOAuthPassword: ownerPassword,
    }),
    createMinimalTestMcpServer
  );
  const baseUrl = `http://${handle.host}:${handle.port}`;
  const mcpUrl = `${baseUrl}${handle.path}`;

  try {
    // 1) Unauthenticated request returns 401 with RFC 9728 resource_metadata hint
    const unauthResp = await fetch(mcpUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: MCP_ACCEPT_HEADER },
      body: makeInitializeBody(1),
    });
    assert.equal(unauthResp.status, 401);
    const wwwAuth = unauthResp.headers.get("www-authenticate") ?? "";
    assert.match(wwwAuth, /resource_metadata="http:\/\/127\.0\.0\.1:\d+\/\.well-known\/oauth-protected-resource\/mcp"/);

    // 2) Protected Resource & Authorization Server metadata respect X-Forwarded-* headers
    const prmResp = await fetch(`${baseUrl}/.well-known/oauth-protected-resource/mcp`, {
      headers: { "X-Forwarded-Proto": "https", "X-Forwarded-Host": "mcp.example.com" },
    });
    assert.equal(prmResp.status, 200);
    const prm = (await prmResp.json()) as { resource: string; authorization_servers: string[] };
    assert.equal(prm.resource, "https://mcp.example.com/mcp");
    assert.deepEqual(prm.authorization_servers, ["https://mcp.example.com"]);

    const asmResp = await fetch(`${baseUrl}/.well-known/oauth-authorization-server`);
    assert.equal(asmResp.status, 200);
    const asm = (await asmResp.json()) as {
      authorization_endpoint: string;
      token_endpoint: string;
      registration_endpoint: string;
      code_challenge_methods_supported: string[];
    };
    assert.equal(asm.authorization_endpoint, `${baseUrl}/oauth/authorize`);
    assert.equal(asm.token_endpoint, `${baseUrl}/oauth/token`);
    assert.equal(asm.registration_endpoint, `${baseUrl}/oauth/register`);
    assert.deepEqual(asm.code_challenge_methods_supported, ["S256"]);

    // 3) Dynamic Client Registration (RFC 7591)
    const redirectUri = "https://gemini.google.com/oauth/callback";
    const regResp = await fetch(`${baseUrl}/oauth/register`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        client_name: "Gemini Custom App Test",
        redirect_uris: [redirectUri],
        token_endpoint_auth_method: "none",
      }),
    });
    assert.equal(regResp.status, 201);
    const reg = (await regResp.json()) as { client_id: string };
    assert.ok(reg.client_id);

    // Prepare PKCE S256 pair
    const crypto = await import("node:crypto");
    const codeVerifier = crypto.randomBytes(32).toString("base64url");
    const codeChallenge = crypto.createHash("sha256").update(codeVerifier, "ascii").digest("base64url");
    const state = "state-xyz-123";

    // 4) GET /oauth/authorize renders HTML consent form
    const authGetUrl = new URL(`${baseUrl}/oauth/authorize`);
    authGetUrl.searchParams.set("response_type", "code");
    authGetUrl.searchParams.set("client_id", reg.client_id);
    authGetUrl.searchParams.set("redirect_uri", redirectUri);
    authGetUrl.searchParams.set("code_challenge", codeChallenge);
    authGetUrl.searchParams.set("code_challenge_method", "S256");
    authGetUrl.searchParams.set("state", state);

    const authGetResp = await fetch(authGetUrl);
    assert.equal(authGetResp.status, 200);
    const authHtml = await authGetResp.text();
    assert.match(authHtml, /Authorize BamEngine MCP/);

    // 5) POST wrong password -> 401
    const wrongPwResp = await fetch(`${baseUrl}/oauth/authorize`, {
      method: "POST",
      redirect: "manual",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: new URLSearchParams({
        response_type: "code",
        client_id: reg.client_id,
        redirect_uri: redirectUri,
        code_challenge: codeChallenge,
        code_challenge_method: "S256",
        state,
        scope: "mcp",
        action: "approve",
        password: "wrong-password",
      }),
    });
    assert.equal(wrongPwResp.status, 401);

    // 6) POST correct password -> 302 with code & state
    const okAuthResp = await fetch(`${baseUrl}/oauth/authorize`, {
      method: "POST",
      redirect: "manual",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: new URLSearchParams({
        response_type: "code",
        client_id: reg.client_id,
        redirect_uri: redirectUri,
        code_challenge: codeChallenge,
        code_challenge_method: "S256",
        state,
        scope: "mcp",
        action: "approve",
        password: ownerPassword,
      }),
    });
    assert.equal(okAuthResp.status, 302);
    const location = okAuthResp.headers.get("location") ?? "";
    const callbackUrl = new URL(location);
    assert.equal(callbackUrl.searchParams.get("state"), state);
    const authCode = callbackUrl.searchParams.get("code");
    assert.ok(authCode);

    // 7) Exchange code with valid PKCE verifier
    const tokenResp = await fetch(`${baseUrl}/oauth/token`, {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: new URLSearchParams({
        grant_type: "authorization_code",
        code: authCode,
        client_id: reg.client_id,
        redirect_uri: redirectUri,
        code_verifier: codeVerifier,
      }),
    });
    assert.equal(tokenResp.status, 200);
    const tokens = (await tokenResp.json()) as {
      access_token: string;
      refresh_token: string;
      token_type: string;
    };
    assert.equal(tokens.token_type, "Bearer");
    assert.ok(tokens.access_token);
    assert.ok(tokens.refresh_token);

    // Reusing the same single-use code must fail
    const reuseResp = await fetch(`${baseUrl}/oauth/token`, {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: new URLSearchParams({
        grant_type: "authorization_code",
        code: authCode,
        client_id: reg.client_id,
        redirect_uri: redirectUri,
        code_verifier: codeVerifier,
      }),
    });
    assert.equal(reuseResp.status, 400);

    // 8) Access /mcp using OAuth access_token
    const initResp = await fetch(mcpUrl, {
      method: "POST",
      headers: {
        "Content-Type": "application/json",
        Accept: MCP_ACCEPT_HEADER,
        Authorization: `Bearer ${tokens.access_token}`,
      },
      body: makeInitializeBody(99),
    });
    assert.equal(initResp.status, 200);
    await initResp.text();

    // 9) Refresh token rotates tokens
    const refreshResp = await fetch(`${baseUrl}/oauth/token`, {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: new URLSearchParams({
        grant_type: "refresh_token",
        refresh_token: tokens.refresh_token,
        client_id: reg.client_id,
      }),
    });
    assert.equal(refreshResp.status, 200);
    const rotated = (await refreshResp.json()) as { access_token: string; refresh_token: string };
    assert.ok(rotated.access_token);
    assert.notEqual(rotated.refresh_token, tokens.refresh_token);

    // 10) Revoking rotated access token invalidates it
    const revokeResp = await fetch(`${baseUrl}/oauth/revoke`, {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: new URLSearchParams({ token: rotated.access_token }),
    });
    assert.equal(revokeResp.status, 200);

    const revokedResp = await fetch(mcpUrl, {
      method: "POST",
      headers: {
        "Content-Type": "application/json",
        Accept: MCP_ACCEPT_HEADER,
        Authorization: `Bearer ${rotated.access_token}`,
      },
      body: makeInitializeBody(100),
    });
    assert.equal(revokedResp.status, 401);
  } finally {
    await handle.close();
  }
});

test("Google Account OAuth allowlist approves allowed verified email and rejects unauthorized emails", async () => {
  assert.throws(
    () => loadConfig(["--transport", "http", "--google-oauth-client-id", "gid-only"], {}),
    /Google OAuth mode requires all three settings/
  );
  const googleCfg = loadConfig(
    [
      "--transport",
      "http",
      "--host",
      "0.0.0.0",
      "--google-oauth-client-id",
      "test-gid",
      "--google-oauth-client-secret",
      "test-gsecret",
      "--allowed-google-emails",
      "Owner@Example.com, second@example.com",
    ],
    {}
  );
  assert.equal(googleCfg.httpOAuthEnabled, true);
  assert.deepEqual(googleCfg.httpGoogleOAuthAllowedEmails, ["owner@example.com", "second@example.com"]);

  const handle = await startStreamableHttpServer(
    makeHttpConfig(process.cwd(), {
      httpOAuthEnabled: true,
      httpPublicUrl: "https://mcp.example.com",
      httpGoogleOAuthClientId: "test-gid",
      httpGoogleOAuthClientSecret: "test-gsecret",
      httpGoogleOAuthAllowedEmails: ["owner@example.com"],
    }),
    createMinimalTestMcpServer
  );
  const baseUrl = `http://${handle.host}:${handle.port}`;
  const originalFetch = globalThis.fetch;

  try {
    const regResp = await originalFetch(`${baseUrl}/oauth/register`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        client_name: "Gemini Google OAuth Test",
        redirect_uris: ["https://gemini.google.com/oauth/callback"],
        token_endpoint_auth_method: "none",
      }),
    });
    assert.equal(regResp.status, 201);
    const { client_id: clientId } = (await regResp.json()) as { client_id: string };

    const crypto = await import("node:crypto");
    const codeVerifier = crypto.randomBytes(32).toString("base64url");
    const codeChallenge = crypto.createHash("sha256").update(codeVerifier, "ascii").digest("base64url");

    const makeAuthUrl = (state: string) => {
      const u = new URL(`${baseUrl}/oauth/authorize`);
      u.searchParams.set("response_type", "code");
      u.searchParams.set("client_id", clientId);
      u.searchParams.set("redirect_uri", "https://gemini.google.com/oauth/callback");
      u.searchParams.set("code_challenge", codeChallenge);
      u.searchParams.set("code_challenge_method", "S256");
      u.searchParams.set("state", state);
      return u;
    };

    // 1) GET /oauth/authorize renders 200 OK consent page with Continue with Google link
    const consent1 = await originalFetch(makeAuthUrl("s1"), { redirect: "manual" });
    assert.equal(consent1.status, 200);
    const consentHtml1 = await consent1.text();
    const startMatch1 = consentHtml1.match(/href="(\/oauth\/google\/start\?state=[^"]+)"/);
    assert.ok(startMatch1, "Expected /oauth/google/start link in consent page");

    const start1 = await originalFetch(`${baseUrl}${startMatch1[1]}`, { redirect: "manual" });
    assert.equal(start1.status, 302);
    const googleUrl1 = new URL(start1.headers.get("location") ?? "");
    assert.equal(googleUrl1.origin, "https://accounts.google.com");
    assert.equal(googleUrl1.searchParams.get("client_id"), "test-gid");
    assert.equal(googleUrl1.searchParams.get("redirect_uri"), "https://mcp.example.com/oauth/google/callback");
    const gState1 = googleUrl1.searchParams.get("state") ?? "";
    assert.ok(gState1);

    // Mock Google token + userinfo endpoints (allowed verified email)
    let mockUserInfo = { email: "owner@example.com", email_verified: true };
    globalThis.fetch = (async (input: RequestInfo | URL, init?: RequestInit) => {
      const u = typeof input === "string" ? input : input instanceof URL ? input.toString() : input.url;
      if (u === "https://oauth2.googleapis.com/token") {
        return new Response(JSON.stringify({ access_token: "g-access-token" }), {
          status: 200,
          headers: { "Content-Type": "application/json" },
        });
      }
      if (u === "https://openidconnect.googleapis.com/v1/userinfo") {
        return new Response(JSON.stringify(mockUserInfo), {
          status: 200,
          headers: { "Content-Type": "application/json" },
        });
      }
      return originalFetch(input, init);
    }) as typeof fetch;

    const cbOk = await originalFetch(
      `${baseUrl}/oauth/google/callback?state=${encodeURIComponent(gState1)}&code=g-code-1`,
      { redirect: "manual" }
    );
    assert.equal(cbOk.status, 302);
    const finalCb = new URL(cbOk.headers.get("location") ?? "");
    assert.equal(finalCb.origin, "https://gemini.google.com");
    assert.equal(finalCb.searchParams.get("state"), "s1");
    assert.equal(finalCb.searchParams.get("iss"), "https://mcp.example.com");
    assert.ok(finalCb.searchParams.get("code"));

    // 2) Unauthorized Google email -> 403 Forbidden
    const consent2 = await originalFetch(makeAuthUrl("s2"), { redirect: "manual" });
    assert.equal(consent2.status, 200);
    const startMatch2 = (await consent2.text()).match(/href="(\/oauth\/google\/start\?state=[^"]+)"/);
    assert.ok(startMatch2);
    const start2 = await originalFetch(`${baseUrl}${startMatch2[1]}`, { redirect: "manual" });
    const gState2 = new URL(start2.headers.get("location") ?? "").searchParams.get("state") ?? "";
    mockUserInfo = { email: "stranger@example.com", email_verified: true };
    const cbDenied = await originalFetch(
      `${baseUrl}/oauth/google/callback?state=${encodeURIComponent(gState2)}&code=g-code-2`,
      { redirect: "manual" }
    );
    assert.equal(cbDenied.status, 403);

    // 3) Invalid / reused state -> 400
    const cbBadState = await originalFetch(
      `${baseUrl}/oauth/google/callback?state=${encodeURIComponent(gState2)}&code=g-code-2`,
      { redirect: "manual" }
    );
    assert.equal(cbBadState.status, 400);
  } finally {
    globalThis.fetch = originalFetch;
    await handle.close();
  }
});
