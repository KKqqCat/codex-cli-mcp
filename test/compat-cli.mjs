import { randomUUID } from "node:crypto";
import { writeFileSync } from "node:fs";
import { join } from "node:path";

// Keep a separate record per invocation, including concurrent startup probes.
const [mode, trace] = process.argv.splice(2, 2);
const args = process.argv.slice(2);
writeFileSync(join(trace, randomUUID()), JSON.stringify(args));

if (mode === "stalled" && args.includes("--help")) {
  setTimeout(() => process.exit(1), 15000);
} else if (mode === "mixed" && args.includes("--version")) {
  console.error("\x1b[32mcodex-cli 0.180.0-alpha.5.1\x1b[0m");
} else if (mode === "mixed" && args.includes("--help")) {
  if (args[1] === "review") {
    console.error("error: unknown subcommand 'review'");
    process.exitCode = 2;
  } else {
    // A missing subcommand may simply return the parent page.
    console.log("Usage: codex exec [OPTIONS] [PROMPT]\r\nCommands:\r\n  resume  Continue\r\n" +
      "Options:\r\n  -o, --output-last-message <FILE>\r\n      --sandbox <MODE>\r\n" +
      "          --json and --effort are mentioned only in this description.");
  }
} else if (args.includes("--version")) {
  console.log(mode === "unknown" ? "unrecognized output" : "codex-cli 0.99.0");
} else if (!args.includes("--help")) {
  // The shared runner fixture understands -o. The trace above keeps the real argv.
  const output = process.argv.indexOf("--output-last-message");
  if (output >= 0) process.argv[output] = "-o";
  await import("./mock-cli.mjs");
} else if (mode === "unknown") {
  console.log("The help format has changed.");
} else if (args[1] === "fork") {
  console.error("error: unrecognized subcommand 'fork'");
  process.exitCode = 2;
} else {
  const command = args.slice(0, -1).join(" ");
  const extra = {
    exec: mode === "no-sandbox" ? "" : "      --sandbox <SANDBOX_MODE>          Select a sandbox",
    "exec resume": "      --effort <LEVEL>                  Reasoning effort",
    "exec review": "      --uncommitted                     Review uncommitted files",
  };
  const commands = command === "exec"
    ? "\nCommands:\n  resume  Resume a session\n  review  Review a change\n  help    Print help\n"
    : "";
  console.log(`Usage: codex ${command} [OPTIONS] [PROMPT]
${commands}
Options:
      --json                             Print JSONL
      --output-last-message <FILE>        Output path
  -m <MODEL>                             Upgrade for --worktree or --effort
${extra[command]}
  -h, --help                              Print help`);
}
