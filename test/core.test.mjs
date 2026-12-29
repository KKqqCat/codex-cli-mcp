import { test } from "node:test";
import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { existsSync, mkdirSync, symlinkSync, writeFileSync } from "node:fs";
import { join, delimiter } from "node:path";
import { detectClientName } from "../dist/clientName.js";
import { checkCwd, configFrom } from "../dist/config.js";
import { cliFailure } from "../dist/codexRunner.js";
import { clip, EventParser } from "../dist/eventParser.js";
import { Guardrails } from "../dist/guardrails.js";
import { createLog, markFinished, pruneLogs } from "../dist/logs.js";
import { resolveCodex } from "../dist/program.js";
import { buildArgs, parseRequest } from "../dist/requests.js";
import { fixture, win } from "./helpers.mjs";

const cwd = process.cwd();
const session_id = randomUUID();
const output = join(cwd, "中文 & space", "last.tmp");
const basic = { cwd, prompt: "中文 & long" };
const validate = (name, args) => parseRequest("codex_" + name, args);
const build = (name, args) => buildArgs(validate(name, args), output);
const code = expected => err => err.detail?.code === expected;

test("client attribution matches exact aliases, never raw SDK names or arbitrary fragments", () => {
  for (const [name, label] of [
    ["Google-Antigravity", "Antigravity"], ["claude-code", "Claude Code"], ["ClaudeDesktop", "Claude Desktop"],
    ["gemini_cli_mcp_client", "Gemini CLI"], ["cursor-vscode", "Cursor"], ["Visual Studio Code", "VS Code"],
    ["cline", "Cline"], ["Roo-Code", "Roo Code"], ["windsurf", "Windsurf"],
    ["github-copilot-chat", "GitHub Copilot"], ["mcp-inspector", "MCP Inspector"],
  ]) assert.equal(detectClientName({ name }), label);
  assert.equal(detectClientName({ name: "Cursor", title: "VSCode" }), "Cursor");
  assert.equal(detectClientName({ name: "mcp-client", title: "Gemini CLI" }), "Gemini CLI");
  assert.equal(detectClientName(), "");
  for (const name of ["claude", "mcp-client", "TypeScript SDK", "Google", "some-cline-plugin", "cursor --token sk-abc",
    "C:\\apps\\Claude Code", "<img src=x>", '{"name":"Cursor"}', "Unknown App", "A".repeat(5000)]) {
    assert.equal(detectClientName({ name, title: name }), "");
  }
});

test("local client overrides accept bounded labels and discard unsafe metadata", () => {
  const label = CODEX_MCP_CLIENT_NAME => configFrom({ CODEX_MCP_CLIENT_NAME }).clientName;
  assert.equal(label("  代理 A-1.2  "), "代理 A-1.2");
  assert.equal(label("claude_code"), "Claude Code");
  for (const value of [undefined, "", "0x100", "x".repeat(33), "a\u202eb", "a\nb", "<b>IDE</b>", "C:\\apps",
    "../test", "abc --token", "abc 123=secret", '{"name":"x"}', "sk-SECRET", "ghp_abc", "Bearer TOKEN",
    "proxy-sk-abc", "api-key abc", "全部来源", " 未知来源 "]) {
    assert.equal(label(value), "");
  }
});

test("exec defaults and safe stdin, workspace, model, effort and switch arguments", () => {
  assert.deepEqual(build("exec", basic), ["exec", "--json", "-o", output, "-s", "workspace-write", "-"]);
  assert.equal(validate("exec", basic).wait_seconds, 30);
  assert.equal(validate("task_status", {}).wait_seconds, 0);
  const args = build("exec", { ...basic, ephemeral: true, sandbox: "read-only", model: "model name",
    subagents: false, effort: "xhigh", skip_git_repo_check: true });
  assert.deepEqual(args, ["exec", "--json", "-o", output, "--model", "model name", "--effort",
    "xhigh", "-s", "read-only", "--ephemeral", "--no-subagents", "--skip-git-repo-check", "-"]);
  assert.deepEqual(build("exec", { ...basic, subagents: true, worktree: true }).slice(-3),
    ["--subagents", "--worktree", "-"]);
});

