#pragma once
// wum.ai's pure logic (Melange 0.18): the [AI] settings and their limits, the [AI] ToolMods list, the Claude Code search
// order and version gate, the claude command line (Windows argument quoting, the cmd.exe shim case, the MCP config that
// points at Melange.exe --mcp), the rules wum.ai.ask is refused by, and the stream-json parser that turns Claude Code's
// output into the melange.ai events. Header-only and portable: no windows.h, only std, tools/json_read.h and
// tools/json_mini.h, so tests/ai_selftest.cpp runs it against recorded Claude Code transcripts without a game.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::ai::logic {
inline constexpr char kServerName[] = "melange";          // the MCP server name in the job's --mcp-config
inline constexpr char kToolPrefix[] = "mcp__melange__";   // Claude Code's name for a tool of that server
inline constexpr size_t kMaxPrompt = 4000;                // wum.ai.ask{prompt}, bytes
inline constexpr size_t kMaxSystem = 16384;               // wum.ai.ask{system}, bytes
inline constexpr size_t kMaxToolSpecs = 64;               // wum.ai.ask{tools} entries
inline constexpr size_t kMaxJobTools = 128;               // tool names one job may allow
inline constexpr size_t kSummaryChars = 120;              // a step's summary, bytes (UTF-8 safe)
inline constexpr size_t kMaxResultText = 32768;           // done.text, bytes
inline constexpr size_t kMaxLine = 8u << 20;              // one stream-json line; longer ones are skipped
inline constexpr size_t kMaxCommandLine = 32000;          // CreateProcessW allows 32767 characters

// ---------------------------------------------------------------- [AI] settings
struct Config {
    std::string backend = "auto";          // auto | claude-code | api | off
    std::string model = "claude-opus-5-5";
    std::string effort = "medium";         // low | medium | high | xhigh | max
    std::string claudePath;                // "" = not set
    std::string toolMods = "landsraad";
    int maxTurns = 24;
    double maxBudgetUSD = 1.0;
    int timeoutSec = 240;
};

// A model id is put on a command line: letters, digits and . _ - : [ ] only, 1..64 bytes.
inline bool ValidModel(std::string_view m) {
    if (m.empty() || m.size() > 64) return false;
    for (unsigned char c : m)
        if (!std::isalnum(c) && c != '.' && c != '_' && c != '-' && c != ':' && c != '[' && c != ']') return false;
    return true;
}

