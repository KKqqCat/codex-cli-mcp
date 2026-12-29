import { test } from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { randomUUID } from "node:crypto";
import { existsSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Client } from "@modelcontextprotocol/sdk/client/index.js";
import { InMemoryTransport } from "@modelcontextprotocol/sdk/inMemory.js";
import { configFrom } from "../dist/config.js";
import { afterRun, beforeRun } from "../dist/git.js";
import { TaskManager } from "../dist/taskManager.js";
import { makeServer } from "../dist/tools.js";
import { entry, expectGone, fixture, git, mockCli, repo, treeFor, until } from "./helpers.mjs";

function setup(t, overrides = {}, program = { file: process.execPath, prefix: [mockCli] }) {
  const f = fixture();
  const config = { ...configFrom({ CODEX_LOG_DIR: f.logs, CODEX_ALLOWED_ROOTS: f.cwd }), ...overrides };
  const manager = new TaskManager(config, program);
  t.after(async () => {
    await manager.close();
    f.cleanup();
  });
  const call = manager.call.bind(manager);
  return { ...f, manager, call, exec: (prompt, rest = {}) => call("codex_exec", { prompt, cwd: f.cwd, ...rest }) };
}

test("real child process: safe stdin, long UTF-8 prompt, cwd, env, logs, truncation", async t => {
  const { exec, cwd } = setup(t, { maxChars: 1000 });
  const payload = ("你好🙂 \r\n $env:PATH & | ` %SYSTEMROOT% \" ' ").repeat(1000);
  const result = await exec(payload);
  assert.equal(result.status, "completed", JSON.stringify(result));
  assert.equal(result.truncated, true);
  assert.ok(result.final_message.length <= 1000);
  assert.ok(payload.startsWith(result.final_message));
  assert.ok(!JSON.stringify(result).includes("SECRET_INTERMEDIATE"));
  assert.equal(result.stats.commands, 1);
  assert.equal(result.stats.subagent_steps, 1);
  assert.equal(readFileSync(join(result.log_path, "final.txt"), "utf8"), payload);
  assert.ok(!existsSync(join(result.log_path, "last.tmp")));
  assert.match(readFileSync(join(result.log_path, "stdout.jsonl"), "utf8"), /SECRET_INTERMEDIATE/);
  assert.match(readFileSync(join(result.log_path, "stderr.log"), "utf8"), /mock diagnostic/);
  process.env.UNRELATED_TEST_VALUE = "must not be inherited";
  try {
    const inspected = JSON.parse((await exec("inspect")).final_message);
    assert.equal(inspected.marker, "1");
    assert.equal(inspected.inherited, undefined);
    assert.equal(inspected.cwd, cwd);
    assert.equal(inspected.args.at(-1), "-");
    assert.ok(!inspected.args.includes("inspect"));
  } finally { delete process.env.UNRELATED_TEST_VALUE; }
});

test("monitor preview is bounded and excludes the prompt body, results and raw events", async t => {
  const { exec, manager, call, cwd } = setup(t);
  const result = await exec("检查   增量构建\r\nPRIVATE_BODY", { ephemeral: true, model: "example", effort: "low", sandbox: "read-only" });
  const preview = manager.monitorSnapshot().tasks[0];
  assert.equal(preview.title, "检查 增量构建");
  assert.equal(preview.cwd, cwd);
  assert.equal(preview.task_id, result.task_id);
  assert.equal(preview.ephemeral, true);
  assert.deepEqual(preview.requested, { model: "example", effort: "low", sandbox: "read-only" });
  assert.equal(result.requested, undefined);
  assert.equal(preview.session_id, result.session_id);
  assert.equal(preview.log_path, result.log_path);
  assert.ok(preview.started_at > 0);
  assert.doesNotMatch(JSON.stringify(preview), /PRIVATE_BODY|SECRET_INTERMEDIATE|final_message/);
  assert.equal((await call("codex_task_status")).tasks[0].title, undefined);
  await exec("a".repeat(119) + "🙂尾部");
  assert.equal(manager.monitorSnapshot().tasks[1].title, "a".repeat(119));
});

