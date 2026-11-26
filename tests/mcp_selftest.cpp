// Offline self-test for src/mcp/registry (the MCP tool registry behind Oasis mcp.tools / mcp.call). No game, no Lua, no
// Oasis: manifest validation, the supported schema subset and its argument checks, core tools (AddTool), availability
// rules, CallAsync, the revision and the JSON shapes the Oasis methods serve. Exit code 0 = all passed.
#include <cstdio>
#include <string>
#include <vector>

#include "mcp/registry.h"
#include "melange/mcp.h"
#include "tools/json_read.h"

namespace reg = melange::mcp::registry;
namespace mcp = melange::mcp;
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
void ExpectEq(const std::string& got, const std::string& want, const std::string& what) {
    if (got != want) printf("  %s: got \"%s\", want \"%s\"\n", what.c_str(), got.c_str(), want.c_str());
    Expect(got == want, what);
}
bool Has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

std::string g_phase = "menu";
bool g_testing = false;
std::string g_allowedMod = "alpha";

reg::Env MakeEnv() {
    reg::Env e;
    e.phase = [] { return g_phase; };
    e.testingEnabled = [] { return g_testing; };
    e.modAllowed = [](const std::string& id) { return id == g_allowedMod; };
    return e;
}

// `body` is one tool's members, or several complete tool objects ("{...},{...}").
std::string OneTool(const std::string& body) {
    const bool objects = !body.empty() && body[0] == '{';
    return R"({"format":"melange-mcp-tools-1","tools":[)" + (objects ? body : "{" + body + "}") + "]}";
}
const char* kPlain = R"("name":"t","description":"d","inputSchema":{"type":"object"})";

bool Parses(const std::string& text, std::string* err = nullptr) {
    std::vector<reg::ToolDecl> out;
    std::string e;
    const bool ok = reg::ParseToolsFile(text, &out, &e);
    if (err) *err = e;
    return ok;
}

bool Valid(const char* schema, const char* value, std::string* err = nullptr) {
    json::Value s, v;
    json::Error je;
    if (!json::Parse(schema, &s, &je) || !json::Parse(value, &v, &je)) {
        if (err) *err = "test input is not JSON";
        return false;
    }
    const std::string e = reg::ValidateValue(s, v);
    if (err) *err = e;
    return e.empty();
}

// ---- core tools
int g_calls = 0;
std::string g_lastArgs;
void EchoTool(std::string_view args, mcp::ToolResult& out, void* user) {
    ++g_calls;
    g_lastArgs.assign(args);
    out.text = std::string("echo ") + static_cast<const char*>(user);
    out.structuredJson = R"({"args":)" + std::string(args) + "}";
}
void BadTool(std::string_view, mcp::ToolResult& out, void*) { out.structuredJson = "[1]"; }

