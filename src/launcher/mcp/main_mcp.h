#pragma once
// Melange.exe --mcp [--url <launch url>] [--url-file <path>] [--game <dir>] [--list-tools]
// An MCP server on stdio for the running game (see docs/mcp.md). It runs before the window, WebView2, the updater, the
// single-instance check and launcher.log: nothing here may print to stdout except protocol messages.
#include <string>
#include <vector>

namespace melange::launcher::mcp {
bool IsMcpCommand(const std::vector<std::wstring>& args);
int Main(const std::vector<std::wstring>& args);
}  // namespace melange::launcher::mcp