test("completed, failed and cancelled tasks publish only their final local monitor previews", async t => {
  const { exec, manager, call } = setup(t);
  const completed = await exec("history preview\nPRIVATE_BODY", { ephemeral: true });
  const failed = await exec("turn.failed");
  const running = await exec("slow", { wait_seconds: 0 });
  assert.equal(running.status, "running");
  assert.ok(!existsSync(join(running.log_path, "task.json")));
  const cancelled = await call("codex_task_cancel", { task_id: running.task_id });
  assert.deepEqual([completed.status, failed.status, cancelled.status], ["completed", "failed", "cancelled"]);
  for (const task of [completed, failed, cancelled]) {
    const preview = manager.monitorSnapshot().tasks.find(v => v.task_id === task.task_id);
    const data = readFileSync(join(task.log_path, "task.json"), "utf8");
    assert.doesNotMatch(data, /PRIVATE_BODY|SECRET_INTERMEDIATE|final_message|stderr_tail|Mock turn failed/);
    assert.deepEqual(JSON.parse(data), JSON.parse(JSON.stringify({ version: 1, pid: process.pid, ...preview })));
    assert.ok(!existsSync(join(task.log_path, "task.json.tmp")));
    assert.ok(existsSync(join(task.log_path, ".codex-cli-mcp")));
  }
});

test("a failed preview write leaves the task result and retention marker intact", async t => {
  const { exec, call } = setup(t);
  const task = await exec("slow", { wait_seconds: 0 });
  writeFileSync(join(task.log_path, "task.json.tmp"), "occupied");
  const done = await call("codex_task_status", { task_id: task.task_id, wait_seconds: 5 });
  assert.equal(done.status, "completed");
  assert.equal(done.final_message, "slow");
  assert.ok(!existsSync(join(task.log_path, "task.json")));
  assert.ok(existsSync(join(task.log_path, ".codex-cli-mcp")));
});

test("zero timeout lets a task outlive its short wait and retain its slot until completion", async t => {
  const { exec, call } = setup(t, { maxConcurrency: 1, timeout: 0 });
  const first = await exec("slow", { wait_seconds: 0.03 });
  assert.equal(first.status, "running");
  const denied = await exec("ignore");
  assert.equal(denied.error.code, "CONCURRENCY_LIMIT");
  assert.ok(denied.error.retryable && denied.error.retry_after_seconds > 0);
  const snapshot = await call("codex_task_status");
  assert.equal(snapshot.available_slots, 0);
  assert.equal(snapshot.starts_last_hour, 1);
  assert.equal(snapshot.tasks[0].task_id, first.task_id);
  const done = await call("codex_task_status", { task_id: first.task_id, wait_seconds: 5 });
  assert.equal(done.status, "completed");
  assert.equal(done.final_message, "slow");
  assert.ok(done.elapsed_ms >= 400);
  assert.equal((await call("codex_task_cancel", { task_id: first.task_id })).status, "completed");
  assert.equal((await call("codex_task_status")).available_slots, 1);
});

test("locks include requested and live session IDs, release on completion", async t => {
  const { call, cwd } = setup(t);
  const session_id = randomUUID();
  const input = { cwd, session_id, prompt: "slow", wait_seconds: 0 };
  const task = await call("codex_resume", input);
  const other = await call("codex_fork", { ...input, session_id: session_id.toUpperCase() });
  assert.equal(other.error.code, "SESSION_BUSY");
  const { task_id } = task;
  assert.equal((await call("codex_task_status", { task_id, wait_seconds: 5 })).session_id, session_id);
  const fork = await call("codex_fork", { ...input, prompt: "forked", wait_seconds: 5 });
  assert.equal(fork.status, "completed");
  assert.notEqual(fork.session_id, session_id);
  const review = await call("codex_review", { cwd, uncommitted: true });
  assert.equal(review.final_message, "reviewed");
});