test("resume and fork accept only supported switches before UUID and stdin", () => {
  const data = { ...basic, session_id, effort: "medium", skip_git_repo_check: true };
  assert.deepEqual(build("resume", data), ["exec", "resume", "--json", "-o", output,
    "--effort", "medium", "--skip-git-repo-check", session_id, "-"]);
  assert.deepEqual(build("fork", { ...data, worktree: true }), ["exec", "fork", "--json", "-o", output,
    "--effort", "medium", "--worktree", "--skip-git-repo-check", session_id, "-"]);
  for (const field of [{ subagents: true }, { sandbox: "read-only" }, { worktree: true }, { session_id: "--last" }]) {
    assert.throws(() => validate("resume", { ...data, ...field }), code("INVALID_ARGUMENT"));
  }
});

test("review supports selectors, title and stdin with mutually exclusive targeting", () => {
  assert.deepEqual(build("review", { cwd }), ["exec", "review", "--json", "-o", output, "--uncommitted"]);
  assert.deepEqual(build("review", basic).slice(-1), ["-"]);
  assert.deepEqual(build("review", { cwd, base: "main" }).slice(-2), ["--base", "main"]);
  assert.deepEqual(build("review", { cwd, title: 'A&B "title"', commit: "abcd" }).slice(-4),
    ["--title", 'A&B "title"', "--commit", "abcd"]);
  const selectors = [{ prompt: "review" }, { uncommitted: true }, { base: "main" }, { commit: "HEAD" }];
  for (const [i, first] of selectors.entries()) {
    for (const second of selectors.slice(i + 1)) {
      assert.throws(() => validate("review", { cwd, ...first, ...second }), code("INVALID_ARGUMENT"));
    }
  }
});

test("rejects unknown flags, unsafe switches, empty input and incompatible modes", () => {
  for (const override of [{ prompt: "  " }, { sandbox: "danger-full-access" },
    { model: "--dangerously-bypass-hook-trust" }, { bypass: true }, { worktree: true, ephemeral: true },
    { wait_seconds: -1 }, { wait_seconds: 121 }, { wait_seconds: Infinity }, { effort: "ultra" }]) {
    assert.throws(() => validate("exec", { ...basic, ...override }), code("INVALID_ARGUMENT"));
  }
  assert.throws(() => parseRequest("constructor", {}), code("UNKNOWN_TOOL"));
  assert.equal(validate("exec", { ...basic, wait_seconds: 120 }).wait_seconds, 120);
});

test("UTF-8 JSONL streaming, no double counts, no progress leaks, final line without LF", () => {
  const events = [
    { type: "thread.started", thread_id: session_id },
    { type: "item.started", item: { type: "command_execution" } },
    { type: "item.completed", item: { type: "command_execution" } },
    { type: "item.completed", item: { type: "collab_tool_call" } },
    { type: "item.completed", item: { type: "file_change", changes: [{ path: "你好.ts" }] } },
    { type: "item.completed", item: { type: "agent_message", text: "注释", phase: "commentary" } },
    { type: "item.completed", item: { type: "agent_message", text: "你好🙂", phase: "final_answer" } },
    { type: "turn.completed", usage: { input_tokens: 4, output_tokens: 7 } },
  ];
  const parser = new EventParser(100);
  const bytes = Buffer.from("bad JSON\r\n" + events.map(e => JSON.stringify(e)).join("\r\n"));
  for (const byte of bytes) parser.push(Buffer.from([byte]));
  parser.end();
  assert.equal(parser.sessionId, session_id);
  assert.equal(parser.final, "你好🙂");
  assert.deepEqual([...parser.files], ["你好.ts"]);
  assert.deepEqual(parser.stats, { events: 8, commands: 1, subagent_steps: 1, skipped_lines: 1,
    input_tokens: 4, output_tokens: 7, total_tokens: 11 });
  assert.equal(clip("你好🙂end", 3), "你好");
  assert.equal(clip("你好🙂end", 4), "你好🙂");
});

