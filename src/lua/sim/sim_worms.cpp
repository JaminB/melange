// wum.sim.worm / worms / land and the worm anchor set. No engine addresses here: the Backend is the game (WormAnchor
// module) or the self-test's fake. Lua 5.0 rules: the trampolines keep only plain data alive and raise through
// Raise() after every helper has returned.
#include "lua/sim/sim_worms.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/log.h"
#include "lua/sim/bridge_internal.h"
#include "lua/sim/sim_melee.h"
#include "melange/sim.h"

namespace melange::simworms {
namespace {
namespace l5 = lua50;
Backend* g_backend = nullptr;
AnchorFn g_observer = nullptr;
void* g_observerUser = nullptr;
char g_err[160];

void Notify(int slot, bool on, bool released) {
    if (g_observer) g_observer(slot, on, released, g_observerUser);
}

struct AnchorState {
    bool anchored = false;   // worm:anchor(true) was called and not undone
    bool pinned = false;     // the pin is still applied (false once the water reached it or the worm died)
    float pin[3] = {0, 0, 0};
};
AnchorState g_anchors[kMaxSlots];

// Scripted kills: 0 none, 1 posted (Worm.KillNow sent), 2 dying (the engine's TimeToDie ran for it), 3 completed
// (sim.wormKilled raised). A posted kill the engine never confirms within kKillConfirmTicks is dropped (stage 0).
struct KillState {
    uint8_t stage = 0;
    KillOpts opts;
    uint32_t tick = 0;
};
KillState g_kills[kMaxSlots];
KillFn g_killObserver = nullptr;
void* g_killUser = nullptr;

// Anchor inputs swallowed since the last tick hook (sim.anchorInput), and this match's count and fold of them.
struct QueuedInput {
    uint8_t slot;
    AnchorInput input;
    uint32_t tick;
};
QueuedInput g_inputs[kAnchorInputCap];
int g_inputCount = 0;
uint32_t g_inputTotal = 0, g_inputFold = 2166136261u, g_inputDropped = 0;

void FoldInput(const QueuedInput& q) {
    const uint8_t b[6] = {q.slot, static_cast<uint8_t>(q.input), static_cast<uint8_t>(q.tick),
                          static_cast<uint8_t>(q.tick >> 8), static_cast<uint8_t>(q.tick >> 16),
                          static_cast<uint8_t>(q.tick >> 24)};
    for (uint8_t c : b) g_inputFold = (g_inputFold ^ c) * 16777619u;
}
// Scripted damage per slot (worm:damage), cleared with the match.
DamageLedger g_damage[kMaxSlots];
// WormDataContainer +0xec bit 4: "waiting to die" (0x5a70e0, set with health 0 when damage or Worm.KillNow kills it).
constexpr uint32_t kWaitingToDie = 0x4;
// Move scales in permille (0.18): sim state, changed only by sim-script calls.
struct MoveState {
    uint16_t walk = kMoveMax, jump = kMoveMax;
};
MoveState g_moves[kMaxSlots];

// A slot of this match: 0 to Slots() - 1 (15, or 31 in a 32-slot match).
bool ValidSlot(int slot) { return slot >= 0 && slot < Slots(); }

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

// The methods live in one shared table per match VM (the worm tables' metatable, kept in the registry under
// kMethodsKey), so wum.sim.worm allocates one small table per call. They are called as w:fn(...): the slot is read
// from self.slot. -1 when self is not a worm table (the caller raises).
constexpr const char kMethodsKey[] = "melange.simworms.methods";

int SlotOf(l5::State* L) {
    const auto& a = l5::A();
    if (a.type(L, 1) != l5::kTTable) return -1;
    const int top = a.gettop(L);
    a.pushstring(L, "slot");
    a.rawget(L, 1);
    int slot = -1;
    if (a.isnumber(L, -1)) {
        const float f = a.tonumber(L, -1);
        if (std::floor(f) == f && f >= 0 && f < Slots()) slot = static_cast<int>(f);
    }
    a.settop(L, top);
    return slot;
}

// For w.fn() (no self) or a self whose slot is not 0..Slots()-1.
int BadSelf(l5::State* L) {
    snprintf(g_err, sizeof g_err, "worm methods take the worm table: call them as w:name()");
    return Raise(L);
}

bool ReadSlot(int slot, WormInfo* w) { return g_backend && ValidSlot(slot) && g_backend->Read(slot, w); }

int Push3(l5::State* L, const float v[3]) {
    const auto& a = l5::A();
    a.pushnumber(L, v[0]);
    a.pushnumber(L, v[1]);
    a.pushnumber(L, v[2]);
    return 3;
}

int __cdecl LPos(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    return Push3(L, w.pos);
}

int __cdecl LVel(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    return Push3(L, w.vel);
}

int __cdecl LAlive(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    const bool ok = ReadSlot(slot, &w);
    l5::A().pushboolean(L, ok && Alive(w));
    return 1;
}

int __cdecl LActive(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    const bool ok = ReadSlot(slot, &w);
    l5::A().pushboolean(L, ok && w.active);
    return 1;
}

int __cdecl LTeam(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    l5::A().pushnumber(L, static_cast<float>(w.team));
    l5::A().pushnumber(L, static_cast<float>(w.posInTeam));
    return 2;
}

int __cdecl LHealth(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    l5::A().pushnumber(L, static_cast<float>(w.health));
    return 1;
}

int __cdecl LState(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    l5::A().pushnumber(L, static_cast<float>(w.state));
    return 1;
}

int __cdecl LYaw(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    l5::A().pushnumber(L, w.yaw);
    return 1;
}

int __cdecl LWeapon(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    l5::A().pushnumber(L, static_cast<float>(w.weapon));
    return 1;
}

int __cdecl LName(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    l5::A().pushstring(L, w.name);
    return 1;
}

int __cdecl LAnchor(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    const auto& a = l5::A();
    const int i = 2;
    const int t = a.type(L, i);
    bool on = true;
    if (t == l5::kTBoolean) on = a.toboolean(L, i) != 0;
    else if (t != l5::kTNone && t != l5::kTNil) {
        snprintf(g_err, sizeof g_err, "worm:anchor(on): on must be a boolean");
        return Raise(L);
    }
    const char* why = nullptr;
    if (!Anchor(slot, on, &why)) return NilReason(L, why ? why : "failed");
    a.pushboolean(L, 1);
    return 1;
}

int __cdecl LAnchored(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    l5::A().pushboolean(L, Anchored(slot));
    l5::A().pushboolean(L, Pinned(slot));
    return 2;
}

int __cdecl LPin(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    float p[3];
    if (!PinOf(slot, p)) return NilReason(L, "not anchored");
    return Push3(L, p);
}

// worm:kill([{explode=, grave=, throes=}]) -> true | nil, reason
int __cdecl LKill(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    const auto& a = l5::A();
    KillOpts o;
    const int t = a.type(L, 2);
    if (t == l5::kTTable) {
        a.pushstring(L, "explode");
        a.rawget(L, 2);
        const int te = a.type(L, -1);
        if (te == l5::kTBoolean) o.explode = a.toboolean(L, -1) != 0;
        a.settop(L, 2);
        a.pushstring(L, "grave");
        a.rawget(L, 2);
        const int tg = a.type(L, -1);
        if (tg == l5::kTBoolean) o.grave = a.toboolean(L, -1) != 0;
        a.settop(L, 2);
        a.pushstring(L, "throes");
        a.rawget(L, 2);
        const int tt = a.type(L, -1);
        float th = 0;
        if (tt == l5::kTNumber) th = a.tonumber(L, -1);
        a.settop(L, 2);
        const bool badE = te != l5::kTNil && te != l5::kTBoolean, badG = tg != l5::kTNil && tg != l5::kTBoolean;
        const bool badT = tt != l5::kTNil && (tt != l5::kTNumber || std::floor(th) != th || th < 1 || th > kMaxThroes);
        if (badE || badG || badT) {
            snprintf(g_err, sizeof g_err, "worm:kill(opts): explode and grave are booleans, throes an integer 1..%u",
                     static_cast<unsigned>(kMaxThroes));
            return Raise(L);
        }
        if (tt == l5::kTNumber) o.throes = static_cast<uint32_t>(th);
    } else if (t != l5::kTNone && t != l5::kTNil) {
        snprintf(g_err, sizeof g_err, "worm:kill(opts): opts must be a table");
        return Raise(L);
    }
    const char* why = nullptr;
    if (!Kill(slot, o, &why)) return NilReason(L, why ? why : "failed");
    a.pushboolean(L, 1);
    return 1;
}

// worm:damage(points[, {show = bool}]) -> newHealth | nil, reason
int __cdecl LDamage(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    const auto& a = l5::A();
    const float f = a.type(L, 2) == l5::kTNumber ? a.tonumber(L, 2) : -1.f;
    if (!(std::floor(f) == f) || f < 0 || f > static_cast<float>(kMaxDamagePoints)) {
        snprintf(g_err, sizeof g_err, "worm:damage(points[, opts]): points must be an integer 0..%u",
                 static_cast<unsigned>(kMaxDamagePoints));
        return Raise(L);
    }
    bool show = false;
    const int t = a.type(L, 3);
    if (t == l5::kTTable) {
        a.pushstring(L, "show");
        a.rawget(L, 3);
        const int ts = a.type(L, -1);
        if (ts == l5::kTBoolean) show = a.toboolean(L, -1) != 0;
        a.settop(L, 3);
        if (ts != l5::kTNil && ts != l5::kTBoolean) {
            snprintf(g_err, sizeof g_err, "worm:damage(points, opts): opts.show must be a boolean");
            return Raise(L);
        }
    } else if (t != l5::kTNone && t != l5::kTNil) {
        snprintf(g_err, sizeof g_err, "worm:damage(points, opts): opts must be a table");
        return Raise(L);
    }
    uint16_t hp = 0;
    const char* why = nullptr;
    if (!Damage(slot, static_cast<uint32_t>(f), show, &hp, &why)) return NilReason(L, why ? why : "failed");
    a.pushnumber(L, static_cast<float>(hp));
    return 1;
}

// worm:aim() -> pitch, yaw, dx, dy, dz
int __cdecl LAim(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, "no worm");
    float d[3];
    AimDir(w.pitch, w.yaw, d);
    const auto& a = l5::A();
    a.pushnumber(L, w.pitch);
    a.pushnumber(L, w.yaw);
    return 2 + Push3(L, d);
}

// worm:moveScale([walk[, jump]]) -> walk, jump (no arguments: read; nil keeps that scale)
int __cdecl LMoveScale(l5::State* L) {
    const int slot = SlotOf(L);
    if (slot < 0) return BadSelf(L);
    const auto& a = l5::A();
    uint16_t walk = kMoveMax, jump = kMoveMax;
    MoveScaleOf(slot, &walk, &jump);
    const int tw = a.type(L, 2), tj = a.type(L, 3);
    const bool hasW = tw != l5::kTNone && tw != l5::kTNil, hasJ = tj != l5::kTNone && tj != l5::kTNil;
    if (hasW || hasJ) {
        const uint16_t nw = !hasW ? walk : tw == l5::kTNumber ? MovePermille(a.tonumber(L, 2)) : 0;
        const uint16_t nj = !hasJ ? jump : tj == l5::kTNumber ? MovePermille(a.tonumber(L, 3)) : 0;
        if (!nw || !nj) {
            snprintf(g_err, sizeof g_err, "worm:moveScale(walk, jump): each scale is a number from 0.1 to 1 (or nil to keep it)");
            return Raise(L);
        }
        const char* why = nullptr;
        if (!SetMoveScale(slot, nw, nj, &why)) return NilReason(L, why ? why : "failed");
        walk = nw;
        jump = nj;
    } else {
        WormInfo w;
        if (!ReadSlot(slot, &w)) return NilReason(L, g_backend ? "no worm" : "unavailable");
    }
    a.pushnumber(L, static_cast<float>(walk) / 1000.0f);
    a.pushnumber(L, static_cast<float>(jump) / 1000.0f);
    return 2;
}

// Pushes the shared method table (also the worm tables' metatable, __index = itself), building it on first use in
// this VM. The registry dies with the VM, so nothing needs freeing at match end.
void PushMethods(l5::State* L) {
    const auto& a = l5::A();
    a.pushstring(L, kMethodsKey);
    a.rawget(L, l5::kRegistry);
    if (a.type(L, -1) == l5::kTTable) return;
    a.settop(L, a.gettop(L) - 1);
    static const struct {
        const char* name;
        l5::CFunction fn;
    } kMethods[] = {{"pos", &LPos},       {"vel", &LVel},       {"alive", &LAlive},   {"active", &LActive},
                    {"team", &LTeam},     {"health", &LHealth}, {"state", &LState},   {"yaw", &LYaw},
                    {"weapon", &LWeapon}, {"name", &LName},     {"anchor", &LAnchor}, {"anchored", &LAnchored},
                    {"pin", &LPin},       {"kill", &LKill},     {"aim", &LAim},       {"damage", &LDamage},
                    {"moveScale", &LMoveScale}};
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
    // Shared by every mod in the VM: getmetatable(w) answers "worm" and setmetatable(w, ...) raises, so no mod can
    // change another's methods.
    a.pushstring(L, "__metatable");
    a.pushstring(L, "worm");
    a.rawset(L, t);
    a.pushstring(L, kMethodsKey);
    a.pushvalue(L, t);
    a.rawset(L, l5::kRegistry);
}
}  // namespace

