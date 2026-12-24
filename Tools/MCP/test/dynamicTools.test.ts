import assert from "node:assert/strict";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { Client } from "@modelcontextprotocol/sdk/client/index.js";
import { InMemoryTransport } from "@modelcontextprotocol/sdk/inMemory.js";
import { ToolListChangedNotificationSchema } from "@modelcontextprotocol/sdk/types.js";
import { BridgeDiscoveryInfo, BridgeRpcError, IBridgeClient } from "../src/bridgeClient.js";
import { McpRuntimeConfig } from "../src/config.js";
import { DynamicBridgeCommandEntry, jsonSchemaToZodSchema } from "../src/dynamicTools.js";
import { createBamMcpServerWithSync } from "../src/index.js";
import { OfflineCliClient } from "../src/offlineClient.js";
import { BamToolRouter } from "../src/router.js";

async function makeTempProjectWithPlugins(): Promise<string> {
  const root = await fs.mkdtemp(path.join(os.tmpdir(), "bam-mcp-dynamic-test-"));
  await fs.mkdir(path.join(root, "Assets"), { recursive: true });
  await fs.mkdir(path.join(root, "Plugins", "BamAvatar"), { recursive: true });
  await fs.mkdir(path.join(root, "Plugins", "UserPanel_Disabled"), { recursive: true });

  await fs.writeFile(
    path.join(root, "Demo.bamproject"),
    JSON.stringify({
      name: "Demo",
      enabledPlugins: ["com.bam.avatar"],
    }),
    "utf8"
  );

  await fs.writeFile(
    path.join(root, "Plugins", "BamAvatar", "plugin.json"),
    JSON.stringify({
      manifestVersion: 1,
      id: "com.bam.avatar",
      name: "BamAvatar",
      version: "1.0.0",
      provides: {
        panels: ["Avatar Editor"],
        mcpCommands: [
          "avatar.get_editor_state",
          "avatar.apply_pose_preset",
          "avatar.set_expression_preview",
          "avatar.toggle_collider_gizmos",
        ],
      },
    }),
    "utf8"
  );

  await fs.writeFile(
    path.join(root, "Plugins", "UserPanel_Disabled", "plugin.json"),
    JSON.stringify({
      manifestVersion: 1,
      id: "user.panel.Disabled",
      name: "Disabled Panel",
      version: "1.0.0",
      provides: {
        panels: ["Disabled Panel"],
        mcpCommands: ["plugin.disabled_panel.ping"],
      },
    }),
    "utf8"
  );

  return root;
}

function makeConfig(projectRoot: string): McpRuntimeConfig {
  return {
    projectRoot,
    engineRoot: projectRoot,
    bamToolPath: null,
    clientPath: null,
    bridgeTimeoutMs: 5000,
    cliTimeoutMs: 5000,
  };
}

class MockDynamicBridge implements IBridgeClient {
  live = true;
  pid = 4242;
  port = 11311;
  commandsRevision = 1;
  commands: DynamicBridgeCommandEntry[] = [];
  invocations: Array<{ method: string; params: Record<string, unknown> }> = [];
  disabledPluginIds = new Set<string>();

  constructor(private readonly projectRoot: string) {}

  async checkLive(): Promise<BridgeDiscoveryInfo | null> {
    if (!this.live) {
      return null;
    }
    return {
      pid: this.pid,
      port: this.port,
      token: "mock-token",
      projectRoot: this.projectRoot,
      commandsRevision: this.commandsRevision,
    };
  }