test("token totals use reported usage or input plus output without double counting subsets", () => {
  const parser = new EventParser(100);
  const push = usage => parser.push(Buffer.from(JSON.stringify({ type: "turn.completed", usage }) + "\n"));
  const usage = { input_tokens: 188518, cached_input_tokens: 170375, output_tokens: 4833,
    reasoning_output_tokens: 9 };
  push(usage);
  push(usage);
  assert.deepEqual(parser.stats, { events: 2, commands: 0, subagent_steps: 0, skipped_lines: 0,
    ...usage, total_tokens: 193351 });
  push({ ...usage, total_tokens: 193400 });
  assert.equal(parser.stats.total_tokens, 193400);
  push({ input_tokens: 0, output_tokens: 0 });
  assert.deepEqual(parser.stats, { events: 4, commands: 0, subagent_steps: 0, skipped_lines: 0,
    input_tokens: 0, output_tokens: 0, total_tokens: 0 });
});

test("partial, malformed and unsafe token counts stay unreported", () => {
  const parse = usage => {
    const parser = new EventParser(100);
    parser.push(Buffer.from(JSON.stringify({ type: "turn.completed", usage })));
    parser.end();
    return parser.stats;
  };
  const empty = { events: 1, commands: 0, subagent_steps: 0, skipped_lines: 0 };
  assert.deepEqual(parse(undefined), empty);
  assert.deepEqual(parse({ input_tokens: "2", cached_input_tokens: -1, output_tokens: 2.5,
    reasoning_output_tokens: null, total_tokens: Number.MAX_SAFE_INTEGER + 1 }), empty);
  assert.deepEqual(parse({ input_tokens: 8 }), { ...empty, input_tokens: 8 });
  assert.deepEqual(parse({ total_tokens: 300 }), { ...empty, total_tokens: 300 });
  assert.equal(parse({ input_tokens: Number.MAX_SAFE_INTEGER, output_tokens: 1 }).total_tokens, undefined);
});

test("oversized events are skipped and subsequent events still parse", () => {
  const p = new EventParser(8);
  p.push(Buffer.alloc(4 * 1024 * 1024 + 1, 65));
  p.push(Buffer.from('\n{"type":"turn.failed","error":{"message":"oops"}}'));
  p.end();
  assert.equal(p.failed, true);
  assert.equal(p.lastError, "oops");
  assert.equal(p.stats.skipped_lines, 1);
  assert.equal(cliFailure("no rollout found for thread id", "", 1).detail.code, "SESSION_NOT_FOUND");
  assert.equal(cliFailure("Not logged in", "", 1).detail.code, "AUTH_REQUIRED");
});

test("concurrency and sliding window admission, including exact expiration", () => {
  let now = 0;
  const guard = new Guardrails({ ...configFrom({}), maxConcurrency: 1, maxStarts: 2 }, () => now);
  guard.enter();
  assert.throws(() => guard.enter(), code("CONCURRENCY_LIMIT"));
  guard.leave("cancelled");
  now = 10_000;
  guard.enter();
  guard.leave("completed");
  assert.throws(() => guard.enter(), err => err.detail.code === "RATE_LIMIT" && err.detail.retry_after_seconds === 3590);
  now = 3600_000;
  guard.enter();
  assert.equal(guard.snapshot().starts_last_hour, 2);
});

