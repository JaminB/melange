// Offline self-test for src/ai/api_logic.h (wum.ai's Messages API backend, Melange 0.18): the tool loop as a state
// machine, driven through api::Drive by a scripted transport and a fake tool runner. Covers two tool rounds, parallel
// tool_use blocks answered in one user message, a tool outside the job, refusal (with its category), max_tokens (one
// retry asking for a shorter answer), 401/403, 429 with retry-after, 5xx/529, transport failures, the budget and turn
// stops, cancel and timeout, the request JSON (no temperature, top_p, top_k, thinking or prefill; the headers; the key
// only in x-api-key) and the history: every prior assistant content byte-identical to the API's answer. No network.
// Exit code 0 = all passed.
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

#include "ai/api_logic.h"

using namespace melange::ai;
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
bool Has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
size_t Count(const std::string& s, const std::string& part) {
    size_t n = 0;
    for (size_t i = s.find(part); i != std::string::npos; i = s.find(part, i + 1)) ++n;
    return n;
}

// ---------------------------------------------------------------- the scripted world
struct Scripted {
    api::HttpResp resp;
    static Scripted Ok(std::string body) {
        Scripted s;
        s.resp.transportOk = true;
        s.resp.status = 200;
        s.resp.body = std::move(body);
        return s;
    }
    static Scripted Status(int status, std::string body, std::string retryAfter = {}) {
        Scripted s;
        s.resp.transportOk = true;
        s.resp.status = status;
        s.resp.body = std::move(body);
        s.resp.retryAfter = std::move(retryAfter);
        return s;
    }
    static Scripted Down(std::string err) {
        Scripted s;
        s.resp.transportOk = false;
        s.resp.error = std::move(err);
        return s;
    }
};

class FakeIo : public api::Io {
public:
    std::deque<Scripted> script;
    std::vector<api::HttpReq> requests;
    std::vector<std::vector<api::ToolCall>> toolRounds;
    std::vector<uint32_t> sleeps;
    std::vector<logic::Out> outs;
    // tool name -> (isError, text)
    std::vector<std::pair<std::string, std::pair<bool, std::string>>> answers;
    const char* stopAfterTools = nullptr;  // Stopped() says this once a tool round ran (cancel during tools)

    void Post(const api::HttpReq& req, api::HttpResp* out) override {
        requests.push_back(req);
        if (script.empty()) {
            out->transportOk = false;
            out->error = "script ran out";
            return;
        }
        *out = script.front().resp;
        script.pop_front();
    }
    std::vector<api::ToolAnswer> RunTools(const std::vector<api::ToolCall>& calls) override {
        toolRounds.push_back(calls);
        std::vector<api::ToolAnswer> out;
        // answered in reverse order: the machine must match by id
        for (size_t i = calls.size(); i-- > 0;) {
            api::ToolAnswer a;
            a.id = calls[i].id;
            a.text = "ok " + calls[i].name;
            for (const auto& [n, r] : answers)
                if (n == calls[i].name) {
                    a.isError = r.first;
                    a.text = r.second;
                }
            out.push_back(a);
        }
        if (stopAfterTools) stopped = stopAfterTools;
        return out;
    }
    bool Sleep(uint32_t ms) override {
        sleeps.push_back(ms);
        return !stopped;
    }
    const char* Stopped() override { return stopped; }
    void Emit(logic::Out o) override { outs.push_back(std::move(o)); }

    const char* stopped = nullptr;

    int Finals() const {
        int n = 0;
        for (const logic::Out& o : outs) n += o.type == "done" || o.type == "error";
        return n;
    }
    const logic::Out* Final() const {
        for (const logic::Out& o : outs)
            if (o.type == "done" || o.type == "error") return &o;
        return nullptr;
    }
    std::vector<const logic::Out*> Steps(const std::string& kind) const {
        std::vector<const logic::Out*> v;
        for (const logic::Out& o : outs)
            if (o.type == "step" && o.kind == kind) v.push_back(&o);
        return v;
    }
};

const char* kRulesSchema = R"({"type":"object","properties":{"which":{"type":"string","enum":["lobby","draft"]}},"required":["which"],"additionalProperties":false})";
const char* kPatchSchema = R"({"type":"object","properties":{"baseRev":{"type":"integer","minimum":0},"ops":{"type":"array"}},"required":["baseRev","ops"],"additionalProperties":false})";
const char* kLooseSchema = R"({"type":"object","properties":{"doc":{"type":"object"}}})";

