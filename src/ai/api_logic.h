#pragma once
// wum.ai's Messages API backend, the pure part (Melange 0.18): the tool loop over POST /v1/messages as a state machine
// with no I/O. The machine says what to do next (send this request, run these tools, wait this long, stop) and is told
// what came back; backend_api.cpp does the I/O (store::fetch::Send, melange::mcp::CallAsync), and
// tests/ai_api_selftest.cpp drives the same machine with a scripted transport. Header-only and portable: only std,
// tools/json_read.h, tools/json_mini.h and ai/logic.h (its Out events and text helpers).
//
// The request: x-api-key, anthropic-version 2026-10-21, the server-side fallback beta; model, max_tokens 16000,
// output_config.effort, system (the core preamble, then the mod's text), the job's tools (strict only where the schema
// qualifies), tool_choice auto, top-level cache_control, fallbacks "default". Never temperature, top_p, top_k, thinking
// or a prefill. The history is append-only: each assistant turn goes back as the response's own `content` bytes,
// unchanged (thinking blocks included), followed by ONE user message with every tool_result of that turn.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/logic.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::ai::api {
inline constexpr char kApiBase[] = "https://api.anthropic.com";
inline constexpr char kMessagesPath[] = "/v1/messages";
inline constexpr char kApiVersion[] = "2026-10-21";
inline constexpr char kBetaFallback[] = "server-side-fallback-2026-07-01";
inline constexpr int kMaxTokens = 16000;
inline constexpr uint32_t kStallMs = 180000;            // a non-streaming answer sends no byte until it is done
inline constexpr uint64_t kResponseCap = 4u << 20;      // bytes
inline constexpr uint32_t kRetry5xxMs = 2000;           // the wait before the one retry of a 5xx / 529
inline constexpr uint32_t kRetryAfterDefaultMs = 10000; // 429 without a readable retry-after
inline constexpr uint32_t kRetryAfterMaxMs = 60000;
inline constexpr size_t kMaxToolResult = 100000;        // bytes of one tool result's text sent back to the model
inline constexpr size_t kMaxStrictTools = 20;           // strict tools per request (structured outputs' limits)
inline constexpr int kMaxStrictOptional = 24;           // optional parameters across the strict tools
inline constexpr int kMaxStrictUnions = 16;             // anyOf parameters across the strict tools
inline constexpr char kShorterNote[] =
    "Your previous answer was cut off at the output limit. Answer again, more briefly: fewer words and smaller tool "
    "inputs.";

// ---------------------------------------------------------------- prices
// USD per million tokens. A response is priced by the model that served it (a fallback can serve another model);
// an unknown model is priced high, so the budget stop errs on the safe side. Cache writes are 5-minute writes (1.25x).
struct Price {
    double in = 0, out = 0, cacheRead = 0, cacheWrite = 0;
};
inline Price PriceFor(std::string_view model) {
    struct Row {
        const char* id;
        Price p;
    };
    static const Row kRows[] = {
        {"claude-opus-5-5", {4.00, 20.00, 0.20, 5.00}},   {"claude-sonnet-5-5", {2.00, 10.00, 0.10, 2.50}},
        {"claude-opus-5", {5.00, 25.00, 0.50, 6.25}},     {"claude-opus-4-8", {5.00, 25.00, 0.50, 6.25}},
        {"claude-sonnet-5", {2.00, 10.00, 0.20, 2.50}},   {"claude-haiku-5-5", {0.10, 0.50, 0.01, 0.125}},
        {"claude-fable-5-2", {8.00, 40.00, 0.20, 10.00}},
    };
    for (const Row& r : kRows)
        if (model == r.id) return r.p;
    return {10.00, 50.00, 1.00, 12.50};
}
struct Usage {
    int64_t input = 0, output = 0, cacheRead = 0, cacheWrite = 0;
};
inline double Cost(const Usage& u, const Price& p) {
    return (static_cast<double>(u.input) * p.in + static_cast<double>(u.output) * p.out +
            static_cast<double>(u.cacheRead) * p.cacheRead + static_cast<double>(u.cacheWrite) * p.cacheWrite) /
           1e6;
}