void SetBackend(Backend* b) { g_backend = b; }

Backend* GetBackend() { return g_backend; }
void SetAnchorObserver(AnchorFn fn, void* user) {
    g_observer = fn;
    g_observerUser = user;
}

bool Alive(const WormInfo& w) {
    return w.active && w.health > 0 && w.state != kDeathThroes && w.state != kDrownFloat;
}

bool Anchor(int slot, bool on, const char** why) {
    if (!ValidSlot(slot)) {
        if (why) *why = "no worm";
        return false;
    }
    AnchorState& s = g_anchors[slot];
    if (!on) {
        const bool was = s.anchored;
        if (was && g_backend) {
            WormInfo w;
            if (g_backend->Read(slot, &w)) g_backend->Write(slot, w.pos, w.vel, 0, kNailFlags);
        }
        s = AnchorState{};
        if (was) Notify(slot, false, false);
        return true;
    }
    WormInfo w;
    if (!g_backend) {
        if (why) *why = "unavailable";
        return false;
    }
    if (!g_backend->Read(slot, &w)) {
        if (why) *why = "no worm";
        return false;
    }
    if (!Alive(w)) {
        if (why) *why = "dead";
        return false;
    }
    if (s.anchored) return true;  // keeps its first pin
    s.anchored = s.pinned = true;
    memcpy(s.pin, w.pos, sizeof s.pin);
    Repin(slot);
    Notify(slot, true, false);
    return true;
}

