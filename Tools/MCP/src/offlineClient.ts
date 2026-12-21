import { spawn } from "node:child_process";
import fs from "node:fs/promises";
import path from "node:path";

export interface SchemaQueryParams {
  component?: string;
  type?: string;
  query?: string;
}

export interface ListAssetsParams {
  subdir?: string;
  extension?: string;
  query?: string;
  limit?: number;
}

export interface RecentLogsParams {
  limit?: number;
  minLevel?: string;
}

export interface OfflineCaptureParams {
  scenePath?: string;
  outputPath?: string;
  frames?: number;
  width?: number;
  height?: number;
}

export interface IOfflineClient {
  getProjectRoot?(): string;
  setProjectRoot?(projectRoot: string): void;
  getComponentSchema(params: SchemaQueryParams): Promise<Record<string, unknown>>;
  listAssets(params: ListAssetsParams): Promise<Record<string, unknown>>;
  readAsset(assetPath: string): Promise<Record<string, unknown>>;
  writeAsset(assetPath: string, content: string, overwrite?: boolean): Promise<Record<string, unknown>>;
  getRecentLogs(params: RecentLogsParams): Promise<Record<string, unknown>>;
  validateScene(scenePath: string, strict?: boolean): Promise<Record<string, unknown>>;
  inspectScene(scenePath: string, entityId?: number, includeComponents?: boolean): Promise<Record<string, unknown>>;
  patchScene(scenePath: string, ops: Record<string, unknown>[], dryRun?: boolean): Promise<Record<string, unknown>>;
  captureViewport(params: OfflineCaptureParams): Promise<Record<string, unknown>>;
}

export function resolveInsideRoot(rootDir: string, requestedPath: string): string | null {
  const normalizedRoot = path.resolve(rootDir);
  const candidate = path.isAbsolute(requestedPath)
    ? path.resolve(requestedPath)
    : path.resolve(normalizedRoot, requestedPath);

  const rootCmp = process.platform === "win32" ? normalizedRoot.toLowerCase() : normalizedRoot;
  const candCmp = process.platform === "win32" ? candidate.toLowerCase() : candidate;
  const sep = path.sep;

  if (candCmp !== rootCmp && !candCmp.startsWith(rootCmp.endsWith(sep) ? rootCmp : rootCmp + sep)) {
    return null;
  }
  return candidate;
}

const MAX_TEXT_ASSET_BYTES = 2 * 1024 * 1024;

