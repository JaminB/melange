// wum.pilot (Melange 0.21): a client mod plays the AI teams this machine owns, through a player's own inputs. The work is
// done by src/pilot. And wum.testing(): [Testing] Enabled.
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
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

int Whole(lua_State* L, const char* fn, int lo, int hi) {
    const lua_Integer n = luaL_checkinteger(L, 1);
    if (n < lo || n > hi) return luaL_error(L, "wum.pilot.%s: %d to %d", fn, lo, hi);
    return static_cast<int>(n);
}
int Fuse(lua_State* L) {
    const int n = Whole(L, "fuse", 1, 5);
    const char* why = "";
    const int id = pl::SetFuse(n, &why);
    return Id(L, id, why);
}
int Herd(lua_State* L) {
    const int n = Whole(L, "herd", 1, 5);
    const char* why = "";
    const int id = pl::SetHerd(n, &why);
    return Id(L, id, why);
}
// The game has no bounce setting (docs/re/hands-fuse.md 3.3): every throw is a low one.
int Bounce(lua_State* L) {
    const std::string_view s = luaL_checkstring(L, 1);
    if (s != "hi" && s != "lo") return luaL_error(L, "wum.pilot.bounce: 'hi' or 'lo'");
    const pl::Why w = pl::Available();
    if (w != pl::Why::Ok) return Refused(L, pl::WhyName(w));
    if (s == "hi") return Refused(L, "no-bounce");
    lua_pushboolean(L, 1);
    return 1;
}
int SelectWorm(lua_State* L) {
    const int slot = Whole(L, "selectWorm", 0, 31);
    const char* why = "";
    const int id = pl::SelectWorm(slot, &why);
    return Id(L, id, why);
}
int Detonate(lua_State* L) {
    const char* why = "";
    const int id = pl::Detonate(&why);
    return Id(L, id, why);
}

