// wum.pilot (Melange 0.21): a client mod plays the AI teams this machine owns, through a player's own inputs. The work is
// done by src/pilot. And wum.testing(): [Testing] Enabled.
#include <cmath>
#include <string>
#include <vector>

#include "core/config.h"
#include "lua/sandbox_core.h"
#include "pilot/pilot.h"

namespace melange::sandbox {
namespace {
namespace pl = melange::pilot;

int Refused(lua_State* L, const char* why) {
    lua_pushnil(L);
    lua_pushstring(L, why);
    return 2;
}
int Id(lua_State* L, int id, const char* why) {
    if (!id) return Refused(L, why);
    lua_pushinteger(L, id);
    return 1;
}

int Available(lua_State* L) {
    const pl::Why w = pl::Available();
    lua_pushboolean(L, w == pl::Why::Ok);
    if (w == pl::Why::Ok) return 1;
    lua_pushstring(L, pl::WhyName(w));
    return 2;
}

int Ready(lua_State* L) {
    const char* why = "";
    if (!pl::Ready(&why)) return Refused(L, why);
    lua_pushboolean(L, 1);
    return 1;
}

int Select(lua_State* L) {
    int weapon = -1;
    if (lua_type(L, 1) == LUA_TNUMBER) {
        weapon = static_cast<int>(luaL_checkinteger(L, 1));
    } else {
        weapon = pl::WeaponOf(luaL_checkstring(L, 1));
        if (weapon < 0) return Refused(L, "unknown-weapon");
    }
    const char* why = "";
    const int id = pl::Select(weapon, &why);
    return Id(L, id, why);
}

// The finite number in field `k` of the table at 1; false when absent.
bool Field(lua_State* L, const char* fn, const char* k, float* out) {
    lua_getfield(L, 1, k);
    const bool has = !lua_isnil(L, -1);
    if (has) {
        const bool num = lua_type(L, -1) == LUA_TNUMBER;
        *out = num ? static_cast<float>(lua_tonumber(L, -1)) : 0.f;
        if (!num || !std::isfinite(*out)) return luaL_error(L, "wum.pilot.%s: %s must be a number", fn, k);
    }
    lua_pop(L, 1);
    return has;
}
int Attitude(lua_State* L, const char* fn) {
    luaL_checktype(L, 1, LUA_TTABLE);
    pl::AimGoal g;
    g.hasPitch = Field(L, fn, "pitch", &g.pitch);
    g.hasYaw = Field(L, fn, "yaw", &g.yaw);
    Field(L, fn, "tol", &g.tol);
    if (!g.hasPitch && !g.hasYaw) return luaL_error(L, "wum.pilot.%s: a pitch or a yaw is needed (radians)", fn);
    if (g.hasPitch && std::fabs(g.pitch) > 1.571f) return luaL_error(L, "wum.pilot.%s: pitch is -1.57 to 1.57", fn);
    if (!(g.tol >= 0.001f && g.tol <= 0.5f)) return luaL_error(L, "wum.pilot.%s: tol is 0.001 to 0.5", fn);
    const char* why = "";
    const int id = pl::AimAt(g, fn, &why);
    return Id(L, id, why);
}
int Aim(lua_State* L) { return Attitude(L, "aim"); }
int Face(lua_State* L) { return Attitude(L, "face"); }

int Hold(lua_State* L) {
    // Checked in full before any C++ object exists: luaL_error jumps over destructors.
    const auto input = [L](int idx) {
        const char* s = lua_type(L, idx) == LUA_TSTRING ? lua_tostring(L, idx) : nullptr;
        const int in = s ? pl::InputOf(s) : -1;
        if (in < 0) luaL_error(L, "wum.pilot.hold: %s is not an input it holds", s ? s : luaL_typename(L, idx));
        return in;
    };
    const lua_Integer ticks = luaL_checkinteger(L, 2);
    if (ticks < 1 || ticks > pl::kMaxHoldTicks) return luaL_error(L, "wum.pilot.hold: ticks is 1 to %d", pl::kMaxHoldTicks);
    bool want[pl::kInputCount] = {};
    if (lua_istable(L, 1)) {
        const lua_Integer n = luaL_len(L, 1);
        if (n < 1 || n > pl::kInputCount) return luaL_error(L, "wum.pilot.hold: a list of 1 to %d inputs", pl::kInputCount);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, 1, i);
            want[input(-1)] = true;
            lua_pop(L, 1);
        }
    } else {
        want[input(1)] = true;
    }
    const char* why = "";
    int id = 0, granted = 0;
    {
        std::vector<int> ins;
        for (int i = 0; i < pl::kInputCount; ++i)
            if (want[i]) ins.push_back(i);
        id = pl::HoldInputs(ins, static_cast<int>(ticks), &granted, &why);
    }
    if (!id) return Refused(L, why);
    lua_pushinteger(L, id);
    lua_pushinteger(L, granted);
    return 2;
}

int Fire(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "full");
    const bool full = lua_toboolean(L, -1) != 0;
    lua_getfield(L, 1, "holdTicks");
    int isnum = 0;
    const lua_Integer t = lua_tointegerx(L, -1, &isnum);
    if (!full && (!isnum || t < 1 || t > 1000)) return luaL_error(L, "wum.pilot.fire: {holdTicks = 1 to 1000} or {full = true}");
    const char* why = "";
    const int id = pl::Fire(full ? 0 : static_cast<int>(t), &why);
    return Id(L, id, why);
}

int Skip(lua_State* L) {
    const char* why = "";
    const int id = pl::Skip(&why);
    return Id(L, id, why);
}

int Cancel(lua_State* L) {
    lua_pushboolean(L, pl::Cancel());
    return 1;
}

int Signal(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    size_t n = 0;
    const char* text = luaL_optlstring(L, 2, "", &n);
    if (n > 4000 || std::char_traits<char>::length(text) != n) return luaL_error(L, "wum.pilot.signal: a text of at most 4000 characters");
    const char* why = "";
    const pl::Sent s = pl::Signal(name, text, &why);
    if (s == pl::Sent::Refused) return Refused(L, why);
    lua_pushboolean(L, 1);
    lua_pushstring(L, s == pl::Sent::Now ? "sent" : "queued");
    return 2;
}

int Status(lua_State* L) {
    const pl::Status s = pl::Now();
    lua_createtable(L, 0, 4);
    lua_pushboolean(L, s.busy);
    lua_setfield(L, -2, "busy");
    lua_pushboolean(L, s.firing);
    lua_setfield(L, -2, "firing");
    lua_pushinteger(L, s.queued);
    lua_setfield(L, -2, "queued");
    lua_createtable(L, static_cast<int>(s.held.size()), 0);
    for (size_t i = 0; i < s.held.size(); ++i) {
        lua_pushstring(L, s.held[i].c_str());
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    lua_setfield(L, -2, "held");
    return 1;
}

int Testing(lua_State* L) {
    lua_pushboolean(L, config::GetBool("Testing", "Enabled", false));
    return 1;
}

void Shared(lua_State* L, int wum) {
    static const luaL_Reg kPilot[] = {{"available", Available}, {"ready", Ready}, {"select", Select}, {"aim", Aim},
                                      {"face", Face},           {"hold", Hold},   {"fire", Fire},     {"skip", Skip},
                                      {"cancel", Cancel},       {"signal", Signal}, {"status", Status}, {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kPilot);
    lua_setfield(L, wum, "pilot");
    lua_pushcfunction(L, Testing);
    lua_setfield(L, wum, "testing");
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