api::Spec MakeSpec() {
    api::Spec s;
    s.apiKey = "sk-ant-test-0123456789";
    s.model = "claude-opus-5-5";
    s.effort = "medium";
    s.maxTurns = 24;
    s.maxBudgetUSD = 1.0;
    s.preamble = "PREAMBLE";
    s.modSystem = "MOD SYSTEM";
    s.prompt = "melee only for 3 turns, then airstrikes";
    s.tools = {{"landsraad_get_rules", "Reads the rules", kRulesSchema},
               {"landsraad_proposal_patch", "Patches the proposal", kPatchSchema},
               {"landsraad_validate", "Validates", kLooseSchema}};
    return s;
}

// A Messages response. `content` is raw JSON (deliberately odd white space and escapes: it must come back unchanged).
std::string Msg(const std::string& content, const std::string& stop, int in = 1000, int out = 200, int cacheRead = 0,
                int cacheWrite = 0, const std::string& model = "claude-opus-5-5", const std::string& extra = "") {
    return "{\"id\":\"msg_01\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"" + model + "\",\"content\": " + content +
           " ,\"stop_reason\":\"" + stop + "\",\"stop_sequence\":null" + extra +
           ",\"usage\":{\"input_tokens\":" + std::to_string(in) + ",\"output_tokens\":" + std::to_string(out) +
           ",\"cache_read_input_tokens\":" + std::to_string(cacheRead) +
           ",\"cache_creation_input_tokens\":" + std::to_string(cacheWrite) + "}}";
}

json::Value Parse(const std::string& s) {
    json::Value v;
    json::Error e;
    json::Parse(s, &v, &e, 8u << 20);
    return v;
}
// The raw "messages" array items of a request body.
std::vector<std::string> RawMessages(const std::string& body) {
    std::string_view m;
    std::vector<std::string_view> items;
    std::vector<std::string> out;
    if (api::RawMember(body, "messages", &m) && api::RawItems(m, &items))
        for (auto i : items) out.emplace_back(i);
    return out;
}

