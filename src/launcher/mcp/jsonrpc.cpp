#include "launcher/mcp/jsonrpc.h"

#include <algorithm>
#include <cctype>

#include "oasis/standalone/json_write.h"
#include "tools/json_mini.h"

namespace melange::launcher::mcp {
namespace {
namespace jm = melange::jsonmini;

constexpr int kParse = -32700, kInvalid = -32600, kNoMethod = -32601, kBadParams = -32602;
constexpr const char kStatusTool[] = "melange_status";

std::string Str(const json::Value& o, const char* key) {
    const json::Value* v = o.Get(key);
    return v && v->IsString() ? v->string : std::string();
}

std::string IdRaw(const json::Value* id) {
    if (!id) return {};
    if (id->IsString()) return "\"" + jm::Escape(id->string) + "\"";
    if (id->IsNumber()) return oasis::standalone::WriteJson(*id);
    if (id->IsNull()) return "null";
    return {};
}

std::string Chomp(std::string s) {
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    return s;
}

std::string TextResult(const std::string& text, bool isError) {
    return jm::Obj().Raw("content", jm::Arr().Raw(jm::Obj().Str("type", "text").Str("text", text).End()).End()).Bool("isError", isError).End();
}

std::string StatusTool() {
    return jm::Obj()
        .Str("name", kStatusTool)
        .Str("title", "Melange status")
        .Str("description", "Says whether Worms Mayhem with Melange is running and reachable, and what to do when it is not. "
                            "The game's own tools appear here as soon as the game is running.")
        .Raw("inputSchema", "{\"type\":\"object\",\"additionalProperties\":false}")
        .Raw("annotations", jm::Obj().Bool("readOnlyHint", true).Bool("destructiveHint", false).Bool("idempotentHint", true).Bool("openWorldHint", false).End())
        .End();
}
}  // namespace

const char* const kProtocolVersions[3] = {"2025-06-18", "2025-03-26", "2024-11-05"};

std::string NegotiateVersion(const std::string& wanted) {
    for (const char* v : kProtocolVersions)
        if (wanted == v) return wanted;
    return kProtocolVersions[0];
}

std::string MapOasisError(int code, const std::string& msg) {
    switch (code) {
        case -32001: return "Not available here: " + Chomp(msg) + ". Tools need the running game, and some need a match.";
        case -32003: return "Refused: Oasis is read-only ([Oasis] ReadOnly=1 in Melange.ini), so tools that change things are off.";
        case -32000: return msg.empty() ? "Refused by the game." : msg;
        case -32002: return "The game is busy (too many calls queued). Try again in a moment.";
        case -32004: return "The tool failed inside the game: " + msg;
        case -32601: return "This game's Melange is too old for this tool server (" + msg + "). Update Melange.";
        case -32602: return "Bad arguments: " + msg;
        default: return "Oasis error " + std::to_string(code) + ": " + msg;
    }
}

bool ValidToolName(const std::string& n) {
    if (n.empty() || n.size() > 80) return false;
    return std::all_of(n.begin(), n.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}

std::string ListedTool(const json::Value& t) {
    if (!t.IsObject()) return {};
    const std::string name = Str(t, "name");
    if (!ValidToolName(name)) return {};
    const json::Value* av = t.Get("available");
    const bool available = av && av->IsBool() ? av->boolean : false;
    const std::string why = Str(t, "why");
    // Unavailable by phase stays listed so the model can tell the player "join a lobby first"; a mod the player did not
    // allow, a disabled test tool or an unbound handler never shows up.
    if (!available && why.rfind("not ", 0) != 0) return {};
    std::string desc = Str(t, "description");
    if (!available) desc = "[Not available right now: " + why + "] " + desc;
    const std::string title = Str(t, "title");
    jm::Obj o;
    o.Str("name", name).Str("title", title.empty() ? name : title).Str("description", desc);
    const json::Value* schema = t.Get("inputSchema");
    o.Raw("inputSchema", schema && schema->IsObject() ? oasis::standalone::WriteJson(*schema) : "{\"type\":\"object\"}");
    const json::Value* a = t.Get("annotations");
    auto hint = [&](const char* k) {
        const json::Value* h = a ? a->Get(k) : nullptr;
        return h && h->IsBool() && h->boolean;
    };
    o.Raw("annotations", jm::Obj()
                             .Bool("readOnlyHint", hint("readOnlyHint"))
                             .Bool("destructiveHint", hint("destructiveHint"))
                             .Bool("idempotentHint", hint("idempotentHint"))
                             .Bool("openWorldHint", false)
                             .End());
    return o.End();
}

std::string NoGameText(const std::string& why) {
    return "The game is not running, or Melange cannot reach it" + (why.empty() ? std::string() : ": " + Chomp(why)) +
           ". Start Worms Mayhem with Melange installed and open a lobby; the game's tools appear here by themselves, "
           "and no restart of this server is needed.";
}

std::string Preamble() {
    return "Melange tools for Worms Mayhem. They run inside the game on this machine: what a tool changes it changes "
           "in the player's running game. Tools of a plugin appear when the game runs and the player allowed that "
           "plugin ([AI] ToolMods). A tool marked not available names the reason (for example not in a lobby): tell "
           "the player what to do instead of retrying.";
}

Server::Server(Backend& backend, Sink sink, Spawn spawn, std::string version)
    : be_(backend), sink_(std::move(sink)), spawn_(std::move(spawn)), version_(std::move(version)) {}

size_t Server::InFlight() {
    std::lock_guard lk(mx_);
    return inflight_.size();
}

void Server::Reply(const std::string& idRaw, const std::string& resultJson) {
    sink_(jm::Obj().Str("jsonrpc", "2.0").Raw("id", idRaw).Raw("result", resultJson).End());
}

void Server::Fail(const std::string& idRaw, int code, const std::string& msg) {
    sink_(jm::Obj().Str("jsonrpc", "2.0").Raw("id", idRaw.empty() ? "null" : idRaw).Raw("error", jm::Obj().Int("code", code).Str("message", msg).End()).End());
}

void Server::NotifyListChanged() {
    sink_(jm::Obj().Str("jsonrpc", "2.0").Str("method", "notifications/tools/list_changed").End());
}

bool Server::Cancelled(const std::string& idRaw) {
    std::lock_guard lk(mx_);
    return cancelled_.count(idRaw) != 0;
}

void Server::Handle(const std::string& line) {
    json::Value msg;
    json::Error err;
    if (!json::Parse(line, &msg, &err)) return Fail({}, kParse, "parse error: " + err.text);
    if (!msg.IsObject()) return Fail({}, kInvalid, "a JSON-RPC message is an object (batches are not supported)");
    const std::string method = Str(msg, "method");
    const json::Value* idv = msg.Get("id");
    const std::string id = IdRaw(idv);
    const bool isCall = idv != nullptr;
    if (method.empty()) {
        // A response to something we never asked (we send no requests): ignore.
        if (msg.Get("result") || msg.Get("error")) return;
        return Fail(id, kInvalid, "no method");
    }
    static const json::Value kEmpty = [] {
        json::Value v;
        v.type = json::Type::Object;
        return v;
    }();
    const json::Value* params = msg.Get("params");
    if (!params || !params->IsObject()) params = &kEmpty;

    if (method == "initialize") {
        initialized_ = true;
        std::string text = Preamble();
        const ListReply l = be_.List(true);
        if (l.connected) {
            const std::string ins = Str(l.tools, "instructions");
            if (!ins.empty()) text += "\n\n" + ins;
        }
        if (isCall)
            Reply(id, jm::Obj()
                          .Str("protocolVersion", NegotiateVersion(Str(*params, "protocolVersion")))
                          .Raw("capabilities", "{\"tools\":{\"listChanged\":true}}")
                          .Raw("serverInfo", jm::Obj().Str("name", "melange").Str("version", version_).End())
                          .Str("instructions", text)
                          .End());
    } else if (method == "notifications/initialized") {
        return;
    } else if (method == "notifications/cancelled") {
        const std::string r = IdRaw(params->Get("requestId"));
        std::lock_guard lk(mx_);
        if (!r.empty() && inflight_.count(r)) cancelled_.insert(r);
    } else if (method == "ping") {
        if (isCall) Reply(id, "{}");
    } else if (method == "tools/list") {
        if (isCall) DoList(id);
    } else if (method == "tools/call") {
        if (isCall) DoCall(id, *params);
    } else if (isCall) {
        Fail(id, kNoMethod, "method not found: " + method + " (this server only offers tools)");
    }
}

void Server::DoList(const std::string& id) {
    const ListReply l = be_.List(false);
    jm::Arr arr;
    if (!l.connected || !l.available) {
        arr.Raw(StatusTool());
    } else if (const json::Value* tools = l.tools.Get("tools"); tools && tools->IsArray()) {
        for (const json::Value& t : tools->items)
            if (const std::string s = ListedTool(t); !s.empty()) arr.Raw(s);
    }
    Reply(id, jm::Obj().Raw("tools", arr.End()).End());
}

void Server::DoCall(const std::string& id, const json::Value& params) {
    const std::string name = Str(params, "name");
    if (!ValidToolName(name)) return Fail(id, kBadParams, "tools/call needs a tool name (letters, digits and _)");
    std::string args = "{}";
    if (const json::Value* a = params.Get("arguments"); a && !a->IsNull()) {
        if (!a->IsObject()) return Fail(id, kBadParams, "arguments must be an object");
        args = oasis::standalone::WriteJson(*a);
    }
    {
        std::lock_guard lk(mx_);
        if (inflight_.size() >= 16) return Reply(id, TextResult("Too many tool calls at once; wait for one to finish.", true));
        inflight_.insert(id);
    }
    spawn_([this, id, name, args] {
        if (name == kStatusTool) {
            // Local unless the game has a core tool of that name.
            const ListReply l = be_.List(false);
            bool gameHas = false;
            int n = 0;
            if (l.connected && l.available)
                if (const json::Value* ts = l.tools.Get("tools"); ts && ts->IsArray())
                    for (const json::Value& t : ts->items) {
                        ++n;
                        if (Str(t, "name") == kStatusTool) gameHas = true;
                    }
            if (!gameHas) {
                {
                    std::lock_guard lk(mx_);
                    if (cancelled_.erase(id)) {
                        inflight_.erase(id);
                        return;
                    }
                    inflight_.erase(id);
                }
                if (!l.connected) return Reply(id, TextResult(NoGameText(l.error), false));
                if (!l.available) return Reply(id, TextResult(NoGameText(l.why), false));
                return Reply(id, TextResult("Connected to the game (phase " + Str(l.tools, "phase") + ", " + std::to_string(n) + " tools known).", false));
            }
        }
        const CallReply r = be_.Call(name, args, [this, id] { return Cancelled(id); });
        bool dropped;
        {
            std::lock_guard lk(mx_);
            dropped = cancelled_.erase(id) != 0 || r.cancelled;
            inflight_.erase(id);
        }
        if (dropped) return;  // the client no longer wants an answer
        if (!r.transport) return Reply(id, TextResult(NoGameText(r.msg), true));
        if (!r.rpcOk) return Reply(id, TextResult(MapOasisError(r.code, r.msg), true));
        json::Value v;
        json::Error e;
        if (json::Parse(r.resultRaw, &v, &e, 8u << 20) && v.IsObject() && v.Get("content") && v.Get("content")->IsArray()) return Reply(id, r.resultRaw);
        Reply(id, TextResult("The game answered with something that is not a tool result.", true));
    });
}
}  // namespace melange::launcher::mcp