bool Anchored(int slot) { return ValidSlot(slot) && g_anchors[slot].anchored; }
bool Pinned(int slot) { return ValidSlot(slot) && g_anchors[slot].pinned; }

bool PinOf(int slot, float out[3]) {
    if (!Anchored(slot)) return false;
    memcpy(out, g_anchors[slot].pin, 12);
    return true;
}

void Repin(int slot) {
    if (!ValidSlot(slot) || !g_backend) return;
    AnchorState& s = g_anchors[slot];
    if (!s.anchored || !s.pinned) return;
    WormInfo w;
    if (!g_backend->Read(slot, &w)) return;
    if (w.state == kDeathThroes || w.state == kDrownFloat) {
        // The engine owns the worm from here: it sinks or lies where it died. Its drowning check reads the pinned
        // position, so a worm the water rises over enters DrownFloat on its own (verified in game, 2026-10-24).
        s.pinned = false;
        Notify(slot, false, true);
        return;
    }
    static const float kZero[3] = {0, 0, 0};
    g_backend->Write(slot, s.pin, kZero, kNailFlags, 0);
}

void RepinAll() {
    for (int i = 0, n = Slots(); i < n; ++i)
        if (g_anchors[i].anchored && g_anchors[i].pinned) Repin(i);
}

void ResetMatch() {
    for (auto& s : g_anchors) s = AnchorState{};
    for (auto& k : g_kills) k = KillState{};
    g_inputCount = 0;
    g_inputTotal = g_inputDropped = 0;
    g_inputFold = 2166136261u;
    for (auto& d : g_damage) d = DamageLedger{};
    for (auto& m : g_moves) m = MoveState{};
}

