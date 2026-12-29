// clientInfo is self-reported. Only keep known labels, never arbitrary handshake
// text (paths, command lines, tokens, etc.). This is display metadata only.
const aliases = new Map<string, string>();
function register(label: string, ...names: string[]) {
  for (const name of [label, ...names]) aliases.set(key(name), label);
}

function key(name: string): string {
  return name.trim().toLowerCase().replace(/[-_]/g, " ");
}

register("Antigravity", "Google Antigravity", "Antigravity IDE", "Antigravity Client", "Antigravity MCP Client");
register("Claude Code", "ClaudeCode", "Claude Code MCP Client");
register("Claude Desktop", "ClaudeDesktop", "Claude Desktop App");
register("Gemini CLI", "GeminiCLI", "Google Gemini CLI", "Gemini CLI MCP Client");
register("Cursor", "Cursor IDE", "Cursor VSCode", "Cursor MCP Client");
register("VS Code", "VSCode", "Visual Studio Code", "Visual Studio Code Insiders");
register("Cline", "Cline MCP Client");
register("Roo Code", "RooCode", "Roo Code MCP Client");
register("Windsurf", "Windsurf IDE", "Windsurf MCP Client");
register("GitHub Copilot", "GitHub Copilot Chat", "GitHub Copilot CLI");
register("MCP Inspector", "Model Context Protocol Inspector");

function known(name?: string): string | undefined {
  return name && name.length <= 80 ? aliases.get(key(name)) : undefined;
}

export function detectClientName(info?: { name: string; title?: string }): string {
  return known(info?.name) ?? known(info?.title) ?? "";
}

// Explicit local labels let users distinguish clients behind a generic proxy.
export function clientNameOverride(raw?: string): string {
  const label = raw?.trim();
  if (!label || label.length > 32 || !/^\p{L}(?:[ ._-]?[\p{L}\p{Nd}])*$/u.test(label)) return "";
  if (label === "全部来源" || label === "未知来源") return ""; // Reserved console filters.
  if (/(?:^|[ ._-])(?:sk[-_]|gh[pousr]_|github_pat_|Bearer |eyJ|(?:api[ _-]?key|token|secret)[ _-])/i.test(label)
      || /^(?:AKIA|ASIA)[A-Z0-9]{16}|[0-9a-f]{20}/i.test(label)) return "";
  return known(label) ?? label;
}
