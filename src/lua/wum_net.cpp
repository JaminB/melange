// wum.net (Melange 0.18.0): public data for client mods through the netfeed source registry. Presentation only, in
// the client Sandbox VM. This file is the Lua surface; the work is done by src/netfeed/* through host.h. A mod declares
// its sources in spice.json network.sources and the player consents per mod (netfeed/consent.cpp) before anything is
// fetched.
//
// fetch() callbacks are scoped to the calling mod generation: a reload drops the requests still waiting and their
// callbacks never run. Answers arrive from netfeed's frame pump, which bounds the time spent turning decoded trees into
// Lua tables ([NetFeeds] ConvertMsPerFrame). JSON null is wum.json.null and an empty JSON array is tagged like
// wum.json.decode's. Errors are raised only for wrong argument types; every refusal is nil plus a reason.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "input/gesture.h"
#include "lua/sandbox_core.h"
#include "netfeed/decode.h"
#include "netfeed/host.h"

namespace melange::sandbox {
namespace {
namespace host = melange::netfeed::host;
namespace nf = melange::netfeed;
namespace dec = melange::netfeed::decode;

constexpr size_t kMaxSourceArg = 64;
constexpr uint32_t kGestureMs = 2000;  // pasteKey, clearKey, setContact, openLink: the click must be this recent
constexpr int kMaxQueryArgs = 32;  // more than the 16 a source may take: the host refuses with "query"

int Fail(lua_State* L, const std::string& why) {
    lua_pushnil(L);
    lua_pushstring(L, why.c_str());
    return 2;
}

ModRec* NeedMod(lua_State* L, const char* fn) {
    ModRec* m = Current();
    if (!m || !CurrentGen()) luaL_error(L, "wum.net.%s needs a mod context (not available in the console environment)", fn);
    return m;
}

// ---------------------------------------------------------------------------------------------------------------- results
// The decoded tree as Lua values. Depth is bounded by the decoders (JSON 64; RSS and CSV 3).
void PushNode(lua_State* L, const dec::Tree& t, uint32_t idx) {
    luaL_checkstack(L, 4, "wum.net: result too deep");
    const dec::Node& n = t.At(idx);
    switch (n.type) {
        case dec::NodeType::Null: lua_getfield(L, LUA_REGISTRYINDEX, "melange.json.null"); return;
        case dec::NodeType::False: lua_pushboolean(L, 0); return;
        case dec::NodeType::True: lua_pushboolean(L, 1); return;
        case dec::NodeType::Int: lua_pushinteger(L, static_cast<lua_Integer>(n.i)); return;
        case dec::NodeType::Num: lua_pushnumber(L, static_cast<lua_Number>(n.d)); return;
        case dec::NodeType::Str: {
            const std::string_view s = t.Str(n);
            lua_pushlstring(L, s.data(), s.size());
            return;
        }
        case dec::NodeType::Arr: {
            lua_createtable(L, static_cast<int>(n.n), 0);
            for (uint32_t k = 0; k < n.n; ++k) {
                PushNode(L, t, t.Item(n, k));
                lua_rawseti(L, -2, static_cast<lua_Integer>(k) + 1);
            }
            if (!n.n) {
                lua_getfield(L, LUA_REGISTRYINDEX, "melange.json.array");
                if (lua_istable(L, -1)) lua_setmetatable(L, -2);
                else lua_pop(L, 1);
            }
            return;
        }
        case dec::NodeType::Obj: {
            lua_createtable(L, 0, static_cast<int>(n.n));
            for (uint32_t k = 0; k < n.n; ++k) {
                const std::string_view key = t.Str(t.At(t.Key(n, k)));
                lua_pushlstring(L, key.data(), key.size());
                PushNode(L, t, t.Val(n, k));
                lua_rawset(L, -3);
            }
            return;
        }
    }
    lua_pushnil(L);
}

void SetStr(lua_State* L, const char* k, const std::string& v) {
    lua_pushlstring(L, v.data(), v.size());
    lua_setfield(L, -2, k);
}
void SetInt(lua_State* L, const char* k, int64_t v) {
    lua_pushinteger(L, static_cast<lua_Integer>(v));
    lua_setfield(L, -2, k);
}
void SetBool(lua_State* L, const char* k, bool v) {
    lua_pushboolean(L, v);
    lua_setfield(L, -2, k);
}

// The callback's argument: {ok = true, status, data | body, fetchedAt, age, cached, stale, bytes, source, linkIds} or
// {ok = false, error, status, retryAfter, message, source}.
void PushOutcome(lua_State* L, const nf::Outcome& o) {
    lua_createtable(L, 0, 11);
    SetBool(L, "ok", o.ok);
    if (!o.source.empty()) SetStr(L, "source", o.source);
    if (!o.ok) {
        SetStr(L, "error", o.error);
        if (o.status) SetInt(L, "status", o.status);
        if (o.retryAfter >= 0) SetInt(L, "retryAfter", o.retryAfter);
        SetStr(L, "message", o.message);
        return;
    }
    SetInt(L, "status", o.status);
    if (o.data) {
        PushNode(L, o.data->tree, o.data->tree.root);
        lua_setfield(L, -2, "data");
    } else if (o.body) {
        lua_pushlstring(L, o.body->data(), o.body->size());
        lua_setfield(L, -2, "body");
    }
    SetInt(L, "fetchedAt", o.fetchedAt);
    SetInt(L, "age", o.age);
    SetBool(L, "cached", o.cached);
    SetBool(L, "stale", o.stale);
    SetInt(L, "bytes", static_cast<int64_t>(o.bytes));
    if (o.stale && !o.message.empty()) SetStr(L, "message", o.message);
    lua_createtable(L, 0, static_cast<int>(o.linkIds.size()));
    for (const auto& [url, id] : o.linkIds) {
        lua_pushlstring(L, url.data(), url.size());
        lua_pushinteger(L, static_cast<lua_Integer>(id));
        lua_rawset(L, -3);
    }
    lua_setfield(L, -2, "linkIds");
}

class LuaSink final : public host::Sink {
public:
    void Deliver(const std::string& mod, uint32_t gen, uint32_t token, const nf::Outcome& o) override {
        sandbox::Callback* cb = FindCallback(token);
        if (CallbackLive(cb) && cb->kind == CbKind::Net && cb->gen->mod->id == mod && cb->gen->serial == gen)
            Invoke(cb, [&o](lua_State* L) {
                PushOutcome(L, o);
                return 1;
            });
        if (cb) KillCallback(token);
    }
};
LuaSink g_sink;

// ---------------------------------------------------------------------------------------------------------------- functions
// available() -> true | false, reason. Never raises; the console (no mod) is "undeclared".
int LAvailable(lua_State* L) {
    ModRec* m = Current();
    std::string reason;
    if (host::Available(m ? m->id : std::string(), &reason)) {
        lua_pushboolean(L, true);
        return 1;
    }
    lua_pushboolean(L, false);
    lua_pushstring(L, reason.empty() ? "unavailable" : reason.c_str());
    return 2;
}

// sources() -> {{id, name, host, state, needsKey, hasKey, needsContact, hasContact, attribution, tos, risk, allowed}, ...}.
// Never raises; the console and a mod without network get {}.
int LSources(lua_State* L) {
    ModRec* m = Current();
    const std::vector<host::SourceInfo> list = host::Sources(m ? m->id : std::string());
    lua_createtable(L, static_cast<int>(list.size()), 0);
    int i = 0;
    for (const host::SourceInfo& s : list) {
        lua_createtable(L, 0, 12);
        SetStr(L, "id", s.id);
        SetStr(L, "state", s.state);
        if (s.state != "unknown") {
            SetStr(L, "name", s.name);
            SetStr(L, "host", s.host);
            SetBool(L, "needsKey", s.needsKey);
            SetBool(L, "hasKey", s.hasKey);
            SetBool(L, "needsContact", s.needsContact);
            SetBool(L, "hasContact", s.hasContact);
            SetStr(L, "attribution", s.attribution);
            SetStr(L, "tos", s.tos);
            SetStr(L, "risk", s.risk);
            SetBool(L, "allowed", s.allowed);
        }
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

// req.query: {key = string | number | boolean}. A key that is not a string, or another value type, raises.
void ReadQuery(lua_State* L, int idx, std::vector<nf::QueryArg>* out) {
    lua_pushnil(L);
    while (lua_next(L, idx)) {
        if (lua_type(L, -2) != LUA_TSTRING) luaL_error(L, "wum.net.fetch: req.query keys must be strings");
        nf::QueryArg a;
        size_t n = 0;
        const char* k = lua_tolstring(L, -2, &n);
        a.key.assign(k, std::min<size_t>(n, 256));
        switch (lua_type(L, -1)) {
            case LUA_TSTRING: {
                const char* v = lua_tolstring(L, -1, &n);
                a.value.assign(v, std::min<size_t>(n, 4096));  // more than 600 bytes is refused anyway
                break;
            }
            case LUA_TNUMBER:
                if (lua_isinteger(L, -1)) a.value = std::to_string(static_cast<long long>(lua_tointeger(L, -1)));
                else if (!nf::FormatNumber(lua_tonumber(L, -1), &a.value)) a.value = "\x01";  // NaN, inf: refused by every pattern
                break;
            case LUA_TBOOLEAN: a.value = lua_toboolean(L, -1) ? "true" : "false"; break;
            default: luaL_error(L, "wum.net.fetch: req.query.%s must be a string, a number or a boolean", a.key.c_str());
        }
        lua_pop(L, 1);
        if (static_cast<int>(out->size()) <= kMaxQueryArgs) out->push_back(std::move(a));
    }
}

// fetch(source, req[, fn]) -> id | nil, reason.
// req = {path, query, decode = "json"|"csv"|"rss"|"text", ttl, maxBytes, priority = "high"|"normal"|"low"}.
int LFetch(lua_State* L) {
    ModRec* m = NeedMod(L, "fetch");
    if (lua_type(L, 1) != LUA_TSTRING) luaL_typeerror(L, 1, "string");
    luaL_checktype(L, 2, LUA_TTABLE);
    const int fn = lua_isnoneornil(L, 3) ? 0 : 3;
    if (fn) luaL_checktype(L, 3, LUA_TFUNCTION);
    host::FetchArgs a;
    size_t sn = 0;
    const char* src = lua_tolstring(L, 1, &sn);
    a.source.assign(src, std::min(sn, kMaxSourceArg));
    if (lua_getfield(L, 2, "path") != LUA_TSTRING) luaL_error(L, "wum.net.fetch: req.path must be a string");
    size_t pn = 0;
    const char* p = lua_tolstring(L, -1, &pn);
    a.path.assign(p, std::min<size_t>(pn, 4096));
    lua_pop(L, 1);
    const int qt = lua_getfield(L, 2, "query");
    if (qt == LUA_TTABLE) ReadQuery(L, lua_gettop(L), &a.query);
    else if (qt != LUA_TNIL) luaL_error(L, "wum.net.fetch: req.query must be a table");
    lua_pop(L, 1);
    const int dt = lua_getfield(L, 2, "decode");
    if (dt == LUA_TSTRING) a.decode = lua_tostring(L, -1);
    else if (dt != LUA_TNIL) luaL_error(L, "wum.net.fetch: req.decode must be a string");
    lua_pop(L, 1);
    const int tt = lua_getfield(L, 2, "ttl");
    if (tt == LUA_TNUMBER) a.ttl = lua_tonumber(L, -1);
    else if (tt != LUA_TNIL) luaL_error(L, "wum.net.fetch: req.ttl must be a number");
    lua_pop(L, 1);
    const int mt = lua_getfield(L, 2, "maxBytes");
    if (mt == LUA_TNUMBER) a.maxBytes = lua_tonumber(L, -1);
    else if (mt != LUA_TNIL) luaL_error(L, "wum.net.fetch: req.maxBytes must be a number");
    lua_pop(L, 1);
    const int rt = lua_getfield(L, 2, "priority");
    if (rt == LUA_TSTRING) {
        const std::string pr = lua_tostring(L, -1);
        if (pr == "high") a.prio = nf::Prio::High;
        else if (pr == "low") a.prio = nf::Prio::Low;
        else if (pr == "normal") a.prio = nf::Prio::Normal;
        else luaL_error(L, "wum.net.fetch: req.priority must be \"high\", \"normal\" or \"low\"");
    } else if (rt != LUA_TNIL) {
        luaL_error(L, "wum.net.fetch: req.priority must be a string");
    }
    lua_pop(L, 1);

    Callback* cb = nullptr;
    if (fn) {
        cb = NewCallback(L, fn, CbKind::Net, "fetch " + a.source);
        Activate(cb);
    }
    Gen* g = CurrentGen();
    std::string why, detail;
    const uint32_t id = host::Fetch(m->id, g->serial, a, cb ? cb->id : 0, &why, &detail);
    if (!id) {
        if (cb) KillCallback(cb->id);
        if (!detail.empty()) ModLog(m, 2, "wum.net.fetch " + a.source + ": " + why + " (" + detail + ")");
        return Fail(L, why);
    }
    if (!g->netCleanup) {  // one per generation: a mod that polls for hours adds nothing
        g->netCleanup = true;
        g->cleanups.push_back([mod = m->id, serial = g->serial] { host::CancelGen(mod, serial); });
    }
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

// cancel(id) -> true if it was this mod's waiting request (its callback then gets error "cancelled").
int LCancel(lua_State* L) {
    ModRec* m = NeedMod(L, "cancel");
    const lua_Integer id = luaL_checkinteger(L, 1);
    lua_pushboolean(L, id > 0 && id <= 0xffffffffLL && host::Cancel(m->id, static_cast<uint32_t>(id)));
    return 1;
}

// stats() -> {requests, hits, bytes, inFlight, queued, perSource = {[id] = {requests, hits, errors, lastError, nextAt}}}.
// Totals are this machine's (every mod); perSource lists the calling mod's declared sources.
int LStats(lua_State* L) {
    ModRec* m = Current();
    const host::StatsInfo s = host::GetStats(m ? m->id : std::string());
    lua_createtable(L, 0, 6);
    SetInt(L, "requests", static_cast<int64_t>(s.requests));
    SetInt(L, "hits", static_cast<int64_t>(s.hits));
    SetInt(L, "bytes", static_cast<int64_t>(s.bytes));
    SetInt(L, "inFlight", s.inFlight);
    SetInt(L, "queued", s.queued);
    lua_createtable(L, 0, static_cast<int>(s.perSource.size()));
    for (const auto& [id, ps] : s.perSource) {
        lua_createtable(L, 0, 5);
        SetInt(L, "requests", static_cast<int64_t>(ps.requests));
        SetInt(L, "hits", static_cast<int64_t>(ps.hits));
        SetInt(L, "errors", static_cast<int64_t>(ps.errors));
        if (!ps.lastError.empty()) SetStr(L, "lastError", ps.lastError);
        if (ps.nextAt) SetInt(L, "nextAt", ps.nextAt);
        lua_setfield(L, -2, id.c_str());
    }
    lua_setfield(L, -2, "perSource");
    return 1;
}

// ---------------------------------------------------------------------------------------------------------------- keys, contact, links
// The click rule is wum.media.install's: a consent-grade click on one of the mod's input regions in the last 2 s. Lua never
// sees a key, the clipboard text or the contact; core does the work (netfeed/keys.cpp).
bool Clicked(const ModRec* m) { return input::gesture::Recent(m->id.c_str(), kGestureMs, true); }

std::string SourceArg(lua_State* L, const char* fn) {
    if (lua_type(L, 1) != LUA_TSTRING) luaL_error(L, "wum.net.%s: the source id must be a string", fn);
    size_t n = 0;
    const char* s = lua_tolstring(L, 1, &n);
    return std::string(s, std::min(n, kMaxSourceArg));
}

// pasteKey(source) -> {hint = "...ab12"} | nil, "gesture" | "undeclared" | "clipboard" | "invalid" | "io" | <available's reason>.
// Needs a click, which it does not use up (one click may paste a key and then fetch with it).
int LPasteKey(lua_State* L) {
    ModRec* m = NeedMod(L, "pasteKey");
    const std::string source = SourceArg(L, "pasteKey");
    if (!Clicked(m)) return Fail(L, "gesture");
    std::string hint, why;
    if (!host::PasteKey(m->id, source, &hint, &why)) return Fail(L, why.empty() ? "io" : why);
    lua_createtable(L, 0, 1);
    SetStr(L, "hint", hint);
    return 1;
}

// clearKey(source) -> true | nil, reason. Needs a click (not used up).
int LClearKey(lua_State* L) {
    ModRec* m = NeedMod(L, "clearKey");
    const std::string source = SourceArg(L, "clearKey");
    if (!Clicked(m)) return Fail(L, "gesture");
    std::string why;
    if (!host::ClearKey(m->id, source, &why)) return Fail(L, why.empty() ? "io" : why);
    lua_pushboolean(L, true);
    return 1;
}

// setContact("sec") -> true | nil, reason. Opens core's secure-entry modal (the typed text never reaches Lua); the outcome
// arrives as the melange.net event {type = "contact", state = "set" | "cleared"}. Needs a click (not used up).
int LSetContact(lua_State* L) {
    ModRec* m = NeedMod(L, "setContact");
    const std::string kind = SourceArg(L, "setContact");
    if (!Clicked(m)) return Fail(L, "gesture");
    std::string why;
    if (!host::SetContact(m->id, kind, &why)) return Fail(L, why.empty() ? "unavailable" : why);
    lua_pushboolean(L, true);
    return 1;
}

// openLink(linkId) -> true | nil, "gesture" | "unknown" | "browser". Needs a click and uses it up: one click, one page.
// Only an https link that core handed out this session in a decoded answer opens.
int LOpenLink(lua_State* L) {
    ModRec* m = NeedMod(L, "openLink");
    if (!lua_isinteger(L, 1)) return Fail(L, "unknown");
    const lua_Integer id = lua_tointeger(L, 1);
    if (!Clicked(m)) return Fail(L, "gesture");
    if (id <= 0 || id > 0xffffffffLL) return Fail(L, "unknown");
    std::string why;
    if (!host::OpenLink(m->id, static_cast<uint32_t>(id), &why)) return Fail(L, why.empty() ? "browser" : why);
    input::gesture::Clear(m->id.c_str());
    lua_pushboolean(L, true);
    return 1;
}

void Shared(lua_State* L, int wum) {
    host::SetSink(&g_sink);  // no per-VM state here: requests live in netfeed, callbacks in the generations
    static const luaL_Reg kNet[] = {{"available", LAvailable}, {"sources", LSources}, {"fetch", LFetch},
                                    {"cancel", LCancel},       {"stats", LStats},     {"pasteKey", LPasteKey},
                                    {"clearKey", LClearKey},   {"setContact", LSetContact}, {"openLink", LOpenLink},
                                    {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kNet);
    lua_setfield(L, wum, "net");
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