inline std::string Lower(std::string_view s) {
    std::string o(s);
    for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

inline std::string Trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

// Out-of-range or unknown values fall back to the defaults (or the nearest limit for numbers).
inline Config Sanitize(Config c) {
    const Config d;
    c.backend = Lower(Trim(c.backend));
    if (c.backend != "auto" && c.backend != "claude-code" && c.backend != "api" && c.backend != "off") c.backend = d.backend;
    c.model = Trim(c.model);
    if (!ValidModel(c.model)) c.model = d.model;
    c.effort = Lower(Trim(c.effort));
    if (c.effort != "low" && c.effort != "medium" && c.effort != "high" && c.effort != "xhigh" && c.effort != "max")
        c.effort = d.effort;
    c.claudePath = Trim(c.claudePath);
    if (c.claudePath.size() >= 2 && c.claudePath.front() == '"' && c.claudePath.back() == '"')
        c.claudePath = c.claudePath.substr(1, c.claudePath.size() - 2);
    c.maxTurns = std::clamp(c.maxTurns, 1, 100);
    if (!std::isfinite(c.maxBudgetUSD)) c.maxBudgetUSD = d.maxBudgetUSD;
    c.maxBudgetUSD = std::clamp(c.maxBudgetUSD, 0.01, 50.0);
    c.timeoutSec = std::clamp(c.timeoutSec, 30, 1800);
    return c;
}

// [AI] ToolMods: ids separated by commas, semicolons or white space; "*" allows every mod (the same rule as Oasis mcp.*).
inline bool ToolModAllowed(std::string_view list, std::string_view modId) {
    if (modId.empty()) return false;
    size_t i = 0;
    auto sep = [](char c) { return c == ',' || c == ';' || c == ' ' || c == '\t'; };
    while (i < list.size()) {
        while (i < list.size() && sep(list[i])) ++i;
        size_t j = i;
        while (j < list.size() && !sep(list[j])) ++j;
        if (j > i) {
            const std::string_view id = list.substr(i, j - i);
            if (id == "*" || id == modId) return true;
        }
        i = j;
    }
    return false;
}

// "<modid>_" with '-' and '.' mapped to '_': the prefix of a mod's MCP tool names (mcp/registry.h FullName).
inline std::string ModToolPrefix(std::string_view modId) {
    std::string s(modId);
    for (char& c : s)
        if (c == '-' || c == '.') c = '_';
    return s + "_";
}

// ---------------------------------------------------------------- finding Claude Code
struct Version {
    int major = 0, minor = 0, patch = 0;
    bool ok = false;
};
// The version these flags were verified on (Claude Code 2.1.332, 2026-11-26): -p reading the prompt from stdin,
// --output-format stream-json --verbose, --mcp-config <file>, --strict-mcp-config, --tools "", --allowedTools,
// --permission-mode dontAsk, --max-turns, --max-budget-usd, --no-session-persistence, --append-system-prompt-file,
// --effort, --disable-slash-commands. Older builds get the fallback set (ClaudeArgs).
inline constexpr Version kVerified{2, 1, 332, true};

// "2.1.332 (Claude Code)" -> 2.1.332. The first a.b.c in the text.
inline Version ParseVersion(std::string_view s) {
    Version v;
    for (size_t i = 0; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i])) || (i && std::isdigit(static_cast<unsigned char>(s[i - 1])))) continue;
        int parts[3] = {0, 0, 0};
        size_t j = i;
        int n = 0;
        for (; n < 3; ++n) {
            if (j >= s.size() || !std::isdigit(static_cast<unsigned char>(s[j]))) break;
            long x = 0;
            while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) && x < 1000000) x = x * 10 + (s[j++] - '0');
            parts[n] = static_cast<int>(x);
            if (n < 2) {
                if (j >= s.size() || s[j] != '.') {
                    ++n;
                    break;
                }
                ++j;
            }
        }
        if (n >= 3) {
            v = {parts[0], parts[1], parts[2], true};
            return v;
        }
    }
    return v;
}

inline bool AtLeast(const Version& v, const Version& min) {
    if (!v.ok) return false;
    if (v.major != min.major) return v.major > min.major;
    if (v.minor != min.minor) return v.minor > min.minor;
    return v.patch >= min.patch;
}

inline std::string VersionText(const Version& v) {
    return v.ok ? std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch) : std::string();
}

inline bool EndsWithI(std::string_view s, std::string_view suf) {
    return s.size() >= suf.size() && Lower(s.substr(s.size() - suf.size())) == Lower(suf);
}
// An npm shim (claude.cmd): it runs through cmd.exe.
inline bool IsCmdShim(std::string_view path) { return EndsWithI(path, ".cmd") || EndsWithI(path, ".bat"); }

inline bool IsAbsoluteWin(std::string_view p) {
    return (p.size() >= 3 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':' && (p[2] == '\\' || p[2] == '/')) ||
           (p.size() >= 2 && (p[0] == '\\' || p[0] == '/') && (p[1] == '\\' || p[1] == '/'));
}

