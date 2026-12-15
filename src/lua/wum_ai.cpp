// wum.ai (Melange 0.18): the in-game AI prompt for client mods listed in [AI] ToolMods (default: landsraad). Others get
// nil, "not-allowed" from every function. The work is done by src/ai (ai.h); this file checks argument types and sizes,
// and the click that ask() and registerClaude() need (input::gesture, consent-grade, within 2 s, used up on success). For
// ask() alone a tap on the paired phone counts too (phone_tap.h), inside the mod's phone method and for one attempt.
// Events go to the calling mod only (melange.ai). No key, token or Oasis URL ever reaches Lua.
#include <cmath>
#include <string>
#include <vector>

#include "ai/ai.h"
#include "ai/logic.h"
#include "input/gesture.h"
#include "lua/event_names.h"
#include "lua/phone_tap.h"
#include "lua/sandbox_core.h"

namespace melange::sandbox {
namespace {
namespace logic = melange::ai::logic;
constexpr uint32_t kGestureMs = 2000;

int Fail(lua_State* L, const char* why) {
    lua_pushnil(L);
    lua_pushstring(L, why);
    return 2;
}

ModRec* NeedMod(lua_State* L, const char* fn) {
    ModRec* m = Current();
    if (!m || !CurrentGen()) luaL_error(L, "wum.ai.%s needs a mod context (not available in the console environment)", fn);
    return m;
}

class LuaSink final : public ai::Sink {
public:
    void Event(const std::string& mod, const json::Value& payload) override { QueueEventFor(mod, ev::kAi, payload); }
};
LuaSink g_sink;

void SetStr(lua_State* L, const char* k, const std::string& v) {
    lua_pushlstring(L, v.data(), v.size());
    lua_setfield(L, -2, k);
}
void SetBool(lua_State* L, const char* k, bool v) {
    lua_pushboolean(L, v);
    lua_setfield(L, -2, k);
}

// wum.ai.status(): works in the console too (the global state), so a developer can check the setup.
int LStatus(lua_State* L) {
    ModRec* m = Current();
    if (m && CurrentGen() && !ai::ModAllowed(m->id)) return Fail(L, "not-allowed");
    const ai::Status s = ai::GetStatus();
    lua_createtable(L, 0, 9);
    SetStr(L, "backend", s.backend);
    if (!s.reason.empty()) SetStr(L, "reason", s.reason);
    SetStr(L, "model", s.model);
    lua_createtable(L, 0, 4);
    SetBool(L, "found", s.claudeFound);
    SetBool(L, "checking", s.checking);
    if (!s.claudeVersion.empty()) SetStr(L, "version", s.claudeVersion);
    if (!s.claudePath.empty()) SetStr(L, "path", s.claudePath);
    lua_setfield(L, -2, "claude");
    SetStr(L, "apiKey", s.apiKey);
    SetBool(L, "busy", s.busy);
    SetBool(L, "oasis", s.oasis);
    SetBool(L, "phone", s.phone);
    return 1;
}

// opts.k as a string: nil -> false; another type raises.
bool OptString(lua_State* L, int idx, const char* k, std::string* out) {
    const int t = lua_getfield(L, idx, k);
    bool got = false;
    if (t != LUA_TNIL) {
        if (t != LUA_TSTRING) luaL_error(L, "wum.ai.ask: opts.%s must be a string", k);
        size_t n = 0;
        const char* s = lua_tolstring(L, -1, &n);
        out->assign(s, n);
        got = true;
    }
    lua_pop(L, 1);
    return got;
}

int LAsk(lua_State* L) {
    ModRec* m = NeedMod(L, "ask");
    luaL_checktype(L, 1, LUA_TTABLE);
    if (!ai::ModAllowed(m->id)) return Fail(L, "not-allowed");
    ai::AskReq r;
    r.mod = m->id;
    if (!OptString(L, 1, "prompt", &r.prompt)) luaL_error(L, "wum.ai.ask: opts.prompt must be a string");
    OptString(L, 1, "system", &r.system);
    bool invalid = false;
    if (lua_getfield(L, 1, "tools") != LUA_TNIL) {
        if (!lua_istable(L, -1)) luaL_error(L, "wum.ai.ask: opts.tools must be a list of strings");
        const lua_Integer n = luaL_len(L, -1);
        if (n > static_cast<lua_Integer>(logic::kMaxToolSpecs)) invalid = true;
        for (lua_Integer i = 1; i <= n && !invalid; ++i) {
            if (lua_rawgeti(L, -1, i) != LUA_TSTRING) luaL_error(L, "wum.ai.ask: opts.tools[%d] must be a string", static_cast<int>(i));
            size_t len = 0;
            const char* s = lua_tolstring(L, -1, &len);
            std::string spec(s, len);
            if (!logic::ValidToolSpec(spec)) invalid = true;
            r.tools.push_back(std::move(spec));
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    if (const int t = lua_getfield(L, 1, "maxTurns"); t != LUA_TNIL) {
        if (t != LUA_TNUMBER) luaL_error(L, "wum.ai.ask: opts.maxTurns must be a number");
        const double d = lua_tonumber(L, -1);
        if (!std::isfinite(d) || std::floor(d) != d || d < 1 || d > 100) invalid = true;
        else r.maxTurns = static_cast<int>(d);
    }
    lua_pop(L, 1);
    if (r.prompt.empty() || logic::Trim(r.prompt).empty() || invalid) return Fail(L, "invalid");
    if (r.prompt.size() > logic::kMaxPrompt || r.system.size() > logic::kMaxSystem) return Fail(L, "too-long");
    const bool tap = phonetap::Take(m->id);   // gone with this attempt, whatever comes of it
    r.gesture = tap || input::gesture::Recent(m->id.c_str(), kGestureMs);
    std::string why;
    const uint32_t job = ai::Ask(r, &why);
    if (!job) return Fail(L, why.c_str());
    input::gesture::Clear(m->id.c_str());  // one click, one job
    lua_pushinteger(L, static_cast<lua_Integer>(job));
    return 1;
}

int LCancel(lua_State* L) {
    ModRec* m = NeedMod(L, "cancel");
    const lua_Integer job = luaL_checkinteger(L, 1);
    if (!ai::ModAllowed(m->id)) return Fail(L, "not-allowed");
    lua_pushboolean(L, job > 0 && job <= 0xffffffff && ai::Cancel(m->id, static_cast<uint32_t>(job)));
    return 1;
}

int LConnectInfo(lua_State* L) {
    ModRec* m = Current();
    if (m && CurrentGen() && !ai::ModAllowed(m->id)) return Fail(L, "not-allowed");
    const ai::ConnectInfo c = ai::GetConnectInfo();
    lua_createtable(L, 0, 6);
    SetStr(L, "command", c.command);
    if (!c.melangeExe.empty()) SetStr(L, "melangeExe", c.melangeExe);
    SetBool(L, "claudeFound", c.claudeFound);
    SetBool(L, "checking", c.checking);
    if (!c.claudeVersion.empty()) SetStr(L, "claudeVersion", c.claudeVersion);
    if (c.registered >= 0) SetBool(L, "registered", c.registered == 1);
    return 1;
}

int LRegisterClaude(lua_State* L) {
    ModRec* m = NeedMod(L, "registerClaude");
    if (!ai::ModAllowed(m->id)) return Fail(L, "not-allowed");
    std::string why;
    if (!ai::RegisterClaude(m->id, input::gesture::Recent(m->id.c_str(), kGestureMs), &why)) return Fail(L, why.c_str());
    input::gesture::Clear(m->id.c_str());
    lua_pushboolean(L, true);
    return 1;
}

// wum.ai.requestKey(): Melange's own modal for the API key. The text never reaches Lua; the answer is the melange.ai
// event {type = "key", state = "set" | "cleared" | "cancelled"}. Needs the click like ask().
int LRequestKey(lua_State* L) {
    ModRec* m = NeedMod(L, "requestKey");
    if (!ai::ModAllowed(m->id)) return Fail(L, "not-allowed");
    std::string why;
    if (!ai::RequestKey(m->id, input::gesture::Recent(m->id.c_str(), kGestureMs), &why)) return Fail(L, why.c_str());
    input::gesture::Clear(m->id.c_str());
    lua_pushboolean(L, true);
    return 1;
}

void Shared(lua_State* L, int wum) {
    ai::SetSink(&g_sink);
    static const luaL_Reg kAi[] = {{"status", LStatus},           {"ask", LAsk},
                                   {"cancel", LCancel},           {"connectInfo", LConnectInfo},
                                   {"registerClaude", LRegisterClaude}, {"requestKey", LRequestKey}, {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kAi);
    lua_setfield(L, wum, "ai");
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
