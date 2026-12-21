// wum.sim.cpu(team) (Melange 0.21; docs/lua-api.md "AI teams"): the facts of teams/cpu/state.h for sim mods. This file
// follows the sim bridge's Lua 5.0 rules: no object with a destructor is alive across a call that can raise.
#include <cmath>

#include "core/log.h"
#include "lua/engine50.h"
#include "lua/sim/bridge_internal.h"
#include "teams/cpu/cpu.h"

namespace melange::teams::cpu {
namespace {
namespace l5 = melange::lua50;
constexpr const char* kMethodsKey = "melange.cpu.methods";

int NilReason(l5::State* L, const char* why) {
    l5::A().pushnil(L);
    l5::A().pushstring(L, why);
    return 2;
}

// The team of the handle at index 1; nullptr after the match (a handle kept in a global never outlives its VM) or for
// something that is not a handle.
const Team* Self(l5::State* L) {
    const auto& a = l5::A();
    if (a.type(L, 1) != l5::kTTable || !Active()) return nullptr;
    a.pushstring(L, "team");
    a.rawget(L, 1);
    const float f = a.type(L, -1) == l5::kTNumber ? a.tonumber(L, -1) : -1.0f;
    a.settop(L, -2);
    if (!(f >= 0 && f < kTeams) || std::floor(f) != f) return nullptr;
    return &Facts().t[static_cast<int>(f)];
}

#define GETTER(fn, push)                               \
    int __cdecl fn(l5::State* L) {                     \
        const Team* t = Self(L);                       \
        if (!t) return NilReason(L, "not an AI team handle"); \
        push;                                          \
        return 1;                                      \
    }
GETTER(LIsRoster, l5::A().pushboolean(L, t->roster))
GETTER(LTaken, l5::A().pushboolean(L, t->taken))
GETTER(LFallback, l5::A().pushboolean(L, t->flipped))
GETTER(LLevel, l5::A().pushnumber(L, static_cast<float>(t->level)))
GETTER(LSeed, l5::A().pushnumber(L, static_cast<float>(t->seed)))   // below 2^24: exact in the VM's floats
GETTER(LInputs, l5::A().pushnumber(L, static_cast<float>(t->inputs)))
GETTER(LIdleTurns, l5::A().pushnumber(L, static_cast<float>(t->idleTurns)))
GETTER(LPersona, l5::A().pushstring(L, t->persona.c_str()))
GETTER(LOwner, l5::A().pushstring(L, t->owner.c_str()))
GETTER(LPlayer, l5::A().pushstring(L, t->player.c_str()))
#undef GETTER

void PushMethods(l5::State* L) {
    const auto& a = l5::A();
    a.pushstring(L, kMethodsKey);
    a.rawget(L, l5::kRegistry);
    if (a.type(L, -1) == l5::kTTable) return;
    a.settop(L, -2);
    static const struct {
        const char* name;
        l5::CFunction fn;
    } kMethods[] = {{"isRoster", &LIsRoster}, {"taken", &LTaken}, {"fallback", &LFallback}, {"level", &LLevel},
                    {"seed", &LSeed},         {"inputs", &LInputs}, {"idleTurns", &LIdleTurns}, {"persona", &LPersona},
                    {"owner", &LOwner},       {"player", &LPlayer}};
    a.newtable(L);
    const int t = a.gettop(L);
    for (const auto& m : kMethods) {
        a.pushstring(L, m.name);
        a.pushcclosure(L, m.fn, 0);
        a.rawset(L, t);
    }
    a.pushstring(L, "__index");
    a.pushvalue(L, t);
    a.rawset(L, t);
    a.pushstring(L, "__metatable");
    a.pushstring(L, "cpu");
    a.rawset(L, t);
    a.pushstring(L, kMethodsKey);
    a.pushvalue(L, t);
    a.rawset(L, l5::kRegistry);
}

int __cdecl LCpu(l5::State* L) {
    const auto& a = l5::A();
    if (a.type(L, 1) != l5::kTNumber) return NilReason(L, "the team must be a number");
    if (!Active()) return NilReason(L, "no roster");
    const float f = a.tonumber(L, 1);
    if (!(f >= 0 && f < kTeams) || std::floor(f) != f || !Facts().t[static_cast<int>(f)].plays) return NilReason(L, "no team");
    if (!a.checkstack(L, 8)) return NilReason(L, "no stack");
    a.newtable(L);
    const int t = a.gettop(L);
    a.pushstring(L, "team");
    a.pushnumber(L, f);
    a.rawset(L, t);
    PushMethods(L);
    a.setmetatable(L, t);
    return 1;
}
}  // namespace

int RegisterSim() {
    const bool ok = l5::Check() && simbridge::AddSimFunction("cpu", &LCpu);
    if (!ok) LOG_WARN("[sim] could not add wum.sim.cpu");
    return ok ? 1 : 0;
}
}  // namespace melange::teams::cpu