// ---------------------------------------------------------------- raw JSON (byte spans, for the unchanged history)
inline size_t SkipWs(std::string_view s, size_t i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    return i;
}
// The end of the JSON value that starts at s[i] (no leading white space), or npos when it is malformed. Strings are
// skipped with their escapes; containers by depth. The text was already accepted by json::Parse, so this only needs
// to find the bounds.
inline size_t SkipValue(std::string_view s, size_t i) {
    if (i >= s.size()) return std::string_view::npos;
    if (s[i] == '"') {
        for (++i; i < s.size(); ++i) {
            if (s[i] == '\\') {
                ++i;
            } else if (s[i] == '"') {
                return i + 1;
            }
        }
        return std::string_view::npos;
    }
    if (s[i] == '{' || s[i] == '[') {
        int depth = 0;
        for (; i < s.size(); ++i) {
            const char c = s[i];
            if (c == '"') {
                const size_t e = SkipValue(s, i);
                if (e == std::string_view::npos) return e;
                i = e - 1;
            } else if (c == '{' || c == '[') {
                ++depth;
            } else if (c == '}' || c == ']') {
                if (--depth == 0) return i + 1;
            }
        }
        return std::string_view::npos;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' &&
           s[i] != '\n')
        ++i;
    return i;
}
// The raw bytes of member `key` of the object `obj` (its top level only). Keys are compared as written.
inline bool RawMember(std::string_view obj, std::string_view key, std::string_view* out) {
    size_t i = SkipWs(obj, 0);
    if (i >= obj.size() || obj[i] != '{') return false;
    i = SkipWs(obj, i + 1);
    while (i < obj.size() && obj[i] == '"') {
        const size_t ke = SkipValue(obj, i);
        if (ke == std::string_view::npos) return false;
        const std::string_view k = obj.substr(i + 1, ke - i - 2);
        i = SkipWs(obj, ke);
        if (i >= obj.size() || obj[i] != ':') return false;
        i = SkipWs(obj, i + 1);
        const size_t ve = SkipValue(obj, i);
        if (ve == std::string_view::npos) return false;
        if (k == key) {
            *out = obj.substr(i, ve - i);
            return true;
        }
        i = SkipWs(obj, ve);
        if (i < obj.size() && obj[i] == ',') i = SkipWs(obj, i + 1);
    }
    return false;
}
// The raw bytes of each element of the array `arr`.
inline bool RawItems(std::string_view arr, std::vector<std::string_view>* out) {
    out->clear();
    size_t i = SkipWs(arr, 0);
    if (i >= arr.size() || arr[i] != '[') return false;
    i = SkipWs(arr, i + 1);
    if (i < arr.size() && arr[i] == ']') return true;
    while (i < arr.size()) {
        const size_t e = SkipValue(arr, i);
        if (e == std::string_view::npos) return false;
        out->push_back(arr.substr(i, e - i));
        i = SkipWs(arr, e);
        if (i < arr.size() && arr[i] == ',') {
            i = SkipWs(arr, i + 1);
            continue;
        }
        return i < arr.size() && arr[i] == ']';
    }
    return false;
}

// ---------------------------------------------------------------- strict tools
// strict: true only on schemas inside structured outputs' subset: every object closed (additionalProperties false),
// only the keywords below, no numeric or length constraints, no recursion ($ref is not used by the registry's subset).
// `optional` and `unions` count what the per-request limits count.
inline bool StrictSchemaOk(const json::Value& s, int depth, int* optional, int* unions) {
    if (!s.IsObject() || depth > 12) return false;
    static const char* const kAllowed[] = {"type", "properties", "required", "additionalProperties", "items", "enum",
                                           "const", "anyOf", "allOf", "description", "title", "format"};
    static const char* const kFormats[] = {"date-time", "time", "date", "duration", "email", "hostname",
                                           "uri", "ipv4", "ipv6", "uuid"};
    for (const auto& [k, v] : s.members) {
        bool ok = false;
        for (const char* a : kAllowed) ok = ok || k == a;
        if (!ok) return false;
        if (k == "format") {
            bool f = false;
            for (const char* a : kFormats) f = f || (v.IsString() && v.string == a);
            if (!f) return false;
        }
    }
    const json::Value* type = s.Get("type");
    const bool isObject = (type && type->IsString() && type->string == "object") || s.Get("properties");
    if (isObject) {
        const json::Value* ap = s.Get("additionalProperties");
        if (!ap || !ap->IsBool() || ap->boolean) return false;
        const json::Value* props = s.Get("properties");
        const json::Value* req = s.Get("required");
        if (props) {
            if (!props->IsObject()) return false;
            for (const auto& [name, sub] : props->members) {
                bool required = false;
                if (req && req->IsArray())
                    for (const json::Value& r : req->items) required = required || (r.IsString() && r.string == name);
                if (!required) ++*optional;
                if (sub.IsObject() && sub.Get("anyOf")) ++*unions;
                if (!StrictSchemaOk(sub, depth + 1, optional, unions)) return false;
            }
        }
    } else if (const json::Value* ap = s.Get("additionalProperties"); ap && !(ap->IsBool() && !ap->boolean)) {
        return false;
    }
    if (const json::Value* items = s.Get("items"); items && !StrictSchemaOk(*items, depth + 1, optional, unions)) return false;
    for (const char* comb : {"anyOf", "allOf"}) {
        if (const json::Value* a = s.Get(comb)) {
            if (!a->IsArray() || a->items.empty()) return false;
            for (const json::Value& sub : a->items)
                if (!StrictSchemaOk(sub, depth + 1, optional, unions)) return false;
        }
    }
    return true;
}

