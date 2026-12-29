import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { existsSync, mkdirSync, readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { Client } from "@modelcontextprotocol/sdk/client/index.js";
import { InMemoryTransport } from "@modelcontextprotocol/sdk/inMemory.js";
import { detectCapabilities } from "../dist/capabilities.js";
import { configFrom } from "../dist/config.js";
import { TaskManager } from "../dist/taskManager.js";
import { makeServer } from "../dist/tools.js";
import { fixture, tools, until } from "./helpers.mjs";

async function setup(t, mode) {
  const f = fixture();
  const trace = join(f.base, "calls");
  mkdirSync(trace);
  const mock = fileURLToPath(new URL("./compat-cli.mjs", import.meta.url));
  const program = { file: process.execPath, prefix: [mock, mode, trace] };
  const caps = await detectCapabilities(program);
  const manager = new TaskManager(configFrom({ CODEX_LOG_DIR: f.logs }), program, caps);
  const [a, b] = InMemoryTransport.createLinkedPair();
  const client = new Client({ name: "compat", version: "1" });
  t.after(async () => {
    await client.close();
    await manager.close();
    f.cleanup();
  });
  await makeServer(manager).connect(b);
  await client.connect(a);
  assert.deepEqual((await client.listTools()).tools.map(x => x.name).sort(), [...tools].sort());
  return {
    ...f,
    calls: () => readdirSync(trace).map(name => JSON.parse(readFileSync(join(trace, name), "utf8"))),
    async call(name, args = {}) {
      const reply = await client.callTool({ name: "codex_" + name, arguments: args });
      assert.deepEqual(reply.structuredContent, JSON.parse(reply.content[0].text));
      assert.equal(!!reply.isError, reply.structuredContent.status === "failed");
      return reply.structuredContent;
    },
  };
}

test("old CLI rejects only unsupported features before consuming a slot, start or log", async t => {
  const { cwd, logs, call, calls } = await setup(t, "old");
  const { cli } = await call("task_status");
  assert.match(cli.version, /0\.99\.0/);
  assert.equal(cli.commands.exec.available, true);
  assert.ok(cli.commands.exec.options.includes("--json"));
  assert.equal(cli.commands.fork.available, false);
  const prompt = "private test prompt";
  const session_id = randomUUID();
  for (const [name, args] of [
    ["fork", { session_id }], ["exec", { worktree: true }], ["exec", { effort: "low" }],
    ["exec", { subagents: false }], ["review", { title: "review" }],
  ]) {
    const rejected = await call(name, { cwd, prompt, ...args });
    assert.equal(rejected.status, "failed");
    assert.equal(rejected.error.code, "CLI_UNSUPPORTED");
    assert.equal(rejected.error.retryable, false);
    assert.ok(!JSON.stringify(rejected).includes(prompt));
  }
  const snapshot = await call("task_status");
  assert.equal(snapshot.available_slots, 3);
  assert.equal(snapshot.starts_last_hour, 0);
  assert.equal(snapshot.consecutive_failures, 0);
  assert.deepEqual(snapshot.tasks, []);
  assert.ok(!existsSync(logs));
  assert.ok(calls().every(args => args.includes("--version") || args.includes("--help")));
  const exec = await call("exec", { cwd, prompt, model: "mock", sandbox: "read-only" });
  assert.equal(exec.final_message, prompt);
  assert.deepEqual(calls().find(args => args.includes("--json")), [
    "exec", "--json", "--output-last-message", join(exec.log_path, "last.tmp"),
    "-m", "mock", "--sandbox", "read-only", "-",
  ]);
  // The same switch is supported on resume but missing from exec.
  assert.equal((await call("resume", { cwd, prompt, session_id, effort: "low" })).status, "completed");
  assert.equal((await call("review", { cwd })).status, "completed");
});

test("a missing sandbox switch never silently falls back to the CLI default", async t => {
  const { cwd, call, calls } = await setup(t, "no-sandbox");
  const result = await call("exec", { cwd, prompt: "inspect", sandbox: "read-only" });
  assert.equal(result.error.code, "CLI_UNSUPPORTED");
  assert.match(result.error.message, /--sandbox/);
  assert.ok(!calls().some(args => args.includes("--json")));
});

test("CLI probes run once, independently of task status and cancellation", async t => {
  const { cwd, call, calls } = await setup(t, "old");
  const startup = calls().map(args => args.join(" ")).sort();
  assert.ok(startup.includes("--version"));
  assert.ok(startup.includes("exec --help"));
  assert.equal(new Set(startup).size, startup.length);
  const task = await call("exec", { cwd, prompt: "hold", wait_seconds: 0 });
  assert.equal(task.status, "running");
  const { task_id } = task;
  await until(() => existsSync(join(cwd, "pids.json")));
  assert.equal((await call("task_status", { task_id })).status, "running");
  assert.equal((await call("task_cancel", { task_id })).status, "cancelled");
  assert.equal((await call("task_status")).starts_last_hour, 1);
  const after = calls();
  assert.equal(after.length, startup.length + 1);
  assert.deepEqual(after.filter(args => !args.includes("--json")).map(args => args.join(" ")).sort(), startup);
});

test("unrecognized CLI help stays unknown and lets the CLI handle requested switches", async t => {
  const { cwd, call } = await setup(t, "unknown");
  const { cli } = await call("task_status");
  assert.equal(cli.commands.exec.available, null);
  const result = await call("exec", { cwd, prompt: "inspect", effort: "high", sandbox: "read-only" });
  assert.equal(result.status, "completed");
  const { args } = JSON.parse(result.final_message);
  assert.ok(args.includes("--effort") && args.includes("high"));
  assert.ok(args.includes("-s") && args.includes("read-only"));
});

test("prerelease, parent help, CRLF and option-like description lines", async t => {
  const { cwd, call } = await setup(t, "mixed");
  const { cli } = await call("task_status");
  assert.equal(cli.version, "0.180.0-alpha.5.1");
  assert.equal(cli.commands.resume.available, null);
  assert.equal(cli.commands.fork.available, false);
  assert.equal(cli.commands.review.available, false);
  const result = await call("exec", { cwd, prompt: "test" });
  assert.equal(result.error.code, "CLI_UNSUPPORTED");
  assert.match(result.error.message, /--json/);
  assert.ok(!cli.commands.exec.options.includes("--effort"));
});

test("stalled probes time out together without disabling usable commands", { timeout: 9000 }, async t => {
  const { cwd, call } = await setup(t, "stalled");
  const { cli, starts_last_hour } = await call("task_status");
  assert.equal(cli.version, "0.99.0");
  assert.equal(starts_last_hour, 0);
  for (const command of Object.values(cli.commands)) assert.equal(command.available, null);
  assert.equal((await call("exec", { cwd, prompt: "ok" })).final_message, "ok");
});