const char* AnchorInputName(AnchorInput in) {
    switch (in) {
    case AnchorInput::Jump: return "jump";
    case AnchorInput::Backflip: return "backflip";
    case AnchorInput::Forward: return "forward";
    case AnchorInput::Back: return "back";
    case AnchorInput::Fire: return "fire";
    default: return nullptr;
    }
}

bool QueueAnchorInput(int slot, AnchorInput in) {
    if (!AnchorInputName(in) || !Pinned(slot)) return false;
    if (g_inputCount >= kAnchorInputCap) {
        if (!g_inputDropped++)
            LOG_WARN("[worms] more than %d anchor inputs in one tick: the rest are dropped (tick %u)", kAnchorInputCap,
                     sim::Tick());
        return false;
    }
    const QueuedInput q{static_cast<uint8_t>(slot), in, sim::Tick()};
    g_inputs[g_inputCount++] = q;
    ++g_inputTotal;
    FoldInput(q);
    return true;
}

int DispatchAnchorInputs() {
    if (!g_inputCount) return 0;
    QueuedInput local[kAnchorInputCap];
    const int n = g_inputCount;
    memcpy(local, g_inputs, sizeof(QueuedInput) * n);
    g_inputCount = 0;
    using simbridge::Arg;
    for (int i = 0; i < n; ++i) {
        const Arg args[3] = {{Arg::Num, static_cast<float>(local[i].slot), nullptr},
                             {Arg::Str, 0, AnchorInputName(local[i].input)},
                             {Arg::Num, static_cast<float>(local[i].tick), nullptr}};
        simbridge::DispatchArgs("sim.anchorInput", args, 3);
    }
    return n;
}