inline std::string JoinPath(std::string dir, std::string_view leaf) {
    while (!dir.empty() && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back();
    return dir + "\\" + std::string(leaf);
}

struct SearchIn {
    std::string userProfile;  // %USERPROFILE%
    std::string path;         // %PATH%
    std::string claudePath;   // [AI] ClaudePath ("" = not set): a file, or a folder holding claude.exe / claude.cmd
};
// Where Claude Code is looked for, in order: %USERPROFILE%\.local\bin\claude.exe (the native installer), then each
// absolute folder of PATH (claude.exe before claude.cmd in each, as Windows does), then [AI] ClaudePath.
inline std::vector<std::string> ClaudeCandidates(const SearchIn& in) {
    std::vector<std::string> out;
    if (IsAbsoluteWin(in.userProfile)) out.push_back(JoinPath(JoinPath(JoinPath(in.userProfile, ".local"), "bin"), "claude.exe"));
    size_t i = 0;
    while (i <= in.path.size()) {
        size_t j = in.path.find(';', i);
        if (j == std::string::npos) j = in.path.size();
        std::string dir = Trim(std::string_view(in.path).substr(i, j - i));
        if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
        if (IsAbsoluteWin(dir)) {  // never a relative folder (".", the current directory)
            out.push_back(JoinPath(dir, "claude.exe"));
            out.push_back(JoinPath(dir, "claude.cmd"));
        }
        i = j + 1;
    }
    if (IsAbsoluteWin(in.claudePath)) {
        if (EndsWithI(in.claudePath, ".exe") || IsCmdShim(in.claudePath)) {
            out.push_back(in.claudePath);
        } else {
            out.push_back(JoinPath(in.claudePath, "claude.exe"));
            out.push_back(JoinPath(in.claudePath, "claude.cmd"));
        }
    }
    return out;
}

// The first candidate `exists(path)` accepts, or "".
template <class Exists>
std::string FindClaude(const SearchIn& in, Exists exists) {
    for (const std::string& c : ClaudeCandidates(in))
        if (exists(c)) return c;
    return {};
}

// ---------------------------------------------------------------- the command line
// One argument as CommandLineToArgvW (and the C runtime) reads it back.
inline std::string QuoteArg(std::string_view a) {
    if (!a.empty() && a.find_first_of(" \t\n\v\"") == std::string_view::npos) return std::string(a);
    std::string o = "\"";
    size_t bs = 0;
    for (char c : a) {
        if (c == '\\') {
            ++bs;
            continue;
        }
        if (c == '"') {
            o.append(bs * 2 + 1, '\\');
        } else {
            o.append(bs, '\\');
        }
        bs = 0;
        o += c;
    }
    o.append(bs * 2, '\\');
    o += '"';
    return o;
}

// cmd.exe expands %VAR% and !VAR! and reads " as a quote toggle even inside an argument: such text never goes through
// a cmd shim. Only the fallback's inline system prompt can contain them, and it is cleaned by CmdSafeText.
inline bool CmdSafe(std::string_view a) { return a.find_first_of("\"%!\r\n") == std::string_view::npos; }
inline std::string CmdSafeText(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        if (c == '"') o += '\'';
        else if (c == '%') o += " percent";
        else if (c == '!') o += '.';
        else if (c == '\r' || c == '\n') o += ' ';
        else o += c;
    }
    return o;
}

struct JobArgs {
    std::string model, effort;
    int maxTurns = 24;
    double maxBudgetUSD = 1.0;
    std::string mcpConfigPath;            // the job's MCP config file (no token in it)
    std::string systemPath, systemText;   // the system prompt: a file (verified flags) or inline text (fallback)
    std::vector<std::string> allowed;     // MCP tool names ("landsraad_get_rules"), without the mcp__melange__ prefix
    bool verified = true;                 // AtLeast(version, kVerified): the verified flag set, else the fallback
    bool viaCmd = false;                  // a claude.cmd shim
};

// Built-in Claude Code tools the fallback denies, for builds that may not know --tools "".
inline constexpr char kDenyBuiltins[] =
    "Bash,PowerShell,Edit,Write,Read,Glob,Grep,WebFetch,WebSearch,Task,Agent,NotebookEdit,TodoWrite,Skill";

// The arguments after the program name. The prompt is not among them: it goes to claude's stdin.
inline std::vector<std::string> ClaudeArgs(const JobArgs& j) {
    std::vector<std::string> a = {"-p", "--output-format", "stream-json", "--verbose", "--model", j.model,
                                  "--mcp-config", j.mcpConfigPath, "--strict-mcp-config"};
    std::string allowed;
    for (const std::string& t : j.allowed) allowed += (allowed.empty() ? "" : ",") + std::string(kToolPrefix) + t;
    if (j.verified) {
        a.insert(a.end(), {"--tools", ""});
    } else {
        a.insert(a.end(), {"--disallowedTools", kDenyBuiltins});
    }
    if (!allowed.empty()) a.insert(a.end(), {"--allowedTools", allowed});
    char budget[32];
    snprintf(budget, sizeof(budget), "%.2f", j.maxBudgetUSD);
    a.insert(a.end(), {"--permission-mode", "dontAsk", "--max-turns", std::to_string(j.maxTurns), "--max-budget-usd", budget,
                       "--no-session-persistence"});
    if (j.verified) {
        a.insert(a.end(), {"--effort", j.effort, "--disable-slash-commands"});
        if (!j.systemPath.empty()) a.insert(a.end(), {"--append-system-prompt-file", j.systemPath});
    } else if (!j.systemText.empty()) {
        a.insert(a.end(), {"--append-system-prompt", j.viaCmd ? CmdSafeText(j.systemText) : j.systemText});
    }
    return a;
}