export function resolveInsideAssets(
  projectRoot: string,
  requestedPath: string
): { fullPath: string; relativePath: string; uri: string } {
  const assetRoot = path.resolve(projectRoot, "Assets");
  const trimmed = requestedPath.trim();
  const stripped = /^project:\/\//i.test(trimmed)
    ? trimmed.replace(/^project:\/\//i, "").replace(/^[/\\]+/, "")
    : trimmed;
  const normalizedInput = stripped.replaceAll("\\", "/");
  const resolved = resolveInsideRoot(assetRoot, normalizedInput);
  if (!resolved) {
    throw new Error("PATH_OUTSIDE_PROJECT: Asset path must stay inside the project Assets directory.");
  }
  const relativePath = path.relative(assetRoot, resolved).replaceAll("\\", "/");
  if (!relativePath || relativePath === ".") {
    throw new Error("INVALID_ASSET_PATH: Asset path must point to a file inside Assets/.");
  }
  return { fullPath: resolved, relativePath, uri: `Project://${relativePath}` };
}

const LOG_LEVEL_RANK: Record<string, number> = {
  trace: 0,
  info: 1,
  warn: 2,
  warning: 2,
  error: 3,
  fatal: 4,
};

function runProcess(
  executable: string,
  args: string[],
  stdinText: string | null,
  timeoutMs: number
): Promise<{ exitCode: number; stdout: string; stderr: string }> {
  return new Promise((resolve, reject) => {
    const child = spawn(executable, args, {
      stdio: ["pipe", "pipe", "pipe"],
      windowsHide: true,
    });

    let stdout = "";
    let stderr = "";
    let timedOut = false;

    const timer = setTimeout(() => {
      timedOut = true;
      child.kill();
    }, timeoutMs);

    child.stdout.setEncoding("utf8");
    child.stderr.setEncoding("utf8");
    child.stdout.on("data", (chunk: string) => {
      stdout += chunk;
    });
    child.stderr.on("data", (chunk: string) => {
      stderr += chunk;
    });

    child.on("error", (err) => {
      clearTimeout(timer);
      reject(err);
    });

    child.on("close", (code) => {
      clearTimeout(timer);
      if (timedOut) {
        reject(new Error(`Process '${executable}' timed out after ${timeoutMs} ms.`));
        return;
      }
      resolve({ exitCode: code ?? -1, stdout, stderr });
    });

    if (stdinText !== null) {
      child.stdin.write(stdinText, "utf8");
    }
    child.stdin.end();
  });
}

function parseJsonFromStdout(stdout: string, stderr: string, toolName: string): Record<string, unknown> {
  const trimmed = stdout.trim();
  if (!trimmed) {
    throw new Error(`${toolName} produced empty stdout. stderr: ${stderr.slice(0, 400)}`);
  }
  try {
    return JSON.parse(trimmed) as Record<string, unknown>;
  } catch {
    // Some engine initialization logs could occasionally appear before the JSON block.
    const firstBrace = trimmed.indexOf("{");
    const lastBrace = trimmed.lastIndexOf("}");
    if (firstBrace >= 0 && lastBrace > firstBrace) {
      return JSON.parse(trimmed.slice(firstBrace, lastBrace + 1)) as Record<string, unknown>;
    }
    throw new Error(`${toolName} output is not valid JSON. stdout: ${trimmed.slice(0, 300)}`);
  }
}

export class OfflineCliClient implements IOfflineClient {
  private projectRoot: string;
  private readonly engineRoot: string;
  private readonly bamToolPath: string | null;
  private readonly clientPath: string | null;
  private readonly cliTimeoutMs: number;

  getProjectRoot(): string {
    return this.projectRoot;
  }

  setProjectRoot(projectRoot: string): void {
    this.projectRoot = path.resolve(projectRoot);
  }

  constructor(options: {
    projectRoot: string;
    engineRoot: string;
    bamToolPath: string | null;
    clientPath: string | null;
    cliTimeoutMs?: number;
  }) {
    this.projectRoot = options.projectRoot;
    this.engineRoot = options.engineRoot;
    this.bamToolPath = options.bamToolPath;
    this.clientPath = options.clientPath;
    this.cliTimeoutMs = options.cliTimeoutMs ?? 60000;
  }

  private async findSchemaPath(): Promise<string> {
    const candidates = [
      path.join(this.projectRoot, "Config", "engine-schema.json"),
      path.join(this.engineRoot, "Config", "engine-schema.json"),
    ];
    for (const candidate of candidates) {
      try {
        await fs.access(candidate);
        return candidate;
      } catch {
        // try next
      }
    }
    throw new Error("SCHEMA_NOT_FOUND: engine-schema.json was not found in project or engine Config directory.");
  }

  async getComponentSchema(params: SchemaQueryParams): Promise<Record<string, unknown>> {
    const schemaPath = await this.findSchemaPath();
    const raw = await fs.readFile(schemaPath, "utf8");
    const doc = JSON.parse(raw) as {
      types?: Array<Record<string, unknown>>;
      enums?: Array<Record<string, unknown>>;
    };
    const types = Array.isArray(doc.types) ? doc.types : [];
    const enums = Array.isArray(doc.enums) ? doc.enums : [];

    const exactTarget = params.component ?? params.type;
    if (exactTarget) {
      const targetLower = exactTarget.toLowerCase();
      const found = types.find((t) => {
        const q = typeof t.qualifiedName === "string" ? t.qualifiedName.toLowerCase() : "";
        const n = typeof t.name === "string" ? t.name.toLowerCase() : "";
        return q === targetLower || n === targetLower;
      });
      if (!found) {
        const enumFound = enums.find((e) => {
          const q = typeof e.qualifiedName === "string" ? e.qualifiedName.toLowerCase() : "";
          const n = typeof e.name === "string" ? e.name.toLowerCase() : "";
          return q === targetLower || n === targetLower;
        });
        if (enumFound) {
          return { schemaPath, enum: enumFound };
        }
        throw new Error(`TYPE_NOT_FOUND: Type '${exactTarget}' was not found in engine-schema.json.`);
      }
      return { schemaPath, type: found };
    }

    if (params.query) {
      const needle = params.query.toLowerCase();
      const matches = types.filter((t) => {
        const q = typeof t.qualifiedName === "string" ? t.qualifiedName.toLowerCase() : "";
        return q.includes(needle);
      });
      return { schemaPath, count: matches.length, matches };
    }

    const components = types
      .filter((t) => t.isComponent === true && typeof t.qualifiedName === "string")
      .map((t) => t.qualifiedName as string);
    return {
      schemaPath,
      typeCount: types.length,
      enumCount: enums.length,
      componentCount: components.length,
      components,
    };
  }

  async listAssets(params: ListAssetsParams): Promise<Record<string, unknown>> {
    const assetRoot = path.join(this.projectRoot, "Assets");
    let scanRoot = assetRoot;
    if (params.subdir && params.subdir.length > 0) {
      const safe = resolveInsideRoot(assetRoot, params.subdir);
      if (!safe) {
        throw new Error("PATH_OUTSIDE_PROJECT: Requested subdir escapes the project Assets directory.");
      }
      scanRoot = safe;
    }

    const extLower = params.extension ? params.extension.toLowerCase() : "";
    const queryLower = params.query ? params.query.toLowerCase() : "";
    const limit = Math.max(1, Math.min(1000, params.limit ?? 200));

    const results: Array<{ uri: string; relativePath: string; sizeBytes: number }> = [];
    let truncated = false;

    async function walk(dir: string): Promise<void> {
      const entries = await fs.readdir(dir, { withFileTypes: true });
      for (const entry of entries) {
        if (truncated) return;
        const full = path.join(dir, entry.name);
        if (entry.isDirectory()) {
          await walk(full);
          continue;
        }
        if (!entry.isFile()) continue;

        const rel = path.relative(assetRoot, full).replaceAll("\\", "/");
        if (extLower && !rel.toLowerCase().endsWith(extLower)) continue;
        if (queryLower && !rel.toLowerCase().includes(queryLower)) continue;

        if (results.length >= limit) {
          truncated = true;
          return;
        }
        const stat = await fs.stat(full);
        results.push({ uri: `Project://${rel}`, relativePath: rel, sizeBytes: stat.size });
      }
    }

    try {
      await walk(scanRoot);
    } catch (err) {
      throw new Error(`DIRECTORY_NOT_FOUND: ${(err as Error).message}`);
    }

    results.sort((a, b) => a.relativePath.localeCompare(b.relativePath));
    return { count: results.length, truncated, assets: results };
  }

  async readAsset(assetPath: string): Promise<Record<string, unknown>> {
    const { fullPath, relativePath, uri } = resolveInsideAssets(this.projectRoot, assetPath);
    let stat: Awaited<ReturnType<typeof fs.stat>>;
    try {
      stat = await fs.stat(fullPath);
    } catch (err) {
      if ((err as NodeJS.ErrnoException).code === "ENOENT") {
        throw new Error(`ASSET_NOT_FOUND: Asset '${uri}' does not exist.`);
      }
      throw err;
    }
    if (!stat.isFile()) {
      throw new Error(`ASSET_NOT_FOUND: '${uri}' is not a regular file.`);
    }
    if (stat.size > MAX_TEXT_ASSET_BYTES) {
      throw new Error(
        `ASSET_TOO_LARGE: Asset '${uri}' is ${stat.size} bytes (max ${MAX_TEXT_ASSET_BYTES} bytes).`
      );
    }
    const content = await fs.readFile(fullPath, "utf8");
    return { ok: true, uri, relativePath, sizeBytes: stat.size, content };
  }

  async writeAsset(assetPath: string, content: string, overwrite = true): Promise<Record<string, unknown>> {
    const { fullPath, relativePath, uri } = resolveInsideAssets(this.projectRoot, assetPath);
    if (relativePath.toLowerCase().endsWith(".json")) {
      try {
        JSON.parse(content);
      } catch (err) {
        throw new Error(`INVALID_JSON: ${(err as Error).message}`);
      }
    }

    let existed = false;
    try {
      const stat = await fs.stat(fullPath);
      if (!stat.isFile()) {
        throw new Error(`ASSET_WRITE_FAILED: Target '${uri}' exists and is not a regular file.`);
      }
      existed = true;
    } catch (err) {
      if ((err as NodeJS.ErrnoException).code !== "ENOENT") {
        throw err;
      }
    }

    if (existed && !overwrite) {
      throw new Error(`ASSET_ALREADY_EXISTS: Asset '${uri}' already exists and overwrite is false.`);
    }

    const dir = path.dirname(fullPath);
    await fs.mkdir(dir, { recursive: true });
    const tempPath = path.join(
      dir,
      `.${path.basename(fullPath)}.${process.pid}.${Date.now()}.${Math.random().toString(16).slice(2)}.tmp`
    );
    try {
      await fs.writeFile(tempPath, content, "utf8");
      await fs.rename(tempPath, fullPath);
    } catch (err) {
      await fs.rm(tempPath, { force: true }).catch(() => {});
      throw err;
    }

    const sizeBytes = Buffer.byteLength(content, "utf8");
    return { ok: true, uri, relativePath, sizeBytes, created: !existed };
  }

  async getRecentLogs(params: RecentLogsParams): Promise<Record<string, unknown>> {
    const limit = Math.max(1, Math.min(500, params.limit ?? 100));
    const minRank = LOG_LEVEL_RANK[(params.minLevel ?? "trace").toLowerCase()] ?? 0;

    const logsDir = path.join(this.projectRoot, "Logs");
    let targetLog: string | null = null;
    try {
      const entries = await fs.readdir(logsDir, { withFileTypes: true });
      const logFiles = entries.filter((e) => e.isFile() && e.name.toLowerCase().endsWith(".log"));
      if (logFiles.length > 0) {
        const stats = await Promise.all(
          logFiles.map(async (f) => {
            const full = path.join(logsDir, f.name);
            const st = await fs.stat(full);
            return { full, mtimeMs: st.mtimeMs };
          })
        );
        stats.sort((a, b) => b.mtimeMs - a.mtimeMs);
        targetLog = stats[0].full;
      }
    } catch {
      return { logFile: null, count: 0, entries: [] };
    }

    if (!targetLog) {
      return { logFile: null, count: 0, entries: [] };
    }

    const content = await fs.readFile(targetLog, "utf8");
    const lines = content.split(/\r?\n/).filter((line) => line.trim().length > 0);
    const lineRegex = /^\[([^\]]+)\]\[([^\]]+)\]\[([^\]]+)\]\[([^\]]+)\](?:\[Thread:[^\]]+\])?\s*(.*)$/;

    const parsed: Array<Record<string, unknown>> = [];
    for (const line of lines) {
      const m = lineRegex.exec(line);
      if (m) {
        const level = m[2];
        const rank = LOG_LEVEL_RANK[level.toLowerCase()] ?? 1;
        if (rank < minRank) continue;
        parsed.push({
          timestamp: m[1],
          level,
          source: m[3],
          category: m[4],
          message: m[5],
        });
      } else if (minRank <= 1) {
        parsed.push({ level: "Info", message: line });
      }
    }

    const sliced = parsed.slice(-limit);
    return { logFile: targetLog, count: sliced.length, entries: sliced };
  }

  private requireBamTool(): string {
    if (!this.bamToolPath) {
      throw new Error(
        "BAMTOOL_NOT_FOUND: BamTool executable was not found. Set BAM_TOOL_PATH or build the BamTool target."
      );
    }
    return this.bamToolPath;
  }

  async validateScene(scenePath: string, strict = false): Promise<Record<string, unknown>> {
    const exe = this.requireBamTool();
    const args = ["validate-scene", "--project", this.projectRoot, "--scene", scenePath];
    if (strict) args.push("--strict");
    const res = await runProcess(exe, args, null, this.cliTimeoutMs);
    return parseJsonFromStdout(res.stdout, res.stderr, "BamTool validate-scene");
  }

  async inspectScene(scenePath: string, entityId?: number, includeComponents = false): Promise<Record<string, unknown>> {
    const exe = this.requireBamTool();
    const args = ["inspect-scene", "--project", this.projectRoot, "--scene", scenePath];
    if (entityId !== undefined) args.push("--entity", String(entityId));
    if (includeComponents) args.push("--components");
    const res = await runProcess(exe, args, null, this.cliTimeoutMs);
    return parseJsonFromStdout(res.stdout, res.stderr, "BamTool inspect-scene");
  }

  async patchScene(scenePath: string, ops: Record<string, unknown>[], dryRun = false): Promise<Record<string, unknown>> {
    const exe = this.requireBamTool();
    const args = ["patch-scene", "--project", this.projectRoot, "--scene", scenePath, "--ops", "-"];
    if (dryRun) args.push("--dry-run");
    const stdinPayload = JSON.stringify({ ops });
    const res = await runProcess(exe, args, stdinPayload, this.cliTimeoutMs);
    return parseJsonFromStdout(res.stdout, res.stderr, "BamTool patch-scene");
  }

  async captureViewport(params: OfflineCaptureParams): Promise<Record<string, unknown>> {
    if (!this.clientPath) {
      throw new Error(
        "CLIENT_NOT_FOUND: Client executable was not found. Set BAM_CLIENT_PATH or build the Client target."
      );
    }

    const requestedOut = params.outputPath ?? path.join("Saved", "Screenshots", "mcp_offline_capture.png");
    const resolvedOut = resolveInsideRoot(this.projectRoot, requestedOut);
    if (!resolvedOut) {
      throw new Error("PATH_OUTSIDE_PROJECT: Screenshot output path must stay inside the active project root.");
    }
    await fs.mkdir(path.dirname(resolvedOut), { recursive: true });

    const logJsonPath = resolvedOut.replace(/\.png$/i, "") + ".log.json";
    const frames = Math.max(1, Math.min(300, params.frames ?? 15));
    const width = Math.max(64, Math.min(3840, params.width ?? 1280));
    const height = Math.max(64, Math.min(2160, params.height ?? 720));

    const args = [
      "--project",
      this.projectRoot,
      "--frames",
      String(frames),
      "--width",
      String(width),
      "--height",
      String(height),
      "--screenshot",
      resolvedOut,
      "--log-json",
      logJsonPath,
      "--exit",
    ];
    if (params.scenePath) {
      args.push("--scene", params.scenePath);
    }

    const res = await runProcess(this.clientPath, args, null, this.cliTimeoutMs);

    let logSummary: Record<string, unknown> | null = null;
    try {
      const logRaw = await fs.readFile(logJsonPath, "utf8");
      logSummary = JSON.parse(logRaw) as Record<string, unknown>;
    } catch {
      // ignore if Client exited before writing log summary
    }

    if (res.exitCode !== 0) {
      throw new Error(
        `CLIENT_CAPTURE_FAILED (exit=${res.exitCode}): ${
          logSummary ? JSON.stringify(logSummary) : res.stderr.slice(0, 400)
        }`
      );
    }

    const stat = await fs.stat(resolvedOut);
    return {
      ok: true,
      path: resolvedOut,
      width,
      height,
      bytes: stat.size,
      logSummary,
    };
  }
}
