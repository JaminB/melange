// wum.rules.start, startStatus and maps (Melange 0.21): a local match with the host's draft, started by a mod (the
// Landsraad panel's "Start match"). The start itself is local/control.h, the one the phone uses too.
#include <string>

#include "local/control.h"
#include "lua/sandbox_core.h"

namespace melange::sandbox {
namespace {
void Set(lua_State* L, const char* k, const std::string& v) {
    lua_pushlstring(L, v.data(), v.size());
    lua_setfield(L, -2, k);
}

int Refused(lua_State* L, const std::string& code, const std::string& why) {
    lua_pushboolean(L, 0);
    lua_pushlstring(L, code.data(), code.size());
    lua_pushlstring(L, why.data(), why.size());
    return 3;
}

// start({humans = 1..4, map = id?}) -> true | false, code, why. Accepted is not started yet: watch startStatus().
int Start(lua_State* L) {
    ModRec* m = Current();
    if (!m || !m->rulesEdit) return luaL_error(L, "wum.rules.start needs permissions.rules \"edit\" in spice.json");
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "humans");
    if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) < 1 || lua_tointeger(L, -1) > rules::local::kMaxHumans)
        return luaL_error(L, "wum.rules.start: humans must be 1 to %d", rules::local::kMaxHumans);
    const int humans = static_cast<int>(lua_tointeger(L, -1));
    lua_getfield(L, 1, "map");
    if (!lua_isnil(L, -1) && lua_type(L, -1) != LUA_TSTRING) return luaL_error(L, "wum.rules.start: map must be a map's id");
    const std::string map = lua_isnil(L, -1) ? "" : lua_tostring(L, -1);
    lua_pop(L, 2);
    std::string why;
    const std::string code = local::StartDraft(humans, map, &why);
    if (!code.empty()) return Refused(L, code, why);
    lua_pushboolean(L, 1);
    return 1;
}

// startStatus() -> {can = "" | code, pending, error, detail, seq}: whether a start could go ahead now, and the last one.
int StartStatus(lua_State* L) {
    const local::Status s = local::Read();
    lua_createtable(L, 0, 5);
    Set(L, "can", local::CanStart());
    lua_pushboolean(L, s.op.pending);
    lua_setfield(L, -2, "pending");
    Set(L, "error", s.op.error);
    Set(L, "detail", s.op.detail);
    lua_pushinteger(L, static_cast<lua_Integer>(s.op.seq));
    lua_setfield(L, -2, "seq");
    return 1;
}

// maps() -> {{id, title, mod}, ...} by title: what start's `map` may name.
int MapList(lua_State* L) {
    const std::vector<local::Map> maps = local::Maps();
    lua_createtable(L, static_cast<int>(maps.size()), 0);
    for (size_t i = 0; i < maps.size(); ++i) {
        lua_createtable(L, 0, 3);
        Set(L, "id", maps[i].id);
        Set(L, "title", maps[i].title);
        lua_pushboolean(L, maps[i].mod);
        lua_setfield(L, -2, "mod");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

void Shared(lua_State* L, int wum) {
    // Get or create: the other wum.rules functions come from other registrars, in either order.
    static const luaL_Reg kRules[] = {{"start", Start}, {"startStatus", StartStatus}, {"maps", MapList}, {nullptr, nullptr}};
    if (lua_getfield(L, wum, "rules") != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, wum, "rules");
    }
    RegisterFunctions(L, -1, kRules);
    lua_pop(L, 1);
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