  async callRpc<T = Record<string, unknown>>(method: string, params: Record<string, unknown> = {}): Promise<T> {
    if (!this.live) {
      throw new BridgeRpcError(-32000, "BRIDGE_OFFLINE", "Editor is offline.");
    }

    if (method === "bridge.list_commands") {
      const includeDisabled = Boolean(params.includeDisabled);
      const visible = this.commands.filter((c) => {
        if (!c.ownerPluginId) return true;
        const enabled = !this.disabledPluginIds.has(c.ownerPluginId);
        return includeDisabled || enabled;
      });
      return {
        ok: true,
        commandsRevision: this.commandsRevision,
        count: visible.length,
        commands: visible.map((c) => ({
          ...c,
          enabled: !c.ownerPluginId || !this.disabledPluginIds.has(c.ownerPluginId),
        })),
      } as unknown as T;
    }

    if (method === "bridge.invoke") {
      const targetMethod = String(params.method ?? "");
      const invokeParams = (params.params ?? {}) as Record<string, unknown>;
      this.invocations.push({ method: targetMethod, params: invokeParams });

      const found = this.commands.find((c) => c.method === targetMethod);
      if (!found) {
        throw new BridgeRpcError(-32601, "METHOD_NOT_FOUND", `Unknown command '${targetMethod}'.`);
      }
      if (found.ownerPluginId && this.disabledPluginIds.has(found.ownerPluginId)) {
        throw new BridgeRpcError(
          -32000,
          "PLUGIN_DISABLED",
          `Command '${targetMethod}' belongs to disabled plugin '${found.ownerPluginId}'.`,
          { code: "PLUGIN_DISABLED", ownerPluginId: found.ownerPluginId, method: targetMethod }
        );
      }

      return {
        ok: true,
        invokedMethod: targetMethod,
        echoParams: invokeParams,
      } as unknown as T;
    }

    throw new BridgeRpcError(-32601, "METHOD_NOT_FOUND", `Unhandled mock RPC '${method}'`);
  }
}

test("jsonSchemaToZodSchema validates typed fields and falls back to arbitrary object when empty", () => {
  const emptySchema = jsonSchemaToZodSchema({});
  const freeResult = emptySchema.safeParse({ customFilter: "hero", gain: 2.5 });
  assert.equal(freeResult.success, true);
  if (freeResult.success) {
    assert.equal(freeResult.data.customFilter, "hero");
    assert.equal(freeResult.data.gain, 2.5);
  }

  const typedSchema = jsonSchemaToZodSchema({
    type: "object",
    required: ["action", "pinIndex"],
    properties: {
      action: { type: "string", enum: ["add", "move", "delete"] },
      pinIndex: { type: "integer", minimum: 0 },
      newTime: { type: "number", exclusiveMinimum: 0 },
      ripple: { type: "boolean" },
      position: { type: "array", items: { type: "number" }, minItems: 2, maxItems: 2 },
      nested: {
        type: "object",
        required: ["tag"],
        properties: {
          tag: { type: "string", minLength: 1 },
        },
      },
    },
  });

  assert.equal(
    typedSchema.safeParse({
      action: "move",
      pinIndex: 1,
      newTime: 0.5,
      ripple: true,
      position: [120, 240],
      nested: { tag: "Throw" },
    }).success,
    true
  );

  assert.equal(typedSchema.safeParse({ action: "invalid_enum", pinIndex: 0 }).success, false);
  assert.equal(typedSchema.safeParse({ action: "move", pinIndex: -1 }).success, false);
  assert.equal(typedSchema.safeParse({ action: "move", pinIndex: 1, newTime: 0 }).success, false);
  assert.equal(typedSchema.safeParse({ action: "move", pinIndex: 1, position: [1] }).success, false);
});

