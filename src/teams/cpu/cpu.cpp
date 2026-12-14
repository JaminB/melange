// See cpu.h. RE (docs/developer-guide.md "AI teams"): the engine decides who plays a turn in Activate 0x5aaac0, which copies
// the team's CPU flag (+0x6e) into the worm (+0x15a), so the flag is switched at that function's entry and nowhere else.
#include "teams/cpu/cpu.h"

#include <windows.h>

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <safetyhook.hpp>

#include "core/config.h"
#include "core/log.h"
#include "core/mem.h"
#include "lua/engine50.h"
#include "melange/bus.h"
#include "melange/jlog.h"
#include "melange/sim.h"
#include "melange/testcmd.h"
#include "melange/wormsign.h"
#include "net/net.h"
#include "teams/apply.h"
#include "teams/takeover/takeover.h"
#include "teams/w32/w32.h"
#include "weapons/engine.h"
#include "weapons/fields.h"
#include "wormsign/inject.h"

namespace melange::teams::cpu {
int RegisterSim();   // src/lua/sim/sim_cpu.cpp

namespace {
namespace eng = melange::weapons::engine;

constexpr uintptr_t kActivate = 0x5aaac0;       // thiscall(worm entity, bool), ret 4
constexpr uintptr_t kActiveEntity = 0x95fb98;   // the active worm's entity
constexpr uintptr_t kWormData = 0x50bdf0;       // cdecl(slot) -> WormDataContainer*; +0x127 team
constexpr uintptr_t kTeamData = 0x50bf60;       // cdecl(team) -> TeamDataContainer*
constexpr uintptr_t kTeamEdit = 0x50bff0;       // cdecl(team, lock*) -> the same for writing
constexpr uintptr_t kAipEdit = 0x50c440;        // cdecl(slot, lock*) -> AIParams.Worm<slot> for writing
constexpr uintptr_t kUnlock = 0x6a22a0;         // thiscall(lock*)
constexpr uintptr_t kCopy = 0x6c42e2;           // thiscall(dst, src): copies every field of an XOM object
constexpr uintptr_t kCloneCpu = 0x4b3820;       // cdecl(): AIParams.CPU<team+0x74> into AIParams.Worm<slot> of each worm of a team with a level
constexpr uintptr_t kSendStr = 0x543130;        // cdecl(id, XString*, time)
constexpr uintptr_t kAddDamage = 0x5ab7e0;      // thiscall(worm entity, points, type), ret 8 (the test verb)
constexpr uintptr_t kTimerPost = 0x50f3ed;      // the turn timer's own post of Timer.TurnTimedOut (a script's comes from elsewhere)
// XScriptService's code: a message a Lua script sends (a mod's weapon pick, say) is posted from here and is no input.
constexpr uintptr_t kScriptFrom = 0x695000, kScriptTo = 0x69a000;
constexpr uint32_t kOffAi = 0x6e, kOffLevel = 0x74;

struct Lock {
    uint32_t a = 0, b = 0xe3a8;
};

State g_s;
bool g_on = false, g_stock = false;
int g_contrib = 0;
std::vector<bus::SubId> g_subs;
SafetyHookInline g_activate;
bool g_engineOk = false;        // every address below has its #1077 bytes: the fallback works
bus::MsgId g_aliveId = bus::kInvalidId;
int g_slots = 16;
uint64_t g_before[32 + 6] = {};  // field digests: AIParams.Worm<slot>, then CPU1..5 at [32 + n]
bool g_snap[32 + 6] = {};
struct Was { bool held; uint8_t ai, level; } g_was[kTeams] = {};

// the test verb cpu.hurt
int g_hurtTeam = -1;
uint32_t g_hurtTicks = 0, g_turnTick = 0;
int g_tickHook = 0;

// ---- engine calls (SEH: no objects with destructors in these)
bool RawTeamRead(int team, uint8_t* ai, uint8_t* level) {
    __try {
        const uint32_t p = reinterpret_cast<uint32_t(__cdecl*)(uint32_t)>(kTeamData)(static_cast<uint32_t>(team));
        if (!p) return false;
        *ai = *reinterpret_cast<uint8_t*>(p + kOffAi);
        *level = *reinterpret_cast<uint8_t*>(p + kOffLevel);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool RawTeamWrite(int team, uint8_t ai, uint8_t level, bool clone) {
    __try {
        Lock lock;
        const uint32_t p = reinterpret_cast<uint32_t(__cdecl*)(uint32_t, void*)>(kTeamEdit)(static_cast<uint32_t>(team), &lock);
        if (p) {
            *reinterpret_cast<uint8_t*>(p + kOffAi) = ai;
            *reinterpret_cast<uint8_t*>(p + kOffLevel) = level;
        }
        reinterpret_cast<void(__thiscall*)(void*)>(kUnlock)(&lock);
        if (p && clone) reinterpret_cast<void(__cdecl*)()>(kCloneCpu)();
        return p != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool RawCopy(uintptr_t dst, uintptr_t src) {
    __try {
        reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t)>(kCopy)(dst, src);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool RawCopyToWorm(int slot, uintptr_t src) {
    __try {
        Lock lock;
        const uint32_t p = reinterpret_cast<uint32_t(__cdecl*)(uint32_t, void*)>(kAipEdit)(static_cast<uint32_t>(slot), &lock);
        if (p) reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t)>(kCopy)(p, src);
        reinterpret_cast<void(__thiscall*)(void*)>(kUnlock)(&lock);
        return p != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
int RawWormTeam(uintptr_t entity, int* slot) {
    __try {
        *slot = *reinterpret_cast<uint8_t*>(entity + 0x30);
        const uint32_t p = reinterpret_cast<uint32_t(__cdecl*)(uint32_t)>(kWormData)(static_cast<uint32_t>(*slot));
        return p ? *reinterpret_cast<uint8_t*>(p + 0x127) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
bool RawSendStr(uint16_t id, void* xstr, uint32_t t) {
    __try {
        reinterpret_cast<void(__cdecl*)(uint32_t, void*, uint32_t)>(kSendStr)(id, xstr, t);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool RawDamage(uintptr_t entity, int points) {
    __try {
        reinterpret_cast<void(__thiscall*)(uintptr_t, int, int)>(kAddDamage)(entity, points, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <class T>
T Rd(uintptr_t a, T def = T{}) {
    T v = def;
    return a && mem::SafeRead(a, &v, sizeof v) ? v : def;
}
uint32_t Clock() { return Rd<uint32_t>(Rd<uintptr_t>(0x96d030) + 0x38); }

// ---- AIParams
// Every field of a container: strings by their text, the rest by the 4 bytes at the offset.
uint64_t Digest(uintptr_t c) {
    if (!c) return 0;
    uint64_t h = 0xcbf29ce484222325ull;
    const auto add = [&h](const void* p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 0x100000001b3ull;
    };
    const auto* list = weapons::fields::ForClass(eng::ClassOf(c));
    if (!list) return 0;
    for (const auto& e : *list) {
        if (e.offset < 0x10) continue;
        if (e.type == weapons::FieldType::String) {
            const std::string s = eng::XStringValue(c + e.offset);
            add(s.c_str(), s.size() + 1);
        } else if (e.type == weapons::FieldType::U8 || e.type == weapons::FieldType::Bool) {
            const uint8_t v = Rd<uint8_t>(c + e.offset);
            add(&v, 1);
        } else if (e.type == weapons::FieldType::U16) {
            const uint16_t v = Rd<uint16_t>(c + e.offset);
            add(&v, 2);
        } else if (e.type != weapons::FieldType::None) {
            const uint32_t v = Rd<uint32_t>(c + e.offset);
            add(&v, 4);
        }
    }
    return h;
}
std::string AipName(int i) {
    char b[32];
    if (i >= 32) snprintf(b, sizeof b, "AIParams.CPU%d", i - 32);
    else snprintf(b, sizeof b, "AIParams.Worm%.2d", i);
    return b;
}
template <class F>
void EachAip(F f) {
    for (int i = 0; i < g_slots && i < 32; ++i) f(i);
    for (int n = 1; n <= 5; ++n) f(32 + n);
}
uint64_t FoldAip(int* missing) {
    uint64_t h = 0xcbf29ce484222325ull;
    EachAip([&](int i) {
        const uint64_t d = Digest(eng::Lookup(AipName(i).c_str()));
        if (!d) ++*missing;
        for (int k = 0; k < 8; ++k) h = (h ^ ((d >> (8 * k)) & 0xff)) * 0x100000001b3ull;
    });
    return h;
}

void SnapshotParams() {
    int kept = 0, want = 0;
    EachAip([&](int i) {
        ++want;
        g_snap[i] = false;
        const std::string name = AipName(i), copy = "Melange.Keep." + name;
        const uintptr_t from = eng::Lookup(name.c_str());
        if (!from || !(g_before[i] = Digest(from))) return;
        uintptr_t to = eng::Lookup(copy.c_str());
        if (!to) {
            if (eng::AddResource(copy.c_str(), from, 0, 0) != 0) return;
            to = eng::Lookup(copy.c_str());
        } else if (!RawCopy(to, from)) {
            return;
        }
        g_snap[i] = to && Digest(to) == g_before[i];
        kept += g_snap[i] ? 1 : 0;
    });
    int missing = 0;
    const uint64_t f = FoldAip(&missing);
    if (kept != want) LOG_WARN("[cpu] AIParams: only %d of %d containers could be kept", kept, want);
    LOG_INFO("[cpu] AIParams kept at the match start: %d of %d containers, digest %016llx", kept, want, static_cast<unsigned long long>(f));
}

void RestoreParams() {
    int changed = 0, bad = 0;
    EachAip([&](int i) {
        if (!g_snap[i]) return;
        const std::string name = AipName(i);
        const uintptr_t at = eng::Lookup(name.c_str()), from = eng::Lookup(("Melange.Keep." + name).c_str());
        if (!at || !from || Digest(at) == g_before[i]) return;
        ++changed;
        const bool ok = i < 32 ? RawCopyToWorm(i, from) : RawCopy(at, from);
        if (!ok || Digest(eng::Lookup(name.c_str())) != g_before[i]) ++bad;
    });
    int missing = 0;
    const uint64_t f = FoldAip(&missing);
    LOG_INFO("[cpu] AIParams put back at the match end: %d changed, %d failed, digest %016llx", changed, bad, static_cast<unsigned long long>(f));
}

// ---- the stock fallback
void SetFlag(int team, bool on) {
    Was& w = g_was[team];
    uint8_t ai = 0, level = 0;
    if (!w.held && RawTeamRead(team, &ai, &level)) w = {true, ai, level};
    const Team& x = g_s.t[team];
    const int cpu = on ? StockLevel(x.level) : 0;
    const bool ok = RawTeamWrite(team, on ? 1 : 0, static_cast<uint8_t>(cpu), on);
    if (on) {
        LOG_INFO("[cpu] fallback on: team %d turn %u level %d plays as CPU%d, simT=%u%s", team, g_s.Turn() + 1, x.level, cpu, Clock(), ok ? "" : " (WRITE FAILED)");
    } else {
        LOG_INFO("[cpu] fallback off: team %d turn %u, its pilot plays again, simT=%u%s", team, g_s.Turn() + 1, Clock(), ok ? "" : " (WRITE FAILED)");
    }
    jlog::Rec("cpu", ok ? jlog::Level::Info : jlog::Level::Error, on ? "fallback_on" : "fallback_off")
        .Int("team", team).Uint("turn", g_s.Turn() + 1).Int("cpu", cpu).Bool("ok", ok);
}

void __fastcall HkActivate(uintptr_t entity, void*, uint32_t on) {
    if (g_on && (on & 0xff) && Rd<uintptr_t>(kActiveEntity) != entity) {
        int slot = -1;
        const int team = RawWormTeam(entity, &slot);
        uint8_t ai = 0, level = 0;
        if (team >= 0) RawTeamRead(team, &ai, &level);
        const Flip f = g_s.OnActivate(team, ai != 0);
        if (f != Flip::None) SetFlag(team, f == Flip::On);
    }
    g_activate.thiscall<void>(entity, on);
}

// ---- messages (Path::Post: applied, the same on every machine)
void OnTurnStarted(const bus::MessageView&, void*) {
    g_s.OnTurnStarted();
    g_turnTick = sim::Tick();
    const int c = g_s.Current();
    if (c < 0) return;
    const Team& x = g_s.t[c];
    LOG_INFO("[cpu] turn %u team %d starts: %s%s owner %s simT=%u", g_s.Turn(), c, x.roster ? "computer" : x.taken ? "computer (seat)" : "human",
             x.flipped ? ", stock AI" : "", x.player.c_str(), Clock());
}
void OnTimedOut(const bus::MessageView& m, void*) {
    if (m.caller == kTimerPost) g_s.OnTimedOut();
}
void OnDisable(const bus::MessageView&, void*) { g_s.OnInputDisabled(); }
void OnTurnEnded(const bus::MessageView&, void*) {
    const TurnEnd e = g_s.OnTurnEnded();
    if (e.team < 0) return;
    LOG_INFO("[cpu] turn %u team %d ended: inputs=%u idle=%u dead=%d simT=%u%s", g_s.Turn(), e.team, e.inputs, e.idleTurns, e.dead ? 1 : 0, Clock(),
             e.newlyMarked ? ": the stock AI plays its next turn" : "");
}
bool g_saidInput = false;
void OnInput(const bus::MessageView& m, void* axis) {
    // A turn the takeover ended: what its player sent past that end reached some machines and not others.
    if (takeover::DropsInputs()) return bus::DropCurrent();
    if (m.caller >= kScriptFrom && m.caller < kScriptTo) return;
    if (axis) {
        int32_t v[2] = {0, 0};
        const bool a = m.Get(8, v[0]);
        m.Get(12, v[1]);
        // -0.0f counts as 0
        if (!a || ((v[0] & 0x7fffffff) == 0 && (v[1] & 0x7fffffff) == 0)) return;
    }
    if (!g_saidInput) {
        g_saidInput = true;
        LOG_INFO("[cpu] first input of the match: %s from %08x", m.name, static_cast<unsigned>(m.caller));
    }
    g_s.OnInput();
}
void OnAlive(const bus::MessageView& m, void*) {
    if (takeover::DropsInputs()) return;
    uintptr_t p = 0;
    char text[16] = {};
    if (!m.Get(8, p) || !p) return;
    for (size_t i = 0; i + 1 < sizeof text; ++i)
        if (!mem::SafeRead(p + i, text + i, 1) || !text[i]) break;
    int team = -1;
    const size_t n = strnlen(text, sizeof text);
    const auto r = std::from_chars(text, text + n, team);
    if (r.ec != std::errc() || r.ptr != text + n) return;
    const Alive a = g_s.OnPilotAlive(team);
    if (a == Alive::Ignored) return;
    LOG_INFO("[cpu] alive: team %d turn %u simT=%u: %s", team, g_s.Turn(), Clock(),
             a == Alive::NotOwner    ? "refused, the turn is not its player's"
             : a == Alive::Cancelled ? "its pending switch to the stock AI is cancelled"
                                     : "its pilot plays from its next turn");
}

void Contrib(wormsign::Hasher& h, uint32_t, void*) {
    uint8_t b[State::kHashBytes];
    h.Bytes(b, g_s.HashBytes(b, sizeof b));
}

void Sub(const char* name, bus::Handler fn, void* user = nullptr) {
    const bus::MsgId id = bus::IdOf(name);
    const bus::SubId s = id != bus::kInvalidId ? bus::Subscribe(id, bus::Path::Post, fn, user) : 0;
    if (s) g_subs.push_back(s);
    else LOG_WARN("[cpu] no message %s", name);
}

// ---- the test verbs
void OnTick(uint32_t tick, void*) {
    if (!g_on || g_hurtTeam < 0 || g_s.Current() != g_hurtTeam || !g_s.Turn() || tick != g_turnTick + g_hurtTicks) return;
    const int team = g_hurtTeam;
    g_hurtTeam = -1;
    const uintptr_t e = Rd<uintptr_t>(kActiveEntity);
    const bool ok = e && RawDamage(e, 10);
    LOG_WARN("[cpu] test: cpu.hurt: the active worm of team %d takes 10 points at tick %u%s", team, tick, ok ? "" : " FAILED");
}
// cpu.hurt <team> <ticks>: that many ticks after <team>'s next turn start its active worm takes 10 points of damage, which
// ends the turn. Needs [Testing] Enabled=1 and must be given on every machine of the match, before that turn.
bool VerbHurt(std::string_view args, void*) {
    int team = -1, ticks = 0;
    if (sscanf_s(std::string(args).c_str(), "%d %d", &team, &ticks) != 2 || team < 0 || team >= kTeams || ticks < 1) return false;
    if (!config::GetBool("Testing", "Enabled", false) || !g_on || !mem::Expect(kAddDamage, {0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68, 0x3e, 0x6c, 0x7d})) {
        LOG_ERROR("[cpu] test: cpu.hurt needs [Testing] Enabled=1 and a match with a roster");
        return false;
    }
    if (g_s.Current() == team) {
        LOG_ERROR("[cpu] test: cpu.hurt must be given before team %d's turn, not in it", team);
        return false;
    }
    g_hurtTeam = team;
    g_hurtTicks = static_cast<uint32_t>(ticks);
    if (!g_tickHook) g_tickHook = sim::AddTickHook(&OnTick, nullptr);
    LOG_WARN("[cpu] test: cpu.hurt is set for team %d, %d ticks into its next turn", team, ticks);
    return true;
}
bool VerbAlive(std::string_view args, void*) {
    const char* why = "";
    const int team = atoi(std::string(args).c_str());
    const bool ok = PostAlive(team, &why);
    LOG_INFO("[cpu] verb cpu.alive %d: %s", team, ok ? "posted" : why);
    return ok;
}
bool VerbStatus(std::string_view, void*) {
    const uint8_t* e = reinterpret_cast<const uint8_t*>(kActivate);
    LOG_INFO("[teams] cpu.status: Activate at %08x holds %02x %02x %02x %02x %02x (vanilla 6a ff 64 a1 00)", static_cast<unsigned>(kActivate), e[0], e[1], e[2], e[3], e[4]);
    if (!g_on) {
        LOG_INFO("[teams] cpu.status: no roster in this match (hook %s, %zu subscriptions)", g_activate ? "IN" : "out", g_subs.size());
        return true;
    }
    LOG_INFO("[cpu] status: turn %u team %d, engine %s, %zu subscriptions", g_s.Turn(), g_s.Current(), g_engineOk ? "ok" : "unknown", g_subs.size());
    for (int i = 0; i < kTeams; ++i) {
        const Team& x = g_s.t[i];
        uint8_t ai = 0, level = 0;
        if (!x.plays || !RawTeamRead(i, &ai, &level)) continue;
        LOG_INFO("[cpu] status: team %d roster=%d taken=%d level=%d owner=%s player=%s inputs=%u idle=%u marked=%d stock=%d engine +6e=%u +74=%u here=%d", i,
                 x.roster, x.taken, x.level, x.owner.c_str(), x.player.c_str(), x.inputs, x.idleTurns, x.marked, x.flipped, ai, level, PilotHere(i) ? 1 : 0);
    }
    int missing = 0;
    const uint64_t f = FoldAip(&missing);
    LOG_INFO("[cpu] status: AIParams digest %016llx (%d missing)", static_cast<unsigned long long>(f), missing);
    return true;
}

bool EngineOk() {
    return mem::Expect(kActivate, {0x6a, 0xff, 0x64, 0xa1, 0, 0, 0, 0, 0x68, 0x0e, 0x6c, 0x7d, 0x00, 0x50}) &&
           mem::Expect(kTeamEdit, {0x6a, 0xff, 0x68, 0x80, 0xff, 0x7c, 0x00}) && mem::Expect(kAipEdit, {0x6a, 0xff, 0x68, 0x80, 0xff, 0x7c, 0x00}) &&
           mem::Expect(kUnlock, {0x56, 0x8b, 0xf1, 0x8b, 0x06, 0x85, 0xc0}) && mem::Expect(kCopy, {0x53, 0x55, 0x56, 0x57, 0x8b, 0xf9}) &&
           mem::Expect(kCloneCpu, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8}) && mem::Expect(kTeamData, {0x56, 0x8b, 0x74, 0x24, 0x08}) &&
           mem::Expect(kWormData, {0x56, 0x8b, 0x74, 0x24, 0x08});
}

void Remove() {
    g_on = false;
    for (const bus::SubId s : g_subs) bus::Unsubscribe(s);
    g_subs.clear();
    if (g_contrib) wormsign::RemoveContributor(g_contrib);
    g_contrib = 0;
    if (g_tickHook) sim::RemoveTickHook(g_tickHook);
    g_tickHook = 0;
    g_hurtTeam = -1;
    g_saidInput = false;
    g_activate = {};
    g_s.Reset();
    g_stock = false;
}
}  // namespace

void Install() {
    RegisterSim();
    testcmd::Register("cpu.status", &VerbStatus);
    testcmd::Register("cpu.alive", &VerbAlive);
    testcmd::Register("cpu.hurt", &VerbHurt);
}

void OnRoster(const Roster& r) {
    Remove();
    if (!r.ok) return;
    g_s.Reset();
    int ai = 0;
    for (int i = 0; i < r.n && i < static_cast<int>(std::size(r.slots)); ++i) {
        Team& x = g_s.t[i];
        const RosterSlot& s = r.slots[i];
        x.plays = true;
        x.roster = s.ai;
        x.level = s.level;
        x.persona = s.persona;
        x.seed = s.seed;
        x.owner = x.player = s.player;
        ai += s.ai ? 1 : 0;
        if (s.ai) LOG_INFO("[cpu] team %d level %d persona %s owner %s seed %lld", i, s.level, s.persona.c_str(), s.player.c_str(), static_cast<long long>(s.seed));
    }
    g_stock = r.stock;
    g_slots = w32::Mode();
    for (Was& w : g_was) w = {};
    for (bool& b : g_snap) b = false;
    g_engineOk = EngineOk();
    // [CpuTest] StockRoster: the game's own AI has the teams already; there is nothing to fall back from.
    if (g_engineOk && !g_stock) SnapshotParams();
    if (g_engineOk) {
        auto h = safetyhook::create_inline(reinterpret_cast<void*>(kActivate), reinterpret_cast<void*>(&HkActivate));
        if (h) g_activate = std::move(h);
    }
    if (!g_activate) LOG_ERROR("[cpu] the Activate hook is NOT in: this machine cannot tell whose turn it is or play the fallback");

    Sub("GameLogic.Turn.Started", &OnTurnStarted);
    Sub("GameLogic.Turn.Ended", &OnTurnEnded);
    Sub("Timer.TurnTimedOut", &OnTimedOut);
    Sub("Net.DisableAllInput", &OnDisable);
    size_t n = 0;
    const InputName* in = Inputs(&n);
    static char axis;
    for (size_t i = 0; i < n; ++i) Sub(in[i].name, &OnInput, in[i].axis ? &axis : nullptr);
    // Registered at the first roster match, not at start-up: the message table of every other match is as it was.
    g_aliveId = lua50::Lookup(kAliveMessage);
    if (g_aliveId == bus::kInvalidId && lua50::Register(kAliveMessage)) g_aliveId = lua50::Lookup(kAliveMessage);
    if (g_aliveId != bus::kInvalidId) {
        if (const bus::SubId s = bus::Subscribe(g_aliveId, bus::Path::Post, &OnAlive)) g_subs.push_back(s);
    } else {
        LOG_ERROR("[cpu] %s could not be registered", kAliveMessage);
    }
    g_contrib = wormsign::AddContributor("melange.cpu", &Contrib, nullptr);
    g_on = true;
    LOG_INFO("[cpu] installed for this match: %d AI team(s), Activate hook %s, %zu subscriptions, %s id %04x%s", ai, g_activate ? "in" : "OUT", g_subs.size(),
             kAliveMessage, g_aliveId, g_stock ? ", [CpuTest] StockRoster" : "");
}

void OnVmClosed() {
    if (!g_on) return;
    for (int i = 0; i < kTeams; ++i)
        if (g_was[i].held) {
            uint8_t ai = 0, level = 0;
            if (RawTeamRead(i, &ai, &level) && (ai != g_was[i].ai || level != g_was[i].level)) RawTeamWrite(i, g_was[i].ai, g_was[i].level, false);
        }
    if (g_engineOk && !g_stock) RestoreParams();
    Remove();
    LOG_INFO("[cpu] removed: the match VM closed");
}

bool Active() { return g_on; }
const State& Facts() { return g_s; }
bool Computer(int team) { return g_on && g_s.Valid(team) && g_s.t[team].Computer(); }

bool PlaysHere(int team) {
    if (!Computer(team) || g_stock) return false;
    if (wum::Phase() == wum::SessionPhase::None) return true;
    const uintptr_t ns = wum::NetService();
    for (int i = 0, n = ns ? wum::PlayerCount(ns) : 0; i < n && i < 16; ++i) {
        const uintptr_t p = wum::PlayerAt(ns, i);
        if (p && Rd<uint8_t>(p + wum::off::PlayerIsLocal) != 0 && eng::XStringValue(p + 0x14) == g_s.t[team].player) return true;
    }
    return false;
}
bool Stock() { return g_on && g_stock; }
bool Fallback(int team) { return g_on && Computer(team) && g_s.FallbackTurn(team); }

bool PilotHere(int team) {
    if (!Computer(team) || g_stock) return false;
    if (wum::Phase() == wum::SessionPhase::None) return true;
    return team == g_s.Current() && wum::CurrentPlayerIsLocal() == wum::Tri::Yes;
}

bool PostAlive(int team, const char** why) {
    if (!g_on || g_aliveId == bus::kInvalidId) return *why = "no roster in this match", false;
    if (!Computer(team)) return *why = "not a computer's team", false;
    const int cur = g_s.Current();
    if (cur < 0 || g_s.t[cur].player != g_s.t[team].player) return *why = "the turn is not its player's", false;
    // The engine sends what a machine posts only in that player's own turn, until Net.DisableAllInput; a post outside is
    // applied here alone and desyncs the match.
    if (wum::Phase() != wum::SessionPhase::None) {
        if (wum::CurrentPlayerIsLocal() != wum::Tri::Yes) return *why = "another machine's turn", false;
        if (Rd<uint8_t>(Rd<uintptr_t>(0x95cc20) + 0x33d) != 1) return *why = "the engine does not send now", false;
    }
    if (Rd<uint8_t>(Rd<uintptr_t>(0x95b2a4) + 0xe9) != 0) return *why = "paused", false;
    // Past the first 8 bytes: Wormsign's input capture hooks this function.
    if (!mem::Expect(kSendStr + 8, {0x68, 0x28, 0x2b, 0x7d, 0x00, 0x50, 0x64, 0x89})) return *why = "unavailable", false;
    char text[8];
    snprintf(text, sizeof text, "%d", team);
    wormsign::inject::EngineString s(text);
    if (!s.Ok() || !RawSendStr(g_aliveId, s.Arg(), (Clock() / 20 + 1) * 20)) return *why = "the post failed", false;
    return true;
}

void Take(int team, int level, const std::string& persona, int64_t seed, const std::string& player) {
    if (!g_on) return;
    g_s.Take(team, level, persona, seed, player);
    LOG_INFO("[cpu] takeover: team %d level %d player %s turn %u", team, level, player.c_str(), g_s.Turn());
}
void Move(int team, const std::string& player) {
    if (!g_on) return;
    g_s.Move(team, player);
    LOG_INFO("[cpu] takeover: team %d plays on at level %d for player %s turn %u", team, g_s.t[team].level, player.c_str(), g_s.Turn());
}
void GiveBack(int team) {
    if (!g_on) return;
    g_s.GiveBack(team);
    LOG_INFO("[cpu] reclaim: team %d turn %u", team, g_s.Turn());
}

}  // namespace melange::teams::cpu
