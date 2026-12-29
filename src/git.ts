import { execFile } from "node:child_process";
import { open, readdir, realpath } from "node:fs/promises";
import { dirname, isAbsolute, join, normalize, relative } from "node:path";
import { promisify } from "node:util";
import { within } from "./config.js";
import { FILE_LIMIT } from "./eventParser.js";
import { cliEnv, onPath } from "./program.js";
import type { Job } from "./requests.js";

const execute = promisify(execFile);
const binary = onPath(process.platform === "win32" ? "git.exe" : "git");

async function git(cwd: string, ...args: string[]): Promise<string> {
  if (!binary) return "";
  try {
    const result = await execute(binary, ["--no-optional-locks", "-c", "core.fsmonitor=false", ...args], {
      cwd, windowsHide: true, timeout: 4000, maxBuffer: 2 * 1024 * 1024,
      env: { ...cliEnv(), GIT_TERMINAL_PROMPT: "0" }, encoding: "utf8",
    });
    return result.stdout.trimEnd();
  } catch { return ""; } // Non-Git directories are supported for exec.
}

async function prefix(path: string) {
  const handle = await open(path, "r");
  try {
    const { buffer, bytesRead } = await handle.read({ length: 4096 });
    return buffer.toString("utf8", 0, bytesRead);
  } finally { await handle.close(); }
}

async function status(root: string) {
  const raw = await git(root, "status", "--porcelain=v1", "--no-renames", "-z", "--untracked-files=all");
  return new Set(raw.split("\0").filter(Boolean));
}

export async function beforeRun(job: Job) {
  const root = await git(job.cwd, "rev-parse", "--show-toplevel");
  if (!root) return;
  const managed = "worktree" in job && job.worktree;
  const [head, previous, common] = await Promise.all([
    git(root, "rev-parse", "--verify", "HEAD"),
    managed ? new Set<string>() : status(root),
    managed ? git(root, "rev-parse", "--path-format=absolute", "--git-common-dir") : "",
  ]);
  return { root, head, previous, common };
}

type Snapshot = Awaited<ReturnType<typeof beforeRun>>;

async function ownedTree(common: string, sessionId: string) {
  if (!common) return;
  const base = join(common, "worktrees");
  const entries = await readdir(base, { withFileTypes: true }).catch(() => []);
  for (const entry of entries) {
    if (!entry.isDirectory()) continue;
    const dir = join(base, entry.name);
    try {
      const marker = JSON.parse(await prefix(join(dir, "codex-thread.json")));
      if (marker.ownerThreadId !== sessionId) continue;
      const dotgit = (await prefix(join(dir, "gitdir"))).trim();
      if (!isAbsolute(dotgit)) continue;
      const path = await realpath(dirname(dotgit));
      // Verify the reverse link before inspecting the worktree.
      const target = (await prefix(join(path, ".git"))).trim().replace(/^gitdir:\s*/, "");
      if (!isAbsolute(target) || relative(await realpath(target), await realpath(dir))) continue;
      const log = await prefix(join(dir, "logs", "HEAD")).catch(() => "");
      const initial = /^0{40,64} ([a-f0-9]{40,64}) /.exec(log)?.[1];
      return { path, initial };
    } catch { /* Unmanaged, not yet ready, or removed by the user. */ }
  }
}

export interface Metadata {
  worktree_path?: string | null;
  branch?: string | null;
  base_commit?: string | null;
  changed_files: string[];
  changed_files_truncated?: boolean;
  metadata_warning?: string;
}

export async function afterRun(job: Job, before: Snapshot, sessionId: string | undefined,
  events: Set<string>): Promise<Metadata> {
  const managed = "worktree" in job && job.worktree;
  const tree = managed && sessionId && before ? await ownedTree(before.common, sessionId) : undefined;
  const root = managed ? tree?.path : before?.root;
  const base = tree?.initial || before?.head || null;
  const files = new Set<string>();
  const metadata: Metadata = { changed_files: [] };
  if (managed) {
    metadata.worktree_path = root ?? null;
    metadata.branch = root ? await git(root, "symbolic-ref", "--short", "-q", "HEAD") || null : null;
    metadata.base_commit = base;
    if (!root) metadata.metadata_warning = "Could not verify a Git worktree owned by this session";
  }
  for (const path of events) {
    const absolute = isAbsolute(path) ? path : join(tree?.path ?? job.cwd, path);
    files.add(root && within(root, absolute) ? relative(root, absolute).replaceAll("\\", "/") : normalize(path));
  }
  if (root && before) {
    const [current, committed] = await Promise.all([
      status(root),
      base ? git(root, "diff", "--no-ext-diff", "--name-only", "-z", "--no-renames", base, "HEAD", "--") : "",
    ]);
    for (const line of current) {
      if (files.size > FILE_LIMIT) break;
      if (!before.previous.has(line)) files.add(line.slice(3));
    }
    for (const path of committed.split("\0")) {
      if (files.size > FILE_LIMIT) break;
      if (path) files.add(path);
    }
  }
  metadata.changed_files = [...files].slice(0, FILE_LIMIT);
  if (files.size > FILE_LIMIT) metadata.changed_files_truncated = true;
  return metadata;
}
