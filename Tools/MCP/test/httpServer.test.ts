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