// ---------------------------------------------------------------- tests
void TestRaw() {
    const std::string obj = R"( { "a" : "x}]\"{" , "content":[ {"t":"[{"}, 1 , [2,3] ,"s\\"] ,"z":null } )";
    std::string_view v;
    Expect(api::RawMember(obj, "content", &v) && v == R"([ {"t":"[{"}, 1 , [2,3] ,"s\\"])", "raw: member with brackets in strings");
    std::vector<std::string_view> items;
    Expect(api::RawItems(v, &items) && items.size() == 4 && items[0] == R"({"t":"[{"})" && items[2] == "[2,3]" &&
               items[3] == R"("s\\")",
           "raw: items");
    Expect(api::RawMember(obj, "z", &v) && v == "null", "raw: literal");
    Expect(!api::RawMember(obj, "missing", &v), "raw: missing");
    Expect(api::RawItems("[ ]", &items) && items.empty(), "raw: empty array");
    Expect(!api::RawItems("[1,", &items), "raw: truncated");
}

void TestPrices() {
    api::Usage u;
    u.input = 1000000;
    Expect(std::abs(api::Cost(u, api::PriceFor("claude-opus-5-5")) - 4.0) < 1e-9, "price: opus 5.5 input $4/MTok");
    u = {};
    u.output = 1000000;
    Expect(std::abs(api::Cost(u, api::PriceFor("claude-opus-5-5")) - 20.0) < 1e-9, "price: opus 5.5 output $20/MTok");
    u = {};
    u.cacheRead = 1000000;
    Expect(std::abs(api::Cost(u, api::PriceFor("claude-opus-5-5")) - 0.20) < 1e-9, "price: opus 5.5 cache read $0.20");
    Expect(std::abs(api::Cost(u, api::PriceFor("claude-sonnet-5-5")) - 0.10) < 1e-9, "price: sonnet 5.5 cache read $0.10");
    u = {};
    u.cacheWrite = 1000000;
    Expect(std::abs(api::Cost(u, api::PriceFor("claude-opus-5-5")) - 5.0) < 1e-9, "price: opus 5.5 cache write 1.25x");
    u = {};
    u.input = 1000000;
    Expect(api::Cost(u, api::PriceFor("claude-unknown-9")) >= api::Cost(u, api::PriceFor("claude-fable-5-2")),
           "price: an unknown model is priced high");
}

void TestStrict() {
    std::vector<bool> strict;
    const std::string tools = api::ToolsJson(MakeSpec().tools, &strict);
    Expect(strict.size() == 3 && strict[0] && !strict[1] && !strict[2],
           "strict: only the closed schema without numeric constraints");
    const json::Value v = Parse(tools);
    Expect(v.IsArray() && v.items.size() == 3, "strict: tools array");
    if (v.IsArray() && v.items.size() == 3) {
        const json::Value* s0 = v.items[0].Get("strict");
        Expect(s0 && s0->IsBool() && s0->boolean, "strict: true on the first");
        Expect(!v.items[1].Get("strict") && !v.items[2].Get("strict"), "strict: omitted on the others");
        Expect(v.items[0].Get("input_schema") && v.items[0].Get("input_schema")->IsObject(), "strict: input_schema object");
    }
    // limits: 21 qualifying tools -> 20 strict
    std::vector<api::ToolDef> many;
    for (int i = 0; i < 21; ++i)
        many.push_back({"t" + std::to_string(i), "d", R"({"type":"object","properties":{},"additionalProperties":false})"});
    api::ToolsJson(many, &strict);
    int n = 0;
    for (bool b : strict) n += b;
    Expect(n == 20, "strict: at most 20 strict tools");
    // optional parameters: 25 optional in one tool -> not strict
    std::string props;
    for (int i = 0; i < 25; ++i) props += std::string(i ? "," : "") + "\"p" + std::to_string(i) + "\":{\"type\":\"string\"}";
    api::ToolsJson({{"big", "d", "{\"type\":\"object\",\"properties\":{" + props + "},\"additionalProperties\":false}"}}, &strict);
    Expect(strict.size() == 1 && !strict[0], "strict: more than 24 optional parameters -> not strict");
    api::ToolsJson({{"f", "d", R"({"type":"object","properties":{"s":{"type":"string","pattern":"^a"}},"additionalProperties":false})"}},
                   &strict);
    Expect(!strict[0], "strict: pattern -> not strict");
    api::ToolsJson({{"f", "d", R"({"type":"object","properties":{"o":{"type":"object","properties":{}}},"additionalProperties":false})"}},
                   &strict);
    Expect(!strict[0], "strict: an open nested object -> not strict");
}

void TestDevBase() {
    Expect(api::ValidDevBase("http://127.0.0.1:47123"), "devbase: loopback ip");
    Expect(api::ValidDevBase("http://localhost:8080/"), "devbase: localhost with slash");
    Expect(!api::ValidDevBase("https://api.anthropic.com"), "devbase: not the real API");
    Expect(!api::ValidDevBase("http://127.0.0.1"), "devbase: needs a port");
    Expect(!api::ValidDevBase("http://127.0.0.1:80/v1"), "devbase: no path");
    Expect(!api::ValidDevBase("http://10.0.0.5:80"), "devbase: no remote host");
    Expect(!api::ValidDevBase("http://127.0.0.1:99999"), "devbase: port range");
    Expect(!api::ValidDevBase("http://127.0.0.1.evil.com:80"), "devbase: no suffix tricks");
}

// The first request: its JSON and headers.
void TestRequest() {
    FakeIo io;
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"Nothing to change."}])", "end_turn")));
    api::Machine m(MakeSpec());
    api::Drive(m, io);
    Expect(io.requests.size() == 1, "request: one");
    if (io.requests.empty()) return;
    const api::HttpReq& r = io.requests[0];
    Expect(r.url == "https://api.anthropic.com/v1/messages", "request: url");
    auto header = [&](const std::string& k) {
        for (const auto& [hk, hv] : r.headers)
            if (hk == k) return hv;
        return std::string("<none>");
    };
    Expect(header("x-api-key") == "sk-ant-test-0123456789", "request: x-api-key");
    Expect(header("anthropic-version") == "2026-10-21", "request: anthropic-version 2026-10-21");
    Expect(header("anthropic-beta") == "server-side-fallback-2026-07-01", "request: fallback beta");
    Expect(header("content-type") == "application/json", "request: content type");
    Expect(!Has(r.body, "sk-ant"), "request: the key is not in the body");
    const json::Value b = Parse(r.body);
    Expect(b.IsObject(), "request: body is JSON");
    for (const char* k : {"temperature", "top_p", "top_k", "thinking", "stop_sequences"})
        Expect(!b.Get(k), std::string("request: no ") + k);
    Expect(!Has(r.body, "\"temperature\"") && !Has(r.body, "\"top_p\"") && !Has(r.body, "\"top_k\"") && !Has(r.body, "\"thinking\""),
           "request: no sampling or thinking keys anywhere");
    const json::Value* mt = b.Get("max_tokens");
    Expect(mt && mt->IsNumber() && mt->number == 16000, "request: max_tokens 16000");
    Expect(b.Get("model") && b.Get("model")->string == "claude-opus-5-5", "request: model");
    const json::Value* oc = b.Get("output_config");
    Expect(oc && oc->Get("effort") && oc->Get("effort")->string == "medium", "request: output_config.effort");
    const json::Value* tc = b.Get("tool_choice");
    Expect(tc && tc->Get("type") && tc->Get("type")->string == "auto", "request: tool_choice auto");
    const json::Value* cc = b.Get("cache_control");
    Expect(cc && cc->Get("type") && cc->Get("type")->string == "ephemeral", "request: top-level cache_control");
    Expect(b.Get("fallbacks") && b.Get("fallbacks")->IsString() && b.Get("fallbacks")->string == "default", "request: fallbacks default");
    const json::Value* sys = b.Get("system");
    Expect(sys && sys->IsArray() && sys->items.size() == 2 && sys->items[0].Get("text")->string == "PREAMBLE" &&
               sys->items[1].Get("text")->string == "MOD SYSTEM",
           "request: system = preamble, then the mod's text");
    const json::Value* msgs = b.Get("messages");
    Expect(msgs && msgs->IsArray() && msgs->items.size() == 1 && msgs->items[0].Get("role")->string == "user" &&
               msgs->items[0].Get("content")->string == "melee only for 3 turns, then airstrikes",
           "request: one user message with the prompt (no prefill)");
    const json::Value* tools = b.Get("tools");
    Expect(tools && tools->IsArray() && tools->items.size() == 3, "request: the job's tools");
    const logic::Out* f = io.Final();
    Expect(io.Finals() == 1 && f && f->type == "done" && f->text == "Nothing to change." && f->turns == 1, "request: done");
    Expect(!io.outs.empty() && io.outs[0].type == "started" && io.outs[0].text == "claude-opus-5-5", "request: started first");

    // no tools: no tools and no tool_choice
    api::Spec s = MakeSpec();
    s.tools.clear();
    s.modSystem.clear();
    FakeIo io2;
    io2.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"hi"}])", "end_turn")));
    api::Machine m2(s);
    api::Drive(m2, io2);
    const json::Value b2 = Parse(io2.requests[0].body);
    Expect(!b2.Get("tools") && !b2.Get("tool_choice"), "request: no tools -> no tools/tool_choice");
    Expect(b2.Get("system")->items.size() == 1, "request: no mod text -> one system block");
    // a base with a trailing slash
    s.base = "http://127.0.0.1:47123/";
    FakeIo io3;
    io3.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"hi"}])", "end_turn")));
    api::Machine m3(s);
    api::Drive(m3, io3);
    Expect(io3.requests[0].url == "http://127.0.0.1:47123/v1/messages", "request: dev base url");
}