test("cancel and shutdown kill the entire mock process tree and release locks", async t => {
  for (const mode of ["cancel", "shutdown"]) {
    const { exec, manager, call, cwd } = setup(t);
    const { task_id } = await exec("hold", { wait_seconds: 0 });
    const pids = await until(() => existsSync(join(cwd, "pids.json")) && JSON.parse(readFileSync(join(cwd, "pids.json"), "utf8")));
    const active = await call("codex_task_status", { task_id });
    const session_id = active.session_id ?? await until(async () => (await call("codex_task_status", { task_id })).session_id);
    assert.equal((await call("codex_resume", { cwd, session_id, prompt: "test" })).error.code, "SESSION_BUSY");
    const waiting = call("codex_task_status", { task_id, wait_seconds: 30 });
    if (mode === "cancel") await call("codex_task_cancel", { task_id });
    else await manager.close();
    assert.equal((await waiting).status, "cancelled");
    await expectGone(pids);
    assert.equal((await call("codex_task_status")).available_slots, 3);
    if (mode === "shutdown") assert.equal((await exec("nope")).error.code, "SHUTTING_DOWN");
  }
});

test("SDK handshake attributes running and saved tasks per server, without changing MCP tool results", async t => {
  const { version } = JSON.parse(readFileSync(new URL("../package.json", import.meta.url), "utf8"));
  for (const [info, override, expected, omitNotification] of [
    [{ name: "antigravity" }, "", "Antigravity"],
    [{ name: "mcp-client", title: "Claude Code" }, "", "Claude Code"],
    [{ name: "gemini-cli" }, "", "Gemini CLI", true],
    [{ name: "Cursor" }, "测试代理", "测试代理"],
    [{ name: "node --token SECRET_INPUT" }, "", ""],
  ]) {
    const { cwd, manager } = setup(t, { clientName: override });
    const [a, b] = InMemoryTransport.createLinkedPair();
    if (omitNotification) {
      const send = a.send.bind(a);
      a.send = async msg => { if (msg.method !== "notifications/initialized") await send(msg); };
    }
    const client = new Client({ ...info, version: "1" });
    const server = makeServer(manager);
    await server.connect(b);
    assert.equal(manager.monitorSnapshot().client_name, override);
    await client.connect(a);
    t.after(() => client.close());
    assert.equal(client.getServerVersion().version, version);
    assert.equal(manager.monitorSnapshot().client_name, omitNotification ? override : expected);
    const call = async (name, args) => {
      const response = await client.callTool({ name, arguments: args });
      assert.doesNotMatch(JSON.stringify(response), /client_name|SECRET_INPUT/);
      return response.structuredContent;
    };
    const running = await call("codex_exec", { cwd, prompt: "slow", wait_seconds: 0 });
    assert.equal(running.status, "running");
    assert.equal(manager.monitorSnapshot().client_name, expected);
    assert.equal(manager.monitorSnapshot().tasks[0].client_name, expected);
    await call("codex_task_status", {});
    const done = await call("codex_task_cancel", { task_id: running.task_id });
    assert.equal(done.status, "cancelled");
    const data = readFileSync(join(done.log_path, "task.json"), "utf8");
    assert.doesNotMatch(data, /SECRET_INPUT/);
    assert.equal(JSON.parse(data).client_name, expected);
    assert.equal(JSON.parse(data).pid, process.pid);
    manager.setClientInfo({ name: "Cline" });
    assert.equal(manager.monitorSnapshot().tasks[0].client_name, expected);
  }
});

test("MCP cancellation during the initial wait stops the task and its descendants", async t => {
  const { cwd, manager, call } = setup(t);
  const [a, b] = InMemoryTransport.createLinkedPair();
  const server = makeServer(manager);
  const client = new Client({ name: "mock", version: "1" });
  await server.connect(b);
  await client.connect(a);
  t.after(() => client.close());
  const controller = new AbortController();
  const request = client.callTool({
    name: "codex_exec", arguments: { cwd, prompt: "hold", wait_seconds: 30 },
  }, undefined, { signal: controller.signal });
  const rejected = assert.rejects(request, /cancel initial wait/);
  const pidFile = join(cwd, "pids.json");
  const pids = await until(() => existsSync(pidFile) && JSON.parse(readFileSync(pidFile, "utf8")));
  const { task_id } = (await call("codex_task_status")).tasks[0];
  controller.abort("cancel initial wait");
  await rejected;
  const result = await call("codex_task_status", { task_id, wait_seconds: 5 });
  assert.equal(result.status, "cancelled");
  await expectGone(pids);
  const snapshot = await call("codex_task_status");
  assert.equal(snapshot.available_slots, 3);
  assert.equal(snapshot.consecutive_failures, 0);
});

