import { randomUUID } from "node:crypto";
import { readFile } from "node:fs/promises";
import { createConnection, type Socket } from "node:net";
import { join } from "node:path";
import type { TaskManager } from "./taskManager.js";

export function monitorDirectory(env = process.env) {
  return env.CODEX_MONITOR_DIR || (env.LOCALAPPDATA && join(env.LOCALAPPDATA, "CodexCliMcp"));
}

// Qt owns the pipe. The server reads shared settings even when no panel is running.
export function connectMonitor(tasks: TaskManager, dir = monitorDirectory()) {
  if (process.platform !== "win32" || !dir) return;
  const instance = randomUUID();
  const endpoint = join(dir, "monitor.pipe");
  let socket: Socket | undefined;
  let closed = false;
  let retry: NodeJS.Timeout | undefined;
  let ticker: NodeJS.Timeout | undefined;
  let last = "";
  let sentAt = 0;

  function publish(force = false) {
    if (!socket?.writable || socket.connecting || socket.writableLength > 128 * 1024) return;
    const data = JSON.stringify({
      type: "snapshot", instance, pid: process.pid, ...tasks.monitorSnapshot(),
    });
    if (data !== last || force || Date.now() - sentAt >= 5000) {
      socket.write(data + "\n");
      last = data;
      sentAt = Date.now();
    }
  }

  function reconnect() {
    if (!closed) retry = setTimeout(discover, 2500).unref();
  }

  async function discover() {
    const name = await readFile(endpoint, "utf8").catch(() => "");
    if (closed) return;
    if (!/^codex-cli-mcp-[0-9a-f]{32}$/.test(name)) return reconnect();
    const client = createConnection("\\\\.\\pipe\\" + name);
    socket = client;
    client.unref();
    client.setEncoding("utf8");
    let buffer = "";
    client.on("connect", () => {
      publish(true);
      ticker = setInterval(publish, 750).unref();
    });
    client.on("data", data => {
      buffer += data;
      if (buffer.length > 16384) return client.destroy();
      let index: number;
      while ((index = buffer.indexOf("\n")) >= 0) {
        const line = buffer.slice(0, index);
        buffer = buffer.slice(index + 1);
        try {
          const command = JSON.parse(line);
          if (command?.instance !== instance || command.type !== "cancel" ||
            typeof command.task_id !== "string" || command.task_id.length !== 36 || closed) continue;
          // Never accept a PID, path, or arbitrary tool call from the monitor.
          void tasks.call("codex_task_cancel", { task_id: command.task_id }).then(result => {
            if (client !== socket || !client.writable) return;
            client.write(JSON.stringify({ type: "cancelled", instance, task_id: command.task_id,
              status: result.status }) + "\n");
            publish(true);
          });
        } catch { client.destroy(); return; }
      }
    });
    client.on("error", () => client.destroy());
    client.once("close", () => {
      clearInterval(ticker);
      socket = undefined;
      last = "";
      reconnect();
    });
  }

  void discover();
  return {
    close() {
      closed = true;
      clearTimeout(retry);
      clearInterval(ticker);
      publish(true);
      socket?.end();
    },
  };
}