struct ToolDef {
    std::string name, description, schemaJson;  // from the MCP registry (schemaJson compact, already validated there)
};
// The request's "tools" array: each tool once, in order; strict on the qualifying ones while the limits allow.
inline std::string ToolsJson(const std::vector<ToolDef>& tools, std::vector<bool>* strictOut = nullptr) {
    jsonmini::Arr a;
    size_t strictTools = 0;
    int optional = 0, unions = 0;
    if (strictOut) strictOut->clear();
    for (const ToolDef& t : tools) {
        json::Value schema;
        json::Error e;
        if (!json::Parse(t.schemaJson, &schema, &e) || !schema.IsObject()) continue;  // the registry never gives one
        int opt = 0, uni = 0;
        const bool strict = strictTools < kMaxStrictTools && StrictSchemaOk(schema, 0, &opt, &uni) &&
                            optional + opt <= kMaxStrictOptional && unions + uni <= kMaxStrictUnions;
        if (strict) {
            ++strictTools;
            optional += opt;
            unions += uni;
        }
        jsonmini::Obj o;
        o.Str("name", t.name).Str("description", t.description).Raw("input_schema", t.schemaJson);
        if (strict) o.Bool("strict", true);
        a.Raw(o.End());
        if (strictOut) strictOut->push_back(strict);
    }
    return a.End();
}

// [AI] DevApiBase (private builds only, backend_api.cpp): http://127.0.0.1:<port> or http://localhost:<port>, an
// optional trailing '/', nothing else. The local replay server the e2e harness runs; never a remote host.
inline bool ValidDevBase(std::string_view b) {
    std::string_view rest;
    for (std::string_view p : {std::string_view("http://127.0.0.1:"), std::string_view("http://localhost:")})
        if (b.size() > p.size() && b.substr(0, p.size()) == p) rest = b.substr(p.size());
    if (rest.empty()) return false;
    if (rest.back() == '/') rest.remove_suffix(1);
    if (rest.empty() || rest.size() > 5) return false;
    long port = 0;
    for (char c : rest) {
        if (c < '0' || c > '9') return false;
        port = port * 10 + (c - '0');
    }
    return port >= 1 && port <= 65535;
}

// ---------------------------------------------------------------- the machine
struct Spec {
    std::string base = kApiBase;  // "https://api.anthropic.com", or a private build's [AI] DevApiBase
    std::string apiKey;
    std::string model = "claude-opus-5-5", effort = "medium";
    int maxTurns = 24;
    double maxBudgetUSD = 1.0;
    std::vector<ToolDef> tools;  // the job's tools only: a call to any other name is answered with an error
    std::string preamble, modSystem, prompt;
};