// The whole command line (UTF-8) for CreateProcessW. A cmd shim runs as `cmd.exe /d /s /c ""<shim>" args"` with every
// argument quoted; false when an argument is not safe for cmd.exe (CmdSafe) or the line is too long.
inline bool CommandLine(const std::string& exe, const std::vector<std::string>& args, bool viaCmd, std::string* out) {
    std::string s;
    if (viaCmd) {
        if (!CmdSafe(exe)) return false;
        s = "cmd.exe /d /s /c \"\"" + exe + "\"";
        for (const std::string& a : args) {
            if (!CmdSafe(a)) return false;
            s += " \"" + a + "\"";  // a trailing backslash would escape the quote for the C runtime: never in these args
            if (!a.empty() && a.back() == '\\') return false;
        }
        s += "\"";
    } else {
        s = QuoteArg(exe);
        for (const std::string& a : args) s += " " + QuoteArg(a);
    }
    if (s.size() > kMaxCommandLine) return false;
    *out = std::move(s);
    return true;
}

// The job's --mcp-config file: Melange.exe --mcp, which reads the Oasis URL (and its token) from the per-instance file
// at run time. Nothing secret is in it.
inline std::string McpConfigJson(const std::string& melangeExe, const std::string& urlFile, uint32_t job = 0) {
    using jsonmini::Arr;
    using jsonmini::Obj;
    Arr args;
    args.Str("--mcp").Str("--url-file").Str(urlFile);
    if (job) args.Str("--job").Str(std::to_string(job));
    const std::string server = Obj().Str("command", melangeExe).Raw("args", args.End()).End();
    return Obj().Raw("mcpServers", Obj().Raw(kServerName, server).End()).End();
}

// The line connectInfo() shows and registerClaude() runs (the token is not in it).
inline std::string RegisterCommand(const std::string& melangeExe) {
    return "claude mcp add --scope user melange -- \"" + melangeExe + "\" --mcp";
}
inline std::vector<std::string> RegisterArgs(const std::string& melangeExe) {
    return {"mcp", "add", "--scope", "user", kServerName, "--", melangeExe, "--mcp"};
}

// ---------------------------------------------------------------- wum.ai.ask refusals
struct AskEnv {
    bool modAllowed = false;   // the caller is in [AI] ToolMods
    bool inMatch = false;      // a match, its loading or its results screen
    bool inLobby = false;      // a Steam (or LocalNet) lobby
    bool isHost = false;       // this machine owns that lobby
    bool backend = false;      // a backend can run a job
    bool busy = false;         // a job runs (this game or another on this machine)
    bool gesture = false;      // a click was delivered to the caller within 2 s
};
// "" = allowed, else the reason wum.ai.ask returns, checked in this order.
inline const char* AskRefusal(const AskEnv& e) {
    if (!e.modAllowed) return "not-allowed";
    if (e.inMatch) return "in-match";
    if (e.inLobby && !e.isHost) return "not-host";
    if (!e.backend) return "no-backend";
    if (e.busy) return "busy";
    if (!e.gesture) return "gesture";
    return "";
}

// wum.ai.ask{tools}: each entry is a whole MCP name or a prefix ending in '_' ("landsraad_"); the job allows every
// registered name it covers. With no entries, the caller's own prefix.
inline bool ToolSpecMatches(std::string_view spec, std::string_view name) {
    if (spec.empty()) return false;
    if (spec.back() == '_' || spec.back() == '*') {
        const std::string_view p = spec.back() == '*' ? spec.substr(0, spec.size() - 1) : spec;
        return name.size() > p.size() && name.substr(0, p.size()) == p;
    }
    return name == spec;
}
inline bool ValidToolSpec(std::string_view s) {
    if (s.empty() || s.size() > 64) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const bool last = i + 1 == s.size();
        if (!(std::islower(c) || std::isdigit(c) || c == '_' || (last && c == '*'))) return false;
    }
    return std::islower(static_cast<unsigned char>(s[0])) != 0;
}
inline std::vector<std::string> SelectTools(const std::vector<std::string>& specs, const std::vector<std::string>& names) {
    std::vector<std::string> out;
    for (const std::string& n : names) {
        for (const std::string& s : specs) {
            if (ToolSpecMatches(s, n)) {
                out.push_back(n);
                break;
            }
        }
        if (out.size() >= kMaxJobTools) break;
    }
    return out;
}