// Two tool rounds, then the answer. Every prior assistant content goes back byte-identical.
void TestTwoRounds() {
    const std::string c1 =
        R"([ {"type":"thinking","thinking":"","signature":"EqQBCkYIBxgCKkB\/sig+=="} ,{"type":"text","text":"Reading the rules first é."},)"
        R"({"type":"tool_use","id":"toolu_01","name":"landsraad_get_rules","input":{ "which" : "lobby" }}])";
    const std::string c2 =
        R"([{"type":"thinking","thinking":"","signature":"Zm9v"},{"type":"tool_use","id":"toolu_02","name":"landsraad_proposal_patch",)"
        R"("input":{"baseRev":3,"ops":[{"op":"replace","path":"/turnTime","value":20.5}]}}])";
    const std::string c3 = R"([{"type":"text","text":"Done: 20 s turns."}])";
    FakeIo io;
    io.script.push_back(Scripted::Ok(Msg(c1, "tool_use", 3000, 150, 0, 2500)));
    io.script.push_back(Scripted::Ok(Msg(c2, "tool_use", 400, 120, 5500, 300)));
    io.script.push_back(Scripted::Ok(Msg(c3, "end_turn", 200, 40, 6000, 100)));
    api::Machine m(MakeSpec());
    api::Drive(m, io);
    Expect(io.requests.size() == 3, "rounds: three requests");
    Expect(io.toolRounds.size() == 2, "rounds: two tool rounds");
    if (io.requests.size() != 3 || io.toolRounds.size() != 2) return;
    Expect(io.toolRounds[0].size() == 1 && io.toolRounds[0][0].name == "landsraad_get_rules" &&
               io.toolRounds[0][0].inputJson == R"({ "which" : "lobby" })",
           "rounds: tool 1 with its raw input");
    Expect(io.toolRounds[1][0].inputJson == R"({"baseRev":3,"ops":[{"op":"replace","path":"/turnTime","value":20.5}]})",
           "rounds: tool 2 input exact (no number reformatting)");
    const std::vector<std::string> m2 = RawMessages(io.requests[1].body), m3 = RawMessages(io.requests[2].body);
    Expect(m2.size() == 3 && m3.size() == 5, "rounds: history grows by assistant + user");
    if (m2.size() != 3 || m3.size() != 5) return;
    Expect(m2[1] == "{\"role\":\"assistant\",\"content\":" + c1 + "}", "rounds: assistant 1 byte-identical (thinking, escapes, spaces)");
    Expect(m3[3] == "{\"role\":\"assistant\",\"content\":" + c2 + "}", "rounds: assistant 2 byte-identical");
    for (size_t i = 0; i < m2.size(); ++i) Expect(m3[i] == m2[i], "rounds: request 3 keeps request 2's history unchanged #" + std::to_string(i));
    const json::Value u1 = Parse(m2[2]);
    const json::Value* uc = u1.Get("content");
    Expect(u1.Get("role")->string == "user" && uc && uc->IsArray() && uc->items.size() == 1 &&
               uc->items[0].Get("type")->string == "tool_result" && uc->items[0].Get("tool_use_id")->string == "toolu_01" &&
               uc->items[0].Get("content")->string == "ok landsraad_get_rules" && !uc->items[0].Get("is_error"),
           "rounds: one user message with the tool_result");
    // events
    const logic::Out* f = io.Final();
    Expect(io.Finals() == 1 && f && f->type == "done" && f->text == "Done: 20 s turns." && f->turns == 3, "rounds: done");
    Expect(io.Steps("tool").size() == 2 && io.Steps("tool")[0]->tool == "landsraad_get_rules" &&
               io.Steps("tool")[0]->summary == R"({"which":"lobby"})",
           "rounds: a tool step per call with the argument summary");
    Expect(io.Steps("thinking").size() == 2 && io.Steps("text").size() == 2, "rounds: thinking and text steps");
    // usage and cost: input = uncached + cache writes; opus 5.5 prices
    Expect(f && f->inputTokens == 3600 + 2900 && f->outputTokens == 310 && f->cacheRead == 11500 && f->cacheWrite == 2900,
           "rounds: usage totals");
    const double want = (3600 * 4.0 + 310 * 20.0 + 11500 * 0.20 + 2900 * 5.0) / 1e6;
    Expect(f && std::abs(f->costUSD - want) < 1e-12, "rounds: cost from the price table");
}