test("failure threshold, success reset, cancellation neutrality and cooldown", () => {
  let now = 0;
  const guard = new Guardrails({ ...configFrom({}), threshold: 2, cooldown: 15 }, () => now);
  for (const outcome of ["failed", "completed", "failed", "cancelled", "failed"]) {
    guard.enter();
    guard.leave(outcome);
  }
  assert.throws(() => guard.enter(), err => err.detail.code === "CIRCUIT_OPEN" && err.detail.retry_after_seconds === 15);
  now = 15_000;
  guard.enter();
  assert.equal(guard.snapshot().consecutive_failures, 0);
});

test("task timeout defaults to unlimited and accepts only non-negative integer seconds", () => {
  assert.equal(configFrom({}).timeout, 0);
  assert.equal(configFrom({ CODEX_TASK_TIMEOUT_SECONDS: "0" }).timeout, 0);
  assert.equal(configFrom({ CODEX_TASK_TIMEOUT_SECONDS: "7200" }).timeout, 7200);
  for (const value of ["-1", "1.5", "NaN", "2000001"]) {
    assert.throws(() => configFrom({ CODEX_TASK_TIMEOUT_SECONDS: value }), /CODEX_TASK_TIMEOUT_SECONDS/);
  }
});

test("realpath restricts junctions and sibling prefixes, optional roots and invalid settings", t => {
  const f = fixture();
  t.after(f.cleanup);
  const sibling = f.cwd + "-sibling";
  mkdirSync(sibling);
  const link = join(f.cwd, "escape");
  symlinkSync(sibling, link, win ? "junction" : "dir");
  const roots = configFrom({ CODEX_ALLOWED_ROOTS: f.cwd }).allowedRoots;
  assert.equal(checkCwd(f.cwd, roots), f.cwd);
  assert.equal(checkCwd(link, []), sibling);
  assert.throws(() => checkCwd(sibling, roots), code("CWD_NOT_ALLOWED"));
  assert.throws(() => checkCwd(link, roots), code("CWD_NOT_ALLOWED"));
  assert.throws(() => checkCwd(f.logs, []), code("INVALID_CWD"));
  assert.throws(() => configFrom({ CODEX_ALLOWED_ROOTS: f.cwd + delimiter + "relative" }));
  assert.throws(() => configFrom({ CODEX_MAX_CONCURRENCY: "0" }));
});

test("log retention respects markers, active tasks and unrelated contents", async t => {
  const f = fixture();
  t.after(f.cleanup);
  const cfg = configFrom({ CODEX_LOG_DIR: f.logs, CODEX_LOG_RETENTION_DAYS: "1" });
  const [old, active, other] = [1, 2, 3].map(() => createLog(cfg, randomUUID()));
  await markFinished(old);
  await markFinished(other);
  writeFileSync(join(old, "stdout.jsonl"), "x");
  writeFileSync(join(old, "task.json"), "{}");
  writeFileSync(join(old, "task.json.tmp"), "partial");
  writeFileSync(join(active, "stderr.log"), "x");
  writeFileSync(join(other, "unrelated"), "x");
  await pruneLogs(cfg);
  assert.ok(existsSync(old));
  await pruneLogs(cfg, Date.now() + 2 * 86400_000);
  assert.ok(!existsSync(old));
  assert.ok(existsSync(join(active, "stderr.log")));
  assert.ok(existsSync(join(other, "unrelated")));
});

test("Windows shim resolution never executes a shell script", { skip: !win }, t => {
  const f = fixture();
  t.after(f.cleanup);
  const shim = join(f.cwd, "codex.cmd");
  writeFileSync(shim, "@echo should-never-run");
  assert.throws(() => resolveCodex({ CODEX_BIN: shim }), code("CLI_NOT_FOUND"));
  const bin = join(f.cwd, "node_modules", "@openai", "codex", "bin");
  mkdirSync(bin, { recursive: true });
  writeFileSync(join(bin, "codex.js"), "");
  assert.deepEqual(resolveCodex({ CODEX_BIN: shim }), { file: process.execPath, prefix: [join(bin, "codex.js")] });
});
