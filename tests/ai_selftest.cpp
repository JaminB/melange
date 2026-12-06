// Offline self-test for src/ai/logic.h (wum.ai's pure logic, Melange 0.18): the [AI] settings, the ToolMods list, the
// Claude Code search order and version gate, the claude command line (checked against CommandLineToArgvW), the MCP
// config, the ask refusals, and the stream-json parser against transcripts recorded from a real `claude -p` (Claude Code
// 2.1.332) in tests/fixtures/ai: success, tool error, MCP server unreachable, budget, and an API error (is_error).
// No game, no network, no claude. Exit code 0 = all passed.
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "ai/logic.h"

using namespace melange::ai::logic;
namespace json = melange::json;

namespace {
int g_fail = 0, g_pass = 0;

void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}
void ExpectEq(const std::string& got, const std::string& want, const std::string& what) {
    if (got != want) printf("  %s:\n    got  %s\n    want %s\n", what.c_str(), got.c_str(), want.c_str());
    Expect(got == want, what);
}
bool Has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

std::vector<std::string> ReadLines(const char* name) {
    std::ifstream f(std::string(MELANGE_SOURCE_DIR) + "/tests/fixtures/ai/" + name, std::ios::binary);
    std::vector<std::string> lines;
    std::string l;
    while (std::getline(f, l)) lines.push_back(l);
    return lines;
}

std::vector<Out> Run(const std::vector<std::string>& lines, Stream* s = nullptr) {
    Stream local;
    Stream& st = s ? *s : local;
    std::vector<Out> out;
    for (const std::string& l : lines) st.Feed(l, &out);
    return out;
}

