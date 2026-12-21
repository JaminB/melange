// wum.game world reads for a client brain (Melange 0.21): var, sweep, sweepBatch, entities, ammo, weapon, the worm
// state fields, teams' alliance and the match's wind. Read only; the rules of what may be read are in
// game/state/reads.h (allow-lists and the honesty gate).
#include "lua/wum_game_reads.h"

#include <cmath>
#include <cstring>
#include <vector>

#include "game/state/reads.h"
#include "lua/sandbox_core.h"

namespace melange::sandbox::gamereads {
namespace {
namespace gs = melange::gamestate;
namespace rd = melange::gamestate::reads;

constexpr float kVelPerSecond = 1000.f;

void SetNum(lua_State* L, const char* k, double v) {
    lua_pushnumber(L, v);
    lua_setfield(L, -2, k);
}
void SetInt(lua_State* L, const char* k, lua_Integer v) {
    lua_pushinteger(L, v);
    lua_setfield(L, -2, k);
}
void SetBool(lua_State* L, const char* k, bool v) {
    lua_pushboolean(L, v);
    lua_setfield(L, -2, k);
}
void SetStr(lua_State* L, const char* k, const char* v) {
    lua_pushstring(L, v);
    lua_setfield(L, -2, k);
}
void SetVec(lua_State* L, const char* k, const gs::Vec3& v, float scale = 1.f) {
    lua_createtable(L, 0, 3);
    SetNum(L, "x", v.x * scale);
    SetNum(L, "y", v.y * scale);
    SetNum(L, "z", v.z * scale);
    lua_setfield(L, -2, k);
}

int Refuse(lua_State* L, const char* why) {
    lua_pushnil(L);
    lua_pushstring(L, why);
    return 2;
}

// A vector argument: {x=, y=, z=} or {a, b, c}. False when it is neither or not three finite numbers.
bool ToVec(lua_State* L, int idx, gs::Vec3* out) {
    if (!lua_istable(L, idx)) return false;
    idx = lua_absindex(L, idx);
    float f[3];
    static const char* const kNames[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; ++i) {
        lua_getfield(L, idx, kNames[i]);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_rawgeti(L, idx, i + 1);
        }
        int isnum = 0;
        const lua_Number n = lua_tonumberx(L, -1, &isnum);
        lua_pop(L, 1);
        if (!isnum || !std::isfinite(n)) return false;
        f[i] = static_cast<float>(n);
    }
    *out = gs::Vec3{f[0], f[1], f[2]};
    return true;
}

constexpr int kSeaWindow = 0;  // maxMs left out: each sweep's own rd::SeaWindowMs

gs::LandRayResult RunSweep(const gs::Vec3& p, const gs::Vec3& v, const gs::Vec3& a, int maxMs, gs::SweepHit* h) {
    if (maxMs == kSeaWindow) {
        gs::Snapshot s;
        maxMs = gs::Read(&s) ? rd::SeaWindowMs(p, v, a, s.match.waterLevel, gs::kSweepMaxMs) : gs::kSweepMaxMs;
    }
    return gs::Sweep(p, v, a, maxMs, h);
}

int MaxMsArg(lua_State* L, int idx, int dflt) {
    if (lua_isnoneornil(L, idx)) return dflt;
    int isnum = 0;
    const lua_Integer v = lua_tointegerx(L, idx, &isnum);
    if (!isnum) {
        const lua_Number n = lua_tonumberx(L, idx, &isnum);
        if (!isnum || !std::isfinite(n)) return -1;
        return n < 1 || n > gs::kSweepMaxMs ? -1 : static_cast<int>(n);
    }
    return v < 1 || v > gs::kSweepMaxMs ? -1 : static_cast<int>(v);
}

void PushHit(lua_State* L, const gs::SweepHit& h) {
    lua_createtable(L, 0, 6);
    SetNum(L, "t", h.t);
    SetNum(L, "x", h.p.x);
    SetNum(L, "y", h.p.y);
    SetNum(L, "z", h.p.z);
    SetInt(L, "frame", h.frame);
    SetBool(L, "inside", h.startInside);
}

const char* WhyOf(gs::LandRayResult r) {
    switch (r) {
        case gs::LandRayResult::Budget: return "budget";
        case gs::LandRayResult::Invalid: return "invalid";
        default: return "unavailable";
    }
}

// wum.game.var(name) -> number | {x, y, z} | nil, "not-allowed" | "unavailable"
int GameVar(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (!rd::VarAllowed(name)) return Refuse(L, "not-allowed");
    rd::VarValue v{};
    if (!rd::ReadVar(name, &v)) return Refuse(L, "unavailable");
    if (v.isVec) {
        lua_createtable(L, 0, 3);
        SetNum(L, "x", v.vec.x);
        SetNum(L, "y", v.vec.y);
        SetNum(L, "z", v.vec.z);
    } else {
        lua_pushnumber(L, v.num);
    }
    return 1;
}

// wum.game.sweep(p, v, a[, maxMs]) -> {t, x, y, z, frame, inside} | nil (no land within maxMs) | nil, why
int GameSweep(lua_State* L) {
    gs::Vec3 p, v, a;
    if (!ToVec(L, 1, &p) || !ToVec(L, 2, &v) || !ToVec(L, 3, &a))
        return luaL_error(L, "wum.game.sweep(p, v, a[, maxMs]): p, v and a are {x, y, z} tables of numbers");
    const int maxMs = MaxMsArg(L, 4, kSeaWindow);
    if (maxMs < 0) return luaL_error(L, "wum.game.sweep: maxMs is 1 to %d", gs::kSweepMaxMs);
    gs::SweepHit h{};
    const gs::LandRayResult r = RunSweep(p, v, a, maxMs, &h);
    if (r == gs::LandRayResult::Hit) {
        PushHit(L, h);
        return 1;
    }
    if (r == gs::LandRayResult::Miss) {
        lua_pushnil(L);
        return 1;
    }
    return Refuse(L, WhyOf(r));
}

// wum.game.sweepBatch(list[, maxMs]) -> results, done[, why]. list = {{p=, v=, a=[, maxMs=]}, ...} (at most 512); results[i]
// is the hit table or false (no land). It stops at the first refusal (the frame budget): done says how many ran.
int GameSweepBatch(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const int dflt = MaxMsArg(L, 2, kSeaWindow);
    if (dflt < 0) return luaL_error(L, "wum.game.sweepBatch: maxMs is 1 to %d", gs::kSweepMaxMs);
    const lua_Integer n = luaL_len(L, 1);
    if (n > gs::kSweepsPerFrame) return luaL_error(L, "wum.game.sweepBatch: at most %d sweeps", gs::kSweepsPerFrame);
    lua_createtable(L, static_cast<int>(n), 0);
    const int res = lua_gettop(L);
    lua_Integer done = 0;
    const char* why = nullptr;
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        const int item = lua_gettop(L);
        gs::Vec3 p, v, a;
        bool ok = lua_istable(L, item);
        if (ok) {
            lua_getfield(L, item, "p");
            lua_getfield(L, item, "v");
            lua_getfield(L, item, "a");
            ok = ToVec(L, -3, &p) && ToVec(L, -2, &v) && ToVec(L, -1, &a);
            lua_pop(L, 3);
        }
        int maxMs = dflt;
        if (ok) {
            lua_getfield(L, item, "maxMs");
            maxMs = MaxMsArg(L, -1, dflt);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        if (!ok || maxMs < 0)
            return luaL_error(L, "wum.game.sweepBatch: item %d needs p, v, a ({x, y, z}) and maxMs 1 to %d",
                              static_cast<int>(i), gs::kSweepMaxMs);
        gs::SweepHit h{};
        const gs::LandRayResult r = RunSweep(p, v, a, maxMs, &h);
        if (r == gs::LandRayResult::Hit) PushHit(L, h);
        else if (r == gs::LandRayResult::Miss) lua_pushboolean(L, 0);
        else {
            why = WhyOf(r);
            break;
        }
        lua_rawseti(L, res, i);
        done = i;
    }
    lua_pushinteger(L, done);
    if (!why) return 2;
    lua_pushstring(L, why);
    return 3;
}

// The viewer argument: nil (the default) or a team slot.
int ViewerArg(lua_State* L, int idx) {
    if (lua_isnoneornil(L, idx)) return -1;
    const lua_Integer v = luaL_checkinteger(L, idx);
    return v < 0 || v > 255 ? 255 : static_cast<int>(v);
}

// wum.game.entities([kinds[, viewer]]) -> {{kind, handle, type, label, pos, vel[, motion, p0, v0, a, t0][, contents]}, ...}
// kinds: a kind name, a list of names or nil (all). Crate contents only while the viewer's Crate Spy is active.
int GameEntities(lua_State* L) {
    bool want[rd::kKindCount] = {};
    if (lua_isnoneornil(L, 1)) {
        for (bool& w : want) w = true;
    } else if (lua_type(L, 1) == LUA_TSTRING) {
        const rd::Kind k = rd::KindFromName(lua_tostring(L, 1));
        if (k == rd::Kind::None) return luaL_error(L, "wum.game.entities: unknown kind '%s'", lua_tostring(L, 1));
        want[static_cast<int>(k)] = true;
    } else {
        luaL_checktype(L, 1, LUA_TTABLE);
        const lua_Integer n = luaL_len(L, 1);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, 1, i);
            const char* s = lua_tostring(L, -1);
            const rd::Kind k = rd::KindFromName(s);
            lua_pop(L, 1);
            if (k == rd::Kind::None) return luaL_error(L, "wum.game.entities: unknown kind at %d", static_cast<int>(i));
            want[static_cast<int>(k)] = true;
        }
    }
    gs::Snapshot s;
    if (!gs::Read(&s)) return Refuse(L, "unavailable");
    if (!s.match.inMatch) return Refuse(L, "not-in-match");
    rd::MarkLocalTeams(&s);
    const char* why = nullptr;
    const int named = ViewerArg(L, 2);
    const int viewer = rd::ResolveViewer(s, named, &why);
    if (named >= 0 && viewer < 0) return Refuse(L, why);  // a named viewer must be a team this machine plays
    const bool spy = rd::CrateSpyOn(s, viewer);
    static std::vector<gs::Entity> buf(1024);
    const int total = gs::Entities(buf.data(), static_cast<int>(buf.size()));
    const int n = total < static_cast<int>(buf.size()) ? total : static_cast<int>(buf.size());
    lua_createtable(L, 16, 0);
    int out = 0;
    for (int i = 0; i < n; ++i) {
        const gs::Entity& e = buf[static_cast<size_t>(i)];
        const rd::Kind k = rd::KindOf(e);
        if (k == rd::Kind::None || !want[static_cast<int>(k)]) continue;
        gs::Vec3 pos = e.pos, vel = e.vel;
        bool hasPos = e.hasPos;
        if (k == rd::Kind::Sentry) hasPos = rd::SentryPos(e.object, &pos), vel = gs::Vec3{0.f, 0.f, 0.f};
        if (e.kind == gs::EntityKind::Projectile) pos = e.livePos, vel = e.liveVel;
        lua_createtable(L, 0, 12);
        SetStr(L, "kind", rd::KindName(k));
        SetInt(L, "handle", e.handle);
        SetStr(L, "type", e.type);
        if (e.label[0]) SetStr(L, "label", e.label);
        if (hasPos) {
            SetVec(L, "pos", pos);
            SetVec(L, "vel", vel, kVelPerSecond);
        }
        if (e.kind == gs::EntityKind::Projectile && e.motion != gs::Entity::Motion::None) {
            SetStr(L, "motion", e.motion == gs::Entity::Motion::Parabolic ? "parabolic"
                                : e.motion == gs::Entity::Motion::Linear  ? "linear"
                                                                          : "raw");
            if (e.motion != gs::Entity::Motion::Raw) {
                SetVec(L, "p0", e.p0);
                SetVec(L, "v0", e.v0);
                SetVec(L, "a", e.a);
                SetInt(L, "t0", e.t0);
            }
        }
        if (k == rd::Kind::Crate && spy)
            if (const char* c = rd::ContentName(e.contents)) SetStr(L, "contents", c);
        lua_rawseti(L, -2, ++out);
    }
    SetInt(L, "now", gs::SimTimeMs());  // the sim time the live values are for (ms); not an array item
    return 1;
}

