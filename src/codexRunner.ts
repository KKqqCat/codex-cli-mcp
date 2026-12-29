import { execFileSync, spawn, type ChildProcess } from "node:child_process";
import { createWriteStream } from "node:fs";
import { join } from "node:path";
import { pipeline } from "node:stream/promises";
import { StringDecoder } from "node:string_decoder";
import { TaskError } from "./errors.js";
import type { EventParser } from "./eventParser.js";
import { readFinal } from "./logs.js";
import { cliEnv, type Program } from "./program.js";
import { buildArgs, type Job } from "./requests.js";

const win = process.platform === "win32";
const taskkill = join(process.env.SYSTEMROOT ?? "C:\\Windows", "System32", "taskkill.exe");

export function killTree(child: ChildProcess) {
  if (!child.pid || child.exitCode !== null || child.signalCode !== null) return;
  try {
    if (win) {
      execFileSync(taskkill, ["/PID", String(child.pid), "/T", "/F"], {
        windowsHide: true, timeout: 5000, stdio: "ignore",
      });
    } else {
      process.kill(-child.pid, "SIGKILL");
    }
  } catch {
    // A simultaneous natural exit is harmless. Never send another signal by stale PID.
    if (child.kill("SIGKILL")) console.error("Could not confirm termination of the whole process tree", child.pid);
  }
}

export function cliFailure(stderr: string, eventError: string, code: number | null) {
  const reason = eventError || stderr.trim().split(/\r?\n/).at(-1)?.slice(-400) || "Codex exited " + code;
  const message = stderr + "\n" + eventError;
  if (/no rollout found|thread not found|session not found/i.test(message)) {
    return new TaskError("SESSION_NOT_FOUND", "Session unavailable. Ephemeral sessions cannot be resumed or forked.");
  }
  if (/unauthorized|not logged in|please (?:log|sign) in|authentication failed|invalid api key/i.test(message)) {
    return new TaskError("AUTH_REQUIRED", "Check login using the official Codex CLI");
  }
  if (/rate limit|too many requests|usage limit|quota exceeded/i.test(message)) {
    return new TaskError("UPSTREAM_LIMIT", reason, false);
  }
  if (/unexpected argument|cannot be combined|cannot be used with/i.test(message)) {
    return new TaskError("CLI_ARGUMENT", reason);
  }
  return new TaskError("CLI_FAILED", reason);
}

export interface RunContext {
  job: Job;
  program: Program;
  log: string;
  parser: EventParser;
  signal: AbortSignal;
  maxChars: number;
}

export async function runCodex(context: RunContext) {
  const { job, program, log, signal, parser, maxChars } = context;
  const args = [...(program.prefix ?? []), ...buildArgs(job, join(log, "last.tmp"))];
  signal.throwIfAborted();
  const child = spawn(program.file, args, {
    cwd: job.cwd, env: cliEnv(), windowsHide: true, shell: false, detached: !win,
    stdio: ["pipe", "pipe", "pipe"],
  });
  const abort = () => killTree(child);
  signal.addEventListener("abort", abort, { once: true });
  let spawnError: Error | undefined;
  let stdinError = false;
  let logError = false;
  let stderr = "";
  const decoder = new StringDecoder("utf8");
  const closed = new Promise<number | null>(resolve => {
    child.on("error", err => { spawnError = err; });
    // A Windows helper may inherit an open output handle after the CLI has exited.
    // Allow pending output to drain without tying the slot to that helper's lifetime.
    let drain: NodeJS.Timeout | undefined;
    child.once("exit", () => {
      drain = setTimeout(() => {
        child.stdout.destroy();
        child.stderr.destroy();
      }, 1500);
    });
    child.once("close", code => {
      clearTimeout(drain);
      resolve(code);
    });
  });
  child.stdin.on("error", () => { stdinError = true; });
  child.stdout.on("data", (chunk: Buffer) => parser.push(chunk));
  child.stderr.on("data", (chunk: Buffer) => {
    stderr = (stderr + decoder.write(chunk)).slice(-2048);
  });
  const record = (stream: typeof child.stdout, name: string) =>
    pipeline(stream, createWriteStream(join(log, name), { flags: "wx", mode: 0o600 }))
      .catch((err: NodeJS.ErrnoException) => {
        if (err.code === "ERR_STREAM_PREMATURE_CLOSE" && child.exitCode !== null) return;
        logError = true;
        abort();
      });
  const stdout = record(child.stdout, "stdout.jsonl");
  const errors = record(child.stderr, "stderr.log");
  child.stdin.end(job.prompt ?? "", "utf8");
  const [code] = await Promise.all([closed, stdout, errors]);
  signal.removeEventListener("abort", abort);
  parser.end();
  stderr = (stderr + decoder.end()).trim().slice(-1200);

  const final = await readFinal(log, maxChars) || parser.final;
  let issue: TaskError | undefined;
  if (spawnError) issue = new TaskError("SPAWN_FAILED", spawnError.message.slice(0, 300));
  else if (logError) issue = new TaskError("LOG_ERROR", "Failed to write task logs");
  else if (code !== 0 || parser.failed || (!parser.completed && parser.lastError)) {
    issue = cliFailure(stderr, parser.lastError, code);
  } else if (stdinError) issue = new TaskError("STDIN_ERROR", "Could not send the complete prompt");
  else if (!final) issue = new TaskError("NO_RESULT", "Codex returned no final message");
  if (issue && stderr) issue.detail.stderr_tail = stderr;
  if (issue) throw issue;
  return final;
}