// Parallel tool_use blocks: one Tools action, one user message with every result (in the model's order), a tool outside
// the job answered with an error, a tool error reported as a step.
void TestParallel() {
    const std::string c1 =
        R"([{"type":"tool_use","id":"a","name":"landsraad_get_rules","input":{"which":"draft"}},)"
        R"({"type":"tool_use","id":"b","name":"test_quit_now","input":{}},)"
        R"({"type":"tool_use","id":"c","name":"landsraad_validate","input":{}}])";
    FakeIo io;
    io.answers.push_back({"landsraad_validate", {true, "args.doc: missing"}});
    io.script.push_back(Scripted::Ok(Msg(c1, "tool_use")));
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn")));
    api::Machine m(MakeSpec());
    api::Drive(m, io);
    Expect(io.toolRounds.size() == 1 && io.toolRounds[0].size() == 2 && io.toolRounds[0][0].id == "a" &&
               io.toolRounds[0][1].id == "c",
           "parallel: the allowed calls in one round (test_quit_now is not run)");
    const std::vector<std::string> msgs = RawMessages(io.requests.back().body);
    Expect(msgs.size() == 3, "parallel: exactly one user message after the assistant turn");
    if (msgs.size() != 3) return;
    const json::Value u = Parse(msgs[2]);
    const json::Value* c = u.Get("content");
    Expect(c && c->IsArray() && c->items.size() == 3, "parallel: three tool_results");
    if (!c || c->items.size() != 3) return;
    Expect(c->items[0].Get("tool_use_id")->string == "a" && c->items[1].Get("tool_use_id")->string == "b" &&
               c->items[2].Get("tool_use_id")->string == "c",
           "parallel: in the model's order");
    Expect(!c->items[0].Get("is_error") && c->items[1].Get("is_error") && c->items[1].Get("is_error")->boolean &&
               Has(c->items[1].Get("content")->string, "not available") && c->items[2].Get("is_error")->boolean &&
               c->items[2].Get("content")->string == "args.doc: missing",
           "parallel: errors marked is_error");
    const auto te = io.Steps("tool-error");
    Expect(te.size() == 2 && te[0]->tool == "test_quit_now" && te[1]->tool == "landsraad_validate", "parallel: tool-error steps");
    Expect(io.Finals() == 1 && io.Final()->type == "done", "parallel: done");
}

