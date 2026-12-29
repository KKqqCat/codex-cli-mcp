import { randomUUID } from "node:crypto";
import { spawn } from "node:child_process";
import { writeFileSync } from "node:fs";
import { setTimeout as delay } from "node:timers/promises";

const args = process.argv.slice(2);
const output = args[args.indexOf("-o") + 1];
let prompt = "";
process.stdin.setEncoding("utf8");
for await (const part of process.stdin) prompt += part;
const thread = args[1] === "resume" ? args.at(-2) : randomUUID();
const emit = obj => process.stdout.write(JSON.stringify(obj) + "\n");
emit({ type: "thread.started", thread_id: thread });
emit({ type: "turn.started" });
if (prompt === "hold") {
  const child = spawn(process.execPath, ["-e", "setInterval(() => {}, 1000)"], {
    windowsHide: true, stdio: "ignore",
  });
  writeFileSync("pids.json", JSON.stringify([process.pid, child.pid]));
  setInterval(() => {}, 1000);
} else if (prompt === "fail" || prompt === "turn.failed") {
  process.stderr.write("x".repeat(5000) + "\nmock failure");
  emit({ type: "turn.failed", error: { message: "Mock turn failed" } });
  process.exitCode = prompt === "fail" ? 1 : 0;
} else if (prompt === "empty") {
  emit({ type: "turn.completed" });
} else {
  if (prompt === "slow") await delay(450);
  emit({ type: "item.completed", item: { type: "agent_message", phase: "commentary", text: "SECRET_INTERMEDIATE" } });
  emit({ type: "item.started", item: { type: "command_execution", id: "cmd1" } });
  emit({ type: "item.completed", item: { type: "command_execution", id: "cmd1" } });
  emit({ type: "item.completed", item: { type: "collab_tool_call" } });
  const result = prompt === "inspect" ? JSON.stringify({ args, marker: process.env.CODEX_CLI_MCP_CHILD,
    cwd: process.cwd(), inherited: process.env.UNRELATED_TEST_VALUE }) : prompt || "reviewed";
  emit({ type: "item.completed", item: { type: "agent_message", text: "JSON fallback" } });
  if (prompt !== "fallback") writeFileSync(output, result);
  process.stderr.write("mock diagnostic\n");
  emit({ type: "turn.completed", usage: { input_tokens: 11, output_tokens: 5 } });
}
