import { test } from "node:test";
import assert from "node:assert/strict";
import { mkdirSync, renameSync, unlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { configFrom } from "../dist/config.js";
import { Guardrails } from "../dist/guardrails.js";
import { LiveLimits } from "../dist/limits.js";
import { monitorDirectory } from "../dist/monitor.js";
import { TaskManager } from "../dist/taskManager.js";
import { fixture, mockCli, until } from "./helpers.mjs";

const encode = overrides => JSON.stringify({ version: 1, overrides });
const defaults = { maxConcurrency: 3, maxStarts: 60, timeout: 0, maxChars: 12000, threshold: 5, cooldown: 300 };

function setup(t) {
  const f = fixture();
  const file = join(f.base, "console-limits.json");
  const managers = [];
  t.after(async () => {
    await Promise.all(managers.map(manager => manager.close()));
    f.cleanup();
  });
  function start(env = {}) {
    const config = configFrom({ CODEX_LOG_DIR: f.logs, CODEX_ALLOWED_ROOTS: f.cwd, ...env });
    const manager = new TaskManager(config, { file: process.execPath, prefix: [mockCli] }, undefined, f.base);
    managers.push(manager);
    return manager;
  }
  function save(overrides) {
    writeFileSync(file + ".tmp", encode(overrides));
    renameSync(file + ".tmp", file);
  }
  return { ...f, file, save, start };
}

test("shared settings load at startup, survive restarts and reset to each instance's own environment", async t => {
  t.mock.timers.enable({ apis: ["setInterval"] });
  const { base, file, save, start } = setup(t);
  assert.equal(monitorDirectory({ LOCALAPPDATA: base }), join(base, "CodexCliMcp"));
  assert.equal(monitorDirectory({ LOCALAPPDATA: base, CODEX_MONITOR_DIR: base }), base);
  assert.equal(monitorDirectory({}), undefined);
  const env = { CODEX_MAX_CONCURRENCY: "7", CODEX_TASK_TIMEOUT_SECONDS: "15" };
  const baseline = { ...defaults, maxConcurrency: 7, timeout: 15 };
  const changes = { maxConcurrency: 2, timeout: 0 };
  save(changes);
  const a = start(env);
  const b = start();
  const original = { base: baseline, effective: { ...baseline, ...changes }, overrides: changes, error: false };
  assert.deepEqual(a.monitorSnapshot().limits, original);
  assert.equal(b.monitorSnapshot().max_concurrency, 2);
  assert.equal("limits" in await a.call("codex_task_status", {}), false);

  save({ maxConcurrency: 8, logDir: "forbidden" });
  t.mock.timers.tick(1000);
  assert.deepEqual(a.monitorSnapshot().limits, { ...original, error: true });
  save({ threshold: 2, maxStarts: 20, cooldown: 4 });
  t.mock.timers.tick(1000);
  assert.equal(a.monitorSnapshot().limits.error, false);
  assert.equal(a.monitorSnapshot().max_concurrency, 7);
  assert.equal(b.monitorSnapshot().max_concurrency, 3);
  assert.equal(b.monitorSnapshot().max_starts_per_hour, 20);
  const persisted = a.monitorSnapshot().limits;
  await a.close();
  const restarted = start(env);
  assert.deepEqual(restarted.monitorSnapshot().limits, persisted);
  save({});
  t.mock.timers.tick(1000);
  assert.deepEqual(a.monitorSnapshot().limits, persisted, "closed manager should stop polling");
  assert.deepEqual(restarted.monitorSnapshot().limits.effective, baseline);
  assert.deepEqual(b.monitorSnapshot().limits.effective, defaults);
  save(changes);
  t.mock.timers.tick(1000);
  assert.equal(restarted.monitorSnapshot().max_concurrency, 2);
  unlinkSync(file);
  t.mock.timers.tick(1000);
  assert.deepEqual(restarted.monitorSnapshot().limits, { base: baseline, effective: baseline, overrides: {}, error: false });
});

test("settings reject a whole invalid file, including non-files, bad encodings and unsupported keys", t => {
  const { file, base } = setup(t);
  const read = () => {
    const live = new LiveLimits(configFrom({}), base);
    live.close();
    return live.snapshot();
  };
  const valid = encode({ maxConcurrency: 2_000_000, maxChars: 1_000_000, timeout: 0 });
  writeFileSync(file, valid.padEnd(8192));
  assert.equal(read().effective.maxConcurrency, 2_000_000);
  const rejected = { base: defaults, effective: defaults, overrides: {}, error: true };
  for (const data of [
    "", "{", "null", "{}", '{"version":2,"overrides":{}}', '{"version":1,"overrides":{},"extra":1}',
    '{"version":1,"overrides":{"__proto__":2}}', encode([]), encode(null), encode({ allowedRoots: [] }),
    encode({ maxConcurrency: 0 }), encode({ maxStarts: "3" }), encode({ maxChars: 1_000_001 }),
    encode({ timeout: -1 }), encode({ timeout: 2_000_001 }), encode({ threshold: 1.5 }), encode({ cooldown: false }),
    valid.padEnd(8193), "\uFEFF" + valid, Buffer.concat([Buffer.from(valid), Buffer.from([0xff])]),
  ]) {
    writeFileSync(file, data);
    assert.deepEqual(read(), rejected, String(data).slice(0, 90));
  }
  unlinkSync(file);
  mkdirSync(file);
  assert.deepEqual(read(), rejected);
});

test("lowering concurrency drains existing jobs; timeout and output limits apply to new jobs", async t => {
  const { cwd, start, save } = setup(t);
  const manager = start();
  const other = join(cwd, "second");
  mkdirSync(other);
  const exec = (prompt, options) => manager.call("codex_exec", { cwd, prompt, ...options });
  const first = await exec("hold", { wait_seconds: 0 });
  const second = await exec("hold", { wait_seconds: 0, cwd: other });
  await until(() => manager.monitorSnapshot().tasks.filter(task => task.session_id).length === 2);
  save({ maxConcurrency: 1, timeout: 1, maxChars: 4 });
  await until(() => manager.monitorSnapshot().max_concurrency === 1);
  assert.equal(manager.monitorSnapshot().active_count, 2);
  assert.equal(manager.monitorSnapshot().available_slots, 0);
  assert.equal((await exec("rejected")).error.code, "CONCURRENCY_LIMIT");
  await manager.call("codex_task_cancel", { task_id: first.task_id });
  assert.equal((await exec("still rejected")).error.code, "CONCURRENCY_LIMIT");
  assert.equal(manager.monitorSnapshot().starts_last_hour, 2);
  save({ maxConcurrency: 2, timeout: 1, maxChars: 4 });
  await until(() => manager.monitorSnapshot().available_slots === 1);
  assert.equal((await exec("hold")).error.code, "TASK_TIMEOUT");
  assert.equal((await manager.call("codex_task_status", { task_id: second.task_id })).status, "running");
  await manager.call("codex_task_cancel", { task_id: second.task_id });
  assert.equal((await exec("abcdefgh")).final_message, "abcd");
  assert.equal(manager.monitorSnapshot().active_count, 0);
  assert.equal(manager.monitorSnapshot().starts_last_hour, 4);
});

test("a reduced hourly limit waits for enough starts to expire without clearing history", () => {
  const config = configFrom({});
  let now = 0;
  const guard = new Guardrails(config, () => now);
  for (let i = 0; i < 3; i++) {
    guard.enter();
    guard.leave("completed");
    now += 10_000;
  }
  config.maxStarts = 1;
  const blocked = seconds => assert.throws(() => guard.enter(),
    err => err.detail.code === "RATE_LIMIT" && err.detail.retry_after_seconds === seconds);
  blocked(3590);
  now = 3_600_000;
  blocked(20);
  now += 20_000;
  guard.enter();
  assert.equal(guard.snapshot().starts_last_hour, 1);
});

test("new thresholds apply on failure and new cooldowns preserve the existing deadline", () => {
  const config = configFrom({});
  let now = 0;
  const guard = new Guardrails(config, () => now);
  for (let i = 0; i < 3; i++) guard.enter();
  guard.leave("failed");
  config.threshold = 2;
  config.cooldown = 7;
  guard.leave("failed");
  config.cooldown = 15;
  assert.equal(guard.snapshot().cooldown_seconds, 7);
  now = 7000;
  guard.leave("failed");
  assert.equal(guard.snapshot().consecutive_failures, 1);
  guard.enter();
  guard.leave("failed");
  assert.equal(guard.snapshot().cooldown_seconds, 15);
});