uint32_t AnchorInputCount() { return g_inputTotal; }

// sin and cos from IEEE basic operations only (+, -, *, floor), so the result does not depend on the C runtime's
// transcendental code paths (CPU-dispatched in the UCRT): bit-identical on every peer that runs this build.
double DetSin(double x) {
    constexpr double kPi = 3.14159265358979323846, kTwoPi = 2 * kPi, kHalfPi = kPi / 2;
    double r = x - std::floor(x / kTwoPi + 0.5) * kTwoPi;  // [-pi, pi]
    if (r > kHalfPi) r = kPi - r;
    else if (r < -kHalfPi) r = -kPi - r;
    const double r2 = r * r;
    // Taylor to r^15: the error is below 3e-12 on [-pi/2, pi/2], far under float precision.
    double p = 1.0 / 1307674368000.0;
    p = p * -r2 + 1.0 / 6227020800.0;
    p = p * -r2 + 1.0 / 39916800.0;
    p = p * -r2 + 1.0 / 362880.0;
    p = p * -r2 + 1.0 / 5040.0;
    p = p * -r2 + 1.0 / 120.0;
    p = p * -r2 + 1.0 / 6.0;
    return r - r * r2 * p;
}
double DetCos(double x) { return DetSin(x + 3.14159265358979323846 / 2); }

