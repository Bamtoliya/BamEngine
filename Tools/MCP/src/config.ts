import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

export interface McpRuntimeConfig {
  projectRoot: string;
  engineRoot: string;
  bamToolPath: string | null;
  clientPath: string | null;
  bridgeTimeoutMs: number;
  cliTimeoutMs: number;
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

export function loadConfig(argv: string[] = process.argv.slice(2), env: NodeJS.ProcessEnv = process.env): McpRuntimeConfig {
  const argMap = new Map<string, string>();
  for (let i = 0; i < argv.length; ++i) {
    const token = argv[i];
    if (token.startsWith("--") && i + 1 < argv.length && !argv[i + 1].startsWith("--")) {
      argMap.set(token.slice(2), argv[i + 1]);
      ++i;
    }
  }

  const engineRoot = path.resolve(argMap.get("engine-root") ?? env.BAM_ENGINE_ROOT ?? defaultEngineRoot());
  const projectRoot = path.resolve(argMap.get("project") ?? env.BAM_PROJECT_ROOT ?? engineRoot);

  const bamToolPath = findBinary("BamTool", argMap.get("bamtool") ?? env.BAM_TOOL_PATH, engineRoot, projectRoot);
  const clientPath = findBinary("Client", argMap.get("client") ?? env.BAM_CLIENT_PATH, engineRoot, projectRoot);

  return {
    projectRoot,
    engineRoot,
    bamToolPath,
    clientPath,
    bridgeTimeoutMs: Number(env.BAM_BRIDGE_TIMEOUT_MS ?? 20000),
    cliTimeoutMs: Number(env.BAM_CLI_TIMEOUT_MS ?? 60000),
  };
}