void TestRefusal() {
    FakeIo io;
    io.script.push_back(Scripted::Ok(Msg(R"([])", "refusal", 100, 0, 0, 0, "claude-opus-5-5",
                                         R"(,"stop_details":{"type":"refusal","category":"cyber","explanation":"x"})")));
    api::Machine m(MakeSpec());
    api::Drive(m, io);
    const logic::Out* f = io.Final();
    Expect(io.Finals() == 1 && f && f->type == "error" && f->reason == "refusal" && f->category == "cyber" &&
               Has(f->message, "cyber"),
           "refusal: error refusal with the category");
    Expect(io.requests.size() == 1, "refusal: no retry");
    FakeIo io2;
    io2.script.push_back(Scripted::Ok(Msg(R"([])", "refusal", 100, 0, 0, 0, "claude-opus-5-5", R"(,"stop_details":null)")));
    api::Machine m2(MakeSpec());
    api::Drive(m2, io2);
    Expect(io2.Final() && io2.Final()->reason == "refusal" && io2.Final()->category.empty(), "refusal: without details");
}

void TestMaxTokens() {
    const std::string c1 = R"([{"type":"tool_use","id":"t1","name":"landsraad_get_rules","input":{"which":"lobby"}}])";
    FakeIo io;
    io.script.push_back(Scripted::Ok(Msg(c1, "tool_use")));
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"very long..."}])", "max_tokens")));
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"short"}])", "end_turn")));
    api::Machine m(MakeSpec());
    api::Drive(m, io);
    Expect(io.requests.size() == 3, "max_tokens: retried once");
    if (io.requests.size() != 3) return;
    const std::vector<std::string> a = RawMessages(io.requests[1].body), b = RawMessages(io.requests[2].body);
    Expect(a.size() == 3 && b.size() == 3 && a[0] == b[0] && a[1] == b[1], "max_tokens: the history before stays identical");
    Expect(b.size() == 3 && Has(b[2], "toolu") == false && Has(b[2], "cut off at the output limit") && Has(b[2], "\"t1\""),
           "max_tokens: the last user message keeps its tool_result and asks for a shorter answer");
    Expect(!Has(io.requests[2].body, "very long"), "max_tokens: the cut answer is not sent back");
    Expect(io.Finals() == 1 && io.Final()->type == "done" && io.Final()->text == "short", "max_tokens: done after the retry");

    FakeIo io2;
    io2.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"a"}])", "max_tokens")));
    io2.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"b"}])", "max_tokens")));
    api::Machine m2(MakeSpec());
    api::Drive(m2, io2);
    Expect(io2.requests.size() == 2 && io2.Finals() == 1 && io2.Final()->reason == "turns", "max_tokens: twice -> turns");
    const json::Value first = Parse(RawMessages(io2.requests[1].body)[0]);
    Expect(first.Get("content")->IsArray() && first.Get("content")->items.size() == 2 &&
               first.Get("content")->items[0].Get("text")->string == "melee only for 3 turns, then airstrikes",
           "max_tokens: a string prompt becomes text blocks plus the note");
}