struct HttpReq {
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
struct HttpResp {
    bool transportOk = false;   // false: no HTTP answer (error says why)
    std::string error;
    int status = 0;
    std::string body, retryAfter;
};
struct ToolCall {
    std::string id, name, inputJson;  // inputJson: the tool_use block's input, as the API sent it
};
struct ToolAnswer {
    std::string id;
    bool isError = false;
    std::string text;
    std::vector<std::pair<std::string, std::string>> images;  // (mimeType, base64)
};

enum class Act { Send, Tools, Wait, End };
struct Action {
    Act act = Act::End;
    HttpReq req;                  // Send
    std::vector<ToolCall> calls;  // Tools: the allowed calls, to run (in parallel if the runner likes) and answer all
    uint32_t waitMs = 0;          // Wait, then OnWaited
};

// The "error" object of an API error answer: its message, clipped, one line.
inline std::string ApiErrorMessage(std::string_view body, int status) {
    json::Value v;
    json::Error e;
    std::string msg;
    if (json::Parse(body, &v, &e, kResponseCap) && v.IsObject())
        if (const json::Value* er = v.Get("error"); er && er->IsObject()) msg = logic::StrOf(er->Get("message"));
    if (msg.empty()) msg = "HTTP " + std::to_string(status);
    return logic::Clip(logic::OneLine(msg), 400);
}
// Retry-After as seconds ("7", "1.5"); an HTTP date or nothing gives the default. Clamped to 1..60 s.
inline uint32_t RetryAfterMs(std::string_view v) {
    const std::string t = logic::Trim(v);
    if (t.empty() || !std::isdigit(static_cast<unsigned char>(t[0]))) return kRetryAfterDefaultMs;
    const double s = std::strtod(t.c_str(), nullptr);
    if (!std::isfinite(s)) return kRetryAfterDefaultMs;
    return static_cast<uint32_t>(std::clamp(s * 1000.0, 1000.0, static_cast<double>(kRetryAfterMaxMs)));
}

class Machine {
public:
    explicit Machine(Spec s) : spec_(std::move(s)) {
        toolsJson_ = ToolsJson(spec_.tools);
        messages_.push_back(jsonmini::Obj().Str("role", "user").Str("content", spec_.prompt).End());
    }

    Action Begin() {
        logic::Out o;
        o.type = "started";
        o.text = spec_.model;
        outs_.push_back(std::move(o));
        return Send();
    }

    // The answer to the last Send.
    Action OnHttp(const HttpResp& r) {
        if (finished_) return {};
        if (!r.transportOk) return Fail("network", r.error.empty() ? "no answer from the API" : logic::Clip(r.error, 400));
        if (r.status == 401 || r.status == 403) return Fail("auth", "the API key was refused: " + ApiErrorMessage(r.body, r.status));
        if (r.status == 429) {
            if (retried429_) return Fail("rate-limit", ApiErrorMessage(r.body, r.status));
            retried429_ = true;
            return Wait(RetryAfterMs(r.retryAfter));
        }
        if (r.status == 529 || r.status == 408 || r.status >= 500) {
            if (retried5xx_) return Fail("overloaded", ApiErrorMessage(r.body, r.status));
            retried5xx_ = true;
            return Wait(kRetry5xxMs);
        }
        if (r.status < 200 || r.status >= 300) return Fail("model", ApiErrorMessage(r.body, r.status));
        retried429_ = retried5xx_ = false;
        return OnMessage(r.body);
    }

    // The answers to the last Tools action (any order; matched by id; a missing answer counts as an error).
    Action OnTools(const std::vector<ToolAnswer>& answers) {
        if (finished_) return {};
        jsonmini::Arr content;
        for (const Pending& p : pending_) {
            const ToolAnswer* a = nullptr;
            ToolAnswer missing;
            if (!p.allowed) {
                missing.isError = true;
                missing.text = "The tool " + p.name + " is not available to this request.";
                a = &missing;
            } else {
                for (const ToolAnswer& x : answers)
                    if (x.id == p.id) a = &x;
                if (!a) {
                    missing.isError = true;
                    missing.text = "The tool gave no answer.";
                    a = &missing;
                }
            }
            if (a->isError) {
                logic::Out s;
                s.type = "step";
                s.kind = "tool-error";
                s.tool = p.name;
                s.summary = logic::Clip(logic::OneLine(a->text), logic::kSummaryChars);
                outs_.push_back(std::move(s));
            }
            content.Raw(ToolResultJson(p.id, *a));
        }
        pending_.clear();
        messages_.push_back(jsonmini::Obj().Str("role", "user").Raw("content", content.End()).End());
        return Send();
    }

    Action OnWaited() { return finished_ ? Action{} : Send(); }

    // The job was cancelled or timed out: the final event, unless one went out already.
    void Stop(const std::string& why) {
        if (finished_) return;
        Fail(why, why == "cancelled" ? "cancelled" : "no answer in time");
    }

