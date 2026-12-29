import { statSync } from "node:fs";
import { delimiter, dirname, extname, isAbsolute, join, resolve } from "node:path";
import { TaskError } from "./errors.js";

export interface Program {
  file: string;
  prefix?: string[];
}

function file(path: string) {
  return statSync(path, { throwIfNoEntry: false })?.isFile() ?? false;
}

export function onPath(name: string, path = process.env.PATH) {
  for (const entry of (path ?? "").split(delimiter)) {
    const dir = entry.trim().replace(/^"|"$/g, "");
    if (!isAbsolute(dir)) continue;
    const full = join(dir, name);
    if (file(full)) return full;
  }
}

// Never parse or execute cmd/PowerShell shim text. Resolve the official npm layout instead.
function fromShim(shim: string): Program | undefined {
  const dir = dirname(shim);
  const platform = "codex-win32-" + process.arch;
  const triple = (process.arch === "arm64" ? "aarch64" : "x86_64") + "-pc-windows-msvc";
  for (const packages of [join(dir, "node_modules"), resolve(dir, "..")]) {
    const owner = join(packages, "@openai", "codex");
    for (const root of [join(owner, "node_modules", "@openai", platform),
      join(packages, "@openai", platform), owner]) {
      const exe = join(root, "vendor", triple, "codex", "codex.exe");
      if (file(exe)) return { file: exe };
    }
    const js = join(owner, "bin", "codex.js");
    if (file(js)) return { file: process.execPath, prefix: [js] };
  }
}

export function resolveCodex(env = process.env): Program {
  const configured = env.CODEX_BIN?.trim();
  const win = process.platform === "win32";
  const local = env.LOCALAPPDATA && join(env.LOCALAPPDATA, "Programs", "OpenAI", "Codex", "bin", "codex.exe");
  const candidates = configured ? [configured] : win
    ? [local, onPath("codex.exe", env.PATH), onPath("codex.cmd", env.PATH), onPath("codex.ps1", env.PATH)]
    : [onPath("codex", env.PATH)];
  for (const path of candidates) {
    if (!path || !isAbsolute(path) || !file(path)) continue;
    if (!win || extname(path).toLowerCase() === ".exe") return { file: path };
    if (/\.(cmd|ps1)$/i.test(path)) {
      const program = fromShim(path);
      if (program) return program;
    }
  }
  throw new TaskError("CLI_NOT_FOUND", "Set CODEX_BIN to the absolute path of the official Codex executable");
}

// An independent CLI should not inherit desktop IPC handles or credentials from the MCP host.
export function cliEnv(): NodeJS.ProcessEnv {
  const env: NodeJS.ProcessEnv = { CODEX_CLI_MCP_CHILD: "1" };
  for (const key of [
    "PATH", "PATHEXT", "SYSTEMROOT", "SYSTEMDRIVE", "WINDIR", "COMSPEC", "PROGRAMFILES",
    "PROGRAMFILES(X86)", "PROGRAMDATA", "APPDATA", "LOCALAPPDATA", "HOMEDRIVE", "HOMEPATH",
    "USERPROFILE", "USERNAME", "USERDOMAIN", "PROCESSOR_ARCHITECTURE", "TEMP", "TMP", "TMPDIR",
    "HOME", "USER", "SHELL", "LANG", "LC_ALL", "CODEX_HOME", "PSModulePath", "COMPUTERNAME",
  ]) {
    const value = process.env[key];
    if (value !== undefined) env[key] = value;
  }
  return env;
}