// ---------------------------------------------------------------- text helpers
// At most `max` bytes, never cutting a UTF-8 sequence; "..." marks a cut.
inline std::string Clip(std::string_view s, size_t max) {
    if (s.size() <= max) return std::string(s);
    size_t n = max >= 3 ? max - 3 : 0;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return std::string(s.substr(0, n)) + "...";
}
// White space runs become one space; the ends are trimmed.
inline std::string OneLine(std::string_view s) {
    std::string o;
    bool space = false;
    for (char c : s) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            space = !o.empty();
            continue;
        }
        if (space) o += ' ';
        space = false;
        o += c;
    }
    return o;
}

inline void WriteCompact(const json::Value& v, std::string* o, size_t cap) {
    if (o->size() > cap) return;
    switch (v.type) {
        case json::Type::Null: *o += "null"; break;
        case json::Type::Bool: *o += v.boolean ? "true" : "false"; break;
        case json::Type::Number: {
            char b[40];
            if (v.IsInteger()) snprintf(b, sizeof(b), "%.0f", v.number);
            else snprintf(b, sizeof(b), "%.6g", v.number);
            *o += b;
            break;
        }
        case json::Type::String: *o += "\"" + jsonmini::Escape(v.string) + "\""; break;
        case json::Type::Array:
            *o += '[';
            for (size_t i = 0; i < v.items.size() && o->size() <= cap; ++i) {
                if (i) *o += ',';
                WriteCompact(v.items[i], o, cap);
            }
            *o += ']';
            break;
        case json::Type::Object:
            *o += '{';
            for (size_t i = 0; i < v.members.size() && o->size() <= cap; ++i) {
                if (i) *o += ',';
                *o += "\"" + jsonmini::Escape(v.members[i].first) + "\":";
                WriteCompact(v.members[i].second, o, cap);
            }
            *o += '}';
            break;
    }
}
// A tool's arguments as compact JSON, clipped to kSummaryChars.
inline std::string SummarizeArgs(const json::Value& input) {
    std::string s;
    WriteCompact(input, &s, kSummaryChars * 2);
    return Clip(s, kSummaryChars);
}

// "mcp__melange__landsraad_get_rules" -> "landsraad_get_rules"; other names are kept whole.
inline std::string ToolName(std::string_view claudeName) {
    const std::string_view p = kToolPrefix;
    if (claudeName.size() > p.size() && claudeName.substr(0, p.size()) == p) return std::string(claudeName.substr(p.size()));
    return std::string(claudeName);
}

// ---------------------------------------------------------------- stream-json
// What one job reports, in order: a "step" per thinking block, text block and tool call (and a "tool-error" step when a
// tool answered with an error), then exactly one "done" or "error".
struct Out {
    std::string type;    // "step" | "done" | "error"
    std::string kind;    // step: "thinking" | "text" | "tool" | "tool-error"
    std::string tool;    // step tool / tool-error: the MCP tool name
    std::string summary;
    // done
    std::string text;
    int64_t inputTokens = 0, outputTokens = 0, cacheRead = 0, cacheWrite = 0;
    double costUSD = 0;
    int turns = 0;
    // error
    std::string reason, message;
    std::string category;  // error "refusal" (Messages API backend): stop_details.category, "" when none
    bool abort = false;  // the job must be stopped now (an error before claude finished by itself)
};

inline const json::Value* Member(const json::Value& v, std::string_view k) { return v.IsObject() ? v.Get(k) : nullptr; }
inline std::string StrOf(const json::Value* v) { return v && v->IsString() ? v->string : std::string(); }
inline double NumOf(const json::Value* v) { return v && v->IsNumber() && std::isfinite(v->number) ? v->number : 0.0; }
inline int64_t IntOf(const json::Value* v) {
    const double d = NumOf(v);
    return d > 0 && d < 9.0e15 ? static_cast<int64_t>(d) : 0;
}

// The text of a tool_result's content: a string, or the text blocks of an array.
inline std::string ContentText(const json::Value* c) {
    if (!c) return {};
    if (c->IsString()) return c->string;
    std::string s;
    if (c->IsArray())
        for (const json::Value& b : c->items)
            if (StrOf(Member(b, "type")) == "text") s += (s.empty() ? "" : " ") + StrOf(Member(b, "text"));
    return s;
}