// wum.game.ammo(team[, viewer]) -> {[name] = count} (-1 unlimited, 0 none or delayed) | nil, why
int GameAmmo(lua_State* L) {
    const lua_Integer team = luaL_checkinteger(L, 1);
    gs::Snapshot s;
    if (!gs::Read(&s)) return Refuse(L, "unavailable");
    if (!s.match.inMatch) return Refuse(L, "not-in-match");
    rd::MarkLocalTeams(&s);
    const char* why = nullptr;
    const int viewer = rd::ResolveViewer(s, ViewerArg(L, 2), &why);
    if (viewer < 0) return Refuse(L, why);
    const int t = team < 0 || team > 255 ? 255 : static_cast<int>(team);
    if (!rd::MayRead(s, viewer, t, &why)) return Refuse(L, why);  // the honesty gate, before the engine is asked
    static rd::AmmoEntry entries[rd::kMaxAmmoEntries];
    const int n = rd::Ammo(s, viewer, t, entries, rd::kMaxAmmoEntries, &why);
    if (n < 0) return Refuse(L, why ? why : "unavailable");
    lua_createtable(L, 0, n);
    for (int i = 0; i < n; ++i) SetInt(L, entries[i].name, entries[i].count);
    return 1;
}

// wum.game.utility() -> the rope, jetpack or parachute the active worm has out | nil
int GameUtility(lua_State* L) {
    gs::Snapshot s;
    rd::UtilityState u;
    if (!gs::Read(&s) || !rd::ReadUtility(s, &u)) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 10);
    SetStr(L, "kind", u.kind == rd::Utility::Rope ? "rope" : u.kind == rd::Utility::Jetpack ? "jetpack" : "parachute");
    SetInt(L, "worm", u.worm);
    SetBool(L, "active", u.active);
    if (u.kind == rd::Utility::Jetpack) SetInt(L, "fuel", u.fuel);
    if (u.kind == rd::Utility::Rope) {
        using Hook = rd::UtilityState::Hook;
        SetStr(L, "hook", u.hook == Hook::Flying ? "flying" : u.hook == Hook::Land ? "land" : u.hook == Hook::Object ? "object" : "idle");
        SetInt(L, "shots", u.shots);
        if (u.hook == Hook::Land || u.hook == Hook::Object) {
            SetVec(L, "anchor", u.anchor);
            SetNum(L, "length", u.length);
            SetNum(L, "angle", u.angle);
            SetNum(L, "spin", u.spin);
            SetInt(L, "bends", u.bends);
        }
    }
    return 1;
}

