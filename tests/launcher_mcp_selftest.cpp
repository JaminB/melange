// Offline self-test for Melange.exe --mcp: the JSON-RPC/MCP server against a fake game (initialize, tools/list,
// tools/call, cancel, ping, unknown methods), the Oasis error mapping, which tools are listed, URL discovery order and
// the launch URL parser. No game, no socket. Exit code 0 = all passed.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <functional>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "launcher/mcp/bridge.h"
#include "launcher/mcp/jsonrpc.h"
#include "launcher/oasislink/ws_client.h"
#include "tools/json_read.h"

namespace mcp = melange::launcher::mcp;
namespace json = melange::json;

namespace {
int g_pass = 0, g_fail = 0;
void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}
bool Has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

json::Value P(const std::string& s) {
    json::Value v;
    json::Error e;
    if (!json::Parse(s, &v, &e)) printf("test bug: bad json %s\n", s.c_str());
    return v;
}

const char* kGameList =
    R"J({"available":true,"rev":3,"phase":"lobby","instructions":"## landsraad\nUse the lobby tools.","tools":[)J"
    R"J({"name":"landsraad_get_config","title":"Get config","description":"Reads the rules.","inputSchema":{"type":"object","properties":{"which":{"enum":["applied","draft"]}}},"annotations":{"readOnlyHint":true,"destructiveHint":false,"idempotentHint":true},"mod":"landsraad","mutating":false,"available":true},)J"
    R"J({"name":"landsraad_start","description":"Starts.","inputSchema":{"type":"object"},"annotations":{},"mod":"landsraad","mutating":true,"available":false,"why":"not in a lobby"},)J"
    R"J({"name":"other_tool","description":"x","inputSchema":{"type":"object"},"annotations":{},"mod":"other","mutating":false,"available":false,"why":"mod 'other' is not in [AI] ToolMods"},)J"
    R"J({"name":"test_blast","description":"x","inputSchema":{"type":"object"},"annotations":{},"mod":"core","mutating":true,"available":false,"why":"needs [Testing] Enabled=1 in Melange.ini"},)J"
    R"J({"name":"lua.eval","description":"x","inputSchema":{"type":"object"},"annotations":{},"mod":"core","mutating":true,"available":true},)J"
    R"J({"name":"unbound","description":"x","inputSchema":{"type":"object"},"annotations":{},"mod":"landsraad","mutating":false,"available":false,"why":"the mod has not bound a handler for it (wum.web.tool)"}]})J";

