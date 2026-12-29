import { realpathSync, statSync } from "node:fs";
import { tmpdir } from "node:os";
import { delimiter, isAbsolute, join, relative, resolve, sep } from "node:path";
import { clientNameOverride } from "./clientName.js";
import { TaskError } from "./errors.js";

export const MAX_LIMIT = 2_000_000;
export const MAX_OUTPUT_CHARS = 1_000_000;

export function directory(path: string): string {
  try {
    const canonical = realpathSync.native(path);
    if (statSync(canonical).isDirectory()) return canonical;
  } catch { /* report invalid directories without exposing filesystem details */ }
  throw new TaskError("INVALID_CWD", "Expected an accessible, existing directory");
}

export function within(root: string, path: string): boolean {
  const rel = relative(root, path);
  return rel !== ".." && !rel.startsWith(".." + sep) && !isAbsolute(rel);
}

export function checkCwd(path: string, roots: string[]): string {
  const cwd = directory(path);
  if (roots.length && !roots.some(root => within(root, cwd))) {
    throw new TaskError("CWD_NOT_ALLOWED", "Real cwd is outside CODEX_ALLOWED_ROOTS");
  }
  return cwd;
}

export function configFrom(env: NodeJS.ProcessEnv) {
  function integer(name: string, fallback: number, { min = 1, max = MAX_LIMIT } = {}): number {
    const value = env[name]?.trim();
    if (!value) return fallback;
    if (!/^\d+$/.test(value) || Number(value) < min || Number(value) > max) {
      throw new Error(name + " must be an integer in " + min + ".." + max);
    }
    return Number(value);
  }
  const raw = env.CODEX_ALLOWED_ROOTS?.trim();
  const allowedRoots = raw ? raw.split(delimiter).map(part => {
    const root = part.trim();
    if (!isAbsolute(root)) throw new Error("CODEX_ALLOWED_ROOTS requires absolute directory paths");
    return directory(root);
  }) : [];
  return {
    allowedRoots,
    clientName: clientNameOverride(env.CODEX_MCP_CLIENT_NAME),
    logDir: resolve(env.CODEX_LOG_DIR?.trim() || join(tmpdir(), "codex-cli-mcp-logs")),
    retentionDays: integer("CODEX_LOG_RETENTION_DAYS", 7, { max: 3650 }),
    maxChars: integer("CODEX_MAX_OUTPUT_CHARS", 12000, { max: MAX_OUTPUT_CHARS }),
    maxConcurrency: integer("CODEX_MAX_CONCURRENCY", 3),
    maxStarts: integer("CODEX_MAX_STARTS_PER_HOUR", 60),
    threshold: integer("CODEX_CIRCUIT_BREAKER_THRESHOLD", 5),
    cooldown: integer("CODEX_CIRCUIT_BREAKER_COOLDOWN_SECONDS", 300),
    timeout: integer("CODEX_TASK_TIMEOUT_SECONDS", 0, { min: 0 }),
  };
}

export type Config = ReturnType<typeof configFrom>;