void AimDir(float pitch, float yaw, float out[3]) {
    const double cp = DetCos(pitch);
    out[0] = static_cast<float>(DetSin(yaw) * cp);
    out[1] = static_cast<float>(DetSin(pitch));
    out[2] = static_cast<float>(DetCos(yaw) * cp);
}

bool Kill(int slot, const KillOpts& o, const char** why) {
    if (!ValidSlot(slot)) return *why = "no worm", false;
    if (!g_backend) return *why = "unavailable", false;
    // Inside the engine's strike loop the death would run under the hit records it is iterating: next tick.
    if (simmelee::InHit()) return *why = "in hit", false;
    WormInfo w;
    if (!g_backend->Read(slot, &w)) return *why = "no worm", false;
    if (w.state == kDrownFloat) return *why = "drowning", false;
    if (!Alive(w) || g_kills[slot].stage) return *why = "dead", false;
    KillState& k = g_kills[slot];
    k.opts = o;
    if (k.opts.throes < 1) k.opts.throes = 1;
    if (k.opts.throes > kMaxThroes) k.opts.throes = kMaxThroes;
    k.tick = sim::Tick();
    k.stage = 1;
    if (!g_backend->Kill(slot)) {
        k = KillState{};
        return *why = "unavailable", false;
    }
    if (g_killObserver) g_killObserver(slot, true, g_killUser);
    return true;
}

bool KillPending(int slot, KillOpts* out) {
    if (!ValidSlot(slot) || (g_kills[slot].stage != 1 && g_kills[slot].stage != 2)) return false;
    if (out) *out = g_kills[slot].opts;
    return true;
}

bool KillDue(int slot, KillOpts* out) {
    if (!KillPending(slot, out)) return false;
    g_kills[slot].stage = 2;
    return true;
}

bool KillDying(int slot, KillOpts* out) {
    if (!ValidSlot(slot) || g_kills[slot].stage != 2) return false;
    if (out) *out = g_kills[slot].opts;
    return true;
}

bool AnyKillPending() {
    for (int i = 0, n = Slots(); i < n; ++i)
        if (g_kills[i].stage == 1 || g_kills[i].stage == 2) return true;
    return false;
}

void SetKillObserver(KillFn fn, void* user) {
    g_killObserver = fn;
    g_killUser = user;
}

int PollKills() {
    int pending = 0;
    const uint32_t now = sim::Tick();
    for (int i = 0, n = Slots(); i < n; ++i) {
        KillState& k = g_kills[i];
        if (k.stage != 1 && k.stage != 2) continue;
        WormInfo w{};
        const bool there = g_backend && g_backend->Read(i, &w) && w.active;
        if (k.stage == 1) {
            // Posted but the engine never ran TimeToDie for it (the message was dropped, or the worm left another
            // way): forget it, so a later vanilla death is not mistaken for this one.
            if (!there || now - k.tick > kKillConfirmTicks) {
                LOG_WARN("[worms] slot %d: the scripted kill of tick %u was not confirmed by the engine; dropped", i, k.tick);
                k = KillState{};
                continue;
            }
            ++pending;
            continue;
        }
        if (there) {
            ++pending;
            continue;
        }
        k.stage = 3;
        if (g_killObserver) g_killObserver(i, false, g_killUser);
        simbridge::Dispatch("sim.wormKilled", {static_cast<float>(i), static_cast<float>(now)});
    }
    return pending;
}

size_t KillHashBytes(uint8_t* out, size_t cap) {
    const int slots = Slots();
    if (cap < KillHashLen(slots)) return 0;
    size_t n = 0;
    for (int i = 0; i < slots; ++i) {
        const KillState& k = g_kills[i];
        out[n++] = k.stage;
        out[n++] = static_cast<uint8_t>((k.opts.explode ? 1 : 0) | (k.opts.grave ? 2 : 0));
        memcpy(out + n, &k.opts.throes, 4);
        n += 4;
        memcpy(out + n, &k.tick, 4);
        n += 4;
    }
    return n;
}