void TestManifest() {
    std::string err;
    Expect(Parses(OneTool(kPlain), &err), "a minimal tool parses: " + err);
    Expect(Parses(R"({"format":"melange-mcp-tools-1","tools":[]})"), "no tools is fine");

    std::vector<reg::ToolDecl> out;
    Expect(reg::ParseToolsFile(OneTool(R"("name":"a_b1","title":"A B","description":"does it","mutating":true,"destructive":true,
        "idempotent":true,"phases":["lobby","lobby","match"],"inputSchema":{"type":"object","properties":{"x":{"type":"integer"}}})"), &out, &err),
           "a full tool parses: " + err);
    Expect(out.size() == 1 && out[0].mutating && out[0].destructive && out[0].idempotent && out[0].title == "A B", "its fields");
    Expect(out.size() == 1 && out[0].phases == std::vector<std::string>({"lobby", "match"}), "duplicate phases collapse");
    Expect(reg::ParseToolsFile(OneTool(kPlain), &out, &err) && out[0].title == "t" && out[0].phases.size() == 3 && !out[0].mutating,
           "title defaults to the name, phases to all, mutating to false");

    Expect(!Parses("{", &err) && Has(err, "tools.json:1:"), "a JSON error has a position: " + err);
    Expect(!Parses("[]", &err) && Has(err, "must be an object"), "root must be an object: " + err);
    Expect(!Parses(R"({"format":"melange-mcp-tools-2","tools":[]})", &err) && Has(err, "melange-mcp-tools-1"), "format is checked: " + err);
    Expect(!Parses(R"({"format":"melange-mcp-tools-1"})", &err) && Has(err, "tools must be an array"), "tools is required: " + err);
    Expect(!Parses(R"({"format":"melange-mcp-tools-1","tools":[],"x":1})", &err) && Has(err, "unknown key 'x'"), "unknown root key: " + err);
    Expect(!Parses(OneTool(std::string(kPlain) + R"(,"frob":1)"), &err) && Has(err, "unknown key"), "unknown tool key: " + err);

    for (const char* bad : {"Upper", "9lead", "has-dash", "", "a b"}) {
        const std::string t = std::string(R"("name":")") + bad + R"(","description":"d","inputSchema":{"type":"object"})";
        Expect(!Parses(OneTool(t), &err) && Has(err, "[a-z][a-z0-9_]{0,40}"), std::string("bad name '") + bad + "': " + err);
    }
    Expect(Parses(OneTool(R"("name":"a)" + std::string(40, 'b') + R"(","description":"d","inputSchema":{"type":"object"})")), "a 41-character name is fine");
    Expect(!Parses(OneTool(R"("name":"a)" + std::string(41, 'b') + R"(","description":"d","inputSchema":{"type":"object"})"), &err), "a 42-character name is not");
    Expect(!Parses(OneTool(std::string("{") + kPlain + "},{" + kPlain + "}"), &err) && Has(err, "declared twice"), "duplicate names: " + err);
    Expect(!Parses(OneTool(R"("name":"t","inputSchema":{"type":"object"})"), &err) && Has(err, "description is required"), "description is required: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":")" + std::string(2049, 'x') + R"(","inputSchema":{"type":"object"})"), &err), "description over 2 KB");
    Expect(!Parses(OneTool(R"("name":"t","description":"d")"), &err) && Has(err, "inputSchema is required"), "schema is required: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":"d","destructive":true,"inputSchema":{"type":"object"})"), &err) && Has(err, "needs mutating"),
           "destructive needs mutating: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":"d","phases":["x"],"inputSchema":{"type":"object"})"), &err) && Has(err, "phases"), "bad phase: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":"d","phases":[],"inputSchema":{"type":"object"})"), &err), "empty phases");
    Expect(!Parses(OneTool(R"("name":"t","description":"d","inputSchema":{"type":"string"})"), &err) && Has(err, "must be \"object\""), "schema must be an object type: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":"d","inputSchema":{"type":"object","properties":{"p":{"type":"string","pattern":"x"}}})"), &err) &&
               Has(err, "unsupported keyword 'pattern'") && Has(err, "inputSchema/properties/p"),
           "an unsupported keyword is named with its path: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":"d","inputSchema":{"type":"object","anyOf":[]})"), &err) && Has(err, "anyOf"), "anyOf is not in the subset: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":"d","inputSchema":{"type":"object","properties":{"p":{"type":"strng"}}})"), &err) && Has(err, "not a JSON Schema type"),
           "a bad type name: " + err);

    // 64 tools, and not 65
    std::string many;
    for (int i = 0; i < 64; ++i) many += std::string(i ? "," : "") + R"({"name":"t)" + std::to_string(i) + R"(","description":"d","inputSchema":{"type":"object"}})";
    Expect(Parses(OneTool(many), &err), "64 tools parse: " + err);
    many += R"(,{"name":"t64","description":"d","inputSchema":{"type":"object"}})";
    Expect(!Parses(OneTool(many), &err) && Has(err, "at most 64"), "65 tools do not: " + err);

    // a schema of 32 KB: enum of long strings
    auto big = [](size_t bytes) {
        std::string s = R"({"type":"object","properties":{"p":{"enum":[)";
        const std::string item = "\"" + std::string(98, 'x') + "\"";
        size_t n = 0;
        while (s.size() + item.size() + 40 < bytes) s += std::string(n++ ? "," : "") + item;
        return s + "]}}}";
    };
    Expect(Parses(OneTool(R"("name":"t","description":"d","inputSchema":)" + big(30000)), &err), "a schema under 32 KB parses: " + err);
    Expect(!Parses(OneTool(R"("name":"t","description":"d","inputSchema":)" + big(34000)), &err) && Has(err, "at most 32768"), "a schema over 32 KB does not: " + err);
}