// The reason a result record reports, "" for a success.
inline std::string ResultReason(const json::Value& r, std::string* message) {
    const std::string subtype = StrOf(Member(r, "subtype"));
    const std::string terminal = StrOf(Member(r, "terminal_reason"));
    const std::string stop = StrOf(Member(r, "stop_reason"));
    const json::Value* ie = Member(r, "is_error");
    const bool isError = ie && ie->IsBool() && ie->boolean;
    std::string msg = StrOf(Member(r, "result"));
    if (const json::Value* errs = Member(r, "errors"); errs && errs->IsArray())
        for (const json::Value& e : errs->items)
            if (e.IsString()) msg += (msg.empty() ? "" : "; ") + e.string;
    *message = Clip(OneLine(msg), 1024);
    if (subtype == "error_max_budget_usd" || terminal == "budget_exhausted") return "budget";
    if (subtype == "error_max_turns" || terminal == "max_turns") return "turns";
    if (stop == "refusal") return "refusal";
    if (!isError && subtype.rfind("error", 0) != 0) return "";
    const int status = static_cast<int>(NumOf(Member(r, "api_error_status")));
    const std::string apiType = StrOf(Member(r, "api_error_type"));
    if (status == 401 || status == 403 || apiType == "authentication_error" || apiType == "permission_error") return "auth";
    if (status == 429 || apiType == "rate_limit_error") return "rate-limit";
    if (status == 529 || status >= 500 || apiType == "overloaded_error" || apiType == "api_error") return "overloaded";
    if (status == 404 || apiType == "not_found_error") return "model";
    if (terminal == "network_error" || apiType == "connection_error") return "network";
    return "claude-exit";
}

