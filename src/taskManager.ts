import { randomUUID } from "node:crypto";
import { runCodex } from "./codexRunner.js";
import { checkCwd, type Config } from "./config.js";
import { failure, TaskError, type Failure } from "./errors.js";
import { clip, EventParser } from "./eventParser.js";
import { afterRun, beforeRun, type Metadata } from "./git.js";
import { Guardrails } from "./guardrails.js";
import { createLog, markFinished } from "./logs.js";
import type { Program } from "./program.js";
import { parseRequest, type Job } from "./requests.js";

type Status = "running" | "completed" | "failed" | "cancelled";

class Task {
  readonly id = randomUUID();
  readonly started = performance.now();
  readonly startedAt = Date.now();
  readonly cwd: string;
  readonly title: string;
  readonly ephemeral: boolean;
  readonly requested: { model?: string; effort?: string; sandbox?: string };
  readonly controller = new AbortController();
  readonly parser: EventParser;
  readonly source?: string;
  readonly tool: string;
  readonly log: string;
  private readonly waiters = new Set<() => void>();
  status: Status = "running";
  elapsed?: number;
  error?: Failure;
  final?: string;
  truncated = false;
  metadata: Metadata = { changed_files: [] };
  done!: Promise<void>;
  stopping?: "timeout" | "cancelled";
  finishing = false;

  constructor(job: Job, config: Config) {
    this.tool = job.name;
    this.cwd = job.cwd;
    this.ephemeral = job.name === "codex_exec" && job.ephemeral;
    this.requested = {
      ...(job.model && { model: clip(job.model, 120) }),
      ...(job.effort && { effort: job.effort }),
      ...(job.name === "codex_exec" && { sandbox: job.sandbox }),
    };
    const review = job.name === "codex_review" ? job.title || job.base || job.commit : "";
    const firstLine = (review || job.prompt || "审查未提交的更改").trim().slice(0, 400).split(/[\r\n]/, 1)[0]!;
    this.title = clip(firstLine.replace(/\s+/gu, " "), 120);
    this.source = "session_id" in job ? job.session_id : undefined;
    this.parser = new EventParser(config.maxChars);
    this.log = createLog(config, this.id);
  }

  stop(reason: "timeout" | "cancelled") {
    if (this.status !== "running" || this.stopping || this.finishing) return;
    this.stopping = reason;
    this.controller.abort();
  }

  async wait(seconds: number, pollSignal?: AbortSignal) {
    if (seconds > 0 && this.status === "running" && !pollSignal?.aborted) {
      await new Promise<void>(resolve => {
        const wake = () => {
          clearTimeout(timer);
          pollSignal?.removeEventListener("abort", wake);
          this.waiters.delete(wake);
          resolve();
        };
        const timer = setTimeout(wake, seconds * 1000);
        this.waiters.add(wake);
        pollSignal?.addEventListener("abort", wake, { once: true });
      });
    }
    return this.result();
  }

  finish(status: Status) {
    this.status = status;
    this.elapsed = Math.round(performance.now() - this.started);
    for (const wake of this.waiters) wake();
  }

  summary() {
    return {
      task_id: this.id, tool: this.tool, status: this.status,
      session_id: this.parser.sessionId ?? (this.tool === "codex_resume" ? this.source : null),
      elapsed_ms: this.elapsed ?? Math.round(performance.now() - this.started),
    };
  }

  result() {
    return {
      ...this.summary(), log_path: this.log, stats: { ...this.parser.stats }, ...this.metadata,
      ...(this.final !== undefined ? { final_message: this.final } : {}),
      ...(this.truncated ? { truncated: true, hint: "See final.txt or stdout.jsonl under log_path" } : {}),
      ...(this.error ? { error: this.error } : {}),
    };
  }

  // Only the local monitor receives this bounded preview. Log contents stay on disk.
  monitorInfo() {
    return {
      ...this.summary(), title: this.title, started_at: this.startedAt, cwd: this.cwd,
      ephemeral: this.ephemeral, requested: this.requested, log_path: this.log, stats: { ...this.parser.stats },
      worktree_path: this.metadata.worktree_path, error_code: this.error?.code,
      stopping: Boolean(this.stopping), finishing: this.finishing && this.status === "running",
    };
  }
}

export class TaskManager {
  private readonly guard: Guardrails;
  private readonly running = new Map<string, Task>();
  private readonly history = new Map<string, Task>();
  private closing = false;

