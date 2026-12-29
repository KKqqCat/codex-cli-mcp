import { closeSync, constants, fstatSync, lstatSync, openSync, readSync } from "node:fs";
import { join } from "node:path";
import { z } from "zod";
import { MAX_LIMIT, MAX_OUTPUT_CHARS, type Config } from "./config.js";

const MAX_BYTES = 8192;
const positive = z.int().min(1).max(MAX_LIMIT);
const limits = z.strictObject({
  maxConcurrency: positive,
  maxStarts: positive,
  timeout: z.int().min(0).max(MAX_LIMIT),
  maxChars: positive.max(MAX_OUTPUT_CHARS),
  threshold: positive,
  cooldown: positive,
});
const schema = z.strictObject({ version: z.literal(1), overrides: limits.partial() });
type Limits = z.infer<typeof limits>;

function numericLimits(config: Config): Limits {
  const { maxConcurrency, maxStarts, timeout, maxChars, threshold, cooldown } = config;
  return { maxConcurrency, maxStarts, timeout, maxChars, threshold, cooldown };
}

function readOverrides(path: string): Partial<Limits> {
  const entry = lstatSync(path, { throwIfNoEntry: false });
  if (!entry) return {}; // Clearing the file restores this instance's own startup values.
  if (!entry.isFile() || entry.size > MAX_BYTES) throw new Error("Invalid limits file");
  const fd = openSync(path, constants.O_RDONLY | (constants.O_NOFOLLOW ?? 0) | (constants.O_NONBLOCK ?? 0));
  try {
    const stat = fstatSync(fd);
    if (!stat.isFile() || stat.ino !== entry.ino || stat.size > MAX_BYTES) throw new Error("Invalid limits file");
    const data = Buffer.alloc(MAX_BYTES + 1);
    const count = readSync(fd, data);
    if (count !== stat.size) throw new Error("Limits file changed while reading");
    // Preserve a BOM in the decoded text so JSON.parse rejects it.
    const text = new TextDecoder("utf-8", { fatal: true, ignoreBOM: true }).decode(data.subarray(0, count));
    return schema.parse(JSON.parse(text)).overrides;
  } finally {
    closeSync(fd);
  }
}

export class LiveLimits {
  private readonly base: Limits;
  private overrides: Partial<Limits> = {};
  private error = false;
  private readonly timer?: NodeJS.Timeout;

  constructor(private readonly config: Config, directory?: string) {
    this.base = numericLimits(config);
    if (!directory) return;
    const path = join(directory, "console-limits.json");
    const refresh = () => {
      try {
        const overrides = readOverrides(path);
        // Guardrails retains this same object, including through a reconnect.
        Object.assign(config, this.base, overrides);
        this.overrides = overrides;
        this.error = false;
      } catch {
        // Reject the entire document and keep the last valid settings.
        this.error = true;
      }
    };
    refresh();
    this.timer = setInterval(refresh, 1000).unref();
  }

  snapshot() {
    return {
      base: { ...this.base }, effective: numericLimits(this.config),
      overrides: { ...this.overrides }, error: this.error,
    };
  }

  close() {
    clearInterval(this.timer);
  }
}
