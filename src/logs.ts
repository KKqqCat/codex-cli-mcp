import { mkdirSync } from "node:fs";
import { lstat, open, readdir, rename, rmdir, unlink, writeFile } from "node:fs/promises";
import { join } from "node:path";
import type { Config } from "./config.js";

const DAY = 86400_000;
const UUID = /^[a-f0-9]{8}-(?:[a-f0-9]{4}-){3}[a-f0-9]{12}$/;
const MARKER = ".codex-cli-mcp";
const FILES = ["stdout.jsonl", "stderr.log", "last.tmp", "final.txt", "task.json", "task.json.tmp"];

export function createLog(config: Config, id: string) {
  const dir = join(config.logDir, id);
  mkdirSync(config.logDir, { recursive: true, mode: 0o700 });
  mkdirSync(dir, { mode: 0o700 });
  return dir;
}

export async function markFinished(dir: string) {
  await writeFile(join(dir, MARKER), "finished\n", { flag: "wx", mode: 0o600 });
}

// Publish one immutable local preview, before creating the retention marker.
// Readers never need to open prompt or response files to recover new tasks.
export async function writeTaskRecord(dir: string, preview: object) {
  const temp = join(dir, "task.json.tmp");
  await writeFile(temp, JSON.stringify({ version: 1, pid: process.pid, ...preview }), { flag: "wx", mode: 0o600 });
  await rename(temp, join(dir, "task.json"));
}

export async function readFinal(dir: string, limit: number): Promise<string> {
  const path = join(dir, "final.txt");
  try {
    await rename(join(dir, "last.tmp"), path);
  } catch (err) {
    if ((err as NodeJS.ErrnoException).code === "ENOENT") return "";
    throw err;
  }
  const file = await open(path, "r");
  try {
    const size = Math.min((await file.stat()).size, 4 * (limit + 2));
    const data = Buffer.alloc(size);
    const { bytesRead } = await file.read(data, 0, size, 0);
    return data.toString("utf8", 0, bytesRead).trimEnd();
  } finally {
    await file.close();
  }
}

// A shared log root can contain unrelated files. Only unlink our known files in
// marked, completed directories, never traverse a link or recursively remove a tree.
export async function pruneLogs(config: Config, now = Date.now()) {
  const dirs = await readdir(config.logDir, { withFileTypes: true }).catch(() => []);
  for (const entry of dirs) {
    if (!entry.isDirectory() || !UUID.test(entry.name)) continue;
    const dir = join(config.logDir, entry.name);
    const marker = join(dir, MARKER);
    try {
      const stat = await lstat(marker);
      if (!stat.isFile() || stat.mtimeMs > now - config.retentionDays * DAY) continue;
      for (const name of FILES) {
        await unlink(join(dir, name)).catch((err: NodeJS.ErrnoException) => {
          if (err.code !== "ENOENT") throw err;
        });
      }
      await unlink(marker);
      await rmdir(dir);
    } catch { /* Active, already removed, or containing other files. */ }
  }
}