class Stream {
public:
    // One stdout line. Lines that are not JSON objects (or are too long) are ignored.
    void Feed(std::string_view line, std::vector<Out>* out) {
        if (finished_) return;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
        if (line.empty() || line.size() > kMaxLine || line.front() != '{') return;
        json::Value v;
        json::Error err;
        if (!json::Parse(line, &v, &err, kMaxLine) || !v.IsObject()) return;
        const std::string type = StrOf(Member(v, "type"));
        if (type == "system") return System(v, out);
        if (type == "assistant") return Assistant(v, out);
        if (type == "user") return User(v, out);
        if (type == "result") return Result(v, out);
    }
    // claude exited (or was stopped). The final event if none came yet: `why` is "cancelled", "timeout", or "" for an
    // exit on its own (then "claude-exit" with the exit code and the end of stderr).
    void Finish(const std::string& why, unsigned long exitCode, const std::string& stderrTail, std::vector<Out>* out) {
        if (finished_) return;
        finished_ = true;
        Out e;
        e.type = "error";
        if (!why.empty()) {
            e.reason = why;
            e.message = why == "cancelled" ? "cancelled" : "no answer in time";
        } else if (!sawInit_) {
            e.reason = "claude-exit";
            e.message = Clip(OneLine("claude exited with code " + std::to_string(exitCode) + " before it started" +
                                     (stderrTail.empty() ? std::string() : ": " + stderrTail)), 1024);
        } else {
            e.reason = "claude-exit";
            e.message = Clip(OneLine("claude exited with code " + std::to_string(exitCode) + " without a result" +
                                     (stderrTail.empty() ? std::string() : ": " + stderrTail)), 1024);
        }
        out->push_back(std::move(e));
    }
    bool Finished() const { return finished_; }
    bool SawInit() const { return sawInit_; }
    const std::string& Model() const { return model_; }
    const std::string& Version() const { return version_; }
    int ToolCalls() const { return toolCalls_; }

private:
    void System(const json::Value& v, std::vector<Out>* out) {
        if (StrOf(Member(v, "subtype")) != "init" || sawInit_) return;
        sawInit_ = true;
        model_ = StrOf(Member(v, "model"));
        version_ = StrOf(Member(v, "claude_code_version"));
        std::string status = "missing";
        if (const json::Value* s = Member(v, "mcp_servers"); s && s->IsArray())
            for (const json::Value& m : s->items)
                if (StrOf(Member(m, "name")) == kServerName) status = StrOf(Member(m, "status"));
        if (status == "connected") return;
        finished_ = true;
        Out e;
        e.type = "error";
        e.reason = "mcp-unreachable";
        e.message = "Claude Code could not start Melange's MCP server (status " + (status.empty() ? std::string("?") : status) + ")";
        e.abort = true;
        out->push_back(std::move(e));
    }
    void Assistant(const json::Value& v, std::vector<Out>* out) {
        const json::Value* content = Member(Member(v, "message") ? *Member(v, "message") : v, "content");
        if (!content || !content->IsArray()) return;
        for (const json::Value& b : content->items) {
            const std::string bt = StrOf(Member(b, "type"));
            Out s;
            s.type = "step";
            if (bt == "tool_use") {
                s.kind = "tool";
                s.tool = ToolName(StrOf(Member(b, "name")));
                const json::Value* in = Member(b, "input");
                s.summary = in ? SummarizeArgs(*in) : std::string("{}");
                const std::string id = StrOf(Member(b, "id"));
                if (!id.empty() && ids_.size() < 4096) ids_[id] = s.tool;
                ++toolCalls_;
            } else if (bt == "text") {
                s.kind = "text";
                s.summary = Clip(OneLine(StrOf(Member(b, "text"))), kSummaryChars);
                if (s.summary.empty()) continue;
            } else if (bt == "thinking" || bt == "redacted_thinking") {
                s.kind = "thinking";
                s.summary = Clip(OneLine(StrOf(Member(b, "thinking"))), kSummaryChars);
            } else {
                continue;
            }
            out->push_back(std::move(s));
        }
    }
    void User(const json::Value& v, std::vector<Out>* out) {
        const json::Value* content = Member(Member(v, "message") ? *Member(v, "message") : v, "content");
        if (!content || !content->IsArray()) return;
        for (const json::Value& b : content->items) {
            if (StrOf(Member(b, "type")) != "tool_result") continue;
            const json::Value* ie = Member(b, "is_error");
            if (!ie || !ie->IsBool() || !ie->boolean) continue;
            Out s;
            s.type = "step";
            s.kind = "tool-error";
            auto it = ids_.find(StrOf(Member(b, "tool_use_id")));
            s.tool = it != ids_.end() ? it->second : std::string();
            s.summary = Clip(OneLine(ContentText(Member(b, "content"))), kSummaryChars);
            out->push_back(std::move(s));
        }
    }
    void Result(const json::Value& v, std::vector<Out>* out) {
        finished_ = true;
        Out r;
        const json::Value* u = Member(v, "usage");
        r.inputTokens = IntOf(Member(u ? *u : v, "input_tokens")) + IntOf(Member(u ? *u : v, "cache_creation_input_tokens"));
        r.outputTokens = IntOf(Member(u ? *u : v, "output_tokens"));
        r.cacheRead = IntOf(Member(u ? *u : v, "cache_read_input_tokens"));
        r.cacheWrite = IntOf(Member(u ? *u : v, "cache_creation_input_tokens"));
        r.costUSD = NumOf(Member(v, "total_cost_usd"));
        r.turns = static_cast<int>(IntOf(Member(v, "num_turns")));
        std::string msg;
        const std::string reason = ResultReason(v, &msg);
        if (reason.empty()) {
            r.type = "done";
            r.text = Clip(StrOf(Member(v, "result")), kMaxResultText);
        } else {
            r.type = "error";
            r.reason = reason;
            r.message = msg.empty() ? reason : msg;
        }
        out->push_back(std::move(r));
    }

    bool sawInit_ = false, finished_ = false;
    std::string model_, version_;
    std::map<std::string, std::string> ids_;  // tool_use id -> tool name
    int toolCalls_ = 0;
};

// Splits a byte stream into lines (claude's stdout arrives in pipe-sized pieces).
class LineSplitter {
public:
    template <class Fn>
    void Push(std::string_view bytes, Fn onLine) {
        for (char c : bytes) {
            if (c == '\n') {
                if (!overflow_) onLine(std::string_view(buf_));
                buf_.clear();
                overflow_ = false;
            } else if (!overflow_) {
                buf_ += c;
                if (buf_.size() > kMaxLine) {
                    buf_.clear();
                    overflow_ = true;
                }
            }
        }
    }
    template <class Fn>
    void Flush(Fn onLine) {
        if (!buf_.empty() && !overflow_) onLine(std::string_view(buf_));
        buf_.clear();
        overflow_ = false;
    }

private:
    std::string buf_;
    bool overflow_ = false;
};
}  // namespace melange::ai::logic