void TestHttpErrors() {
    for (int status : {401, 403}) {
        FakeIo io;
        io.script.push_back(Scripted::Status(status, R"({"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}})"));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.requests.size() == 1 && io.Finals() == 1 && io.Final()->reason == "auth" &&
                   Has(io.Final()->message, "invalid x-api-key") && !Has(io.Final()->message, "sk-ant"),
               "http: " + std::to_string(status) + " -> auth, no retry, no key in the message");
    }
    {  // 429 honours retry-after once
        FakeIo io;
        io.script.push_back(Scripted::Status(429, R"({"type":"error","error":{"type":"rate_limit_error","message":"slow down"}})", "3"));
        io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn")));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.sleeps.size() == 1 && io.sleeps[0] == 3000 && io.requests.size() == 2 && io.Final()->type == "done",
               "http: 429 waits retry-after (3 s) and retries");
        Expect(io.requests[0].body == io.requests[1].body, "http: the retry sends the same body");
    }
    {  // 429 twice -> rate-limit
        FakeIo io;
        io.script.push_back(Scripted::Status(429, "{}", "1"));
        io.script.push_back(Scripted::Status(429, R"({"type":"error","error":{"type":"rate_limit_error","message":"slow down"}})", "1"));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.requests.size() == 2 && io.Finals() == 1 && io.Final()->reason == "rate-limit" && Has(io.Final()->message, "slow down"),
               "http: 429 twice -> rate-limit");
    }
    {  // retry-after missing / huge / a date
        Expect(api::RetryAfterMs("") == api::kRetryAfterDefaultMs, "retry-after: missing -> default");
        Expect(api::RetryAfterMs("600") == api::kRetryAfterMaxMs, "retry-after: clamped to 60 s");
        Expect(api::RetryAfterMs("0") == 1000, "retry-after: at least 1 s");
        Expect(api::RetryAfterMs("Wed, 21 Oct 2026 07:28:00 GMT") == api::kRetryAfterDefaultMs, "retry-after: a date -> default");
    }
    {  // 529 once, then fine
        FakeIo io;
        io.script.push_back(Scripted::Status(529, R"({"type":"error","error":{"type":"overloaded_error","message":"Overloaded"}})"));
        io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn")));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.requests.size() == 2 && io.Final()->type == "done" && io.sleeps.size() == 1, "http: 529 retried once");
    }
    {  // 500 twice -> overloaded
        FakeIo io;
        io.script.push_back(Scripted::Status(500, "oops"));
        io.script.push_back(Scripted::Status(503, "oops"));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.requests.size() == 2 && io.Final()->reason == "overloaded" && Has(io.Final()->message, "HTTP 503"),
               "http: 5xx twice -> overloaded");
    }
    {  // the retry allowance is per request: 529 in round 1 and again in round 2 both retry
        FakeIo io;
        io.script.push_back(Scripted::Status(529, "{}"));
        io.script.push_back(Scripted::Ok(Msg(R"([{"type":"tool_use","id":"x","name":"landsraad_validate","input":{}}])", "tool_use")));
        io.script.push_back(Scripted::Status(529, "{}"));
        io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn")));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.requests.size() == 4 && io.Final()->type == "done", "http: one retry per request");
    }
    {  // 400 / 404
        FakeIo io;
        io.script.push_back(Scripted::Status(404, R"({"type":"error","error":{"type":"not_found_error","message":"model: claude-x"}})"));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.Final()->reason == "model" && Has(io.Final()->message, "claude-x"), "http: 404 -> model");
    }
    {  // transport
        FakeIo io;
        io.script.push_back(Scripted::Down("connect: could not connect"));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.Finals() == 1 && io.Final()->reason == "network" && Has(io.Final()->message, "could not connect"),
               "transport failure -> network");
    }
    {  // unreadable 200
        FakeIo io;
        io.script.push_back(Scripted::Ok("<html>proxy</html>"));
        api::Machine m(MakeSpec());
        api::Drive(m, io);
        Expect(io.Finals() == 1 && io.Final()->reason == "network", "unreadable answer -> network");
    }
}

void TestLimits() {
    // Budget: the first answer already costs more than the budget -> stop before running its tools.
    api::Spec s = MakeSpec();
    s.maxBudgetUSD = 0.05;
    FakeIo io;
    // 10000 input + 2000 output at opus 5.5 = 0.04 + 0.04 = $0.08
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"tool_use","id":"t","name":"landsraad_validate","input":{}}])", "tool_use", 10000, 2000)));
    api::Machine m(s);
    api::Drive(m, io);
    Expect(io.toolRounds.empty() && io.requests.size() == 1 && io.Finals() == 1 && io.Final()->reason == "budget" &&
               Has(io.Final()->message, "$0.05") && std::abs(io.Final()->costUSD - 0.08) < 1e-9,
           "budget: stops at MaxBudgetUSD before another turn");
    // Budget accumulates over turns
    s.maxBudgetUSD = 0.10;
    FakeIo io2;
    for (int i = 0; i < 5; ++i)
        io2.script.push_back(Scripted::Ok(Msg(R"([{"type":"tool_use","id":"t)" + std::to_string(i) +
                                                  R"(","name":"landsraad_validate","input":{}}])",
                                              "tool_use", 10000, 1000)));  // $0.06 each
    api::Machine m2(s);
    api::Drive(m2, io2);
    Expect(io2.requests.size() == 2 && io2.toolRounds.size() == 1 && io2.Final()->reason == "budget", "budget: across turns");
    // A done answer over the budget is still done (the work finished).
    s.maxBudgetUSD = 0.01;
    FakeIo io3;
    io3.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn", 10000, 2000)));
    api::Machine m3(s);
    api::Drive(m3, io3);
    Expect(io3.Final()->type == "done", "budget: a finished answer is done");
    // Priced by the model that served it (a fallback).
    FakeIo io4;
    io4.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn", 1000000, 0, 0, 0, "claude-opus-5")));
    api::Machine m4(MakeSpec());
    api::Drive(m4, io4);
    Expect(std::abs(io4.Final()->costUSD - 5.0) < 1e-9, "budget: a fallback-served answer at its model's price");
    // Turns
    api::Spec t = MakeSpec();
    t.maxTurns = 2;
    FakeIo io5;
    for (int i = 0; i < 3; ++i)
        io5.script.push_back(Scripted::Ok(Msg(R"([{"type":"tool_use","id":"u)" + std::to_string(i) +
                                                  R"(","name":"landsraad_validate","input":{}}])",
                                              "tool_use", 10, 10)));
    api::Machine m5(t);
    api::Drive(m5, io5);
    Expect(io5.requests.size() == 2 && io5.toolRounds.size() == 1 && io5.Final()->reason == "turns" && io5.Final()->turns == 2,
           "turns: stops at MaxTurns");
}