// weapon(name):get(field) / weapon(name).get(field)
int WeaponGet(lua_State* L) {
    const char* name = lua_tostring(L, lua_upvalueindex(1));
    const int fi = lua_istable(L, 1) ? 2 : 1;
    const char* field = luaL_checkstring(L, fi);
    rd::FieldValue v{};
    if (const char* err = rd::WeaponField(name, field, &v)) return Refuse(L, err);
    switch (v.type) {
        case rd::FieldValue::Type::Bool: lua_pushboolean(L, v.b); break;
        case rd::FieldValue::Type::String: lua_pushstring(L, v.str ? v.str : ""); break;
        default: lua_pushnumber(L, v.num); break;
    }
    return 1;
}

// wum.game.weapon(name) -> {name, get} | nil, "unknown weapon". Read only: there is no set.
int GameWeapon(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (!rd::WeaponNameAllowed(name) || !rd::WeaponExists(name)) return Refuse(L, "unknown weapon");
    lua_createtable(L, 0, 2);
    SetStr(L, "name", name);
    lua_pushstring(L, name);
    lua_pushcclosure(L, WeaponGet, 1);
    lua_setfield(L, -2, "get");
    return 1;
}
}  // namespace

void Register(lua_State* L, int gameTable) {
    static const luaL_Reg kFns[] = {{"var", GameVar},           {"sweep", GameSweep},   {"sweepBatch", GameSweepBatch},
                                    {"entities", GameEntities}, {"ammo", GameAmmo},     {"weapon", GameWeapon},
                                    {"utility", GameUtility},
                                    {nullptr, nullptr}};
    RegisterFunctions(L, gameTable, kFns);
}

void BeginWorms(const gs::Snapshot& s) { rd::ObserveWorms(s); }

void WormFields(lua_State* L, const gs::Snapshot& s, const gs::Worm& w) {
    const rd::WormExtra x = rd::ExtraOf(w.slot);
    SetStr(L, "state", rd::MoveName(x.move));
    SetInt(L, "physicsState", w.physicsState);
    SetBool(L, "anchored", x.anchored);
    lua_createtable(L, 0, 2);
    SetNum(L, "walk", (x.walkScale ? x.walkScale : 1000) / 1000.0);
    SetNum(L, "jump", (x.jumpScale ? x.jumpScale : 1000) / 1000.0);
    lua_setfield(L, -2, "moveScale");
    SetBool(L, "poisoned", s.wormMore[&w - s.worms].poisonRate > 0);
}

void TeamFields(lua_State* L, const gs::Team& t) { SetInt(L, "alliance", t.alliance); }

void MatchFields(lua_State* L, const gs::Match& m) {
    lua_createtable(L, 0, 2);
    SetNum(L, "speed", m.windSpeed);
    SetNum(L, "dir", m.windDir);
    lua_setfield(L, -2, "wind");
}
}  // namespace melange::sandbox::gamereads
