import { StringDecoder } from "node:string_decoder";

const MAX_LINE = 4 * 1024 * 1024;
export const FILE_LIMIT = 100;

export function clip(text: string, limit: number) {
  if (text.length <= limit) return text;
  // Never cut a UTF-16 surrogate pair.
  return text.slice(0, limit).replace(/[\uD800-\uDBFF]$/, "");
}

const tokenFields = [
  "input_tokens", "cached_input_tokens", "output_tokens", "reasoning_output_tokens", "total_tokens",
] as const;
type TokenUsage = Partial<Record<typeof tokenFields[number], number>>;

type Stats = TokenUsage & {
  events: number;
  commands: number;
  subagent_steps: number;
  skipped_lines: number;
};

export class EventParser {
  readonly stats: Stats = { events: 0, commands: 0, subagent_steps: 0, skipped_lines: 0 };
  readonly files = new Set<string>();
  sessionId?: string;
  final = "";
  lastError = "";
  failed = false;
  completed = false;
  private readonly decoder = new StringDecoder("utf8");
  private pending = "";
  private skipping = false;

  constructor(private readonly maxChars: number) {}

  push(data: Buffer) {
    this.consume(this.decoder.write(data));
  }

  end() {
    this.consume(this.decoder.end() + "\n");
  }

  // Keep the raw stream on disk even for giant single-line tool results.
  private consume(text: string) {
    let offset = 0;
    while (offset < text.length) {
      const end = text.indexOf("\n", offset);
      const part = text.slice(offset, end === -1 ? undefined : end);
      if (!this.skipping) {
        if (this.pending.length + part.length > MAX_LINE) {
          this.skipping = true;
          this.pending = "";
          this.stats.skipped_lines++;
        } else this.pending += part;
      }
      if (end === -1) break;
      if (!this.skipping && this.pending.trim()) {
        try { this.record(JSON.parse(this.pending)); }
        catch { this.stats.skipped_lines++; }
      }
      this.skipping = false;
      this.pending = "";
      offset = end + 1;
    }
  }

  private record(event: Record<string, unknown>) {
    if (typeof event?.type !== "string") throw new Error("Missing event type");
    this.stats.events++;
    if (event.type === "thread.started" && typeof event.thread_id === "string") {
      this.sessionId = event.thread_id;
    } else if (event.type === "turn.completed") {
      this.completed = true;
      const usage = event.usage as TokenUsage | undefined;
      for (const key of tokenFields) {
        const value = usage?.[key];
        if (value !== undefined && Number.isSafeInteger(value) && value >= 0) this.stats[key] = value;
        else delete this.stats[key];
      }
      // Cached input and reasoning output are subsets of the corresponding counts.
      const { input_tokens, output_tokens, total_tokens } = this.stats;
      if (total_tokens === undefined && input_tokens !== undefined && output_tokens !== undefined) {
        const total = input_tokens + output_tokens;
        if (Number.isSafeInteger(total)) this.stats.total_tokens = total;
      }
    } else if (event.type === "turn.failed" || event.type === "error") {
      if (event.type === "turn.failed") this.failed = true;
      const error = event.error as { message?: unknown } | undefined;
      const message = error?.message ?? event.message;
      if (typeof message === "string") this.lastError = clip(message, 600);
    } else if (event.type === "item.completed") {
      const item = event.item as Record<string, unknown>;
      if (item.type === "agent_message" && typeof item.text === "string" &&
        (item.phase == null || item.phase === "final_answer")) {
        this.final = clip(item.text, this.maxChars + 2);
      } else if (item.type === "command_execution") {
        this.stats.commands++;
      } else if (item.type === "collab_tool_call" || item.type === "agent_tool_call") {
        this.stats.subagent_steps++;
      } else if (item.type === "file_change" && item.status !== "failed" && Array.isArray(item.changes)) {
        for (const change of item.changes) {
          if (this.files.size > FILE_LIMIT) break;
          if (typeof change?.path === "string") this.files.add(change.path);
        }
      }
    }
  }
}
