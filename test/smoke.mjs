// Explicit opt-in only. These three operations invoke the user's actual Codex CLI.
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { resolveCodex } from "../dist/program.js";
import { alive, codexTree, connect, expectTreeGone, fixture, repo, tools, until, win } from "./helpers.mjs";

const cli = resolveCodex();
console.log(cli.file, execFileSync(cli.file, [...(cli.prefix ?? []), "--version"],
  { encoding: "utf8", windowsHide: true }).trim());
const f = fixture();
const request = { cwd: f.cwd, sandbox: "read-only", ephemeral: true, subagents: false, effort: "low" };
let server;
try {
  repo(f.cwd);
  server = await connect(f, { CODEX_TASK_TIMEOUT_SECONDS: "120" });
  const { client, call, pid } = server;
  const list = await client.listTools();
  assert.deepEqual(list.tools.map(t => t.name).sort(), [...tools].sort());
  console.log("PASS tools/list", list.tools.length);
  const result = await call("codex_exec", {
    ...request, prompt: "Do not use any tools. Reply with exactly MCP_SMOKE_你好", wait_seconds: 90,
  });
  assert.equal(result.status, "completed", JSON.stringify(result));
  assert.match(result.session_id, /^[0-9a-f-]{36}$/i);
  assert.equal(result.final_message, "MCP_SMOKE_你好");
  assert.equal(result.log_path, join(f.logs, result.task_id));
  for (const name of ["stdout.jsonl", "stderr.log", "final.txt"]) assert.ok(existsSync(join(result.log_path, name)));
  assert.match(readFileSync(join(result.log_path, "stdout.jsonl"), "utf8"), /"thread.started"/);
  assert.ok(!JSON.stringify(result).includes("thread.started"));
  const snapshot = await call("codex_task_status");
  assert.equal(snapshot.tasks[0].task_id, result.task_id);
  assert.equal(snapshot.available_slots, 3);
  assert.equal(snapshot.starts_last_hour, 1);
  console.log("PASS ephemeral result/logs/status", result.session_id, result.final_message);

  for (const action of ["cancel", "disconnect"]) {
    const task = await call("codex_exec", {
      ...request, wait_seconds: 0,
      prompt: win
        ? "Run exactly one read-only PowerShell command Start-Sleep -Seconds 60 and wait for it to finish, then reply OK. No other commands, files or tools."
        : "Run exactly one command sleep 60 and wait for it to finish, then reply OK. No other commands or tools.",
    });
    assert.equal(task.status, "running", JSON.stringify(task));
    const path = join(task.log_path, "stdout.jsonl");
    const tree = await until(async () => {
      const current = await call("codex_task_status", { task_id: task.task_id });
      assert.equal(current.status, "running", JSON.stringify(current));
      if (!current.session_id || !existsSync(path)) return;
      const data = readFileSync(path, "utf8");
      if (!data.includes("command_execution")) return;
      const rows = await codexTree(pid);
      if (!rows.length || !alive(rows[0].pid)) return;
      if (!rows.some(p => /^(powershell|pwsh|sleep)(\.exe)?$/i.test(p.name) && alive(p.pid))) return;
      return rows;
    }, 65000, "live Codex process with descendants");
    console.log("Observed", action, tree.map(p => p.name + "/" + p.pid).join(" "));
    if (action === "cancel") {
      const cancelled = await call("codex_task_cancel", { task_id: task.task_id });
      assert.equal(cancelled.status, "cancelled", JSON.stringify(cancelled));
      assert.equal((await call("codex_task_status")).available_slots, 3);
      assert.ok(alive(pid));
    } else {
      await server.close();
      server = undefined;
    }
    await expectTreeGone(tree);
    console.log("PASS", action, "no residual descendants");
  }
  f.cleanup();
  console.log("PASS real MCP smoke");
} catch (err) {
  console.error("Smoke test files retained:", f.base);
  throw err;
} finally {
  if (server) await server.close();
}