bool Damage(int slot, uint32_t points, bool show, uint16_t* newHealth, const char** why) {
    if (!ValidSlot(slot)) return *why = "no worm", false;
    if (!g_backend) return *why = "unavailable", false;
    // Inside the engine's strike loop: the hit records it iterates would see the health change mid-loop. Next tick.
    if (simmelee::InHit()) return *why = "in hit", false;
    WormInfo w;
    if (!g_backend->Read(slot, &w)) return *why = "no worm", false;
    if (!w.active) return *why = "dead", false;
    if (w.state == kDrownFloat) return *why = "drowning", false;
    if (w.state == kDeathThroes || w.health == 0 || (w.flags & kWaitingToDie) || KillPending(slot, nullptr))
        return *why = "dying", false;
    // Never below 1: a worm at 0 health that the engine did not kill would stay alive (see worm:kill).
    const uint32_t room = w.health - 1u;
    const uint16_t amount = static_cast<uint16_t>(points < room ? points : room);
    if (amount == 0) {
        *newHealth = w.health;
        return true;
    }
    if (!g_backend->Damage(slot, w.health, amount, show)) return *why = "unavailable", false;
    DamageLedger& d = g_damage[slot];
    d.points += amount;
    ++d.calls;
    d.lastTick = sim::Tick();
    d.last = amount;
    *newHealth = static_cast<uint16_t>(w.health - amount);
    return true;
}

DamageLedger DamageOf(int slot) { return ValidSlot(slot) ? g_damage[slot] : DamageLedger{}; }

size_t DamageHashBytes(uint8_t* out, size_t cap) {
    const int slots = Slots();
    if (cap < DamageHashLen(slots)) return 0;
    size_t n = 0;
    for (int i = 0; i < slots; ++i) {
        const DamageLedger& d = g_damage[i];
        memcpy(out + n, &d.points, 4);
        memcpy(out + n + 4, &d.calls, 4);
        memcpy(out + n + 8, &d.lastTick, 4);
        memcpy(out + n + 12, &d.last, 2);
        n += 14;
    }
    return n;
}

uint16_t MovePermille(float v) {
    if (!(v == v)) return 0;  // NaN
    const double p = std::floor(static_cast<double>(v) * 1000.0 + 0.5);
    return p >= kMoveMin && p <= kMoveMax ? static_cast<uint16_t>(p) : 0;
}

bool SetMoveScale(int slot, uint16_t walk, uint16_t jump, const char** why) {
    if (!ValidSlot(slot)) return *why = "no worm", false;
    if (walk < kMoveMin || walk > kMoveMax || jump < kMoveMin || jump > kMoveMax) return *why = "bad scale", false;
    if (!g_backend) return *why = "unavailable", false;
    WormInfo w;
    if (!g_backend->Read(slot, &w)) return *why = "no worm", false;
    if (!g_backend->SetMove(slot, walk, jump)) return *why = "unavailable", false;
    g_moves[slot].walk = walk;
    g_moves[slot].jump = jump;
    return true;
}

bool MoveScaleOf(int slot, uint16_t* walk, uint16_t* jump) {
    const MoveState m = ValidSlot(slot) ? g_moves[slot] : MoveState{};
    if (walk) *walk = m.walk;
    if (jump) *jump = m.jump;
    return m.walk != kMoveMax || m.jump != kMoveMax;
}

bool AnyMoveScaled() {
    for (int i = 0, n = Slots(); i < n; ++i)
        if (MoveScaleOf(i, nullptr, nullptr)) return true;
    return false;
}

float JumpSpeedFactor(uint16_t jump) {
    // sqrt is correctly rounded (IEEE), so the factor is the same bits on every machine.
    return static_cast<float>(std::sqrt(static_cast<double>(jump) / 1000.0));
}

