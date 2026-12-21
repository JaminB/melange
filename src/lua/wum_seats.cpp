// wum.seats (Melange 0.21; docs/lua-api.md): the seats of a match whose rules let the computer take them over. The work is
// done by src/teams/takeover.
#include "lua/sandbox_core.h"
#include "teams/takeover/takeover.h"

namespace melange::sandbox {
namespace {
namespace to = melange::teams::takeover;

int Refused(lua_State* L, const char* why) {
    lua_pushnil(L);
    lua_pushstring(L, why);
    return 2;
}
void Flag(lua_State* L, const char* k, bool v) {
    lua_pushboolean(L, v);
    lua_setfield(L, -2, k);
}
void Int(lua_State* L, const char* k, lua_Integer v) {
    lua_pushinteger(L, v);
    lua_setfield(L, -2, k);
}

int List(lua_State* L) {
    static to::Info in;   // main thread; static, for a Lua error jumps over destructors
    if (!to::Get(&in)) return Refused(L, "off");
    lua_createtable(L, 0, 5);
    Flag(L, "host", in.host);
    Flag(L, "holding", in.holding);
    Int(L, "level", in.level);
    Int(L, "afkTurns", in.afkTurns);
    lua_createtable(L, static_cast<int>(in.seats.size()), 0);
    int n = 0;
    for (const to::Seat& s : in.seats) {
        lua_createtable(L, 0, 13);
        Int(L, "team", s.team);
        Int(L, "level", s.level);
        Int(L, "idleTurns", s.idleTurns);
        lua_pushstring(L, s.owner.c_str());
        lua_setfield(L, -2, "owner");
        lua_pushstring(L, s.player.c_str());
        lua_setfield(L, -2, "player");
        Flag(L, "computer", s.computer);
        Flag(L, "roster", s.roster);
        Flag(L, "taken", s.taken);
        Flag(L, "here", s.here);
        Flag(L, "gone", s.gone);
        Flag(L, "taking", s.taking);
        Flag(L, "returning", s.returning);
        Flag(L, "reclaimable", s.reclaimable);
        lua_rawseti(L, -2, ++n);
    }
    lua_setfield(L, -2, "seats");
    return 1;
}
int Take(lua_State* L) {
    const char* why = "";
    if (!to::Take(static_cast<int>(luaL_checkinteger(L, 1)), &why)) return Refused(L, why);
    lua_pushboolean(L, 1);
    return 1;
}
int Reclaim(lua_State* L) {
    const char* why = "";
    const int r = to::Reclaim(static_cast<int>(luaL_checkinteger(L, 1)), &why);
    if (!r) return Refused(L, why);
    lua_pushboolean(L, 1);
    lua_pushstring(L, r == 1 ? "sent" : "queued");
    return 2;
}

void Shared(lua_State* L, int wum) {
    static const luaL_Reg kSeats[] = {{"list", List}, {"take", Take}, {"reclaim", Reclaim}, {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kSeats);
    lua_setfield(L, wum, "seats");
}
const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