int Sequence(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const lua_Integer n = luaL_len(L, 1);
    if (n < 1 || n > pl::kMaxSteps) return luaL_error(L, "wum.pilot.sequence: a list of 1 to %d steps", pl::kMaxSteps);
    // Read into plain memory first: luaL_error jumps over destructors.
    pl::SeqStep buf[pl::kMaxSteps];
    for (lua_Integer i = 1; i <= n; ++i) {
        const int at = static_cast<int>(i);
        lua_rawgeti(L, 1, i);
        if (!lua_istable(L, -1)) return luaL_error(L, "wum.pilot.sequence: step %d is not a table", at);
        lua_rawgeti(L, -1, 1);
        const char* s = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
        const int in = std::strcmp(s, "Fire") == 0 || std::strcmp(s, "Input.Fire") == 0 ? pl::kFire : pl::InputOf(s);
        if (in < 0) return luaL_error(L, "wum.pilot.sequence: step %d: %s is not an input", at, s);
        lua_pop(L, 1);
        int ok[2] = {};
        lua_getfield(L, -1, "at");
        const lua_Integer t = lua_tointegerx(L, -1, &ok[0]);
        lua_getfield(L, -2, "ticks");
        const lua_Integer len = lua_tointegerx(L, -1, &ok[1]);
        if (!ok[0] || !ok[1] || t < 0 || t > pl::kMaxHoldTicks || len < 1 || len > pl::kMaxHoldTicks)
            return luaL_error(L, "wum.pilot.sequence: step %d: at is 0 to %d and ticks 1 to %d", at, pl::kMaxHoldTicks, pl::kMaxHoldTicks);
        lua_pop(L, 3);
        buf[i - 1] = {in, static_cast<int>(t), static_cast<int>(len)};
    }
    const char *why = "", *bad = "";
    int id = 0;
    {
        std::vector<pl::SeqStep> steps(buf, buf + n);
        bad = pl::CheckSteps(steps);
        if (!*bad) id = pl::Sequence(steps, &why);
    }
    if (*bad) return luaL_error(L, "wum.pilot.sequence: %s", bad);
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

// A point from the table at `idx`: x, y, z numbers. False when a field is missing (luaL_error for a wrong type).
bool Point(lua_State* L, int idx, const char* fn, pl::V3* out) {
    float v[3] = {};
    const char* k[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; ++i) {
        lua_getfield(L, idx, k[i]);
        const bool num = lua_type(L, -1) == LUA_TNUMBER;
        v[i] = num ? static_cast<float>(lua_tonumber(L, -1)) : 0.f;
        const bool nil = lua_isnil(L, -1);
        lua_pop(L, 1);
        if (nil) return false;
        if (!num || !std::isfinite(v[i])) return luaL_error(L, "wum.pilot.%s: %s must be a number", fn, k[i]);
    }
    *out = pl::V3{v[0], v[1], v[2]};
    return true;
}
float OptNum(lua_State* L, const char* fn, const char* k, float def) {
    lua_getfield(L, 1, k);
    float v = def;
    if (!lua_isnil(L, -1)) {
        if (lua_type(L, -1) != LUA_TNUMBER || !std::isfinite(lua_tonumber(L, -1))) return luaL_error(L, "wum.pilot.%s: %s must be a number", fn, k), def;
        v = static_cast<float>(lua_tonumber(L, -1));
    }
    lua_pop(L, 1);
    return v;
}

// target{x, y, z [, dir = {x, z}] [, tol] [, ytol] [, commit] [, bombs] [, eye]}
int Target(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    pl::TargetGoal g;
    if (!Point(L, 1, "target", &g.p)) return luaL_error(L, "wum.pilot.target: x, y and z are needed");
    lua_getfield(L, 1, "dir");
    if (!lua_isnil(L, -1)) {
        if (!lua_istable(L, -1)) return luaL_error(L, "wum.pilot.target: dir is {x = , z = }");
        float x = 0, z = 0;
        lua_getfield(L, -1, "x");
        lua_getfield(L, -2, "z");
        if (lua_type(L, -2) != LUA_TNUMBER || lua_type(L, -1) != LUA_TNUMBER) return luaL_error(L, "wum.pilot.target: dir is {x = , z = }");
        x = static_cast<float>(lua_tonumber(L, -2)), z = static_cast<float>(lua_tonumber(L, -1));
        lua_pop(L, 2);
        if (!std::isfinite(x) || !std::isfinite(z) || std::fabs(x) + std::fabs(z) < 1e-6f) return luaL_error(L, "wum.pilot.target: dir needs a direction");
        g.hasDir = true, g.dirX = x, g.dirZ = z;
    }
    lua_pop(L, 1);
    g.tol = OptNum(L, "target", "tol", 0.f);
    g.ytol = OptNum(L, "target", "ytol", g.ytol);
    g.eye = OptNum(L, "target", "eye", g.eye);
    g.bombs = static_cast<int>(OptNum(L, "target", "bombs", 1.f));
    if (g.tol < 0 || g.tol > 100 || g.ytol < 0 || g.bombs < 1 || g.bombs > 3) return luaL_error(L, "wum.pilot.target: tol 0 to 100, ytol 0 up, bombs 1 to 3");
    lua_getfield(L, 1, "commit");
    g.commit = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    const char* why = "";
    const int id = pl::Target(g, &why);
    return Id(L, id, why);
}

// girder{pos = {x, y, z} (or x, y, z) [, angle = 0] [, tol]}: the id, then whether the angle was answered with the allowed one
int Girder(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    pl::GirderGoal g;
    lua_getfield(L, 1, "pos");
    const bool nested = lua_istable(L, -1);
    const bool ok = nested ? Point(L, lua_gettop(L), "girder", &g.p) : Point(L, 1, "girder", &g.p);
    lua_pop(L, 1);
    if (!ok) return luaL_error(L, "wum.pilot.girder: pos = {x, y, z} is needed");
    const float angle = OptNum(L, "girder", "angle", 0.f);
    g.tol = OptNum(L, "girder", "tol", 5.5f);
    if (!(g.tol >= 1.f && g.tol <= 20.f)) return luaL_error(L, "wum.pilot.girder: tol is 1 to 20");
    const char* why = "";
    const int id = pl::Girder(g, angle, &why);
    if (!id) return Refused(L, why);
    lua_pushinteger(L, id);
    lua_pushboolean(L, std::fabs(std::remainder(angle, 360.f)) > 0.01f);
    return 2;
}

int Status(lua_State* L) {
    const pl::Status s = pl::Now();
    lua_createtable(L, 0, 7);
    lua_pushboolean(L, s.busy);
    lua_setfield(L, -2, "busy");
    lua_pushboolean(L, s.firing);
    lua_setfield(L, -2, "firing");
    lua_pushboolean(L, s.choosing);
    lua_setfield(L, -2, "choosing");
    if (s.fuse >= 0) {
        lua_pushinteger(L, s.fuse);
        lua_setfield(L, -2, "fuse");
    }
    if (s.herd >= 0) {
        lua_pushinteger(L, s.herd);
        lua_setfield(L, -2, "herd");
    }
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
                                      {"cancel", Cancel},       {"signal", Signal}, {"status", Status},
                                      {"fuse", Fuse},           {"herd", Herd},   {"bounce", Bounce}, {"selectWorm", SelectWorm},
                                      {"detonate", Detonate},   {"sequence", Sequence}, {"target", Target}, {"girder", Girder}, {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kPilot);
    lua_setfield(L, wum, "pilot");
    lua_pushcfunction(L, Testing);
    lua_setfield(L, wum, "testing");
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