test("DynamicToolSync promotes live commands, notifies on revision updates, forwards PLUGIN_DISABLED, and cleans up offline", async () => {
  const projectRoot = await makeTempProjectWithPlugins();
  try {
    const config = makeConfig(projectRoot);
    const offline = new OfflineCliClient({
      projectRoot,
      engineRoot: projectRoot,
      bamToolPath: null,
      clientPath: null,
    });
    const bridge = new MockDynamicBridge(projectRoot);
    bridge.commands = [
      {
        method: "timeline.edit_timing_pin",
        mcpToolName: "timeline_edit_timing_pin",
        summary: "Edit timing warp pin with ripple support.",
        inputSchema: {
          type: "object",
          required: ["action"],
          properties: {
            action: { type: "string", enum: ["add", "move", "delete"] },
            pinIndex: { type: "integer", minimum: 0 },
            newTime: { type: "number", minimum: 0 },
          },
        },
        readOnly: false,
        supportsUndo: true,
      },
      {
        method: "avatar.apply_pose_preset",
        mcpToolName: "avatar_apply_pose_preset",
        summary: "Apply pose preset in Avatar Editor.",
        inputSchema: {
          type: "object",
          required: ["preset"],
          properties: {
            preset: { type: "string" },
          },
        },
        ownerPluginId: "com.bam.avatar",
        targetPanelId: "Avatar Editor",
        readOnly: false,
      },
    ];

    const router = new BamToolRouter({ config, bridge, offline });
    const { server, dynamicSync } = createBamMcpServerWithSync(router);

    const initialSync = await dynamicSync.syncNow();
    assert.equal(initialSync.connected, true);
    assert.equal(initialSync.registeredCount, 2);
    assert.deepEqual(initialSync.added, ["avatar_apply_pose_preset", "timeline_edit_timing_pin"]);

    const [clientTransport, serverTransport] = InMemoryTransport.createLinkedPair();
    let listChangedNotifications = 0;
    const client = new Client({ name: "dynamic-test-client", version: "1.0.0" });
    client.setNotificationHandler(ToolListChangedNotificationSchema, () => {
      listChangedNotifications += 1;
    });

    await Promise.all([server.connect(serverTransport), client.connect(clientTransport)]);

    const listed1 = await client.listTools();
    const names1 = listed1.tools.map((t) => t.name);
    assert.ok(names1.includes("timeline_edit_timing_pin"));
    assert.ok(names1.includes("avatar_apply_pose_preset"));

    // Native dynamic tool call routes directly to bridge.invoke
    const callRes = await client.callTool({
      name: "timeline_edit_timing_pin",
      arguments: { action: "move", pinIndex: 1, newTime: 0.5 },
    });
    assert.equal(callRes.isError, false);
    assert.equal(bridge.invocations.length, 1);
    assert.equal(bridge.invocations[0].method, "timeline.edit_timing_pin");
    assert.equal(bridge.invocations[0].params.newTime, 0.5);

    // Hot-reload adds a thirdparty plugin command and bumps commandsRevision
    bridge.commandsRevision = 2;
    bridge.commands.push({
      method: "plugin.user_panel.set_filter",
      summary: "Custom C ABI plugin command with empty schema.",
      ownerPluginId: "user.panel.Test",
    });

    const reloadSync = await dynamicSync.syncNow();
    assert.equal(reloadSync.changed, true);
    assert.deepEqual(reloadSync.added, ["plugin_user_panel_set_filter"]);
    await new Promise((resolve) => setTimeout(resolve, 20));
    assert.ok(listChangedNotifications >= 1, "expected notifications/tools/list_changed on hot-reload");

    const customRes = await client.callTool({
      name: "plugin_user_panel_set_filter",
      arguments: { keyword: "Fireball", minScore: 0.8 },
    });
    assert.equal(customRes.isError, false);
    assert.equal(bridge.invocations.at(-1)?.params.keyword, "Fireball");

    // Disable com.bam.avatar -> invoke_editor_command surfaces PLUGIN_DISABLED cleanly
    bridge.disabledPluginIds.add("com.bam.avatar");
    const gatedRes = await router.invokeEditorCommand({
      method: "avatar.apply_pose_preset",
      params: { preset: "Wave" },
    });
    assert.equal(gatedRes.isError, true);
    const gatedErr = gatedRes.data.error as { code?: string; ownerPluginId?: string };
    assert.equal(gatedErr.code, "PLUGIN_DISABLED");
    assert.equal(gatedErr.ownerPluginId, "com.bam.avatar");

    // Sync after plugin disable removes avatar_apply_pose_preset from native tools
    bridge.commandsRevision = 3;
    const disableSync = await dynamicSync.syncNow();
    assert.deepEqual(disableSync.removed, ["avatar_apply_pose_preset"]);

    // Editor goes offline -> dynamic live-only tools are removed and list_editor_commands falls back to plugin.json
    bridge.live = false;
    const offlineInvoke = await router.invokeEditorCommand({
      method: "timeline.edit_timing_pin",
      params: { action: "move" },
    });
    assert.equal(offlineInvoke.isError, true);
    assert.equal((offlineInvoke.data.error as { code?: string }).code, "EDITOR_NOT_RUNNING");

    const offlineSync = await dynamicSync.syncNow();
    assert.equal(offlineSync.connected, false);
    assert.equal(offlineSync.registeredCount, 0);

    const listedOffline = await client.listTools();
    const offlineToolNames = listedOffline.tools.map((t) => t.name);
    assert.equal(offlineToolNames.includes("timeline_edit_timing_pin"), false);
    assert.ok(offlineToolNames.includes("list_editor_commands"));

    // Offline list_editor_commands scans Plugins/*/plugin.json provides.mcpCommands respecting .bamproject enabledPlugins
    const manifestFallback = await router.listEditorCommands({});
    assert.equal(manifestFallback.isError ?? false, false);
    assert.equal(manifestFallback.data.mode, "offline-cli");
    const fallbackCmds = manifestFallback.data.commands as Array<{ method: string; ownerPluginId: string }>;
    assert.equal(fallbackCmds.length, 4);
    assert.ok(fallbackCmds.every((c) => c.ownerPluginId === "com.bam.avatar"));

    const manifestWithDisabled = await router.listEditorCommands({ includeDisabled: true });
    const allFallbackCmds = manifestWithDisabled.data.commands as Array<{ method: string }>;
    assert.equal(allFallbackCmds.length, 5);
    assert.ok(allFallbackCmds.some((c) => c.method === "plugin.disabled_panel.ping"));

    await client.close();
    await server.close();
  } finally {
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});

test("DynamicToolSync adaptive mode exposes global commands and open-panel commands only", async () => {
  const projectRoot = await makeTempProjectWithPlugins();
  const bridge = new MockDynamicBridge(projectRoot);
  bridge.commands = [
    {
      method: "editor.ui.list_panels",
      summary: "List panels (global)",
      origin: "core",
      readOnly: true,
    },
    {
      method: "vfx.get_state",
      summary: "Inspect VFX panel",
      targetPanelId: "Composite VFX Editor",
      panelOpen: false,
      origin: "core",
      readOnly: true,
    },
    {
      method: "timeline.get_state",
      summary: "Inspect timeline panel",
      targetPanelId: "Animation Timeline",
      panelOpen: true,
      origin: "core",
      readOnly: true,
    },
  ];

  const config = makeConfig(projectRoot);
  const router = new BamToolRouter({
    config,
    bridge,
    offline: new OfflineCliClient(config),
  });
  const { server, dynamicSync } = createBamMcpServerWithSync(router, {
    exposureMode: "adaptive",
  });

  try {
    const sync1 = await dynamicSync.syncNow();
    assert.equal(sync1.connected, true);
    assert.deepEqual(dynamicSync.getRegisteredToolNames(), ["editor_ui_list_panels", "timeline_get_state"]);

    // Open VFX panel and close Timeline panel -> revision bumps -> tool set adapts automatically
    bridge.commands[1].panelOpen = true;
    bridge.commands[2].panelOpen = false;
    bridge.commandsRevision = 2;

    const sync2 = await dynamicSync.syncNow();
    assert.equal(sync2.changed, true);
    assert.deepEqual(sync2.added, ["vfx_get_state"]);
    assert.deepEqual(sync2.removed, ["timeline_get_state"]);
    assert.deepEqual(dynamicSync.getRegisteredToolNames(), ["editor_ui_list_panels", "vfx_get_state"]);

    await server.close();
  } finally {
    await fs.rm(projectRoot, { recursive: true, force: true });
  }
});