void TestSchemaChecks() {
    std::string e;
    Expect(Valid(R"({"type":"object","additionalProperties":false,"properties":{"a":{"type":"integer","minimum":1,"maximum":5}}})", R"({"a":3})"), "valid object");
    Expect(!Valid(R"({"type":"object"})", "[]", &e) && e == "args: must be an object", "type object: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"integer"}}})", R"({"a":1.5})", &e) && e == "args.a: must be an integer", "integer: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"string"}}})", R"({"a":1})", &e) && e == "args.a: must be a string", "string: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"array"}}})", R"({"a":1})", &e) && e == "args.a: must be an array", "an array (article): " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"boolean"}}})", R"({"a":"x"})", &e) && e == "args.a: must be a boolean", "boolean: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":["string","null"]}}})", R"({"a":1})", &e) && e == "args.a: must be a string or a null", "type list: " + e);
    Expect(Valid(R"({"type":"object","properties":{"a":{"type":["string","null"]}}})", R"({"a":null})"), "a null in a type list");
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"number","minimum":1}}})", R"({"a":0.5})", &e) && e == "args.a: must be at least 1", "minimum: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"number","maximum":2.5}}})", R"({"a":3})", &e) && e == "args.a: must be at most 2.5", "maximum: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"enum":["x","y"]}}})", R"({"a":"z"})", &e) && e == "args.a: must be one of x, y", "enum: " + e);
    Expect(Valid(R"({"type":"object","properties":{"a":{"enum":[1,2,null]}}})", R"({"a":null})"), "enum with null");
    Expect(!Valid(R"({"type":"object","properties":{"a":{"const":"k"}}})", R"({"a":"j"})", &e) && e == "args.a: must be k", "const: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"string","minLength":2}}})", R"({"a":"x"})", &e) && Has(e, "at least 2 characters"), "minLength: " + e);
    Expect(Valid(R"({"type":"object","properties":{"a":{"type":"string","maxLength":2}}})", R"({"a":"éé"})"), "maxLength counts characters, not bytes");
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"array","maxItems":1}}})", R"({"a":[1,2]})", &e) && Has(e, "at most 1 items"), "maxItems: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"a":{"type":"array","items":{"type":"integer"}}}})", R"({"a":[1,"x"]})", &e) && e == "args.a[1]: must be an integer",
           "items with an index path: " + e);
    Expect(!Valid(R"({"type":"object","required":["a","b"]})", R"({"a":1})", &e) && e == "args.b: is required", "required: " + e);
    Expect(!Valid(R"({"type":"object","additionalProperties":false,"properties":{"sections":{"type":"string"},"kind":{"type":"string"}}})", R"({"section":"x"})", &e) &&
               Has(e, "args.section: is not a known argument (did you mean sections?)"),
           "unknown key hint: " + e);
    Expect(!Valid(R"({"type":"object","additionalProperties":false,"properties":{"alpha":{},"beta":{}}})", R"({"zzzzzz":1})", &e) &&
               Has(e, "(the arguments are alpha, beta)"),
           "unknown key, no near match: lists the arguments: " + e);
    Expect(Valid(R"({"type":"object","properties":{"a":{}}})", R"({"other":1})"), "extra keys are fine without additionalProperties:false");
    Expect(!Valid(R"({"type":"object","additionalProperties":{"type":"integer"}})", R"({"k":"x"})", &e) && e == "args.k: must be an integer", "additionalProperties as a schema: " + e);
    const char* one = R"({"type":"object","properties":{"v":{"oneOf":[{"type":"integer"},{"type":"string","enum":["auto"]}]}}})";
    Expect(Valid(one, R"({"v":3})") && Valid(one, R"({"v":"auto"})"), "oneOf accepts each branch");
    Expect(!Valid(one, R"({"v":"other"})", &e) && Has(e, "matches none of the allowed shapes"), "oneOf rejects the rest: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"v":{"oneOf":[{"type":"integer"},{"type":"number"}]}}})", R"({"v":1})", &e) && Has(e, "more than one"), "oneOf: two matches: " + e);
    Expect(!Valid(R"({"type":"object","properties":{"o":{"type":"object","properties":{"n":{"type":"integer"}}}}})", R"({"o":{"n":"x"}})", &e) && e == "args.o.n: must be an integer",
           "nested path: " + e);
}