struct FakeGame : mcp::Backend {
    bool up = true;
    bool available = true;
    std::string list = kGameList;
    std::vector<std::string> calls;      // name + args
    std::map<std::string, mcp::CallReply> replies;
    std::atomic<bool> hold{false};       // a call waits until cancelled
    mcp::ListReply List(bool) override {
        mcp::ListReply r;
        if (!up) {
            r.error = "no oasis_url.txt";
            return r;
        }
        r.connected = true;
        r.available = available;
        if (!available) r.why = "MCP tools are served by the running game";
        r.tools = P(list);
        return r;
    }
    mcp::CallReply Call(const std::string& name, const std::string& args, const std::function<bool()>& cancelled) override {
        calls.push_back(name + " " + args);
        if (hold) {
            for (int i = 0; i < 100 && !cancelled(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            mcp::CallReply c;
            c.cancelled = cancelled();
            return c;
        }
        if (!up) {
            mcp::CallReply c;
            c.transport = false;
            c.msg = "no oasis_url.txt";
            return c;
        }
        auto it = replies.find(name);
        if (it != replies.end()) return it->second;
        mcp::CallReply c;
        c.resultRaw = R"({"content":[{"type":"text","text":"pong"}],"structuredContent":{"n":1},"isError":false})";
        return c;
    }
};

struct Rig {
    FakeGame game;
    std::vector<std::string> out;
    std::mutex mx;
    std::vector<std::thread> threads;
    std::unique_ptr<mcp::Server> srv;
    Rig() {
        srv = std::make_unique<mcp::Server>(
            game, [this](const std::string& l) { std::lock_guard lk(mx); out.push_back(l); },
            [this](std::function<void()> j) { threads.emplace_back(std::move(j)); }, "9.9.9");
    }
    ~Rig() { Join(); }
    void Join() {
        for (auto& t : threads)
            if (t.joinable()) t.join();
        threads.clear();
    }
    std::string Send(const std::string& line) {
        size_t before;
        {
            std::lock_guard lk(mx);
            before = out.size();
        }
        srv->Handle(line);
        Join();
        std::lock_guard lk(mx);
        return out.size() > before ? out.back() : std::string();
    }
    size_t Count() {
        std::lock_guard lk(mx);
        return out.size();
    }
};

std::string Text(const std::string& resp) {
    json::Value v = P(resp);
    const json::Value* r = v.Get("result");
    const json::Value* c = r ? r->Get("content") : nullptr;
    if (!c || !c->IsArray() || c->items.empty()) return {};
    const json::Value* t = c->items[0].Get("text");
    return t ? t->string : std::string();
}
bool IsErrorResult(const std::string& resp) {
    json::Value v = P(resp);
    const json::Value* r = v.Get("result");
    const json::Value* e = r ? r->Get("isError") : nullptr;
    return e && e->IsBool() && e->boolean;
}

void TestPure() {
    Expect(mcp::NegotiateVersion("2024-11-05") == "2024-11-05", "version echo old");
    Expect(mcp::NegotiateVersion("2025-03-26") == "2025-03-26", "version echo mid");
    Expect(mcp::NegotiateVersion("2099-01-01") == "2025-06-18", "unknown version -> newest");
    Expect(mcp::NegotiateVersion("") == "2025-06-18", "no version -> newest");

    Expect(Has(mcp::MapOasisError(-32001, "MCP tools are served by the running game"), "Not available here"), "32001");
    Expect(Has(mcp::MapOasisError(-32003, "x"), "read-only"), "32003");
    Expect(mcp::MapOasisError(-32000, "policy says no") == "policy says no", "32000 passes the policy text");
    Expect(Has(mcp::MapOasisError(-32002, ""), "busy"), "32002");
    Expect(Has(mcp::MapOasisError(-32004, "boom"), "boom"), "32004");
    Expect(Has(mcp::MapOasisError(-32601, "mcp.call"), "too old"), "32601");
    Expect(Has(mcp::MapOasisError(-1, "weird"), "-1"), "unknown code keeps the number");

    Expect(mcp::ValidToolName("landsraad_get_config"), "name ok");
    Expect(!mcp::ValidToolName("lua.eval"), "lua.eval is not a tool name");
    Expect(!mcp::ValidToolName("ini.set"), "ini.set is not a tool name");
    Expect(!mcp::ValidToolName(""), "empty name");
    Expect(!mcp::ValidToolName("a b"), "space");
    Expect(!mcp::ValidToolName(std::string(81, 'a')), "too long");

    const json::Value list = P(kGameList);
    std::vector<std::string> names;
    for (const json::Value& t : list.Get("tools")->items)
        if (const std::string s = mcp::ListedTool(t); !s.empty()) names.push_back(P(s).Get("name")->string);
    Expect(names.size() == 2 && names[0] == "landsraad_get_config" && names[1] == "landsraad_start", "listed: available + phase-gated only");
    const json::Value t0 = list.Get("tools")->items[1];
    const std::string phased = mcp::ListedTool(t0);
    Expect(Has(phased, "Not available right now: not in a lobby"), "a phase-gated tool says why in its description");
    const json::Value first = P(mcp::ListedTool(list.Get("tools")->items[0]));
    Expect(first.Get("annotations")->Get("readOnlyHint")->boolean, "annotations carried");
    Expect(first.Get("inputSchema")->Get("properties") != nullptr, "schema carried");
    Expect(first.Get("mod") == nullptr && first.Get("mutating") == nullptr && first.Get("available") == nullptr, "internal members dropped");
}

void TestServer() {
    Rig r;
    std::string resp = r.Send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26","capabilities":{},"clientInfo":{"name":"t","version":"1"}}})");
    json::Value v = P(resp);
    Expect(v.Get("id")->number == 1, "initialize id");
    const json::Value* res = v.Get("result");
    Expect(res && res->Get("protocolVersion")->string == "2025-03-26", "initialize echoes version");
    Expect(res->Get("serverInfo")->Get("name")->string == "melange" && res->Get("serverInfo")->Get("version")->string == "9.9.9", "serverInfo");
    Expect(res->Get("capabilities")->Get("tools")->Get("listChanged")->boolean, "listChanged advertised");
    Expect(Has(res->Get("instructions")->string, "Use the lobby tools."), "instructions carry the game's");
    Expect(res->Get("capabilities")->Get("resources") == nullptr && res->Get("capabilities")->Get("prompts") == nullptr, "tools only");

    const size_t n0 = r.Count();
    r.Send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    Expect(r.Count() == n0, "a notification gets no reply");

    resp = r.Send(R"({"jsonrpc":"2.0","id":"a","method":"tools/list"})");
    v = P(resp);
    Expect(v.Get("id")->string == "a", "string ids survive");
    Expect(v.Get("result")->Get("tools")->items.size() == 2, "tools/list: two tools");

    resp = r.Send(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"landsraad_get_config","arguments":{"which":"draft","n":12345678901}}})");
    Expect(!IsErrorResult(resp) && Text(resp) == "pong", "tools/call forwards the result");
    Expect(P(resp).Get("result")->Get("structuredContent")->Get("n")->number == 1, "structuredContent verbatim");
    Expect(r.game.calls.size() == 1 && Has(r.game.calls[0], "landsraad_get_config") && Has(r.game.calls[0], "\"which\":\"draft\"") && Has(r.game.calls[0], "12345678901"),
           "arguments forwarded exactly: " + (r.game.calls.empty() ? std::string("none") : r.game.calls[0]));

    resp = r.Send(R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"lua.eval","arguments":{"code":"x"}}})");
    Expect(P(resp).Get("error") && P(resp).Get("error")->Get("code")->number == -32602, "lua.eval refused as a tool name");
    Expect(r.game.calls.size() == 1, "lua.eval never reaches the game");
    resp = r.Send(R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"arguments":{}}})");
    Expect(P(resp).Get("error") != nullptr, "no name");
    resp = r.Send(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"x","arguments":[1]}})");
    Expect(P(resp).Get("error") != nullptr, "arguments not an object");

    // Oasis errors become isError results.
    mcp::CallReply ro;
    ro.rpcOk = false;
    ro.code = -32003;
    ro.msg = "Oasis is read-only";
    r.game.replies["landsraad_start"] = ro;
    resp = r.Send(R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"landsraad_start"}})");
    Expect(IsErrorResult(resp) && Has(Text(resp), "read-only"), "-32003 maps to an isError result");
    Expect(P(resp).Get("error") == nullptr, "...and is not a JSON-RPC error");

    // Image content passes through untouched.
    mcp::CallReply img;
    img.resultRaw = R"({"content":[{"type":"image","data":"QUJD","mimeType":"image/png"}],"isError":false})";
    r.game.replies["test_shot"] = img;
    resp = r.Send(R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"test_shot"}})");
    Expect(Has(resp, R"("type":"image","data":"QUJD","mimeType":"image/png")"), "image content forwarded");

    // A garbage answer from the game is an error result, not a crash.
    mcp::CallReply bad;
    bad.resultRaw = "42";
    r.game.replies["landsraad_junk"] = bad;
    resp = r.Send(R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"landsraad_junk"}})");
    Expect(IsErrorResult(resp), "non-result answer -> isError");

    resp = r.Send(R"({"jsonrpc":"2.0","id":10,"method":"ping"})");
    Expect(P(resp).Get("result") != nullptr && P(resp).Get("result")->IsObject(), "ping");

    for (const char* m : {"resources/list", "prompts/list", "lua.eval", "ini.set", "completion/complete", "logging/setLevel"}) {
        resp = r.Send(std::string(R"({"jsonrpc":"2.0","id":11,"method":")") + m + R"("})");
        Expect(P(resp).Get("error") && P(resp).Get("error")->Get("code")->number == -32601, std::string("method not found: ") + m);
    }
    const size_t n1 = r.Count();
    r.Send(R"({"jsonrpc":"2.0","method":"notifications/something"})");
    Expect(r.Count() == n1, "an unknown notification is ignored");

    resp = r.Send("{nope");
    Expect(P(resp).Get("error")->Get("code")->number == -32700, "parse error");
    resp = r.Send("[1,2]");
    Expect(P(resp).Get("error")->Get("code")->number == -32600, "batch refused");

    // list_changed
    r.srv->NotifyListChanged();
    Expect(Has(r.out.back(), "notifications/tools/list_changed"), "list_changed notification");

    // No game: tools/list is melange_status alone, melange_status answers, other tools say the game is down.
    r.game.up = false;
    resp = r.Send(R"({"jsonrpc":"2.0","id":20,"method":"tools/list"})");
    v = P(resp);
    Expect(v.Get("result")->Get("tools")->items.size() == 1 && v.Get("result")->Get("tools")->items[0].Get("name")->string == "melange_status", "no game: melange_status alone");
    resp = r.Send(R"({"jsonrpc":"2.0","id":21,"method":"tools/call","params":{"name":"melange_status"}})");
    Expect(!IsErrorResult(resp) && Has(Text(resp), "not running"), "melange_status explains");
    resp = r.Send(R"({"jsonrpc":"2.0","id":22,"method":"tools/call","params":{"name":"landsraad_get_config"}})");
    Expect(IsErrorResult(resp) && Has(Text(resp), "not running"), "a tool with no game is an isError result");
    resp = r.Send(R"({"jsonrpc":"2.0","id":23,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})");
    Expect(P(resp).Get("result") != nullptr && !Has(P(resp).Get("result")->Get("instructions")->string, "lobby tools"), "initialize works with no game");

    // The launcher's own Oasis (no game): the same status tool.
    r.game.up = true;
    r.game.available = false;
    resp = r.Send(R"({"jsonrpc":"2.0","id":24,"method":"tools/list"})");
    Expect(P(resp).Get("result")->Get("tools")->items.size() == 1, "launcher oasis: status only");
    r.game.available = true;
    resp = r.Send(R"({"jsonrpc":"2.0","id":25,"method":"tools/call","params":{"name":"melange_status"}})");
    Expect(!IsErrorResult(resp) && Has(Text(resp), "Connected"), "melange_status with a game up");
}