    std::vector<logic::Out> TakeOuts() {
        std::vector<logic::Out> o;
        o.swap(outs_);
        return o;
    }
    bool Finished() const { return finished_; }
    int Turns() const { return turns_; }
    double CostUSD() const { return cost_; }
    const std::vector<std::string>& Messages() const { return messages_; }  // the history, as sent (tests)
    const HttpReq& LastRequest() const { return last_; }

    // The request body for the current history.
    std::string Body() const {
        jsonmini::Arr system;
        system.Raw(jsonmini::Obj().Str("type", "text").Str("text", spec_.preamble).End());
        if (!spec_.modSystem.empty()) system.Raw(jsonmini::Obj().Str("type", "text").Str("text", spec_.modSystem).End());
        std::string msgs = "[";
        for (size_t i = 0; i < messages_.size(); ++i) msgs += (i ? "," : "") + messages_[i];
        msgs += "]";
        jsonmini::Obj o;
        o.Str("model", spec_.model)
            .Int("max_tokens", kMaxTokens)
            .Raw("output_config", jsonmini::Obj().Str("effort", spec_.effort).End())
            .Raw("system", system.End());
        if (!spec_.tools.empty()) {
            o.Raw("tools", toolsJson_);
            o.Raw("tool_choice", jsonmini::Obj().Str("type", "auto").End());
        }
        o.Raw("cache_control", jsonmini::Obj().Str("type", "ephemeral").End())
            .Str("fallbacks", "default")
            .Raw("messages", msgs);
        return o.End();
    }

private:
    struct Pending {
        std::string id, name;
        bool allowed = false;
    };

    Action Send() {
        Action a;
        a.act = Act::Send;
        std::string base = spec_.base;
        while (!base.empty() && base.back() == '/') base.pop_back();
        a.req.url = base + kMessagesPath;
        a.req.headers = {{"x-api-key", spec_.apiKey},
                         {"anthropic-version", kApiVersion},
                         {"anthropic-beta", kBetaFallback},
                         {"content-type", "application/json"}};
        a.req.body = Body();
        last_ = a.req;
        return a;
    }
    Action Wait(uint32_t ms) {
        Action a;
        a.act = Act::Wait;
        a.waitMs = ms;
        return a;
    }
    Action Fail(const std::string& reason, const std::string& message, const std::string& category = {}) {
        if (finished_) return {};
        finished_ = true;
        logic::Out e;
        e.type = "error";
        e.reason = reason;
        e.message = message.empty() ? reason : message;
        e.category = category;
        e.costUSD = cost_;
        e.turns = turns_;
        FillUsage(&e);
        outs_.push_back(std::move(e));
        return {};
    }
    void FillUsage(logic::Out* o) const {
        o->inputTokens = total_.input + total_.cacheWrite;
        o->outputTokens = total_.output;
        o->cacheRead = total_.cacheRead;
        o->cacheWrite = total_.cacheWrite;
    }
    bool Allowed(const std::string& name) const {
        for (const ToolDef& t : spec_.tools)
            if (t.name == name) return true;
        return false;
    }

    std::string ToolResultJson(const std::string& id, const ToolAnswer& a) const {
        std::string text = a.text;
        if (text.size() > kMaxToolResult) text = logic::Clip(text, kMaxToolResult) + " [the rest was cut]";
        jsonmini::Obj o;
        o.Str("type", "tool_result").Str("tool_use_id", id);
        if (a.images.empty()) {
            o.Str("content", text.empty() ? std::string("(no output)") : text);
        } else {
            jsonmini::Arr c;
            if (!text.empty()) c.Raw(jsonmini::Obj().Str("type", "text").Str("text", text).End());
            for (const auto& [mime, data] : a.images)
                c.Raw(jsonmini::Obj()
                          .Str("type", "image")
                          .Raw("source", jsonmini::Obj().Str("type", "base64").Str("media_type", mime).Str("data", data).End())
                          .End());
            o.Raw("content", c.End());
        }
        if (a.isError) o.Bool("is_error", true);
        return o.End();
    }

    // The last user message gets a note asking for a shorter answer (the truncated answer itself is dropped, so the
    // history before it stays byte-identical).
    void AskShorter() {
        std::string& last = messages_.back();
        std::string_view content;
        if (!RawMember(last, "content", &content)) return;
        jsonmini::Arr c;
        if (!content.empty() && content.front() == '"') {
            json::Value v;
            json::Error e;
            json::Parse(content, &v, &e, kResponseCap);
            c.Raw(jsonmini::Obj().Str("type", "text").Str("text", v.string).End());
        } else {
            std::vector<std::string_view> items;
            RawItems(content, &items);
            for (std::string_view it : items) c.Raw(it);
        }
        c.Raw(jsonmini::Obj().Str("type", "text").Str("text", kShorterNote).End());
        last = jsonmini::Obj().Str("role", "user").Raw("content", c.End()).End();
    }