test("pre-cancel skips admission, cancellation after handoff or during polling leaves the task running", async t => {
  const { call, cwd, manager } = setup(t);
  const args = { cwd, prompt: "hold", wait_seconds: 0 };
  const skipped = await call("codex_exec", args, AbortSignal.abort());
  assert.equal(skipped.status, "cancelled");
  assert.equal((await call("codex_task_status")).starts_last_hour, 0);

  const initial = new AbortController();
  const { task_id } = await call("codex_exec", args, initial.signal);
  initial.abort();
  const poll = new AbortController();
  const waiting = call("codex_task_status", { task_id, wait_seconds: 5 }, poll.signal);
  poll.abort();
  assert.equal((await waiting).status, "running");
  assert.equal(manager.monitorSnapshot().tasks[0].stopping, false);
  assert.equal((await call("codex_task_cancel", { task_id })).status, "cancelled");
});

test("absolute timeout kills mock children independently of wait_seconds", async t => {
  const { exec, call, cwd } = setup(t, { timeout: 1 });
  const task = await exec("hold", { wait_seconds: 0 });
  const done = await call("codex_task_status", { task_id: task.task_id, wait_seconds: 6 });
  assert.equal(done.status, "failed");
  assert.equal(done.error.code, "TASK_TIMEOUT");
  await expectGone(JSON.parse(readFileSync(join(cwd, "pids.json"), "utf8")));
  assert.equal((await call("codex_task_status")).consecutive_failures, 1);
});

test("CLI failures, missing output, fallback and circuit breaker", async t => {
  const { exec, call } = setup(t, { threshold: 3 });
  assert.equal((await exec("fallback")).final_message, "JSON fallback");
  assert.equal((await exec("empty")).error.code, "NO_RESULT");
  for (const prompt of ["fail", "turn.failed"]) {
    const v = await exec(prompt);
    assert.equal(v.error.code, "CLI_FAILED");
    assert.equal(v.error.message, "Mock turn failed");
    assert.ok(v.error.stderr_tail.endsWith("mock failure") && v.error.stderr_tail.length <= 1200);
  }
  assert.equal((await exec("rejected")).error.code, "CIRCUIT_OPEN");
  assert.equal((await call("codex_task_status")).starts_last_hour, 4);
});

test("invalid input is rejected before admission, spawn failure releases slot", async t => {
  const { exec, call } = setup(t, {}, { file: join(process.cwd(), "missing-program.exe") });
  assert.equal((await exec("x", { cwd: process.cwd() })).error.code, "CWD_NOT_ALLOWED");
  assert.equal((await exec("x", { wait_seconds: 123 })).error.code, "INVALID_ARGUMENT");
  assert.equal((await call("codex_task_status", { task_id: "unknown" })).error.code, "TASK_NOT_FOUND");
  assert.equal((await call("codex_task_status")).starts_last_hour, 0);
  assert.equal((await exec("x")).error.code, "SPAWN_FAILED");
  assert.equal((await call("codex_task_status")).available_slots, 3);
});

test("terminal history keeps only the most recent 50 entries", async t => {
  const { exec, call } = setup(t, { threshold: 100 }, { file: join(process.cwd(), "missing-program.exe") });
  // Missing binaries provide a fast failure; complete more tasks than the ring holds.
  const ids = [];
  for (let i = 0; i < 51; i++) {
    const task = await exec("x");
    assert.ok(task.task_id);
    ids.push(task.task_id);
  }
  const snapshot = await call("codex_task_status");
  assert.equal(snapshot.tasks.length, 50);
  assert.equal(snapshot.tasks[0].task_id, ids.at(-1));
  assert.equal((await call("codex_task_status", { task_id: ids[0] })).error.code, "TASK_NOT_FOUND");
});