void TestStop() {
    FakeIo io;
    io.stopAfterTools = "cancelled";
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"tool_use","id":"t","name":"landsraad_validate","input":{}}])", "tool_use")));
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn")));
    api::Machine m(MakeSpec());
    api::Drive(m, io);
    Expect(io.requests.size() == 1 && io.Finals() == 1 && io.Final()->reason == "cancelled", "stop: cancel during tools");
    struct TimeoutIo : FakeIo {
        bool Sleep(uint32_t ms) override {
            sleeps.push_back(ms);
            stopped = "timeout";
            return false;
        }
    } io3;
    io3.script.push_back(Scripted::Status(429, "{}", "5"));
    api::Machine m3(MakeSpec());
    api::Drive(m3, io3);
    Expect(io3.Finals() == 1 && io3.Final()->reason == "timeout", "stop: timeout while waiting for retry-after");
    // Stop after the final event changes nothing.
    api::Machine m4(MakeSpec());
    FakeIo io4;
    io4.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn")));
    api::Drive(m4, io4);
    m4.Stop("cancelled");
    Expect(m4.TakeOuts().empty() && io4.Finals() == 1, "stop: after done, nothing more");
}

void TestPauseAndOdd() {
    FakeIo io;
    const std::string c1 = R"([{"type":"text","text":"partial"}])";
    io.script.push_back(Scripted::Ok(Msg(c1, "pause_turn")));
    io.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"rest"}])", "end_turn")));
    api::Machine m(MakeSpec());
    api::Drive(m, io);
    const std::vector<std::string> msgs = RawMessages(io.requests[1].body);
    Expect(msgs.size() == 2 && msgs[1] == "{\"role\":\"assistant\",\"content\":" + c1 + "}" && io.Final()->type == "done",
           "pause_turn: content appended, continued");
    FakeIo io2;
    io2.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"?"}])", "model_context_window_exceeded")));
    api::Machine m2(MakeSpec());
    api::Drive(m2, io2);
    Expect(io2.Final()->reason == "model", "unknown stop_reason -> model");
    // A fallback block in the content is kept in history and not shown as a step.
    FakeIo io3;
    const std::string c3 =
        R"([{"type":"fallback","from":{"model":"claude-opus-5-5"},"to":{"model":"claude-opus-5"}},{"type":"tool_use","id":"f","name":"landsraad_validate","input":{}}])";
    io3.script.push_back(Scripted::Ok(Msg(c3, "tool_use", 10, 10, 0, 0, "claude-opus-5")));
    io3.script.push_back(Scripted::Ok(Msg(R"([{"type":"text","text":"ok"}])", "end_turn")));
    api::Machine m3(MakeSpec());
    api::Drive(m3, io3);
    Expect(RawMessages(io3.requests[1].body)[1] == "{\"role\":\"assistant\",\"content\":" + c3 + "}" &&
               io3.Steps("tool").size() == 1 && io3.Final()->type == "done",
           "fallback block: kept unchanged");
}
}  // namespace

int main() {
    TestRaw();
    TestPrices();
    TestStrict();
    TestDevBase();
    TestRequest();
    TestTwoRounds();
    TestParallel();
    TestRefusal();
    TestMaxTokens();
    TestHttpErrors();
    TestLimits();
    TestStop();
    TestPauseAndOdd();
    printf("ai_api_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
