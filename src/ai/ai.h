#pragma once
// wum.ai's host (Melange 0.18): the in-game AI prompt for client mods in [AI] ToolMods. lua/wum_ai.cpp is the Lua face
// and checks argument types and the click; this module checks the rest (the mod list, the match, the lobby host, the
// backend, one job per machine), runs the job and reports it as melange.ai events to the calling mod only.
// Main thread only. ai.cpp implements it; sandbox_selftest fakes it (tests/sandbox_fakes_ai.inc).
//
// Backend claude-code (backend_claude.cpp): the player's own Claude Code (`claude -p`, stream-json) in a Job Object,
// with Melange.exe --mcp as its only MCP server, so its tools are the game's registry (mcp/registry.h). No key and no
// token pass through Lua, the command line or a file Melange writes: Melange.exe reads the Oasis URL from the
// per-instance oasis_url.txt itself. The Messages API backend is ai-04's (Backend=api).
#include <cstdint>
#include <string>
#include <vector>

#include "tools/json_read.h"

namespace melange::ai {
// The calling mod may use wum.ai ([AI] ToolMods).
bool ModAllowed(const std::string& mod);

struct Status {
    std::string backend = "none";  // "claude-code" | "api" | "none"
    std::string reason;            // backend "none": "off" | "checking" | "no-claude" | "api-unavailable" | "unavailable"
    std::string model;
    bool claudeFound = false, checking = false;
    std::string claudeVersion, claudePath;
    std::string apiKey = "unset";  // "set" | "unset" (never the key)
    bool busy = false;             // a job runs on this machine (this game or another)
    bool oasis = false;            // Oasis is running
    bool phone = false;            // PhoneAllowed
};
Status GetStatus();
// The host's paired phone may work wum.ai: [AI] Phone (default 1), and Oasis is not read-only.
bool PhoneAllowed();

struct AskReq {
    std::string mod;
    std::string prompt, system;
    std::vector<std::string> tools;  // MCP names or prefixes ("landsraad_"); empty = the mod's own tools
    int maxTurns = 0;                // 0 = [AI] MaxTurns; never more than it
    // A click was delivered to the mod within 2 s (the binding checks input::gesture), or this is the paired phone's tap
    // (lua/phone_tap.h).
    bool gesture = false;
};
// Starts a job. Its id (never 0), or 0 and the reason: "not-allowed" | "in-match" | "not-host" | "no-backend" | "busy" |
// "gesture" | "unavailable".
uint32_t Ask(const AskReq& r, std::string* reason);
// Stops `mod`'s job `job` (claude and its Melange.exe child are killed). false when it is not running.
bool Cancel(const std::string& mod, uint32_t job);

struct ConnectInfo {
    std::string command;       // the `claude mcp add ...` line for an external Claude Code (no token)
    std::string melangeExe;    // "" when Melange.exe is not next to melange.asi
    bool claudeFound = false, checking = false;
    std::string claudeVersion;
    int registered = -1;       // 1 yes, 0 no, -1 unknown yet (`claude mcp get melange` runs once per session)
};
ConnectInfo GetConnectInfo();
// Runs `claude mcp add --scope user melange -- <Melange.exe> --mcp` on a worker; the answer comes as a melange.ai event
// {type = "register", ok, message}. false and "no-claude" | "no-exe" | "busy" | "gesture".
bool RegisterClaude(const std::string& mod, bool gesture, std::string* reason);

// Opens Melange's own secure-entry modal for [AI] ApiKey (core/secrets.h: the text goes to DPAPI and the ini, never to
// Lua). Needs the click like ask(). false and "not-allowed" | "gesture" | "busy" (a modal is already open) |
// "unavailable". The answer comes as a melange.ai event {type = "key", state = "set" | "cleared" | "cancelled"}.
bool RequestKey(const std::string& mod, bool gesture, std::string* reason);

// Delivery to Lua, installed once by wum_ai.cpp. Main thread.
class Sink {
public:
    virtual ~Sink() = default;
    virtual void Event(const std::string& mod, const json::Value& payload) = 0;  // a melange.ai event for `mod` only
};
void SetSink(Sink* sink);

// The id of the job that runs now, or 0 (Oasis mcp.call tags a call that carries it as the lobby prompt's).
uint32_t ActiveJob();

// prompt.cpp: the core preamble (stable text first, for prompt caching) and the job's system prompt.
const char* Preamble();
std::string SystemPrompt(const std::string& modSystem);
}  // namespace melange::ai