  constructor(readonly config: Config, private readonly program: Program) {
    this.guard = new Guardrails(config);
  }

  monitorSnapshot() {
    return {
      ...this.guard.snapshot(),
      tasks: [...this.running.values(), ...this.history.values()].map(t => t.monitorInfo()),
    };
  }

  async call(name: string, args: unknown, signal?: AbortSignal): Promise<Record<string, unknown>> {
    try {
      if (signal?.aborted) return { status: "cancelled" };
      const job = parseRequest(name, args);
      if (job.name === "codex_task_status") {
        if (job.task_id) return await this.lookup(job.task_id).wait(job.wait_seconds, signal);
        return {
          ...this.guard.snapshot(),
          tasks: [...this.running.values(), ...[...this.history.values()].reverse()].map(t => t.summary()),
        };
      }
      if (job.name === "codex_task_cancel") {
        const task = this.lookup(job.task_id);
        task.stop("cancelled");
        await task.done;
        return task.result();
      }
      if (this.closing) throw new TaskError("SHUTTING_DOWN", "Server is closing");
      job.cwd = checkCwd(job.cwd, this.config.allowedRoots);
      if ("session_id" in job) {
        for (const task of this.running.values()) {
          if (job.session_id === task.source || job.session_id === task.parser.sessionId) {
            throw new TaskError("SESSION_BUSY", "This session is already in use", true, 3);
          }
        }
      }
      this.guard.enter();
      let task: Task;
      try {
        task = new Task(job, this.config);
      } catch {
        this.guard.leave("failed");
        throw new TaskError("LOG_ERROR", "Cannot create the task log directory");
      }
      this.running.set(task.id, task);
      // A cancelled initial RPC never delivers its task_id. Detach its
      // cancellation signal as soon as ownership passes to the caller.
      const cancel = () => task.stop("cancelled");
      signal?.addEventListener("abort", cancel, { once: true });
      task.done = this.execute(task, job);
      try {
        return await task.wait(job.wait_seconds);
      } finally {
        signal?.removeEventListener("abort", cancel);
      }
    } catch (err) {
      return { status: "failed", error: failure(err) };
    }
  }

  private lookup(id: string) {
    const task = this.running.get(id) ?? this.history.get(id);
    if (!task) throw new TaskError("TASK_NOT_FOUND", "Task not found in this server");
    return task;
  }

  private async execute(task: Task, job: Job) {
    const { timeout, maxChars } = this.config;
    const timer = timeout > 0 ? setTimeout(() => task.stop("timeout"), timeout * 1000) : undefined;
    let before: Awaited<ReturnType<typeof beforeRun>>;
    let outcome: Exclude<Status, "running"> = "failed";
    try {
      before = await beforeRun(job);
      const result = await runCodex({
        job, program: this.program, log: task.log, parser: task.parser,
        signal: task.controller.signal, maxChars,
      });
      task.final = clip(result, maxChars);
      task.truncated = result.length > maxChars;
      outcome = "completed";
    } catch (err) {
      task.error = failure(err);
    } finally {
      clearTimeout(timer);
      task.finishing = true;
    }
    if (task.stopping) {
      task.final = undefined;
      task.truncated = false;
      if (task.stopping === "timeout") {
        outcome = "failed";
        task.error = new TaskError("TASK_TIMEOUT", "Execution exceeded " + timeout + " seconds").detail;
      } else {
        outcome = "cancelled";
        task.error = undefined;
      }
    }
    try {
      task.metadata = await afterRun(job, before, task.parser.sessionId, task.parser.files);
    } catch {
      task.metadata.metadata_warning = "Git metadata unavailable";
    }
    await markFinished(task.log).catch(() => console.error("Could not mark completed log", task.id));
    // Retain only bounded result data, not prompts, raw streams or intermediate messages.
    task.parser.final = "";
    task.parser.files.clear();
    this.guard.leave(outcome);
    this.running.delete(task.id);
    this.history.set(task.id, task);
    if (this.history.size > 50) this.history.delete(this.history.keys().next().value!);
    task.finish(outcome);
  }

  stopAll() {
    this.closing = true;
    for (const task of this.running.values()) task.stop("cancelled");
  }

  async close() {
    this.stopAll();
    await Promise.allSettled([...this.running.values()].map(t => t.done));
  }
}