std::wstring W(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::string N(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
// What a program started with `line` receives as argv (the C runtime and CommandLineToArgvW agree for these).
std::vector<std::string> Argv(const std::string& line) {
    int n = 0;
    LPWSTR* a = CommandLineToArgvW(W(line).c_str(), &n);
    std::vector<std::string> v;
    for (int i = 0; i < n; ++i) v.push_back(N(a[i]));
    LocalFree(a);
    return v;
}

void TestConfig() {
    Config c;
    c.backend = " Claude-Code ";
    c.model = "claude-sonnet-5-5";
    c.effort = "HIGH";
    c.maxTurns = 500;
    c.maxBudgetUSD = -3;
    c.timeoutSec = 5;
    c.claudePath = "\"D:\\tools\\claude.exe\"";
    Config s = Sanitize(c);
    ExpectEq(s.backend, "claude-code", "backend trimmed and lowered");
    ExpectEq(s.model, "claude-sonnet-5-5", "model kept");
    ExpectEq(s.effort, "high", "effort lowered");
    Expect(s.maxTurns == 100 && s.maxBudgetUSD == 0.01 && s.timeoutSec == 30, "numbers clamped");
    ExpectEq(s.claudePath, "D:\\tools\\claude.exe", "ClaudePath unquoted");
    c = Config();
    c.backend = "gpt";
    c.model = "x\" --dangerously-skip-permissions";
    c.effort = "extreme";
    s = Sanitize(c);
    Expect(s.backend == "auto" && s.model == "claude-opus-5-5" && s.effort == "medium", "bad values fall back to the defaults");
    Expect(Sanitize(Config()).model == "claude-opus-5-5" && Sanitize(Config()).effort == "medium", "default model and effort");
    Expect(ValidModel("claude-opus-5-5[1m]") && !ValidModel("a b") && !ValidModel("") && !ValidModel(std::string(65, 'a')),
           "model id characters");

    Expect(ToolModAllowed("landsraad", "landsraad"), "ToolMods: one id");
    Expect(ToolModAllowed("kanly, landsraad;holo", "holo") && ToolModAllowed("a\tb", "b"), "ToolMods: separators");
    Expect(!ToolModAllowed("landsraad", "landsraad2") && !ToolModAllowed("", "landsraad") && !ToolModAllowed("x", ""),
           "ToolMods: whole ids only");
    Expect(ToolModAllowed("*", "anything"), "ToolMods: *");
    ExpectEq(ModToolPrefix("va-probe.x"), "va_probe_x_", "mod tool prefix maps - and .");
}

void TestSearch() {
    const Version v = ParseVersion("2.1.332 (Claude Code)\n");
    Expect(v.ok && v.major == 2 && v.minor == 1 && v.patch == 332, "version parsed");
    ExpectEq(VersionText(v), "2.1.332", "version text");
    Expect(AtLeast(v, kVerified) && AtLeast(ParseVersion("2.2.0"), kVerified) && AtLeast(ParseVersion("3.0.0"), kVerified),
           "verified or newer");
    Expect(!AtLeast(ParseVersion("2.1.331"), kVerified) && !AtLeast(ParseVersion("1.9.999"), kVerified), "older builds");
    Expect(!ParseVersion("Claude Code").ok && !ParseVersion("2.1").ok && !AtLeast(Version(), kVerified), "no version");
    Expect(ParseVersion("v10.20.30-beta").ok && ParseVersion("v10.20.30-beta").patch == 30, "version inside text");

    SearchIn in;
    in.userProfile = "C:\\Users\\p";
    in.path = "C:\\Windows;.;\"C:\\Program Files\\nodejs\";relative\\dir;D:\\x\\";
    in.claudePath = "E:\\claude";
    const std::vector<std::string> c = ClaudeCandidates(in);
    const std::vector<std::string> want = {"C:\\Users\\p\\.local\\bin\\claude.exe",
                                           "C:\\Windows\\claude.exe",
                                           "C:\\Windows\\claude.cmd",
                                           "C:\\Program Files\\nodejs\\claude.exe",
                                           "C:\\Program Files\\nodejs\\claude.cmd",
                                           "D:\\x\\claude.exe",
                                           "D:\\x\\claude.cmd",
                                           "E:\\claude\\claude.exe",
                                           "E:\\claude\\claude.cmd"};
    Expect(c == want, "search order: .local\\bin, PATH (exe before cmd, no relative folders), then ClaudePath");
    if (c != want)
        for (const std::string& s : c) printf("    %s\n", s.c_str());
    in.claudePath = "E:\\bin\\claude.cmd";
    Expect(ClaudeCandidates(in).back() == "E:\\bin\\claude.cmd", "ClaudePath as a file");
    Expect(FindClaude(in, [](const std::string& p) { return p == "C:\\Program Files\\nodejs\\claude.cmd"; }) ==
               "C:\\Program Files\\nodejs\\claude.cmd",
           "the first that exists");
    Expect(FindClaude(in, [](const std::string& p) { return p == "C:\\Users\\p\\.local\\bin\\claude.exe" || p == "C:\\Windows\\claude.exe"; }) ==
               "C:\\Users\\p\\.local\\bin\\claude.exe",
           ".local\\bin wins over PATH");
    Expect(FindClaude(in, [](const std::string&) { return false; }).empty(), "not found");
    Expect(IsCmdShim("C:\\a\\claude.CMD") && IsCmdShim("x.bat") && !IsCmdShim("claude.exe"), "cmd shims");
    SearchIn none;
    none.userProfile = "relative";
    Expect(ClaudeCandidates(none).empty(), "no absolute folder: nothing to try");
}

void TestCommandLine() {
    for (const std::string& a : {std::string(""), std::string("plain"), std::string("two words"), std::string("q\"uote"),
                                 std::string("trail\\"), std::string("C:\\Program Files\\x\\"), std::string("a\\\\\"b"),
                                 std::string("tab\there"), std::string("ünïcödé \"x\"")}) {
        const std::vector<std::string> v = Argv("prog.exe " + QuoteArg(a));
        Expect(v.size() == 2 && v[1] == a, "QuoteArg round trip: [" + a + "]");
    }

    JobArgs j;
    j.model = "claude-opus-5-5";
    j.effort = "medium";
    j.maxTurns = 24;
    j.maxBudgetUSD = 1.0;
    j.mcpConfigPath = "C:\\Users\\p q\\AppData\\Local\\Melange\\ai\\job-1\\mcp.json";
    j.systemPath = "C:\\Users\\p q\\AppData\\Local\\Melange\\ai\\job-1\\system.txt";
    j.systemText = "Use \"quotes\" and 100% care!";
    j.allowed = {"landsraad_get_rules", "landsraad_propose"};
    const std::vector<std::string> args = ClaudeArgs(j);
    std::string line;
    Expect(CommandLine("C:\\Users\\p q\\.local\\bin\\claude.exe", args, false, &line), "exe command line built");
    const std::vector<std::string> got = Argv(line);
    std::vector<std::string> want = {"C:\\Users\\p q\\.local\\bin\\claude.exe",
                                     "-p", "--output-format", "stream-json", "--verbose", "--model", "claude-opus-5-5",
                                     "--mcp-config", j.mcpConfigPath, "--strict-mcp-config", "--tools", "",
                                     "--allowedTools", "mcp__melange__landsraad_get_rules,mcp__melange__landsraad_propose",
                                     "--permission-mode", "dontAsk", "--max-turns", "24", "--max-budget-usd", "1.00",
                                     "--no-session-persistence", "--effort", "medium", "--disable-slash-commands",
                                     "--append-system-prompt-file", j.systemPath};
    Expect(got == want, "verified flag set, read back as claude sees it");
    if (got != want)
        for (const std::string& s : got) printf("    [%s]\n", s.c_str());
    Expect(!Has(line, "?k=") && !Has(line, "oasis_url") && !Has(line, "quotes"), "no token, URL or system text on the line");

    j.verified = false;
    const std::vector<std::string> fb = ClaudeArgs(j);
    std::string fbLine;
    Expect(CommandLine("claude.exe", fb, false, &fbLine), "fallback line built");
    const std::vector<std::string> fv = Argv(fbLine);
    auto has = [&](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
    Expect(!has(fv, "--tools") && has(fv, "--disallowedTools") && has(fv, kDenyBuiltins), "fallback: --disallowedTools, no --tools");
    Expect(!has(fv, "--effort") && !has(fv, "--disable-slash-commands") && !has(fv, "--append-system-prompt-file"),
           "fallback: no flags newer than the gate");
    Expect(has(fv, "--append-system-prompt") && has(fv, j.systemText), "fallback: inline system prompt, exact");

    // a cmd shim: every argument quoted, nothing cmd.exe would expand
    j.verified = true;
    j.viaCmd = true;
    std::string cmd;
    Expect(CommandLine("C:\\Users\\p q\\AppData\\Roaming\\npm\\claude.cmd", ClaudeArgs(j), true, &cmd), "cmd shim line built");
    Expect(cmd.rfind("cmd.exe /d /s /c \"\"C:\\Users\\p q\\AppData\\Roaming\\npm\\claude.cmd\" \"-p\"", 0) == 0 &&
               cmd.back() == '"' && Has(cmd, " \"\" "),
           "cmd shim form: /d /s /c, quoted shim, the empty --tools value kept");
    j.verified = false;
    const std::vector<std::string> fbCmd = ClaudeArgs(j);
    Expect(has(fbCmd, "Use 'quotes' and 100 percent care.") && CommandLine("C:\\npm\\claude.cmd", fbCmd, true, &cmd),
           "fallback via cmd: the inline system prompt is made cmd-safe");
    Expect(!CommandLine("C:\\npm\\claude.cmd", {"%PATH%"}, true, &cmd) && !CommandLine("C:\\npm\\claude.cmd", {"a\"b"}, true, &cmd) &&
               !CommandLine("C:\\npm\\claude.cmd", {"C:\\dir\\"}, true, &cmd),
           "cmd shim refuses % \" and a trailing backslash");
    Expect(!CommandLine("claude.exe", {std::string(kMaxCommandLine, 'x')}, false, &cmd), "too long refused");

    const std::string mcp = McpConfigJson("C:\\Games\\WXHD\\Melange.exe", "C:\\Games\\WXHD\\Melange\\oasis_url.txt");
    json::Value v;
    json::Error e;
    Expect(json::Parse(mcp, &v, &e), "mcp config is JSON");
    const json::Value* srv = v.Get("mcpServers") ? v.Get("mcpServers")->Get("melange") : nullptr;
    Expect(srv && srv->Get("command") && srv->Get("command")->string == "C:\\Games\\WXHD\\Melange.exe", "mcp config command");
    const json::Value* a = srv ? srv->Get("args") : nullptr;
    Expect(a && a->items.size() == 3 && a->items[0].string == "--mcp" && a->items[1].string == "--url-file" &&
               a->items[2].string == "C:\\Games\\WXHD\\Melange\\oasis_url.txt",
           "mcp config args: --mcp --url-file <per-instance file>");
    json::Parse(McpConfigJson(R"(C:\G\Melange.exe)", R"(C:\G\Melange\oasis_url.txt)", 7), &v, &e);
    a = v.Get("mcpServers")->Get("melange")->Get("args");
    Expect(a->items.size() == 5 && a->items[3].string == "--job" && a->items[4].string == "7", "mcp config: --job <id>");
    ExpectEq(RegisterCommand("C:\\G\\Melange.exe"), "claude mcp add --scope user melange -- \"C:\\G\\Melange.exe\" --mcp",
             "the connect command");
    Expect(RegisterArgs("C:\\G\\Melange.exe") ==
               std::vector<std::string>{"mcp", "add", "--scope", "user", "melange", "--", "C:\\G\\Melange.exe", "--mcp"},
           "registerClaude's arguments");
}

void TestAsk() {
    AskEnv e;
    e.modAllowed = true;
    e.backend = true;
    e.gesture = true;
    ExpectEq(AskRefusal(e), "", "menu, a click, a backend: allowed");
    e.inLobby = true;
    e.isHost = true;
    ExpectEq(AskRefusal(e), "", "the lobby host: allowed");
    e.isHost = false;
    ExpectEq(AskRefusal(e), "not-host", "a joiner: not-host");
    e.isHost = true;
    e.inMatch = true;
    ExpectEq(AskRefusal(e), "in-match", "a match: in-match");
    e.gesture = false;
    ExpectEq(AskRefusal(e), "in-match", "a match without a click: in-match first");
    e.inMatch = false;
    ExpectEq(AskRefusal(e), "gesture", "no click: gesture");
    e.gesture = true;
    e.busy = true;
    ExpectEq(AskRefusal(e), "busy", "a job runs: busy");
    e.backend = false;
    ExpectEq(AskRefusal(e), "no-backend", "no backend");
    e.modAllowed = false;
    ExpectEq(AskRefusal(e), "not-allowed", "a mod outside ToolMods: not-allowed first");

    const std::vector<std::string> names = {"landsraad_get_rules", "landsraad_propose", "landsraadx_y", "test_state", "holo_x"};
    Expect(SelectTools({"landsraad_"}, names) == std::vector<std::string>{"landsraad_get_rules", "landsraad_propose"},
           "a prefix selects that mod's tools only");
    Expect(SelectTools({"test_state", "holo_*"}, names) == std::vector<std::string>{"test_state", "holo_x"}, "names and *");
    Expect(SelectTools({}, names).empty(), "no specs, no tools");
    Expect(ValidToolSpec("landsraad_") && ValidToolSpec("test_state") && ValidToolSpec("holo_*"), "valid specs");
    Expect(!ValidToolSpec("") && !ValidToolSpec("Bash") && !ValidToolSpec("a,b") && !ValidToolSpec("_x") &&
               !ValidToolSpec("a*b") && !ValidToolSpec("mcp__melange__x y"),
           "invalid specs");
}

void TestText() {
    ExpectEq(Clip("abcdef", 10), "abcdef", "short text kept");
    ExpectEq(Clip("abcdefghij", 6), "abc...", "clipped with ...");
    const std::string u = "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9";  // 4 x U+00E9
    const std::string c = Clip(u, 6);
    Expect(c == "\xc3\xa9..." , "a UTF-8 sequence is never cut");
    ExpectEq(OneLine("  a\n\n b\t c  "), "a b c", "one line");
    ExpectEq(ToolName("mcp__melange__landsraad_x"), "landsraad_x", "server prefix removed");
    ExpectEq(ToolName("Bash"), "Bash", "other names kept");
    json::Value v;
    json::Error e;
    json::Parse(R"({"baseRev":3,"ops":[{"op":"replace","path":"/worms/health","value":50}],"note":"x"})", &v, &e);
    ExpectEq(SummarizeArgs(v), R"({"baseRev":3,"ops":[{"op":"replace","path":"/worms/health","value":50}],"note":"x"})",
             "arguments summarized as compact JSON");
    json::Parse("{\"s\":\"" + std::string(500, 'z') + "\"}", &v, &e);
    Expect(SummarizeArgs(v).size() <= kSummaryChars, "summaries are at most 120 bytes");

    LineSplitter sp;
    std::vector<std::string> lines;
    auto on = [&](std::string_view l) { lines.emplace_back(l); };
    sp.Push("{\"a\":1}\n{\"b\"", on);
    sp.Push(":2}\r\n\n{\"c\":3}", on);
    sp.Flush(on);
    Expect(lines.size() == 4 && lines[0] == "{\"a\":1}" && lines[1] == "{\"b\":2}\r" && lines[2].empty() && lines[3] == "{\"c\":3}",
           "lines split across reads");
}

void TestTranscripts() {
    // ---- success: one tool call, then the answer
    {
        const std::vector<std::string> lines = ReadLines("success.jsonl");
        Expect(lines.size() >= 5, "success transcript read");
        Stream st;
        const std::vector<Out> o = Run(lines, &st);
        Expect(st.SawInit() && st.Version() == "2.1.332" && st.Model() == "claude-sonnet-5-5", "init: version and model");
        Expect(o.size() == 3, "success: tool step, text step, done");
        if (o.size() == 3) {
            Expect(o[0].type == "step" && o[0].kind == "tool" && o[0].tool == "fake_ok" && o[0].summary == "{\"note\":\"hello\"}",
                   "success: the tool step names the MCP tool and its arguments");
            Expect(o[1].type == "step" && o[1].kind == "text" && o[1].summary == "DONE", "success: text step");
            Expect(o[2].type == "done" && o[2].text == "DONE" && o[2].turns == 2, "success: done with the text and turns");
            Expect(std::abs(o[2].costUSD - 0.0163669) < 1e-9, "success: done carries the cost");
            Expect(o[2].inputTokens == 4 + 3841 && o[2].outputTokens == 62 && o[2].cacheRead == 3749, "success: usage");
        }
        Expect(st.Finished() && st.ToolCalls() == 1, "success: finished after the result");
        std::vector<Out> more;
        st.Finish("", 0, "", &more);
        Expect(more.empty(), "success: nothing after the result");
    }
    // ---- a tool answers with an error; the model reports it
    {
        const std::vector<Out> o = Run(ReadLines("tool_error.jsonl"));
        Expect(o.size() == 4, "tool error: tool, tool-error, text, done");
        if (o.size() == 4) {
            Expect(o[0].kind == "tool" && o[0].tool == "fake_fail", "tool error: the call");
            Expect(o[1].kind == "tool-error" && o[1].tool == "fake_fail" && o[1].summary == "not in a lobby",
                   "tool error: the error step names the tool and its message");
            Expect(o[2].kind == "text", "tool error: the model's text");
            Expect(o[3].type == "done" && Has(o[3].text, "not in a lobby") && o[3].costUSD > 0, "tool error: done");
        }
    }
    // ---- Melange.exe could not be started: stop at init, before any model turn is paid for
    {
        Stream st;
        const std::vector<std::string> lines = ReadLines("mcp_unreachable.jsonl");
        const std::vector<Out> o = Run(lines, &st);
        Expect(o.size() == 1, "mcp-unreachable: one event");
        if (!o.empty())
            Expect(o[0].type == "error" && o[0].reason == "mcp-unreachable" && o[0].abort && Has(o[0].message, "failed"),
                   "mcp-unreachable: an error that stops the job at init");
        std::vector<Out> more;
        st.Finish("", 1, "", &more);
        Expect(more.empty() && st.Finished(), "mcp-unreachable: nothing after it");
    }
    // ---- the budget ran out between tool calls
    {
        const std::vector<Out> o = Run(ReadLines("budget.jsonl"));
        Expect(o.size() == 4, "budget: three tool steps, then the error");
        if (o.size() == 4) {
            Expect(o[0].kind == "tool" && o[1].kind == "tool" && o[2].kind == "tool", "budget: the tool steps");
            Expect(o[3].type == "error" && o[3].reason == "budget" && Has(o[3].message, "maximum budget") && !o[3].abort,
                   "budget: error budget with Claude Code's message");
        }
    }
    // ---- an API error (unknown model): is_error with api_error_status 404
    {
        const std::vector<Out> o = Run(ReadLines("is_error.jsonl"));
        Expect(o.size() == 2, "is_error: text step, error");
        if (o.size() == 2)
            Expect(o[1].type == "error" && o[1].reason == "model" && Has(o[1].message, "claude-nonexistent-9"),
                   "is_error: error model with the message");
    }
    // ---- synthetic records built from the real ones
    {
        auto reason = [](const std::string& rec) {
            Stream st;
            std::vector<Out> o;
            st.Feed(R"({"type":"system","subtype":"init","mcp_servers":[{"name":"melange","status":"connected"}]})", &o);
            st.Feed(rec, &o);
            return o.empty() ? std::string("<none>") : o.back().type == "done" ? std::string("done") : o.back().reason;
        };
        ExpectEq(reason(R"({"type":"result","subtype":"error_max_turns","is_error":true,"num_turns":3})"), "turns", "max turns");
        ExpectEq(reason(R"({"type":"result","subtype":"success","is_error":true,"api_error_status":401,"result":"Invalid API key"})"),
                 "auth", "401: auth");
        ExpectEq(reason(R"({"type":"result","subtype":"success","is_error":true,"api_error_status":429})"), "rate-limit", "429");
        ExpectEq(reason(R"({"type":"result","subtype":"success","is_error":true,"api_error_status":529})"), "overloaded", "529");
        ExpectEq(reason(R"({"type":"result","subtype":"success","is_error":false,"stop_reason":"refusal","result":""})"), "refusal",
                 "refusal");
        ExpectEq(reason(R"({"type":"result","subtype":"error_during_execution","is_error":true})"), "claude-exit", "other errors");
        ExpectEq(reason(R"({"type":"result","subtype":"success","is_error":false,"result":"ok","total_cost_usd":0.5})"), "done", "ok");
        // a server missing from init is unreachable too
        Stream st;
        std::vector<Out> o;
        st.Feed(R"({"type":"system","subtype":"init","mcp_servers":[]})", &o);
        Expect(o.size() == 1 && o[0].reason == "mcp-unreachable", "no melange server at init: mcp-unreachable");
        // non-JSON noise and other record types are ignored
        Stream st2;
        std::vector<Out> o2;
        st2.Feed("Warning: something on stdout", &o2);
        st2.Feed(R"({"type":"rate_limit_event"})", &o2);
        st2.Feed(R"({"type":"system","subtype":"thinking_tokens"})", &o2);
        Expect(o2.empty() && !st2.Finished(), "noise ignored");
    }
    // ---- cancelled or killed before the result; an exit before init
    {
        const std::vector<std::string> lines = ReadLines("success.jsonl");
        Stream st;
        std::vector<Out> o = Run(std::vector<std::string>(lines.begin(), lines.begin() + 2), &st);
        Expect(o.size() == 1 && o[0].kind == "tool", "partial: the tool step");
        st.Finish("cancelled", 1, "", &o);
        Expect(o.size() == 2 && o[1].type == "error" && o[1].reason == "cancelled", "cancel: error cancelled");
        Stream st2;
        std::vector<Out> o2;
        st2.Finish("timeout", 1, "", &o2);
        Expect(o2.size() == 1 && o2[0].reason == "timeout", "timeout");
        Stream st3;
        std::vector<Out> o3;
        st3.Feed("not json", &o3);
        st3.Finish("", 2, "error: unknown option '--frobnicate'", &o3);
        Expect(o3.size() == 1 && o3[0].reason == "claude-exit" && Has(o3[0].message, "code 2") &&
                   Has(o3[0].message, "before it started") && Has(o3[0].message, "--frobnicate"),
               "an exit before init: claude-exit with the code and stderr");
    }
}
}  // namespace

int main() {
    TestConfig();
    TestSearch();
    TestCommandLine();
    TestAsk();
    TestText();
    TestTranscripts();
    printf("ai_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