test("recursion guard exits before serving stdio", () => {
  const result = spawnSync(process.execPath, [entry], {
    env: { ...process.env, CODEX_CLI_MCP_CHILD: "1" }, encoding: "utf8", windowsHide: true, timeout: 5000,
  });
  assert.equal(result.status, 1);
  assert.equal(result.stdout, "");
  assert.match(result.stderr, /Recursive/);
});

test("managed worktree selection matches owner, detached HEAD and changed files", async t => {
  const f = fixture();
  t.after(f.cleanup);
  repo(f.cwd);
  const job = { cwd: f.cwd, worktree: true };
  const start = await beforeRun(job);
  const ids = [randomUUID(), randomUUID()];
  for (const [i, id] of ids.entries()) {
    const path = join(f.base, "tree-" + i);
    git(f.cwd, "worktree", "add", "--quiet", "--detach", path);
    const dir = git(path, "rev-parse", "--absolute-git-dir");
    writeFileSync(join(dir, "codex-thread.json"), JSON.stringify({ version: 1, ownerThreadId: id }));
    writeFileSync(join(path, "task-" + i + ".txt"), "yes");
  }
  const result = await afterRun(job, start, ids[1], new Set());
  assert.equal(result.worktree_path, join(f.base, "tree-1"));
  assert.equal(result.branch, null);
  assert.equal(result.base_commit, start.head);
  assert.deepEqual(result.changed_files, ["task-1.txt"]);
  const unknown = await afterRun(job, start, randomUUID(), new Set());
  assert.equal(unknown.worktree_path, null);
  assert.ok(unknown.metadata_warning);
});

test("unchanged pre-existing dirty files are excluded from git fallback", async t => {
  const f = fixture();
  t.after(f.cleanup);
  repo(f.cwd);
  writeFileSync(join(f.cwd, "existing.txt"), "user work");
  const job = { cwd: f.cwd, worktree: false };
  const start = await beforeRun(job);
  renameSync(join(f.cwd, "hello.txt"), join(f.cwd, "你好.txt"));
  const result = await afterRun(job, start, undefined, new Set());
  assert.deepEqual(result.changed_files.sort(), ["hello.txt", "你好.txt"]);
});

test("PID reuse cannot attach older processes to a new parent", () => {
  const root = { pid: 8, born: 100 };
  const rows = [
    { pid: 9, born: 120, parent: 8 }, { pid: 10, born: 70, parent: 9 },
    { pid: 11, born: 140, parent: 10 }, { pid: 12, born: 140, parent: 9 },
  ];
  assert.deepEqual(treeFor(rows, root).map(item => item.pid), [8, 9, 12]);
});

test("MCP validation and throttling return structured errors without leaking switches or prompt text", async t => {
  const { manager, cwd } = setup(t, { maxStarts: 1 });
  const [a, b] = InMemoryTransport.createLinkedPair();
  const server = makeServer(manager);
  const client = new Client({ name: "mock", version: "1" });
  await server.connect(b);
  await client.connect(a);
  t.after(() => client.close());
  const { tools } = await client.listTools();
  assert.equal(tools.length, 6);
  assert.doesNotMatch(JSON.stringify(tools), /bypass|danger-full-access/);
  const call = args => client.callTool({ name: "codex_exec", arguments: { cwd, prompt: "safe", ...args } });
  const invalid = await call({ sandbox: "danger-full-access", prompt: "DO_NOT_ECHO" });
  assert.equal(invalid.isError, true);
  assert.equal(invalid.structuredContent.error.code, "INVALID_ARGUMENT");
  assert.ok(!JSON.stringify(invalid).includes("DO_NOT_ECHO"));
  const ok = await call({});
  assert.equal(ok.structuredContent.final_message, "safe");
  assert.deepEqual(JSON.parse(ok.content[0].text), ok.structuredContent);
  const limited = await call({});
  assert.equal(limited.isError, true);
  assert.equal(limited.structuredContent.error.code, "RATE_LIMIT");
  assert.ok(limited.structuredContent.error.retry_after_seconds > 0);
});
