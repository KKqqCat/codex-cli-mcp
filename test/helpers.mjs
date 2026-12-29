import assert from "node:assert/strict";
import { execFile, execFileSync } from "node:child_process";
import { mkdtempSync, mkdirSync, realpathSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join } from "node:path";
import { setTimeout as delay } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";
import { Client } from "@modelcontextprotocol/sdk/client/index.js";
import { StdioClientTransport } from "@modelcontextprotocol/sdk/client/stdio.js";
import { resolveCodex } from "../dist/program.js";

export const win = process.platform === "win32";
export const entry = fileURLToPath(new URL("../dist/index.js", import.meta.url));
export const mockCli = fileURLToPath(new URL("./mock-cli.mjs", import.meta.url));
export const tools = [
  "codex_exec", "codex_resume", "codex_fork", "codex_review", "codex_task_status", "codex_task_cancel",
];

export function fixture() {
  const tmp = realpathSync.native(tmpdir());
  const base = mkdtempSync(join(tmp, "codex-mcp-test-"));
  const cwd = join(base, "中文 项目 & [stdio]");
  const logs = join(base, "日志 & logs");
  mkdirSync(cwd);
  return {
    cwd, logs, base,
    cleanup() {
      assert.equal(dirname(realpathSync.native(base)), tmp);
      assert.match(basename(base), /^codex-mcp-test-[a-zA-Z0-9]+$/);
      rmSync(base, { recursive: true, force: true, maxRetries: 4, retryDelay: 200 });
    },
  };
}

export function git(cwd, ...args) {
  return execFileSync("git", args, { cwd, encoding: "utf8", windowsHide: true }).trim();
}

export function repo(cwd) {
  git(cwd, "init", "-q", "-b", "main");
  writeFileSync(join(cwd, "hello.txt"), win ? "你好\r\n" : "你好\n");
  git(cwd, "add", "hello.txt");
  git(cwd, "-c", "user.email=test@localhost", "-c", "user.name=Test", "-c", "commit.gpgSign=false",
    "commit", "-qm", "Test fixture");
}

export async function connect(f, env = {}) {
  const cli = resolveCodex();
  const transport = new StdioClientTransport({
    command: process.execPath, args: [entry], stderr: "pipe",
    env: {
      ...(!cli.prefix ? { CODEX_BIN: cli.file } : {}),
      ...(process.env.CODEX_BIN ? { CODEX_BIN: process.env.CODEX_BIN } : {}),
      CODEX_LOG_DIR: f.logs,
      CODEX_MONITOR_DIR: join(f.base, "monitor"),
      CODEX_ALLOWED_ROOTS: f.cwd,
      ...(process.env.CODEX_HOME ? { CODEX_HOME: process.env.CODEX_HOME } : {}),
      ...env,
    },
  });
  let stderr = "";
  transport.stderr.on("data", chunk => { stderr = (stderr + chunk.toString()).slice(-2048); });
  const client = new Client({ name: "codex-mcp-test", version: "1.0.0" });
  const protocolErrors = [];
  client.onerror = err => protocolErrors.push(err.message);
  try {
    await client.connect(transport);
  } catch (err) {
    await transport.close();
    throw new Error(String(err) + " " + stderr);
  }
  const pid = transport.pid;
  return {
    pid, client, protocolErrors,
    async call(name, args = {}) {
      const result = await client.callTool({ name, arguments: args }, undefined, { timeout: 135_000 });
      assert.deepEqual(result.structuredContent, JSON.parse(result.content[0].text));
      assert.equal(!!result.isError, result.structuredContent.status === "failed");
      return result.structuredContent;
    },
    async close() {
      await client.close();
      await expectGone([pid]);
      assert.deepEqual(protocolErrors, [], stderr);
    },
  };
}

export async function until(fn, ms = 10000, note = "condition") {
  const deadline = Date.now() + ms;
  do {
    const value = await fn();
    if (value) return value;
    await delay(100);
  } while (Date.now() < deadline);
  throw new Error("Timed out waiting for " + note);
}

export function alive(pid) {
  try { process.kill(pid, 0); return true; }
  catch (e) { if (e.code === "ESRCH") return false; throw e; }
}

export async function expectGone(pids) {
  await until(() => pids.every(pid => !alive(pid)), 5000, "process exit " + pids.join(","));
}

async function processes() {
  const run = promisify(execFile);
  let rows;
  if (win) {
    const shell = join(process.env.SYSTEMROOT, "System32", "WindowsPowerShell", "v1.0", "powershell.exe");
    const { stdout } = await run(shell, ["-NoProfile", "-NonInteractive", "-Command",
      "Get-CimInstance Win32_Process -Property Name,ProcessId,ParentProcessId,CreationDate | Select-Object Name,ProcessId,ParentProcessId,@{N='Born';E={$_.CreationDate.ToUniversalTime().ToFileTimeUtc().ToString()}} | ConvertTo-Json -Compress",
    ], { windowsHide: true, timeout: 10000 });
    rows = JSON.parse(stdout).map(p => ({
      name: p.Name, pid: p.ProcessId, parent: p.ParentProcessId, born: BigInt(p.Born ?? 0),
    }));
  } else {
    const { stdout } = await run("ps", ["-A", "-o", "pid=,ppid=,comm="]);
    rows = stdout.trim().split("\n").map(line => {
      const [pid, ppid, name] = line.trim().split(/\s+/);
      return { pid: +pid, parent: +ppid, name };
    });
  }
  return rows;
}

// Windows can reuse an exited parent's PID while its old children are still alive.
export function treeFor(rows, root) {
  const found = new Map([[root.pid, root]]);
  for (const parent of found.values()) {
    for (const row of rows) {
      if (row.parent === parent.pid && !(row.born < parent.born)) found.set(row.pid, row);
    }
  }
  return [...found.values()];
}

export async function codexTree(serverPid) {
  const rows = await processes();
  const server = rows.find(p => p.pid === serverPid);
  const root = server && rows.find(p => p.parent === server.pid && !(p.born < server.born)
    && /^(codex|node)(\.exe)?$/i.test(p.name));
  return root ? treeFor(rows, root) : [];
}

export async function expectTreeGone(tree) {
  await until(async () => {
    const rows = await processes();
    return tree.every(old => !rows.some(p => p.pid === old.pid && p.born === old.born)
      && treeFor(rows, old).length === 1);
  }, 7000, "process tree exit " + tree.map(p => p.pid).join(","));
}
