#pragma once
// The MCP tool registry behind Oasis mcp.tools / mcp.call (Melange 0.18). Pure: no Lua, no Oasis, no game, so
// tests/mcp_selftest.cpp drives all of it offline. The Sandbox feeds it mod manifests and handlers
// (lua/wum_web.cpp), src/oasis/rpc/mcp.cpp serves it, and melange::mcp (sdk/melange/mcp.h) is its C++ face.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "melange/mcp.h"
#include "tools/json_read.h"

namespace melange::mcp::registry {
constexpr size_t kMaxTools = 64;           // per mod
constexpr size_t kMaxSchemaBytes = 32768;  // per tool, as written back (compact)
constexpr size_t kMaxDescription = 2048;
constexpr size_t kMaxTitle = 80;
constexpr size_t kMaxInstructions = 4096;  // instructions.md per mod
constexpr size_t kMaxToolsFileBytes = 1u << 20;

inline constexpr char kFormat[] = "melange-mcp-tools-1";

// What the registry asks the game about. Any member may be null (then: phase "menu", every mod allowed, testing off).
struct Env {
    std::string (*phase)() = nullptr;                    // "menu" | "lobby" | "match"
    bool (*modAllowed)(const std::string& modId) = nullptr;  // is the mod in [AI] ToolMods
    bool (*testingEnabled)() = nullptr;                  // [Testing] Enabled
};
void SetEnv(const Env& e);

// ---- manifest (mcp/tools.json)
struct ToolDecl {
    std::string name, title, description;
    std::string schemaJson;  // compact, as validated
    bool mutating = false, destructive = false, idempotent = false;
    std::vector<std::string> phases;  // subset of menu/lobby/match; never empty
};
struct ModTools {
    std::string modId;
    std::vector<ToolDecl> tools;  // empty when `error` is set
    std::string instructions;
    std::string error;            // "" = fine; shown on the Mods page, the mod's tools are off
};

// "<modid>_<name>", with '-' and '.' in the id turned into '_'.
std::string FullName(const std::string& modId, const std::string& name);
bool ValidToolName(const std::string& name);  // [a-z][a-z0-9_]{0,40}

// Parses and validates a tools.json. False with `err` set (first problem, with a position or path).
bool ParseToolsFile(std::string_view text, std::vector<ToolDecl>* out, std::string* err);
// The supported JSON Schema subset (docs/mcp.md). False with `err` naming the path and the keyword.
bool CheckSchema(const json::Value& schema, std::string* err);
// The first way `args` breaks `schema`, as "args.x: why" (erg-mcp's messages, with did-you-mean for unknown keys).
// "" = valid.
std::string ValidateValue(const json::Value& schema, const json::Value& value, const std::string& path = "args");

// Builds a mod's declaration. `toolsText` is the file's content ("" with `readError` set when it could not be read);
// never fails: a problem lands in ->error and the tools stay empty. Also checks the full names against the other
// mods' and the core tools' (collisions are an error).
std::shared_ptr<ModTools> MakeModTools(const std::string& modId, std::string_view toolsText, const std::string& readError,
                                       std::string_view instructions);
bool Declares(const ModTools& m, const std::string& name);

// ---- publishing (main thread; AddTool/RemoveTool in sdk/melange/mcp.h are any-thread)
void SetMod(std::shared_ptr<const ModTools> m);  // replaces the mod's declarations (its handlers are dropped)
void ClearMod(const std::string& modId);         // the mod unloaded
std::string ModError(const std::string& modId);  // the manifest error of a loaded mod, "" if none

struct CallCtx {
    std::string client = "mcp";  // "mcp" | "ai"
    std::string caller = "external";  // "external" | "lobby-prompt"
    std::string job;
};
using Handler = std::function<void(std::string_view argsJson, const CallCtx& ctx, ToolResult& out)>;
// Binds a Lua (or other) handler to a declared tool of `modId`. Returns a handle, or 0 when the mod does not declare
// `name` or the tool already has a handler.
int BindHandler(const std::string& modId, const std::string& name, Handler fn);
void UnbindHandler(int handle);

// ---- query
struct ToolInfo {
    std::string name, title, description, schemaJson, mod;  // mod "" = core
    bool readOnly = false, mutating = false, destructive = false, idempotent = false;
    bool available = false;
    std::string why;  // when !available
};
struct Listing {
    uint64_t rev = 0;
    std::string phase;
    std::vector<ToolInfo> tools;  // sorted by name
    std::string instructions;
};
Listing List();
std::string ListJson();                    // the mcp.tools result
uint64_t Rev();
void Touch();  // bumps the revision and notifies: the game calls it when availability changes (phase, [Testing], [AI] ToolMods)
bool IsMutating(const std::string& name);  // false for an unknown tool

// Runs a tool now, on the calling (main) thread: finds it, checks availability and the arguments, runs the handler.
// Every failure is an isError result. `mutating` (optional) reports whether the tool mutates, before it runs.
ToolResult Call(const std::string& name, std::string_view argsJson, const CallCtx& ctx, bool* mutating = nullptr);
std::string ResultJson(const ToolResult& r);  // the mcp.call result

using ChangeFn = void (*)(void* user);
int OnChange(ChangeFn fn, void* user);  // called on whichever thread changed the registry
void RemoveOnChange(int handle);

// Runs queued CallAsync jobs (at most a few per call). Main thread, once per frame.
void PumpMain();
void ResetForTest();  // drops everything (selftests)

// The implementations behind melange::mcp::AddTool / RemoveTool / CallAsync (sdk/melange/mcp.h).
int AddCoreTool(const char* name, const char* title, const char* description, const char* inputSchemaJson, ToolFn fn, void* user,
                uint32_t flags);
void RemoveCoreTool(int handle);
void QueueCall(std::string name, std::string argsJson, std::function<void(ToolResult)> done, const CallOptions& opt);
}  // namespace melange::mcp::registry