    Action OnMessage(const std::string& body) {
        json::Value v;
        json::Error e;
        if (!json::Parse(body, &v, &e, kResponseCap) || !v.IsObject())
            return Fail("network", "the API's answer could not be read");
        ++turns_;
        // Cost: this response's usage at the price of the model that served it.
        Usage u;
        if (const json::Value* us = v.Get("usage"); us && us->IsObject()) {
            u.input = logic::IntOf(us->Get("input_tokens"));
            u.output = logic::IntOf(us->Get("output_tokens"));
            u.cacheRead = logic::IntOf(us->Get("cache_read_input_tokens"));
            u.cacheWrite = logic::IntOf(us->Get("cache_creation_input_tokens"));
        }
        std::string served = logic::StrOf(v.Get("model"));
        if (served.empty()) served = spec_.model;
        cost_ += Cost(u, PriceFor(served));
        total_.input += u.input;
        total_.output += u.output;
        total_.cacheRead += u.cacheRead;
        total_.cacheWrite += u.cacheWrite;

        std::string_view rawContent;
        std::vector<std::string_view> rawBlocks;
        if (!RawMember(body, "content", &rawContent) || !RawItems(rawContent, &rawBlocks))
            return Fail("network", "the API's answer has no content");
        const json::Value* content = v.Get("content");
        const std::string stop = logic::StrOf(v.Get("stop_reason"));

        // Steps, in order; the tool calls.
        std::vector<Pending> calls;
        std::vector<ToolCall> run;
        std::string text;
        for (size_t i = 0; content && content->IsArray() && i < content->items.size(); ++i) {
            const json::Value& b = content->items[i];
            const std::string bt = logic::StrOf(b.Get("type"));
            logic::Out s;
            s.type = "step";
            if (bt == "tool_use") {
                Pending p;
                p.id = logic::StrOf(b.Get("id"));
                p.name = logic::StrOf(b.Get("name"));
                p.allowed = Allowed(p.name);
                s.kind = "tool";
                s.tool = p.name;
                const json::Value* in = b.Get("input");
                s.summary = in ? logic::SummarizeArgs(*in) : std::string("{}");
                if (p.allowed) {
                    ToolCall c;
                    c.id = p.id;
                    c.name = p.name;
                    std::string_view rawIn;
                    c.inputJson = i < rawBlocks.size() && RawMember(rawBlocks[i], "input", &rawIn) && !rawIn.empty() &&
                                          rawIn.front() == '{'
                                      ? std::string(rawIn)
                                      : std::string("{}");
                    run.push_back(std::move(c));
                }
                calls.push_back(std::move(p));
            } else if (bt == "text") {
                const std::string t = logic::StrOf(b.Get("text"));
                text += (text.empty() || t.empty() ? "" : "\n") + t;
                s.kind = "text";
                s.summary = logic::Clip(logic::OneLine(t), logic::kSummaryChars);
                if (s.summary.empty()) continue;
            } else if (bt == "thinking" || bt == "redacted_thinking") {
                s.kind = "thinking";
                s.summary = logic::Clip(logic::OneLine(logic::StrOf(b.Get("thinking"))), logic::kSummaryChars);
            } else {
                continue;  // fallback markers and anything new: kept in the history, not shown
            }
            outs_.push_back(std::move(s));
        }

        if (stop == "refusal") {
            const json::Value* sd = v.Get("stop_details");
            const std::string cat = sd && sd->IsObject() ? logic::StrOf(sd->Get("category")) : std::string();
            const std::string expl = sd && sd->IsObject() ? logic::StrOf(sd->Get("explanation")) : std::string();
            std::string msg = "Claude declined the request" + (cat.empty() ? std::string() : " (category " + cat + ")");
            if (!expl.empty()) msg += ": " + logic::Clip(logic::OneLine(expl), 300);
            return Fail("refusal", msg, cat);
        }
        if (stop == "max_tokens") {
            if (retriedMaxTokens_) return Fail("turns", "the answer was longer than the output limit twice");
            retriedMaxTokens_ = true;
            if (const char* why = Limit()) return Fail(why, LimitMessage(why));
            AskShorter();
            return Send();
        }
        if (stop == "tool_use" && !calls.empty()) {
            messages_.push_back(std::string("{\"role\":\"assistant\",\"content\":") + std::string(rawContent) + "}");
            if (const char* why = Limit()) return Fail(why, LimitMessage(why));
            pending_ = std::move(calls);
            if (run.empty()) return OnTools({});  // only refused names: answered here
            Action a;
            a.act = Act::Tools;
            a.calls = std::move(run);
            return a;
        }
        if (stop == "pause_turn") {
            messages_.push_back(std::string("{\"role\":\"assistant\",\"content\":") + std::string(rawContent) + "}");
            if (const char* why = Limit()) return Fail(why, LimitMessage(why));
            return Send();
        }
        if (stop.empty() || stop == "end_turn" || stop == "stop_sequence" || stop == "tool_use") {
            finished_ = true;
            logic::Out d;
            d.type = "done";
            d.text = logic::Clip(text, logic::kMaxResultText);
            d.costUSD = cost_;
            d.turns = turns_;
            FillUsage(&d);
            outs_.push_back(std::move(d));
            return {};
        }
        return Fail("model", "the API stopped for an unexpected reason: " + logic::Clip(stop, 60));
    }

