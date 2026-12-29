import { execFile } from "node:child_process";
import { stripVTControlCharacters } from "node:util";
import { TaskError } from "./errors.js";
import { cliEnv, type Program } from "./program.js";

type Command = "exec" | "resume" | "fork" | "review";
type Support = { available: boolean | null; options: string[] };
export type CliCapabilities = {
  version: string | null;
  commands: Record<Command, Support>;
};

// Keep the status response small. Never return arbitrary help, diagnostics or paths.
const switches = [
  "--json", "-o", "--output-last-message", "--model", "-m", "--effort", "-s", "--sandbox",
  "--ephemeral", "--subagents", "--no-subagents", "--worktree", "--skip-git-repo-check",
  "--title", "--base", "--commit", "--uncommitted",
];
const aliases: Record<string, string> = { "-o": "--output-last-message", "-s": "--sandbox", "--model": "-m" };
const unknown = (): Support => ({ available: null, options: [] });

// Only explicit CLI diagnostics mean "not available". A timeout or other
// failure leaves the feature unknown so we can still try the original argv.
type Probe = string | false;
function probe(program: Program, command: Command | "version", signal?: AbortSignal): Promise<Probe> {
  const args = command === "version" ? ["--version"] :
    command === "exec" ? ["exec", "--help"] : ["exec", command, "--help"];
  return new Promise<Probe>(resolve => {
    const child = execFile(program.file, [...(program.prefix ?? []), ...args], {
      env: { ...cliEnv(), NO_COLOR: "1" }, windowsHide: true, shell: false, encoding: "utf8",
      timeout: 2500, maxBuffer: 256 * 1024, killSignal: "SIGKILL", signal,
    }, (error, stdout, stderr) => {
      const text = stripVTControlCharacters(stdout + "\n" + stderr).replace(/\r/g, "");
      if (!error) return resolve(text);
      const missing = /(?:unrecognized|unknown|invalid) subcommand\s+['"`]?([\w-]+)/i.exec(text);
      resolve(missing?.[1] === command || missing?.[1] === "exec" ? false : "");
    });
    child.stdin?.end();
  }).catch(() => "");
}

function parseHelp(text: Probe, command: Command): Support {
  if (text === false) return { available: false, options: [] };
  // An older CLI can treat "fork" as a positional prompt and show exec's help.
  const usage = /^Usage:\s+\S+\s+exec(?:\s+(resume|fork|review))?(?=\s|$)/im.exec(text);
  if (!usage || (usage[1] ?? "exec") !== command) return unknown();
  const section = /^Options:[ \t]*\n((?:[ \t].*(?:\n|$)|\n)*)/im.exec(text)?.[1];
  if (!section) return unknown();
  const flags = new Set<string>();
  // Clap indents descriptions more deeply than declarations. A description
  // may even start with "--model and --effort ...".
  for (const line of section.split("\n")) {
    const match = /^[ \t]{1,6}(?:(-\w),[ \t]+)?(--[\w-]+|-\w)(?=[ \t=]|$)/.exec(line);
    if (match?.[1]) flags.add(match[1]);
    if (match?.[2]) flags.add(match[2]);
  }
  const options = switches.filter(flag => flags.has(flag));
  return options.length || flags.has("--help") ? { available: true, options } : unknown();
}

export async function detectCapabilities(program: Program, signal?: AbortSignal): Promise<CliCapabilities> {
  const [versionText, parent, resume, fork, review] = await Promise.all([
    probe(program, "version", signal), probe(program, "exec", signal), probe(program, "resume", signal),
    probe(program, "fork", signal), probe(program, "review", signal),
  ]);
  const version = /^(?:codex(?:-cli)?[ \t]+)?v?(\d+\.\d+\.\d+[-+.\w]*)[ \t]*$/im.exec(versionText || "")?.[1];
  const list = /^Commands:[ \t]*\n((?:[ \t].*(?:\n|$)|\n)*)/im.exec(parent || "")?.[1] ?? "";
  const names = new Set(Array.from(list.matchAll(/^[ \t]{1,6}([\w-]+)(?=[ \t]|$)/gm), m => m[1]));
  const knownList = ["resume", "fork", "review"].some(c => names.has(c));
  function subcommand(name: Command, help: Probe): Support {
    const parsed = parseHelp(help, name);
    if (parsed.available === null && knownList && !names.has(name)) return { available: false, options: [] };
    return parsed;
  }
  return {
    version: version?.slice(0, 80) ?? null,
    commands: { exec: parseHelp(parent, "exec"), resume: subcommand("resume", resume),
      fork: subcommand("fork", fork), review: subcommand("review", review) },
  };
}

export function selectOption(command: Command, cli?: CliCapabilities) {
  const support = cli?.commands[command];
  const name = command === "exec" ? "exec" : "exec " + command;
  const unsupported = (feature: string) => new TaskError("CLI_UNSUPPORTED",
    "Codex CLI " + (cli?.version ?? "(unknown version)") + " does not support " + feature +
    ". Check codex " + name + " --help or upgrade the CLI and restart this MCP server.");
  if (support?.available === false) throw unsupported("codex " + name);
  return (flag: string) => {
    if (!support?.available || support.options.includes(flag)) return flag;
    const alias = aliases[flag];
    if (alias && support.options.includes(alias)) return alias;
    throw unsupported((alias && flag.length === 2 ? alias : flag) + " for codex " + name);
  };
}
