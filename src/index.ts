import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { detectCapabilities } from "./capabilities.js";
import { configFrom } from "./config.js";
import { pruneLogs } from "./logs.js";
import { connectMonitor, monitorDirectory } from "./monitor.js";
import { resolveCodex } from "./program.js";
import { TaskManager } from "./taskManager.js";
import { makeServer } from "./tools.js";

async function main() {
  if (process.env.CODEX_CLI_MCP_CHILD === "1") throw new Error("Recursive Codex MCP invocation refused");
  const config = configFrom(process.env);
  const program = resolveCodex();
  const probes = new AbortController();
  const directory = monitorDirectory();
  // Start the MCP handshake immediately. All jobs share the same bounded probe.
  const tasks = new TaskManager(config, program, detectCapabilities(program, probes.signal), directory);
  const server = makeServer(tasks);
  const monitor = connectMonitor(tasks, directory);
  const cleanup = () => void pruneLogs(config).catch(err => console.error("Log cleanup failed", err));
  const sweep = setInterval(cleanup, 24 * 3600_000).unref();
  cleanup();

  let closing = false;
  const shutdown = () => {
    if (closing) return;
    closing = true;
    probes.abort();
    clearInterval(sweep);
    void tasks.close().then(() => {
      monitor?.close();
      return server.close();
    }).catch(err => {
      console.error("Shutdown failed", err);
      process.exitCode = 1;
    });
  };
  process.stdin.once("end", shutdown);
  process.stdin.once("close", shutdown);
  process.stdin.once("error", shutdown);
  process.stdout.once("error", shutdown);
  process.once("SIGINT", shutdown);
  process.once("SIGTERM", shutdown);
  // The exit event permits synchronous work only. Abort listeners run taskkill synchronously.
  process.once("exit", () => tasks.stopAll());
  if (process.platform === "win32") process.once("SIGBREAK", shutdown);
  server.onclose = shutdown;
  server.onerror = err => console.error("MCP error", err.message);
  await server.connect(new StdioServerTransport());
}

main().catch(err => {
  console.error(err instanceof Error ? err.message : String(err));
  process.exitCode = 1;
});