void TestCancel() {
    Rig r;
    r.game.hold = true;
    r.srv->Handle(R"({"jsonrpc":"2.0","id":30,"method":"tools/call","params":{"name":"landsraad_get_config"}})");
    for (int i = 0; i < 50 && r.srv->InFlight() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    Expect(r.srv->InFlight() == 1, "a call is in flight");
    r.srv->Handle(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":30}})");
    r.Join();
    Expect(r.Count() == 0, "a cancelled call sends no answer");
    Expect(r.srv->InFlight() == 0, "and is no longer in flight");
}

void TestDiscovery() {
    std::map<std::wstring, std::string> files = {
        {L"G\\Melange\\oasis_url.txt", "http://127.0.0.1:1001/?k=game\r\n"},
        {L"E\\Melange\\oasis_url.txt", "http://127.0.0.1:1002/?k=exe"},
        {L"D\\Melange\\oasis_url.txt", "http://127.0.0.1:1003/?k=docs"},
        {L"U.txt", "\xEF\xBB\xBFhttp://127.0.0.1:1004/?k=file\n"},
    };
    auto rd = [&](const std::wstring& p) { auto it = files.find(p); return it == files.end() ? std::string() : it->second; };
    mcp::DiscoverIn in;
    in.exeDir = L"E";
    in.docsDir = L"D";
    auto c = mcp::Candidates(in, rd);
    Expect(c.size() == 2 && c[0].via == "game folder" && Has(c[0].url, "1002") && c[1].via == "Documents" && Has(c[1].url, "1003"), "default: exe folder, then Documents");

    in.gameDir = L"G";
    c = mcp::Candidates(in, rd);
    Expect(c.size() == 1 && Has(c[0].url, "1001"), "--game: its folder only, never the shared Documents copy");
    Expect(c[0].url.find('\n') == std::string::npos && c[0].url.find('\r') == std::string::npos, "the file's newline is trimmed");

    in.urlFile = L"U.txt";
    c = mcp::Candidates(in, rd);
    Expect(c.size() == 1 && c[0].via == "--url-file" && c[0].url == "http://127.0.0.1:1004/?k=file", "--url-file wins, BOM trimmed");

    in.envUrl = "http://127.0.0.1:1005/?k=env";
    c = mcp::Candidates(in, rd);
    Expect(c.size() == 2 && c[0].via == "MELANGE_OASIS_URL" && c[1].via == "--url-file", "env before --url-file");

    in.url = "http://127.0.0.1:1006/?k=arg";
    c = mcp::Candidates(in, rd);
    Expect(c.size() == 3 && c[0].via == "--url" && Has(c[0].url, "1006"), "--url first");
    Expect(c.size() == 3, "explicit sources are exclusive");

    mcp::DiscoverIn none;
    Expect(mcp::Candidates(none, rd).empty(), "nothing to look at");
    mcp::DiscoverIn missing;
    missing.exeDir = L"Nowhere";
    c = mcp::Candidates(missing, rd);
    Expect(c.size() == 1 && c[0].url.empty(), "a missing file gives an empty candidate");
}

void TestUrl() {
    mcp::WsUrl u;
    std::string why;
    Expect(mcp::ParseWsUrl("http://127.0.0.1:34567/?k=abc123", &u, &why) && u.host == L"127.0.0.1" && u.port == 34567 && u.target == L"/ws?k=abc123", "launch URL -> /ws?k=");
    Expect(mcp::ParseWsUrl("ws://localhost:9/ws?k=zz\r\n", &u, &why) && u.host == L"localhost" && u.target == L"/ws?k=zz", "ws URL");
    Expect(mcp::ParseWsUrl("http://127.0.0.1:34567/?k=abc#/erg", &u, &why), "a hash does not hurt");
    Expect(!mcp::ParseWsUrl("http://127.0.0.1:34567/", &u, &why) && Has(why, "token"), "no token");
    Expect(!mcp::ParseWsUrl("https://x:1/?k=a", &u, &why), "https refused");
    Expect(!mcp::ParseWsUrl("", &u, &why), "empty");
    Expect(!mcp::ParseWsUrl("http://:5/?k=a", &u, &why), "no host");
    const std::string m = mcp::MaskToken("connect http://127.0.0.1:1/?k=SECRETVALUE&x=1 and ws://h/ws?k=OTHER end");
    Expect(!Has(m, "SECRETVALUE") && !Has(m, "OTHER") && Has(m, "k=...&x=1") && Has(m, "end"), "token masked: " + m);
    Expect(mcp::MaskToken("nothing to hide ok=1") == "nothing to hide ok=1", "no token, no change");
}
}  // namespace

int main() {
    TestPure();
    TestServer();
    TestCancel();
    TestDiscovery();
    TestUrl();
    printf("launcher_mcp_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
