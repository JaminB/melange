#pragma once
// The MCP tool registry (Melange 0.18): tools that an MCP client (Melange.exe --mcp, an external Claude Code) or the
// in-game AI may list and call. Mods declare theirs statically in spice.json ("mcp": {"tools": "mcp/tools.json"}) and
// bind handlers with wum.web.tool; C++ modules add core tools here. Oasis exposes the registry as mcp.tools / mcp.call
// and the channel "mcp" (docs/mcp.md).
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace melange::mcp {
enum ToolFlags : uint32_t {
    kToolReadOnly = 1,     // changes nothing
    kToolMutating = 2,     // changes something: refused over Oasis when [Oasis] ReadOnly=1
    kToolDestructive = 4,  // MCP destructiveHint
    kToolTesting = 8,      // listed and callable only with [Testing] Enabled=1
    kToolIdempotent = 16,  // MCP idempotentHint
};

struct Image {
    std::string data;      // base64
    std::string mimeType;  // "image/png"
};

struct ToolResult {
    bool isError = false;
    std::string text;            // shown to the model; for a structured result, the same value as compact JSON
    std::string structuredJson;  // "" or one JSON object
    std::vector<Image> images;
};

// Runs on the main thread, within one frame's budget. `argsJson` is a JSON object already checked against the
// tool's inputSchema.
using ToolFn = void (*)(std::string_view argsJson, ToolResult& out, void* user);

// Registers a core tool. `name` is the whole MCP name and starts with "test_" or "melange_" ([a-z][a-z0-9_]{0,63});
// `inputSchemaJson` is a JSON object schema (the subset in docs/mcp.md, at most 32 KB). Any thread. Returns a
// handle, or 0 when the name is taken or reserved, or the schema is bad.
int AddTool(const char* name, const char* title, const char* description, const char* inputSchemaJson, ToolFn fn,
            void* user, uint32_t flags);
void RemoveTool(int handle);  // any thread

struct CallOptions {
    std::string caller = "lobby-prompt";  // what a Lua handler sees in ctx.caller
    std::string job;                      // ctx.job, "" = nil
};

// In-process call for the Messages API backend (no Oasis round trip). Checks the arguments, then runs the handler on
// the main thread. `done` is always called exactly once, on the main thread (an unknown tool, bad arguments or an
// unavailable tool come back as an isError result).
void CallAsync(std::string name, std::string argsJson, std::function<void(ToolResult)> done,
               const CallOptions& opt = {});
}  // namespace melange::mcp
