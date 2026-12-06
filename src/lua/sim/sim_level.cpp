// wum.level: the table a level script gets (its level, its knots, trigger and crate spawns at a knot, and mines: one at
// a point, or the factory's next fire).
// Trampolines keep only plain data alive: every raise happens after the helpers have returned.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/mem.h"
#include "lua/sim/sim_internal.h"

namespace melange::simcore {
namespace {
char g_err[256];
LevelEngine g_engine;

int Raise(l5::State* L) {
    l5::A().pushstring(L, g_err);
    l5::A().error(L);
    return 0;
}

int NilReason(l5::State* L, const char* why) {
    l5::A().pushnil(L);
    l5::A().pushstring(L, why);
    return 2;
}

int ModOf(l5::State* L) { return static_cast<int>(l5::A().tonumber(L, Upvalue(1))); }

const char* KnotKind(int mod, const char* knot) noexcept {
    if (mod < 0 || mod >= static_cast<int>(g.mods.size())) return nullptr;
    for (const auto& [name, kind] : g.mods[mod].knots)
        if (name == knot) return kind.c_str();
    return nullptr;
}

// Reads opts[key] (a number in [lo, hi], an integer when `integral`; a boolean counts as 0/1). False: bad value.
bool OptNum(l5::State* L, const char* key, float def, float lo, float hi, bool integral, float* out) noexcept {
    const auto& a = l5::A();
    *out = def;
    if (a.type(L, 2) != l5::kTTable) return true;
    a.pushstring(L, key);
    a.rawget(L, 2);
    const int t = a.type(L, -1);
    bool ok = true;
    if (t == l5::kTBoolean) *out = a.toboolean(L, -1) ? 1.0f : 0.0f;
    else if (t == l5::kTNumber) *out = a.tonumber(L, -1);
    else if (t != l5::kTNil) ok = false;
    a.settop(L, -2);
    if (ok && (!(*out >= lo && *out <= hi) || (integral && std::floor(*out) != *out))) ok = false;
    if (!ok) snprintf(g_err, sizeof g_err, "%s must be %s %g-%g", key, integral ? "an integer" : "a number",
                      static_cast<double>(lo), static_cast<double>(hi));
    return ok;
}

// Copies opts[key] into buf when it is a string of 1-63 of [A-Za-z0-9_]. False: bad value.
bool OptName(l5::State* L, const char* key, char* buf, size_t len) noexcept {
    const auto& a = l5::A();
    buf[0] = 0;
    if (a.type(L, 2) != l5::kTTable) return true;
    a.pushstring(L, key);
    a.rawget(L, 2);
    bool ok = true;
    if (a.type(L, -1) == l5::kTString) {
        const char* s = a.tostring(L, -1);
        const size_t n = std::strlen(s);
        ok = n >= 1 && n < len;
        for (size_t i = 0; ok && i < n; ++i)
            ok = (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_';
        if (ok) memcpy(buf, s, n + 1);
    } else if (a.type(L, -1) != l5::kTNil) {
        ok = false;
    }
    a.settop(L, -2);
    if (!ok) snprintf(g_err, sizeof g_err, "%s must be a name of 1-%u letters, digits or _", key, static_cast<unsigned>(len - 1));
    return ok;
}

struct Field {
    const char* name;
    const char* str;  // nullptr: num
    float num;
};

// Resets, sets the fields in order and creates, as the generated chunk does. nullptr or the reason. The sends can
// allocate (DeliverEvent), so an allocation failure is caught by Spawn below.
const char* SpawnUnguarded(l5::State* L, const char* reset, const Field* f, int n, const char* create) {
    const auto& a = l5::A();
    sim::SendResult r = DoSend(SendArgs{SendKind::Plain, reset, 0, 0, nullptr});
    if (r != sim::SendResult::Ok) return SendResultText(r);
    for (int i = 0; i < n; ++i) {
        if (f[i].str) a.pushstring(L, f[i].str);
        else a.pushnumber(L, f[i].num);
        const char* why = SetDataAt(L, f[i].name, a.gettop(L));
        a.settop(L, -2);
        if (why) {
            snprintf(g_err, sizeof g_err, "%s: %s", f[i].name, why);
            return g_err;
        }
    }
    r = DoSend(SendArgs{SendKind::Plain, create, 0, 0, nullptr});
    return r == sim::SendResult::Ok ? nullptr : SendResultText(r);
}

const char* Spawn(l5::State* L, const char* reset, const Field* f, int n, const char* create) noexcept {
    try {
        return SpawnUnguarded(L, reset, f, n, create);
    } catch (...) {
        mem::ReportOutOfMemory("sim: level spawn");
        snprintf(g_err, sizeof g_err, "out of memory");
        return g_err;
    }
}

// wum.level.trigger(knot [, {index, radius, teamCollect, teamDestroy, hitpoints, wormCollect}])
int __cdecl LTrigger(l5::State* L) {
    const auto& a = l5::A();
    if (a.type(L, 1) != l5::kTString || (a.gettop(L) >= 2 && a.type(L, 2) != l5::kTTable && a.type(L, 2) != l5::kTNil)) {
        snprintf(g_err, sizeof g_err, "wum.level.trigger: expected (knot [, options])");
        return Raise(L);
    }
    const char* knot = a.tostring(L, 1);
    if (!KnotKind(ModOf(L), knot)) return NilReason(L, "unknown knot");
    float index, radius, collect, destroy, hp, worm;
    if (!OptNum(L, "index", 0, 0, 255, true, &index) || !OptNum(L, "radius", 60, 1, 1000, false, &radius) ||
        !OptNum(L, "teamCollect", 0, 0, 8, true, &collect) || !OptNum(L, "teamDestroy", 4, 0, 8, true, &destroy) ||
        !OptNum(L, "hitpoints", 1, 0, 1000, true, &hp) || !OptNum(L, "wormCollect", 0, 0, 1, true, &worm))
        return Raise(L);
    const Field f[] = {{"Trigger.Spawn", knot, 0},         {"Trigger.Radius", nullptr, radius},
                       {"Trigger.Index", nullptr, index},  {"Trigger.TeamCollect", nullptr, collect},
                       {"Trigger.TeamDestroy", nullptr, destroy}, {"Trigger.HitPoints", nullptr, hp},
                       {"Trigger.WormCollect", nullptr, worm}};
    if (const char* why = Spawn(L, "GameLogic.ResetTriggerParams", f, 7, "GameLogic.CreateTrigger")) return NilReason(L, why);
    a.pushboolean(L, 1);
    return 1;
}

// wum.level.crate(knot [, {kind = "weapon"|"health"|"utility", contents, count, amount, hitpoints, parachute}])
int __cdecl LCrate(l5::State* L) {
    const auto& a = l5::A();
    if (a.type(L, 1) != l5::kTString || (a.gettop(L) >= 2 && a.type(L, 2) != l5::kTTable && a.type(L, 2) != l5::kTNil)) {
        snprintf(g_err, sizeof g_err, "wum.level.crate: expected (knot [, options])");
        return Raise(L);
    }
    const char* knot = a.tostring(L, 1);
    if (!KnotKind(ModOf(L), knot)) return NilReason(L, "unknown knot");
    char kind[16], contents[64];
    float count, amount, hp, chute;
    if (!OptName(L, "kind", kind, sizeof kind) || !OptName(L, "contents", contents, sizeof contents) ||
        !OptNum(L, "count", 1, 1, 99, true, &count) || !OptNum(L, "amount", 25, 1, 500, true, &amount) ||
        !OptNum(L, "hitpoints", 25, 1, 1000, true, &hp) || !OptNum(L, "parachute", 0, 0, 1, true, &chute))
        return Raise(L);
    if (!kind[0]) memcpy(kind, "weapon", 7);
    const bool health = std::strcmp(kind, "health") == 0;
    if (!health && std::strcmp(kind, "weapon") != 0 && std::strcmp(kind, "utility") != 0) {
        snprintf(g_err, sizeof g_err, "wum.level.crate: kind must be weapon, health or utility");
        return Raise(L);
    }
    if (!health && !contents[0]) {
        snprintf(g_err, sizeof g_err, "wum.level.crate: a %s crate needs contents", kind);
        return Raise(L);
    }
    const Field f[] = {{"Crate.Type", kind, 0},
                       {"Crate.Contents", health ? "health" : contents, 0},
                       {"Crate.NumContents", nullptr, health ? amount : count},
                       {"Crate.Spawn", knot, 0},
                       {"Crate.GroundSnap", nullptr, 1},
                       {"Crate.Parachute", nullptr, chute},
                       {"Crate.RandomSpawnPos", nullptr, 0},
                       {"Crate.Hitpoints", nullptr, hp},
                       {"Crate.Scale", nullptr, 1}};
    if (const char* why = Spawn(L, "GameLogic.ResetCrateParameters", f, 9, "GameLogic.CreateCrate")) return NilReason(L, why);
    a.pushboolean(L, 1);
    return 1;
}

// Reads table `idx` as a point: {x, y, z} or {[1], [2], [3]}, every value a finite number within `lim`.
bool VecArg(l5::State* L, int idx, float lim, float out[3]) noexcept {
    const auto& a = l5::A();
    if (a.type(L, idx) != l5::kTTable) return false;
    static const char* const kKeys[] = {"x", "y", "z"};
    for (int i = 0; i < 3; ++i) {
        a.pushstring(L, kKeys[i]);
        a.rawget(L, idx);
        if (a.type(L, -1) == l5::kTNil) {
            a.settop(L, -2);
            a.rawgeti(L, idx, i + 1);
        }
        const bool num = a.type(L, -1) == l5::kTNumber;
        out[i] = num ? a.tonumber(L, -1) : 0;
        a.settop(L, -2);
        if (!num || !(std::fabs(out[i]) <= lim)) return false;
    }
    return true;
}

// wum.level.mine(pos [, vel]): a mine at pos (world units), moving at vel (default {0, -0.3, 0}, the factory's own),
// made by the game's own mine maker as the factory's are, in the sim: every machine makes it at the same tick.
int __cdecl LMine(l5::State* L) {
    const auto& a = l5::A();
    float pos[3], vel[3] = {0, -0.3f, 0};
    if (!VecArg(L, 1, 100000, pos) || (a.gettop(L) >= 2 && a.type(L, 2) != l5::kTNil && !VecArg(L, 2, 1000, vel))) {
        snprintf(g_err, sizeof g_err, "wum.level.mine: expected (pos [, vel]): {x, y, z} tables of numbers, world units");
        return Raise(L);
    }
    if (!g_engine.mine) return NilReason(L, "unavailable");
    if (g.turns == 0) return NilReason(L, "before the first turn");
    if (const char* why = g_engine.mine(pos, vel)) return NilReason(L, why);
    a.pushboolean(L, 1);
    return 1;
}

// wum.level.fireFactory([{now = true}]): the level's mine factory fires at the next turn start (its idle countdown is
// set to 0), when fewer mines than its target are in the level; `now` also sends GameLogic.StartMineFactory at once,
// so it fires in this tick. nil and why when there is no factory, it is gone, or it is firing.
int __cdecl LFireFactory(l5::State* L) {
    const auto& a = l5::A();
    if (a.gettop(L) >= 1 && a.type(L, 1) != l5::kTTable && a.type(L, 1) != l5::kTNil) {
        snprintf(g_err, sizeof g_err, "wum.level.fireFactory: expected ([options])");
        return Raise(L);
    }
    bool now = false;
    if (a.type(L, 1) == l5::kTTable) {
        a.pushstring(L, "now");
        a.rawget(L, 1);
        now = a.toboolean(L, -1) != 0;
        a.settop(L, -2);
    }
    if (!g_engine.armFactory) return NilReason(L, "unavailable");
    if (g.turns == 0) return NilReason(L, "before the first turn");
    if (const char* why = g_engine.armFactory()) return NilReason(L, why);
    if (now) {
        const sim::SendResult r = DoSend(SendArgs{SendKind::Plain, "GameLogic.StartMineFactory", 0, 0, nullptr});
        if (r != sim::SendResult::Ok) return NilReason(L, SendResultText(r));
    }
    a.pushboolean(L, 1);
    return 1;
}

WaterEngine g_water;

// The engine field a wum.level.water key names: its own name, or opacity (NearOpacity) and reflection
// (ReflectionStrength).
const char* WaterField(const char* key) {
    if (std::strcmp(key, "opacity") == 0) return "NearOpacity";
    if (std::strcmp(key, "reflection") == 0) return "ReflectionStrength";
    for (const char* const* f = g_water.fields; f && *f; ++f)
        if (std::strcmp(*f, key) == 0) return *f;
    return nullptr;
}

// wum.level.water([fields]): the match's water look. With a table, sets each field (opacity 0-1, reflection, or a
// WaterPlaneTweaks field by name: a number, or {r, g, b[, a]} 0-255 for a colour, {x, y, z} for a vector) and answers
// true, or nil and why for the first it could not set (those before it are set). With no argument, a table of every
// field's value now. Render state only: nothing the sim reads changes, and the theme's values come back when the match
// ends.
int __cdecl LWater(l5::State* L) {
    const auto& a = l5::A();
    if (a.gettop(L) >= 1 && a.type(L, 1) != l5::kTTable && a.type(L, 1) != l5::kTNil) {
        snprintf(g_err, sizeof g_err, "wum.level.water: expected ([fields])");
        return Raise(L);
    }
    if (!g_water.set || !g_water.get) return NilReason(L, "unavailable");
    if (a.type(L, 1) != l5::kTTable) {
        a.newtable(L);
        const int t = a.gettop(L);
        for (const char* const* f = g_water.fields; f && *f; ++f) {
            float v[4];
            const int n = g_water.get(*f, v);
            if (n < 1) continue;
            a.pushstring(L, *f);
            if (n == 1) {
                a.pushnumber(L, v[0]);
            } else {
                a.newtable(L);
                for (int i = 0; i < n; ++i) {
                    a.pushnumber(L, v[i]);
                    a.rawseti(L, -2, i + 1);
                }
            }
            a.rawset(L, t);
        }
        return 1;
    }
    a.pushnil(L);
    while (a.next(L, 1)) {
        // key at -2, value at -1
        if (a.type(L, -2) != l5::kTString) {
            snprintf(g_err, sizeof g_err, "wum.level.water: the fields are named by strings");
            return Raise(L);
        }
        char key[64];
        snprintf(key, sizeof key, "%s", a.tostring(L, -2));
        const char* field = WaterField(key);
        if (!field) {
            a.settop(L, -3);
            snprintf(g_err, sizeof g_err, "unknown water field '%s'", key);
            return NilReason(L, g_err);
        }
        float v[4] = {};
        int n = 0;
        if (a.type(L, -1) == l5::kTNumber) {
            v[n++] = a.tonumber(L, -1);
        } else if (a.type(L, -1) == l5::kTTable) {
            for (int i = 0; i < 4; ++i) {
                a.rawgeti(L, -1, i + 1);
                const bool num = a.type(L, -1) == l5::kTNumber;
                if (num) v[n++] = a.tonumber(L, -1);
                a.settop(L, -2);
                if (!num) break;
            }
        }
        a.settop(L, -2);   // the value; the key stays for next
        if (n == 0) {
            snprintf(g_err, sizeof g_err, "wum.level.water: %s must be a number or a table of numbers", key);
            return Raise(L);
        }
        if (const char* why = g_water.set(field, v, n)) {
            a.settop(L, -2);
            snprintf(g_err, sizeof g_err, "%s: %s", key, why);
            return NilReason(L, g_err);
        }
    }
    a.pushboolean(L, 1);
    return 1;
}

void SetStr(l5::State* L, int t, const char* k, const char* v) {
    l5::A().pushstring(L, k);
    l5::A().pushstring(L, v);
    l5::A().rawset(L, t);
}

void SetFn(l5::State* L, int t, const char* name, l5::CFunction fn, int mod) {
    const auto& a = l5::A();
    a.pushstring(L, name);
    a.pushnumber(L, static_cast<float>(mod));
    a.pushcclosure(L, fn, 1);
    a.rawset(L, t);
}
}  // namespace

void PushLevel(int mod) {
    l5::State* L = g.L;
    const auto& a = l5::A();
    const Mod& m = g.mods[mod];
    a.newtable(L);
    const int t = a.gettop(L);
    SetStr(L, t, "key", m.levelKey.c_str());
    SetStr(L, t, "stem", m.stem.c_str());
    a.pushstring(L, "knots");
    a.newtable(L);
    for (const auto& [name, kind] : m.knots) SetStr(L, t + 2, name.c_str(), kind.c_str());
    a.rawset(L, t);
    SetFn(L, t, "trigger", &LTrigger, mod);
    SetFn(L, t, "crate", &LCrate, mod);
    SetFn(L, t, "mine", &LMine, mod);
    SetFn(L, t, "fireFactory", &LFireFactory, mod);
    SetFn(L, t, "water", &LWater, mod);
}

void SetLevelEngine(const LevelEngine& e) { g_engine = e; }
void SetWaterEngine(const WaterEngine& e) { g_water = e; }
}  // namespace melange::simcore