size_t MoveHashBytes(uint8_t* out, size_t cap) {
    const int slots = Slots();
    if (cap < MoveHashLen(slots)) return 0;
    size_t n = 0;
    for (int i = 0; i < slots; ++i) {
        const MoveState& m = g_moves[i];
        out[n++] = static_cast<uint8_t>(m.walk & 0xff);
        out[n++] = static_cast<uint8_t>(m.walk >> 8);
        out[n++] = static_cast<uint8_t>(m.jump & 0xff);
        out[n++] = static_cast<uint8_t>(m.jump >> 8);
    }
    return n;
}

int AnchoredCount() {
    int n = 0;
    for (int i = 0, slots = Slots(); i < slots; ++i) n += g_anchors[i].anchored;
    return n;
}

size_t HashBytes(uint8_t* out, size_t cap) {
    const int slots = Slots();
    if (cap < HashLen(slots)) return 0;
    size_t n = 0;
    for (int i = 0; i < slots; ++i) {
        const AnchorState& s = g_anchors[i];
        out[n++] = s.anchored;
        out[n++] = s.pinned;
        memcpy(out + n, s.pin, 12);
        n += 12;
    }
    if (!g_inputTotal) return n;  // no anchor input yet: the 0.17 bytes
    const uint16_t pending = static_cast<uint16_t>(g_inputCount);
    memcpy(out + n, &pending, 2);
    n += 2;
    memcpy(out + n, &g_inputTotal, 4);
    n += 4;
    memcpy(out + n, &g_inputFold, 4);
    n += 4;
    return n;
}

int __cdecl LWorm(l5::State* L) {
    const auto& a = l5::A();
    if (a.type(L, 1) != l5::kTNumber) {  // a number, not a numeric string ("1" raises like any other non-number)
        snprintf(g_err, sizeof g_err, "wum.sim.worm(slot): slot must be a number (0 to %d)", Slots() - 1);
        return Raise(L);
    }
    const float f = a.tonumber(L, 1);
    if (!(std::floor(f) == f) || f < 0 || f >= Slots()) return NilReason(L, "no worm");
    const int slot = static_cast<int>(f);
    WormInfo w;
    if (!ReadSlot(slot, &w)) return NilReason(L, g_backend ? "no worm" : "unavailable");
    if (!a.checkstack(L, 6)) return NilReason(L, "no stack");
    a.newtable(L);
    const int t = a.gettop(L);
    a.pushstring(L, "slot");
    a.pushnumber(L, static_cast<float>(slot));
    a.rawset(L, t);
    PushMethods(L);
    a.setmetatable(L, t);
    return 1;
}

int __cdecl LWorms(l5::State* L) {
    const auto& a = l5::A();
    a.newtable(L);
    const int t = a.gettop(L);
    int n = 0;
    WormInfo w;
    for (int i = 0, slots = Slots(); i < slots; ++i) {
        if (!ReadSlot(i, &w)) continue;
        a.pushnumber(L, static_cast<float>(i));
        a.rawseti(L, t, ++n);
    }
    a.pushnumber(L, static_cast<float>(n));
    return 2;
}

int __cdecl LLand(l5::State* L) {
    float b[6];
    if (!g_backend || !g_backend->Land(b)) return NilReason(L, g_backend ? "no land" : "unavailable");
    const auto& a = l5::A();
    for (float v : b) a.pushnumber(L, v);
    return 6;
}

// wum.sim.slots() -> 16 or 32: the worm slots of this match (Melange 0.20). Set before the match VM runs any script and
// the same on every machine (the agreed rules' teams.slots), so a sim script may loop over it.
int __cdecl LSlots(l5::State* L) {
    l5::A().pushnumber(L, static_cast<float>(Slots()));
    return 1;
}

bool AddSimFunctions() {
    bool ok = simbridge::AddSimFunction("worm", &LWorm);
    ok = simbridge::AddSimFunction("worms", &LWorms) && ok;
    ok = simbridge::AddSimFunction("land", &LLand) && ok;
    ok = simbridge::AddSimFunction("slots", &LSlots) && ok;
    return ok;
}
}  // namespace melange::simworms