void TestRegistry() {
    reg::ResetForTest();
    reg::SetEnv(MakeEnv());
    int changes = 0;
    const int ch = reg::OnChange([](void* u) { ++*static_cast<int*>(u); }, &changes);
    const uint64_t rev0 = reg::Rev();

    // a mod: declared, unbound, then bound
    auto mt = reg::MakeModTools("alpha", OneTool(R"({"name":"get","description":"reads","inputSchema":{"type":"object","additionalProperties":false,"properties":{"q":{"type":"string"}}}},
        {"name":"put","description":"writes","mutating":true,"destructive":true,"phases":["lobby"],"inputSchema":{"type":"object"}})"), "", "Use get first.");
    Expect(mt->error.empty() && mt->tools.size() == 2, "MakeModTools: " + mt->error);
    Expect(reg::Declares(*mt, "get") && !reg::Declares(*mt, "nope"), "Declares");
    reg::SetMod(mt);
    Expect(reg::Rev() > rev0 && changes == 1, "SetMod bumps the revision and notifies");
    reg::Listing l = reg::List();
    Expect(l.tools.size() == 2 && l.tools[0].name == "alpha_get" && l.tools[1].name == "alpha_put", "listed by name, sorted");
    Expect(!l.tools[0].available && Has(l.tools[0].why, "has not bound a handler"), "unbound: " + l.tools[0].why);
    reg::CallCtx ctx;
    mcp::ToolResult r = reg::Call("alpha_get", "{}", ctx);
    Expect(r.isError && Has(r.text, "not available"), "an unbound tool refuses the call: " + r.text);

    std::string seenArgs, seenCaller;
    const int h1 = reg::BindHandler("alpha", "get", [&](std::string_view a, const reg::CallCtx& c, mcp::ToolResult& out) {
        seenArgs.assign(a);
        seenCaller = c.caller + "/" + c.client + "/" + c.job;
        out.text = "got";
    });
    Expect(h1 != 0 && changes == 2, "BindHandler");
    Expect(reg::BindHandler("alpha", "get", [](std::string_view, const reg::CallCtx&, mcp::ToolResult&) {}) == 0, "a second bind is refused");
    Expect(reg::BindHandler("alpha", "nope", [](std::string_view, const reg::CallCtx&, mcp::ToolResult&) {}) == 0, "binding an undeclared name is refused");
    Expect(reg::BindHandler("beta", "get", [](std::string_view, const reg::CallCtx&, mcp::ToolResult&) {}) == 0, "binding for an unknown mod is refused");
    const int h2 = reg::BindHandler("alpha", "put", [](std::string_view, const reg::CallCtx&, mcp::ToolResult& out) { out.text = "put"; });
    l = reg::List();
    Expect(l.tools[0].available && l.tools[0].readOnly && !l.tools[0].mutating, "get: available, read-only");
    Expect(!l.tools[1].available && l.tools[1].why == "not in a lobby" && l.tools[1].mutating && l.tools[1].destructive, "put: only in a lobby: " + l.tools[1].why);
    Expect(Has(l.instructions, "## alpha\nUse get first."), "instructions of an allowed mod");

    reg::CallCtx c2;
    c2.client = "ai";
    c2.caller = "lobby-prompt";
    c2.job = "j1";
    r = reg::Call("alpha_get", R"({"q":"x"})", c2);
    Expect(!r.isError && r.text == "got" && seenArgs == R"({"q":"x"})" && seenCaller == "lobby-prompt/ai/j1", "a call reaches the handler with its ctx: " + seenArgs + " " + seenCaller);
    r = reg::Call("alpha_get", R"({"z":"x"})", ctx);
    Expect(r.isError && Has(r.text, "is not a known argument"), "bad args never reach the handler: " + r.text);
    ExpectEq(seenArgs, R"({"q":"x"})", "the handler was not run for bad args");
    g_phase = "lobby";
    bool mutating = false;
    r = reg::Call("alpha_put", "{}", ctx, &mutating);
    Expect(!r.isError && r.text == "put" && mutating, "put works in a lobby and reports mutating");
    g_phase = "menu";
    r = reg::Call("alpha_put", "{}", ctx, &mutating);
    Expect(r.isError && Has(r.text, "not in a lobby") && mutating, "put is refused at the menu, mutating is still reported: " + r.text);

    // ToolMods
    g_allowedMod = "someone-else";
    l = reg::List();
    Expect(!l.tools[0].available && Has(l.tools[0].why, "[AI] ToolMods") && l.instructions.empty(), "not in ToolMods: " + l.tools[0].why);
    g_allowedMod = "alpha";

    // results
    ExpectEq(reg::ResultJson(r), R"({"content":[{"type":"text","text":"tool 'alpha_put' is not available: not in a lobby"}],"isError":true})", "an error result's JSON");

    // JSON of the listing
    json::Value v;
    json::Error je;
    Expect(json::Parse(reg::ListJson(), &v, &je) && v.Get("tools") && v.Get("tools")->items.size() == 2 && v.Get("rev") && v.Get("phase") && v.Get("instructions"),
           "ListJson parses and has rev, phase, tools, instructions");
    const json::Value& t0 = v.Get("tools")->items[0];
    Expect(t0.Get("annotations") && t0.Get("annotations")->Get("readOnlyHint") && t0.Get("annotations")->Get("readOnlyHint")->boolean &&
               t0.Get("inputSchema") && t0.Get("inputSchema")->IsObject() && t0.Get("mod")->string == "alpha" && t0.Get("available")->boolean,
           "a tool's JSON: name, annotations, inputSchema, mod, available");
    Expect(v.Get("tools")->items[1].Get("why") && !v.Get("tools")->items[1].Get("available")->boolean, "an unavailable tool carries why");

    // an unbind
    reg::UnbindHandler(h1);
    Expect(!reg::List().tools[0].available, "an unbound handler makes the tool unavailable");
    (void)h2;

    // replace and clear
    const uint64_t rev1 = reg::Rev();
    reg::SetMod(reg::MakeModTools("alpha", OneTool(kPlain), "", ""));
    Expect(reg::Rev() > rev1 && reg::List().tools.size() == 1 && reg::List().tools[0].name == "alpha_t", "SetMod replaces the mod's tools");
    reg::ClearMod("alpha");
    Expect(reg::List().tools.empty(), "ClearMod");
    const uint64_t rev2 = reg::Rev();
    reg::ClearMod("alpha");
    Expect(reg::Rev() == rev2, "clearing an unknown mod changes nothing");

    // a bad manifest: error kept, nothing listed
    auto bad = reg::MakeModTools("alpha", "{ nope", "", "");
    Expect(!bad->error.empty() && bad->tools.empty(), "a bad manifest has an error and no tools");
    reg::SetMod(bad);
    Expect(reg::ModError("alpha") == bad->error && reg::List().tools.empty(), "ModError reports it, no tools are listed");
    auto unread = reg::MakeModTools("alpha", "", "cannot read mcp.tools 'x'", "");
    Expect(unread->error == "cannot read mcp.tools 'x'", "a read error is the manifest error");
    auto longIns = reg::MakeModTools("alpha", OneTool(kPlain), "", std::string(4097, 'x'));
    Expect(Has(longIns->error, "at most 4096"), "instructions over 4 KB: " + longIns->error);
    reg::ClearMod("alpha");

    // name rules for the full name
    auto longId = reg::MakeModTools(std::string(30, 'm'), OneTool(R"("name":")" + std::string(40, 'n') + R"(","description":"d","inputSchema":{"type":"object"})"), "", "");
    Expect(Has(longId->error, "longer than 64"), "the full MCP name is capped at 64: " + longId->error);
    ExpectEq(reg::FullName("a-b.c", "d"), "a_b_c_d", "FullName maps - and . to _");

    reg::RemoveOnChange(ch);
    const int before = changes;
    reg::Touch();
    Expect(changes == before, "a removed listener is not called");
}

void TestCoreTools() {
    reg::ResetForTest();
    reg::SetEnv(MakeEnv());
    const char* schema = R"({"type":"object","additionalProperties":false,"properties":{"n":{"type":"integer"}}})";
    const int a = mcp::AddTool("test_echo", "Echo", "Echoes.", schema, &EchoTool, const_cast<char*>("hi"), mcp::kToolReadOnly | mcp::kToolTesting);
    Expect(a != 0, "AddTool test_echo");
    Expect(mcp::AddTool("test_echo", "x", "d", schema, &EchoTool, nullptr, 0) == 0, "a duplicate name is refused");
    Expect(mcp::AddTool("echo", "x", "d", schema, &EchoTool, nullptr, 0) == 0, "a name without a reserved prefix is refused");
    Expect(mcp::AddTool("alpha_x", "x", "d", schema, &EchoTool, nullptr, 0) == 0, "a mod-looking name is refused");
    Expect(mcp::AddTool("test_Bad", "x", "d", schema, &EchoTool, nullptr, 0) == 0, "an upper-case name is refused");
    Expect(mcp::AddTool("test_x", "x", "d", R"({"type":"string"})", &EchoTool, nullptr, 0) == 0, "a non-object schema is refused");
    Expect(mcp::AddTool("test_x", "x", "d", R"({"type":"object","pattern":"x"})", &EchoTool, nullptr, 0) == 0, "an unsupported schema keyword is refused");
    Expect(mcp::AddTool("test_x", "x", "d", "{", &EchoTool, nullptr, 0) == 0, "bad schema JSON is refused");
    const int m = mcp::AddTool("melange_ping", "", "Pings.", schema, &EchoTool, const_cast<char*>("pong"), mcp::kToolMutating);
    Expect(m != 0, "AddTool melange_ping");
    const int bad = mcp::AddTool("melange_bad", "Bad", "Returns a bad structured result.", schema, &BadTool, nullptr, 0);

    reg::Listing l = reg::List();
    Expect(l.tools.size() == 3, "three core tools");
    const reg::ToolInfo* echo = nullptr;
    const reg::ToolInfo* ping = nullptr;
    for (const auto& t : l.tools) {
        if (t.name == "test_echo") echo = &t;
        if (t.name == "melange_ping") ping = &t;
    }
    Expect(echo && !echo->available && Has(echo->why, "[Testing] Enabled=1"), "a testing tool needs [Testing] Enabled: " + (echo ? echo->why : ""));
    Expect(ping && ping->available && ping->mutating && ping->mod.empty() && ping->title == "melange_ping", "a core tool: no mod, title defaults to the name");
    reg::CallCtx ctx;
    mcp::ToolResult r = reg::Call("test_echo", "{}", ctx);
    Expect(r.isError && Has(r.text, "not available") && g_calls == 0, "the testing tool is refused while off: " + r.text);
    g_testing = true;
    Expect(reg::List().tools[2].available || reg::List().tools[1].available, "on with [Testing] Enabled=1");
    r = reg::Call("test_echo", R"({"n":5})", ctx);
    Expect(!r.isError && g_calls == 1 && g_lastArgs == R"({"n":5})" && r.text == "echo hi" && r.structuredJson == R"({"args":{"n":5}})", "the core tool runs: " + r.text);
    r = reg::Call("test_echo", R"({"n":"x"})", ctx);
    Expect(r.isError && r.text == "args.n: must be an integer" && g_calls == 1, "core tools get the same argument checks");
    r = reg::Call("melange_bad", "{}", ctx);
    Expect(r.isError && Has(r.text, "not a JSON object"), "a non-object structured result is an error: " + r.text);
    r = reg::Call("melange_ping", "", ctx);
    Expect(!r.isError && r.text == "echo pong", "an empty argument string means {}: " + r.text);

    // a mod cannot take a core tool's name
    auto clash = reg::MakeModTools("test", OneTool(R"("name":"echo","description":"d","inputSchema":{"type":"object"})"), "", "");
    Expect(Has(clash->error, "already taken by a core tool"), "a mod/core name clash: " + clash->error);

    // CallAsync: queued, run on PumpMain, done once each, in order
    std::vector<std::string> order;
    mcp::CallAsync("test_echo", R"({"n":1})", [&](mcp::ToolResult res) { order.push_back("a:" + res.text); });
    mcp::CallAsync("nope", "{}", [&](mcp::ToolResult res) { order.push_back(std::string("b:") + (res.isError ? "error" : "ok")); });
    mcp::CallAsync("melange_ping", "{}", [&](mcp::ToolResult res) { order.push_back("c:" + res.text); });
    Expect(order.empty(), "CallAsync does not run anything by itself");
    reg::PumpMain();
    Expect(order == std::vector<std::string>({"a:echo hi", "b:error", "c:echo pong"}), "PumpMain runs the queue in order, each done once");
    reg::PumpMain();
    Expect(order.size() == 3, "a second pump finds nothing");
    for (int i = 0; i < 20; ++i) mcp::CallAsync("melange_ping", "{}", [&](mcp::ToolResult) { order.push_back("n"); });
    reg::PumpMain();
    Expect(order.size() == 3 + 8, "one pump runs at most 8 jobs");
    reg::PumpMain();
    reg::PumpMain();
    Expect(order.size() == 3 + 20, "the rest follow on later frames");

    // RemoveTool
    const uint64_t rev = reg::Rev();
    mcp::RemoveTool(a);
    mcp::RemoveTool(m);
    mcp::RemoveTool(bad);
    mcp::RemoveTool(0);
    Expect(reg::List().tools.empty() && reg::Rev() > rev, "RemoveTool removes and bumps the revision");
    g_testing = false;
}
}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::pair<const char*, void (*)()> tests[] = {{"manifest", TestManifest}, {"schema", TestSchemaChecks}, {"registry", TestRegistry}, {"core tools", TestCoreTools}};
    for (const auto& [name, fn] : tests) {
        const int before = g_fail;
        fn();
        printf("  %-12s %s\n", name, g_fail == before ? "ok" : "FAILED");
    }
    printf("mcp_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
