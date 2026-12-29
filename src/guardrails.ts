import type { Config } from "./config.js";
import { TaskError } from "./errors.js";

const HOUR = 3600_000;

// Admission is synchronous. No await between checking a slot and reserving it.
export class Guardrails {
  private starts: number[] = [];
  private active = 0;
  private failures = 0;
  private openUntil = 0;
  constructor(private readonly config: Config, private readonly time = () => performance.now()) {}

  private expire(now: number) {
    while (this.starts.length && this.starts[0]! <= now - HOUR) this.starts.shift();
    if (this.openUntil && this.openUntil <= now) {
      this.openUntil = 0;
      this.failures = 0;
    }
  }

  enter() {
    const now = this.time();
    this.expire(now);
    if (this.openUntil) {
      throw new TaskError("CIRCUIT_OPEN", "Cooling down after consecutive failures", true,
        (this.openUntil - now) / 1000);
    }
    if (this.active >= this.config.maxConcurrency) {
      throw new TaskError("CONCURRENCY_LIMIT", "All slots in this server are busy", true, 3);
    }
    if (this.starts.length >= this.config.maxStarts) {
      throw new TaskError("RATE_LIMIT", "Hourly start limit reached", true,
        (this.starts[this.starts.length - this.config.maxStarts]! + HOUR - now) / 1000);
    }
    this.active++;
    this.starts.push(now);
  }

  leave(outcome: "failed" | "completed" | "cancelled") {
    const now = this.time();
    this.expire(now);
    this.active--;
    if (outcome === "cancelled" || this.openUntil) return;
    this.failures = outcome === "completed" ? 0 : this.failures + 1;
    if (this.failures >= this.config.threshold) this.openUntil = now + this.config.cooldown * 1000;
  }

  snapshot() {
    const now = this.time();
    this.expire(now);
    return {
      active_count: this.active,
      available_slots: Math.max(0, this.config.maxConcurrency - this.active),
      max_concurrency: this.config.maxConcurrency,
      starts_last_hour: this.starts.length,
      max_starts_per_hour: this.config.maxStarts,
      consecutive_failures: this.failures,
      cooldown_seconds: Math.max(0, Math.ceil((this.openUntil - now) / 1000)),
    };
  }
}
