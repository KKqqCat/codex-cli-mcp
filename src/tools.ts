import { Server } from "@modelcontextprotocol/sdk/server/index.js";
import { CallToolRequestSchema, ListToolsRequestSchema, type Tool } from "@modelcontextprotocol/sdk/types.js";
import { z } from "zod";
import { schemas, type ToolName } from "./requests.js";
import type { TaskManager } from "./taskManager.js";

const descriptions: Record<ToolName, string> = {
  codex_exec: "Start a fresh Codex task. Poll running tasks with codex_task_status. Ephemeral sessions cannot resume, fork or use worktree.",
  codex_resume: "Continue a saved session in place. Poll running tasks with codex_task_status.",
  codex_fork: "Branch a saved session with inherited history and a new ID. Poll running tasks with codex_task_status.",
  codex_review: "Run a native review. Choose one of prompt, base, commit or uncommitted (default). Poll with codex_task_status.",
  codex_task_status: "Get a task by ID, optionally waiting up to 120 seconds. Omit ID for tasks, limits and CLI capabilities.",
  codex_task_cancel: "Stop a running task and its process tree. Existing file edits are preserved.",
};

export function makeServer(manager: TaskManager) {
  // Use the SDK's protocol handler so invalid arguments also get structured error codes.
  const server = new Server({ name: "codex-cli-mcp", version: "1.2.0" }, { capabilities: { tools: {} } });
  const identify = () => manager.setClientInfo(server.getClientVersion());
  server.oninitialized = identify;
  const tools: Tool[] = (Object.keys(schemas) as ToolName[]).map(name => {
    const schema = z.toJSONSchema(schemas[name], { io: "input", target: "draft-7" });
    delete schema.$schema;
    return { name, description: descriptions[name], inputSchema: schema as Tool["inputSchema"] };
  });
  server.setRequestHandler(ListToolsRequestSchema, () => ({ tools }));
  server.setRequestHandler(CallToolRequestSchema, async ({ params }, { signal }) => {
    // Some clients call tools before sending notifications/initialized.
    identify();
    const result = await manager.call(params.name, params.arguments, signal);
    return {
      content: [{ type: "text" as const, text: JSON.stringify(result) }],
      structuredContent: result,
      ...(result.status === "failed" ? { isError: true } : {}),
    };
  });
  return server;
}
