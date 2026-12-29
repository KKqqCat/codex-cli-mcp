import { z } from "zod";
import { TaskError } from "./errors.js";

const wait = z.number().min(0).max(120);
const prompt = z.string().refine(s => s.trim().length > 0, "Empty prompt");
const option = z.string().trim().min(1).max(1024).regex(/^[^-\0\r\n][^\0\r\n]*$/);
const common = {
  cwd: z.string().min(1).regex(/^[^\0]+$/),
  model: option.optional(),
  effort: z.enum(["low", "medium", "high", "xhigh"]).optional(),
  wait_seconds: wait.default(30),
};
const conversation = {
  ...common, prompt, skip_git_repo_check: z.boolean().default(false),
};
const session = { ...conversation, session_id: z.uuid().toLowerCase() };

export const schemas = {
  codex_exec: z.strictObject({
    ...conversation,
    sandbox: z.enum(["read-only", "workspace-write"]).default("workspace-write"),
    subagents: z.boolean().optional(),
    worktree: z.boolean().default(false),
    ephemeral: z.boolean().default(false),
  }).refine(v => !(v.worktree && v.ephemeral), "worktree and ephemeral are mutually exclusive"),
  codex_resume: z.strictObject(session),
  codex_fork: z.strictObject({ ...session, worktree: z.boolean().default(false) }),
  codex_review: z.strictObject({
    ...common, prompt: prompt.optional(), uncommitted: z.boolean().optional(),
    base: option.optional(), commit: option.optional(), title: option.optional(),
  }).refine(v => [v.prompt, v.uncommitted, v.base, v.commit].filter(Boolean).length <= 1,
    "Choose only one of prompt, uncommitted, base or commit"),
  codex_task_status: z.strictObject({ task_id: z.string().min(1).optional(), wait_seconds: wait.default(0) }),
  codex_task_cancel: z.strictObject({ task_id: z.string().min(1) }),
};

export type ToolName = keyof typeof schemas;
export type Request = {
  [K in ToolName]: { name: K } & z.infer<(typeof schemas)[K]>
}[ToolName];
export type Job = Extract<Request, { cwd: string }>;

export function parseRequest(name: string, args: unknown): Request {
  if (!Object.hasOwn(schemas, name)) throw new TaskError("UNKNOWN_TOOL", "Unknown tool");
  const result = schemas[name as ToolName].safeParse(args ?? {});
  if (!result.success) {
    const issue = result.error.issues[0]!;
    throw new TaskError("INVALID_ARGUMENT", [issue.path.join("."), issue.message].filter(Boolean).join(" - ").slice(0, 300));
  }
  return { name, ...result.data } as Request;
}

export function buildArgs(job: Job, output: string): string[] {
  const args = ["exec"];
  if (job.name !== "codex_exec") args.push(job.name.slice("codex_".length));
  args.push("--json", "-o", output);
  if (job.model) args.push("--model", job.model);
  if (job.effort) args.push("--effort", job.effort);
  if (job.name === "codex_review") {
    if (job.title) args.push("--title", job.title);
    if (job.base) args.push("--base", job.base);
    else if (job.commit) args.push("--commit", job.commit);
    else if (job.prompt !== undefined) args.push("-");
    else args.push("--uncommitted");
    return args;
  }
  if (job.name === "codex_exec") {
    args.push("-s", job.sandbox);
    if (job.ephemeral) args.push("--ephemeral");
    if (job.subagents !== undefined) args.push(job.subagents ? "--subagents" : "--no-subagents");
  }
  if ("worktree" in job && job.worktree) args.push("--worktree");
  if (job.skip_git_repo_check) args.push("--skip-git-repo-check");
  if ("session_id" in job) args.push(job.session_id);
  args.push("-");
  return args;
}