    // Before another model turn: the budget, then the turn limit.
    const char* Limit() const {
        if (cost_ >= spec_.maxBudgetUSD) return "budget";
        if (turns_ >= spec_.maxTurns) return "turns";
        return nullptr;
    }
    std::string LimitMessage(const char* why) const {
        char b[160];
        if (std::string_view(why) == "budget")
            snprintf(b, sizeof(b), "stopped at $%.4f of the $%.2f budget ([AI] MaxBudgetUSD)", cost_, spec_.maxBudgetUSD);
        else
            snprintf(b, sizeof(b), "stopped after %d model turns ([AI] MaxTurns)", turns_);
        return b;
    }

    Spec spec_;
    std::string toolsJson_;
    std::vector<std::string> messages_;  // each one JSON object, as sent
    std::vector<Pending> pending_;       // the tool_use blocks of the last turn, in order
    std::vector<logic::Out> outs_;
    HttpReq last_;
    Usage total_;
    double cost_ = 0;
    int turns_ = 0;
    bool finished_ = false, retried429_ = false, retried5xx_ = false, retriedMaxTokens_ = false;
};

// ---------------------------------------------------------------- the driver
// The I/O a job needs. Every call blocks; Stopped() is polled between them.
class Io {
public:
    virtual ~Io() = default;
    virtual void Post(const HttpReq& req, HttpResp* out) = 0;
    virtual std::vector<ToolAnswer> RunTools(const std::vector<ToolCall>& calls) = 0;
    virtual bool Sleep(uint32_t ms) = 0;     // false when the job was stopped meanwhile
    virtual const char* Stopped() = 0;       // nullptr, "cancelled" or "timeout"
    virtual void Emit(logic::Out o) = 0;
};

// Runs a job to its one final event.
inline void Drive(Machine& m, Io& io) {
    auto flush = [&] {
        for (logic::Out& o : m.TakeOuts()) io.Emit(std::move(o));
    };
    Action a = m.Begin();
    flush();
    while (a.act != Act::End) {
        if (const char* why = io.Stopped()) {
            m.Stop(why);
            break;
        }
        switch (a.act) {
            case Act::Send: {
                HttpResp r;
                io.Post(a.req, &r);
                if (const char* why = io.Stopped()) {
                    m.Stop(why);
                    a = {};
                } else {
                    a = m.OnHttp(r);
                }
                break;
            }
            case Act::Tools: {
                const std::vector<ToolAnswer> answers = io.RunTools(a.calls);
                if (const char* why = io.Stopped()) {
                    m.Stop(why);
                    a = {};
                } else {
                    a = m.OnTools(answers);
                }
                break;
            }
            case Act::Wait:
                if (!io.Sleep(a.waitMs)) {
                    const char* why = io.Stopped();
                    m.Stop(why ? why : "cancelled");
                    a = {};
                } else {
                    a = m.OnWaited();
                }
                break;
            case Act::End: break;
        }
        flush();
    }
    flush();
}
}  // namespace melange::ai::api
