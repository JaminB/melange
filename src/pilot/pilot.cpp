// See pilot.h. RE: docs/re/pilot-input.md (the send window, the posters, the hot seat, holds across a turn end).
//
// LOCKSTEP RULE. Nothing here changes the simulation. Every act is one of the messages a key, the mouse or the weapon panel
// sends, made on the machine that owns the turn and stamped for the next tick, so the engine replicates and Wormsign records
// it as that person's input. A post outside the send window (CanSend) would be applied on this machine alone, a desync, so
// the gate is asked again right before each one. Holds are timed by the sim's own ticks: a hitch, in which the engine runs
// several ticks in one frame, does not change their length.
#include "pilot/pilot.h"

#include <windows.h>

#include <intrin.h>
#include <safetyhook.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "game/state/reads.h"
#include "game/state/turn_logic.h"
#include "lua/event_names.h"
#include "lua/sandbox_core.h"
#include "melange/bus.h"
#include "melange/gamestate.h"
#include "melange/sim.h"
#include "melange/testcmd.h"
#include "melange/weapons.h"
#include "net/net.h"
#include "oasis/rpc/test_tools_logic.h"
#include "pilot/tag.h"
#include "rules/apply.h"
#include "teams/cpu/cpu.h"
#include "teams/w32/w32.h"
#include "weapons/engine.h"
#include "wormsign/inject.h"

namespace melange::pilot {
namespace {
namespace eng = melange::weapons::engine;
using teams::cpu::Facts;

constexpr uintptr_t kSvcPtr = 0x95b2a4;        // InputTranslationService*
constexpr uintptr_t kSvcRefresh = 0x504920;    // thiscall(svc): recomputes the cached pause flag [svc]+0xe9 (docs/re/pilot-input.md "The stale pause flag")
constexpr uintptr_t kStorePtr = 0x95cc20;      // ReplayMessageStore*; +0x33d the send window, +0x330/+0x334 the ids it never replicates
constexpr uintptr_t kGateDrop = 0x505270;      // thiscall(svc, id) ret 4: every poster asks it first; 1 = post nothing
constexpr uintptr_t kPanelPick = 0x600c30;     // thiscall(panel): the weapon panel's pick
constexpr uintptr_t kPanelOpen = 0x602ea0;     // thiscall(panel): opens it
constexpr uintptr_t kPosters[6] = {0x5056b0, 0x5057a0, 0x5058b0, 0x505990, 0x505a80, 0x505b70};
enum Poster { kButton, kString, kInt, kMouse, kFloat, kFloat2, kPick, kOpen, kPosterCount };
constexpr const char* kPosterNames[kPosterCount] = {"button", "string", "int", "mouse", "float", "two-float", "panel-pick", "panel-open"};
constexpr uintptr_t kSendInt = 0x5427f0;       // cdecl(id, value, time)
constexpr uintptr_t kSendStr = 0x543130;       // cdecl(id, XString*, time)
constexpr uintptr_t kWormAmmo = 0x50d640;      // cdecl(slot, weapon) -> count, 0 none, -1 unlimited
constexpr uintptr_t kWormData = 0x50bdf0;      // cdecl(slot) -> the worm's container
constexpr uintptr_t kActiveEntity = 0x95fb98;  // the active worm's entity; +0x30 slot, +0x31..+0x38 its held inputs
constexpr uintptr_t kGetInt = 0x50b790;        // cdecl(const char** name, int*)
constexpr uintptr_t kFrontendLayers = 0x97a614;
constexpr uintptr_t kWormSelect = 0x95fa0c;    // WormSelectLogicEntity*: the worm-select mode (its constructor is 0x59a320)
constexpr uintptr_t kRope = 0x95e114;          // NinjaRopeUtilityLogicEntity*; +0x38 mode (docs/re/hands-rope.md)
constexpr uint32_t kWormFuse = 0xd4, kWormHerd = 0xdc;   // of the worm's container (docs/re/hands-fuse.md)
constexpr uint32_t kStarburstLifeMs = 30000, kStarburstFuseMs = 3500;   // docs/re/hands-walkers.md
constexpr size_t kMaxQueue = 16;

// What a person may still do in an AI team's turn: chat, open the menu and use it. The engine replicates none of these.
constexpr const char* kPassAlways[] = {"App.Pause", "Chat.ToggleConsole", "Chat.CloseConsole", "Input.KeyTyped", "HUD.TogglePlayerNames",
                                       "Input.StartButton", "CTIS.PauseMenuController1", "CTIS.PauseMenuController2",
                                       "CTIS.PauseMenuController3", "CTIS.PauseMenuController4"};
constexpr const char* kPassMenu[] = {"Input.MouseMoved", "Input.Menu.Left", "Input.Menu.Right", "Input.Menu.Up", "Input.Menu.Down",
                                     "Input.Menu.Left.Release", "Input.Menu.Right.Release", "Input.Menu.Up.Release",
                                     "Input.Menu.Down.Release", "Input.Menu.Select", "Input.Menu.Cancel", "Input.Menu.SelectReleased",
                                     "Input.Menu.CancelReleased", "Input.PageUp", "Input.PageDown", "Input.LeftMousePressed",
                                     "Input.LeftMouseReleased", "Input.RightMousePressed", "Input.RightMouseReleased", "Input.AButton"};

bool g_on = false, g_replay = false;
bool g_inputOff = true, g_inTurn = false;
gamestate::TurnTracker g_phase;
Runner g_run;
std::vector<bus::SubId> g_subs;
int g_tickHook = 0;
SafetyHookInline g_hDrop, g_hPick, g_hOpen;
std::vector<uint16_t> g_passAlways, g_passMenu;
uint32_t g_drops[kPosterCount] = {}, g_dropLines = 0;
int g_heldCheck = 0;   // ticks until the new turn's worm's held inputs are logged
struct Pending {
    std::string name, text;
};
std::deque<Pending> g_queue;
std::vector<std::string> g_signals = {teams::cpu::kAliveMessage};
// test verbs
int g_hitchMs = 0;
bool g_hitchFire = false, g_noMargin = false, g_lockOff = false;
uint32_t g_hitched = 0;

// ---------------------------------------------------------------- the engine
template <class T>
T Rd(uintptr_t a, T def = T{}) {
    T v = def;
    return a && mem::SafeRead(a, &v, sizeof v) ? v : def;
}
uint32_t Clock() { return Rd<uint32_t>(Rd<uint32_t>(wum::addr::TaskManagerPtr) + 0x38); }
uint32_t Stamp() { return (Clock() / kTickMs + 1) * kTickMs; }
uint32_t Svc() { return Rd<uint32_t>(kSvcPtr); }

template <class Fn>
bool Guard(Fn f) {   // no object with a destructor in f
    __try {
        f();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
int GetInt(const char* name) {
    int v = -1;
    return Guard([&] { reinterpret_cast<void(__cdecl*)(const char**, int*)>(kGetInt)(&name, &v); }) ? v : -1;
}
int ActiveSlot() {
    const uint32_t e = Rd<uint32_t>(kActiveEntity);
    const int slot = e ? Rd<uint8_t>(e + 0x30) : -1;
    return slot < teams::w32::Slots() ? slot : -1;
}
uint32_t ActiveWorm() {
    const int slot = ActiveSlot();
    uint32_t p = 0;
    if (slot < 0) return 0;
    return Guard([&] { p = reinterpret_cast<uint32_t(__cdecl*)(uint32_t)>(kWormData)(static_cast<uint32_t>(slot)); }) ? p : 0;
}
// The active worm's: 0 none (or delayed), -1 unlimited or unknown.
int Ammo(int weapon) {
    int n = 0;
    const int slot = ActiveSlot();
    if (slot < 0 || !Guard([&] { n = reinterpret_cast<int(__cdecl*)(int, int)>(kWormAmmo)(slot, weapon); })) return -1;
    return n;
}

// The walker or flyer of the shot (docs/re/hands-walkers.md), if one lives.
struct Payload {
    bool any = false, flyer = false, starburst = false, scouser = false, sea = false;
    uint32_t expiry = 0;
};
Payload LivePayload() {
    static std::vector<gamestate::Entity> buf(512);
    Payload p;
    const int n = gamestate::Entities(buf.data(), static_cast<int>(buf.size()));
    for (int i = 0; i < n && i < static_cast<int>(buf.size()); ++i) {
        const gamestate::Entity& e = buf[static_cast<size_t>(i)];
        const std::string_view type = e.type;
        const bool fly = type.starts_with("FlyingPayload"), star = type.starts_with("Starburst");
        if (!fly && !star && !type.starts_with("WalkingPayload") && !type.starts_with("JumpingPayload")) continue;
        gamestate::reads::VarValue water{};
        if (!fly && !star && gamestate::reads::ReadVar("Water.Level", &water) && !water.isVec && e.livePos.y < static_cast<float>(water.num)) {
            p.sea = true;   // sinking: it only waits to be taken away
            continue;
        }
        p.any = true;
        p.flyer |= fly || star;
        p.starburst |= star;
        p.scouser |= std::string_view(e.label).starts_with("Scouser");
        p.expiry = Rd<uint32_t>(e.object + 0x58);
    }
    return p;
}
bool RopeAttached() {
    const uint32_t rope = Rd<uint32_t>(kRope), mode = rope ? Rd<uint32_t>(rope + 0x38) : 0;
    return mode == 3 || mode == 4;
}

// ---------------------------------------------------------------- the gate
Phase PhaseNow() {
    gamestate::TurnInput in;
    in.inMatch = true;
    in.team = 0;
    switch (g_phase.Update(in).phase) {
        case gamestate::TurnPhase::Intro: return Phase::Intro;
        case gamestate::TurnPhase::Play: return Phase::Play;
        case gamestate::TurnPhase::Retreat: return Phase::Retreat;
        case gamestate::TurnPhase::Settle: return Phase::Settle;
        case gamestate::TurnPhase::None: break;
    }
    return Phase::None;
}

// [svc]+0xe9 is a cache: the engine recomputes it (0x504920) only when the service handles an input event (0x506fa0, 0x507b40),
// from the sim's pause flag (TM+0x3c) and two more switches. At a match's start it is left at 1 from the loading, and an
// untouched first turn keeps it until the first input. When the sim itself is not paused, ask the engine to recompute it.
// What the engine decides stays the answer (a pause menu or popup keeps the flag at 1).
void RefreshSvcPause() {
    const uint32_t svc = Svc();
    if (!svc || Rd<uint8_t>(svc + 0xe9, 0) == 0 || Rd<uint8_t>(Rd<uint32_t>(wum::addr::TaskManagerPtr) + 0x3c, 1) != 0) return;
    static const bool ok = mem::Expect(kSvcRefresh, {0x56, 0x8b, 0xf1, 0xe8}) && mem::Expect(kSvcRefresh + 8, {0x88, 0x86, 0xe9, 0x00, 0x00, 0x00});
    if (!ok) return;
    static uint32_t logged = 0;
    const bool done = Guard([&] { reinterpret_cast<void(__thiscall*)(uint32_t)>(kSvcRefresh)(svc); });
    if (logged++ < 4) LOG_INFO("[pilot] the input service's pause flag was stale (the sim runs): recomputed by the engine%s, now %u", done ? "" : " (FAILED)", Rd<uint8_t>(svc + 0xe9, 1));
}

// `inTick`: from the sim tick, where the net throttle's pause only means that the next tick waits.
GateIn Look(bool inTick) {
    GateIn g;
    g.roster = g_on;
    if (!g_on) return g;
    const int team = Facts().Current();
    g.replay = g_replay;
    g.clock = Clock() > 0;
    RefreshSvcPause();
    g.paused = Rd<uint8_t>(Svc() + 0xe9, 1) != 0 || Rd<uint8_t>(Rd<uint32_t>(wum::addr::TaskManagerPtr) + 0x3c, 1) != 0;
    if (!inTick && !g.paused)
        if (const uint32_t ns = Rd<uint32_t>(wum::addr::NetServicePtr))
            if (const uint32_t th = Rd<uint32_t>(ns + wum::off::Throttle)) g.paused = Rd<uint8_t>(th + wum::off::ThrottlePaused) != 0;
    g.held = sim::GetTurnHold().holding;
    g.online = wum::Phase() != wum::SessionPhase::None;
    g.local = !g.online || wum::CurrentPlayerIsLocal() == wum::Tri::Yes;
    g.window = !g.online || Rd<uint8_t>(Rd<uint32_t>(kStorePtr) + 0x33d) == 1;
    g.inputOff = g_inputOff;
    g.computer = teams::cpu::Computer(team);
    g.stock = teams::cpu::Stock() || teams::cpu::Fallback(team);
    g.menu = Rd<int32_t>(kFrontendLayers) != 0;
    g.phase = PhaseNow();
    if (g.phase == Phase::Settle && g.computer && g.local && !g.inputOff) g.steer = LivePayload().any;
    return g;
}

bool Locked() {
    if (!g_on || g_lockOff || !g_inTurn) return false;
    GateIn g;
    g.roster = true;
    g.replay = g_replay;
    g.computer = teams::cpu::Computer(Facts().Current());
    g.online = wum::Phase() != wum::SessionPhase::None;
    g.local = !g.online || wum::CurrentPlayerIsLocal() == wum::Tri::Yes;
    return LockOn(g, g_inTurn);
}

int MsLeft() {
    if (g_noMargin) return -1;
    const Phase p = PhaseNow();
    // The retreat's end does not end a walker or a flyer, nor its owner's hold on it.
    if (p == Phase::Retreat && LivePayload().any) return -1;
    const int v = p == Phase::Play ? GetInt("TurnTimeRemaining") : p == Phase::Retreat ? GetInt("RetreatTimeRemaining") : -1;
    return v > 0 ? v : -1;   // 0: a clock that does not run
}

// ---------------------------------------------------------------- posting
void Audit(const char* what, int a, int b) {
    LOG_INFO("[pilot] t=%u tick=%u team=%d worm=%d post %s %d %d", Clock(), sim::Tick(), Facts().Current(), ActiveSlot(), what, a, b);
}
bool PostButton(const std::string& msg) {
    const bus::MsgId id = bus::IdOf(msg);
    const uint32_t svc = Svc();
    if (id == bus::kInvalidId || !svc || !CanSend(Look(true))) return false;
    PostScope tag;
    const bool ok = Guard([&] { reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t)>(kPosters[kButton])(svc, id); });
    if (ok) Audit(msg.c_str(), 0, 0);
    return ok;
}
bool SendInt(const char* msg, int value) {
    const bus::MsgId id = bus::IdOf(msg);
    if (id == bus::kInvalidId || !CanSend(Look(true))) return false;
    const uint32_t t = Stamp();
    const bool ok = Guard([&] { reinterpret_cast<void(__cdecl*)(uint32_t, uint32_t, uint32_t)>(kSendInt)(id, static_cast<uint32_t>(value), t); });
    if (ok) Audit(msg, value, 0);
    return ok;
}
bool SendStr(const char* msg, const char* text) {
    const bus::MsgId id = bus::IdOf(msg);
    if (id == bus::kInvalidId || !SignalGate(Look(true))) return false;
    wormsign::inject::EngineString s(text);
    if (!s.Ok()) return false;
    const uint32_t t = Stamp();
    void* arg = s.Arg();
    const bool ok = Guard([=] { reinterpret_cast<void(__cdecl*)(uint32_t, void*, uint32_t)>(kSendStr)(id, arg, t); });
    if (ok) LOG_INFO("[pilot] t=%u tick=%u team=%d signal %s '%s' sent", Clock(), sim::Tick(), Facts().Current(), msg, text);
    return ok;
}

bool FindClone(int vid, weapons::CloneInfo* out) {
    if (!weapons::Enabled() || !weapons::Live()) return false;
    weapons::CloneInfo c[weapons::kMaxClones];
    const int n = weapons::Declared(c, weapons::kMaxClones);
    for (int i = 0; i < n && i < weapons::kMaxClones; ++i)
        if (c[i].vid == vid && c[i].live) return *out = c[i], true;
    return false;
}

struct GameIo final : Io {
    bool Button(int input, bool down) override {
        const char* m = InputMsg(input, down);
        return m ? PostButton(m) : true;
    }
    bool Gone(int input) override {
        if (IsRope(input)) return !RopeAttached();
        return IsFly(input) && !LivePayload().flyer;
    }
    int Value(Set what) override {
        if (what == Set::Worm) return ActiveSlot();
        const uint32_t w = ActiveWorm();
        return w ? Rd<int32_t>(w + (what == Set::Fuse ? kWormFuse : kWormHerd), -1) : -1;
    }
    bool Press(Set what, int want, bool accept) override {
        switch (what) {
            case Set::Fuse: return PostButton("Input.Fuse" + std::to_string(want) + "Pressed");
            case Set::Herd: return PostButton("Input.FusePressed") && PostButton("Input.FuseReleased");
            case Set::Worm: return PostButton(accept ? "Input.WormSelectAcceptPressed" : "Input.WormSelectCyclePressed");
        }
        return false;
    }
    void Note(const char* msg) override { LOG_INFO("[pilot] t=%u tick=%u %s", Clock(), sim::Tick(), msg); }
    bool Var(const char* name, V3* out) override {
        gamestate::reads::VarValue v{};
        if (!gamestate::reads::ReadVar(name, &v) || !v.isVec) return false;
        *out = V3{v.vec.x, v.vec.y, v.vec.z};
        return true;
    }
    bool Num(const char* name, double* out) override {
        gamestate::reads::VarValue v{};
        if (!gamestate::reads::ReadVar(name, &v) || v.isVec) return false;
        *out = v.num;
        return true;
    }
    bool WormPos(V3* out) override {
        const uint32_t w = ActiveWorm();
        float f[3] = {};
        if (!w || !mem::SafeRead(w + 0x38, f, sizeof f) || !std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) return false;
        *out = V3{f[0], f[1], f[2]};
        return true;
    }
    // The Super Airstrike's plane: SuperBomberLogicEntity, position +0x24, velocity +0x30, state +0x6c, bombs left +0x94 (docs/re/hands-cursor.md).
    bool Plane(PlaneInfo* out) override {
        static std::vector<gamestate::Entity> ents(1024);
        int n = gamestate::Entities(ents.data(), static_cast<int>(ents.size()));
        if (n > static_cast<int>(ents.size())) {
            ents.resize(static_cast<size_t>(std::min(n, 8192)));
            n = gamestate::Entities(ents.data(), static_cast<int>(ents.size()));
        }
        for (int i = 0; i < n && i < static_cast<int>(ents.size()); ++i) {
            if (!std::strstr(ents[i].type, "SuperBomberLogicEntity")) continue;
            float f[6] = {};
            uint32_t state = 0, left = 0;
            const uintptr_t o = ents[i].object;
            if (!mem::SafeRead(o + 0x24, f, 12) || !mem::SafeRead(o + 0x30, f + 3, 12) || !mem::SafeRead(o + 0x6c, &state, 4) ||
                !mem::SafeRead(o + 0x94, &left, 4))
                return false;
            out->pos = V3{f[0], f[1], f[2]};
            out->vel = V3{f[3], f[4], f[5]};
            out->state = static_cast<int>(state);
            out->left = static_cast<int>(left);
            return true;
        }
        return false;
    }
    bool Mouse(int dx, int dy) override {
        const bus::MsgId id = bus::IdOf("Input.AimMouse");
        const uint32_t svc = Svc();
        if (id == bus::kInvalidId || !svc || !CanSend(Look(true))) return false;
        PostScope tag;
        const bool ok = Guard([&] { reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t, int, int)>(kPosters[kMouse])(svc, id, dx, dy); });
        if (ok) Audit("Input.AimMouse", dx, dy);
        return ok;
    }
    bool Select(int weapon) override { return SendInt("Weapon.DelayedPanelChanged", weapon); }
    bool Has(int weapon) override {
        const uint32_t w = ActiveWorm();
        if (!w) return false;
        const int held = Rd<int32_t>(w + 0xf4), clone = weapons::Live() ? weapons::ActiveClone() : -1;
        weapons::CloneInfo c;
        if (weapon >= weapons::kVidBase) return FindClone(weapon, &c) && held == c.base && clone == c.k;
        return held == weapon && clone < 0;
    }
    bool Attitude(float* pitch, float* yaw) override {
        const uint32_t w = ActiveWorm();
        if (!w || !mem::SafeRead(w + 0xd0, pitch, 4) || !mem::SafeRead(w + 0x90, yaw, 4)) return false;
        return std::isfinite(*pitch) && std::isfinite(*yaw);
    }
    // GunWobblePitch, GunWobbleYaw: written every tick while a gun is out (0x55f9e0), added to the aim by the shot (0x55f493's function).
    bool Wobble(float* pitch, float* yaw) override {
        const uint32_t w = ActiveWorm();
        return w && mem::SafeRead(w + 0xd8, pitch, 4) && mem::SafeRead(w + 0xe0, yaw, 4) && std::isfinite(*pitch) && std::isfinite(*yaw);
    }
};
GameIo g_io;

// ---------------------------------------------------------------- melange.pilot
json::Value Num(double n) {
    json::Value v;
    v.type = json::Type::Number;
    v.number = n;
    return v;
}
json::Value Str(const std::string& s) {
    json::Value v;
    v.type = json::Type::String;
    v.string = s;
    return v;
}
json::Value Bool(bool b) {
    json::Value v;
    v.type = json::Type::Bool;
    v.boolean = b;
    return v;
}
void Drain() {
    while (!g_run.results.empty()) {
        const Result r = g_run.results.front();
        g_run.results.pop_front();
        LOG_INFO("[pilot] t=%u call %d %s: %s%s ticks=%d", Clock(), r.id, r.call, r.ok ? "done" : "failed, ", r.why, r.ticks);
        json::Value p;
        p.type = json::Type::Object;
        p.members.emplace_back("type", Str("call"));
        p.members.emplace_back("id", Num(r.id));
        p.members.emplace_back("call", Str(r.call));
        p.members.emplace_back("ok", Bool(r.ok));
        if (*r.why) p.members.emplace_back("why", Str(r.why));
        p.members.emplace_back("ticks", Num(r.ticks));
        if (r.hasAt) {
            p.members.emplace_back("x", Num(r.at.x));
            p.members.emplace_back("y", Num(r.at.y));
            p.members.emplace_back("z", Num(r.at.z));
        }
        if (r.err >= 0) p.members.emplace_back("err", Num(r.err));
        if (std::strcmp(r.call, "girder") == 0) {
            p.members.emplace_back("angleSnapped", Bool(r.snapped));
            p.members.emplace_back("steps", Num(r.steps));
        }
        sandbox::QueueEvent(sandbox::ev::kPilot, std::move(p));
    }
}

void FlushSignals() {
    while (!g_queue.empty() && SignalGate(Look(true))) {
        const Pending s = g_queue.front();
        g_queue.pop_front();
        const bool ok = SendStr(s.name.c_str(), s.text.c_str());
        if (!ok) LOG_WARN("[pilot] signal %s '%s' could not be sent", s.name.c_str(), s.text.c_str());
        json::Value p;
        p.type = json::Type::Object;
        p.members.emplace_back("type", Str("signal"));
        p.members.emplace_back("name", Str(s.name));
        p.members.emplace_back("text", Str(s.text));
        p.members.emplace_back("ok", Bool(ok));
        sandbox::QueueEvent(sandbox::ev::kPilot, std::move(p));
    }
}

// ---------------------------------------------------------------- per tick and per message
void OnTick(uint32_t, void*) {
    if (!g_on) return;
    if (g_heldCheck > 0 && --g_heldCheck == 0) {
        uint8_t b[8] = {};
        const uint32_t e = Rd<uint32_t>(kActiveEntity);
        if (e && mem::SafeRead(e + 0x31, b, sizeof b)) {
            int held = 0;
            for (uint8_t x : b) held += (x & 2) ? 1 : 0;
            LOG_INFO("[pilot] turn %u team %d worm %d: %d inputs held at the turn's start, t=%u", Facts().Turn(), Facts().Current(),
                     ActiveSlot(), held, Clock());
        }
    }
    if (g_replay) return;
    if (g_run.Busy()) {
        const GateIn g = Look(true);
        if (!g.paused) g_run.Tick(Clock() / kTickMs, Gate(g, Need::PlayOrRetreat), CanSend(g), MsLeft(), g_io);
    }
    Drain();
    if (!g_queue.empty()) FlushSignals();
}

void EndTurn(const char* why) {
    g_inputOff = true;
    if (!g_run.Busy()) return;
    const int n = g_run.Abandon(why);
    if (n) LOG_INFO("[pilot] t=%u %s: %d held inputs left to the engine, which lets go of them at the next worm", Clock(), why, n);
}
void OnTurnMsg(const bus::MessageView&, void* user) {
    const auto m = static_cast<gamestate::TurnMsg>(reinterpret_cast<uintptr_t>(user));
    g_phase.OnMessage(m);
    if (m == gamestate::TurnMsg::TurnStarted) {
        g_inputOff = false;
        g_inTurn = true;
        g_run.NewTurn();
        g_heldCheck = 3;
        g_dropLines = 0;
        for (uint32_t& d : g_drops) d = 0;
    } else if (m == gamestate::TurnMsg::TurnEnded) {
        EndTurn("turn-ended");
        uint32_t sum = 0;
        std::string s;
        for (int i = 0; i < kPosterCount; ++i) {
            if (!g_drops[i]) continue;
            sum += g_drops[i];
            s += std::string(" ") + kPosterNames[i] + "=" + std::to_string(g_drops[i]);
        }
        if (sum && g_inTurn)
            LOG_INFO("[pilot] lock: turn %u team %d: %u of this machine's own inputs dropped:%s", Facts().Turn(), Facts().Current(), sum, s.c_str());
        g_inTurn = false;
    }
}
void OnDisable(const bus::MessageView&, void*) { EndTurn("input-off"); }
// The fire button as every machine applies it: the ticks a shot was really pressed and let go at.
void OnFireApplied(const bus::MessageView& m, void*) {
    if (teams::cpu::Computer(Facts().Current())) LOG_INFO("[pilot] applied %s at t=%u team %d", m.name, Clock(), Facts().Current());
}

// ---------------------------------------------------------------- the input lock
void Dropped(Poster p, const char* name) {
    ++g_drops[p];
    if (++g_dropLines <= 40)
        LOG_INFO("[pilot] lock: dropped %s (%s) t=%u turn %u team %d", name, kPosterNames[p], Clock(), Facts().Turn(), Facts().Current());
}
bool Passes(uint16_t id) {
    const auto in = [id](const std::vector<uint16_t>& v) { return std::find(v.begin(), v.end(), id) != v.end(); };
    return in(g_passAlways) || (Rd<int32_t>(kFrontendLayers) != 0 && in(g_passMenu));
}
uint8_t __fastcall HkDrop(uint32_t svc, void*, uint32_t id) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (!Posting() && Locked() && !Passes(static_cast<uint16_t>(id))) {
        int p = 0;
        for (int i = 0; i < 6; ++i)
            if (ret >= kPosters[i]) p = i;
        Dropped(static_cast<Poster>(p), bus::NameOf(static_cast<bus::MsgId>(id)));
        return 1;
    }
    return g_hDrop.thiscall<uint8_t>(svc, id);
}
void __fastcall HkPick(uint32_t panel, void*) {
    if (Locked()) return Dropped(kPick, "the weapon panel's pick");
    g_hPick.thiscall<void>(panel);
}
void __fastcall HkOpen(uint32_t panel, void*) {
    if (Locked()) return Dropped(kOpen, "the weapon panel's opening");
    g_hOpen.thiscall<void>(panel);
}

bool EngineOk() {
    return mem::Expect(kGateDrop, {0xa1, 0x30, 0xd0, 0x96, 0x00, 0x83, 0x78, 0x38, 0x00, 0x75, 0x05}) &&
           mem::Expect(kPosters[kButton], {0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68, 0x8b, 0xf3, 0x7c, 0x00}) &&
           mem::Expect(kSvcRefresh, {0x56, 0x8b, 0xf1, 0xe8}) && mem::Expect(kSvcRefresh + 8, {0x88, 0x86, 0xe9, 0, 0, 0}) &&
           mem::Expect(kPosters[kString], {0x6a, 0xff, 0x68, 0xf3, 0xfa, 0x7c, 0x00}) &&
           // the mouse poster's call of the gate: its head is under the Controls module's hook
           mem::Expect(0x5059ad, {0x8b, 0xf9, 0xe8, 0xbc, 0xf8, 0xff, 0xff, 0x84, 0xc0}) &&
           mem::Expect(kPanelPick, {0x56, 0x8b, 0xf1, 0x80, 0x7e, 0x58, 0x00}) &&
           mem::Expect(kPanelOpen, {0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68, 0xa9, 0xa6, 0x7d, 0x00}) &&
           // past the bytes Wormsign's capture hooks
           mem::Expect(kSendInt + 5, {0x83, 0xec, 0x10, 0x56, 0x8b, 0x74, 0x24, 0x20, 0x3b, 0x70, 0x38}) &&
           mem::Expect(kSendStr + 8, {0x68, 0x28, 0x2b, 0x7d, 0x00, 0x50, 0x64, 0x89}) &&
           mem::Expect(kWormData, {0x56, 0x8b, 0x74, 0x24, 0x08}) && mem::Expect(kGetInt, {0xe8, 0x88, 0xe3, 0x12, 0x00});
}

void ResolvePass(const char* const* names, size_t n, std::vector<uint16_t>* out) {
    out->clear();
    const uint32_t store = Rd<uint32_t>(kStorePtr), from = Rd<uint32_t>(store + 0x330), to = Rd<uint32_t>(store + 0x334);
    for (size_t i = 0; i < n; ++i) {
        const bus::MsgId id = bus::IdOf(names[i]);
        if (id == bus::kInvalidId) continue;
        bool local = false;   // the engine never replicates it
        for (uint32_t p = from; from && p < to && p < from + 4096; p += 2) local |= Rd<uint16_t>(p) == id;
        if (local) out->push_back(id);
        else LOG_INFO("[pilot] %s is replicated: the input lock does not let it through", names[i]);
    }
}

void Sub(const char* name, bus::Handler fn, void* user = nullptr) {
    const bus::MsgId id = bus::IdOf(name);
    const bus::SubId s = id != bus::kInvalidId ? bus::Subscribe(id, bus::Path::Post, fn, user) : 0;
    if (s) g_subs.push_back(s);
    else LOG_WARN("[pilot] no message %s", name);
}

void Remove() {
    g_on = false;
    for (const bus::SubId s : g_subs) bus::Unsubscribe(s);
    g_subs.clear();
    if (g_tickHook) sim::RemoveTickHook(g_tickHook);
    g_tickHook = 0;
    g_hDrop = {};
    g_hPick = {};
    g_hOpen = {};
    g_run.Abandon("match-over");
    Drain();
    g_queue.clear();
    g_phase.Reset();
    g_inputOff = true;
    g_inTurn = g_noMargin = g_lockOff = false;
    g_heldCheck = 0;
}

// ---------------------------------------------------------------- test verbs ([Testing] Enabled=1)
bool Testing() {
    if (config::GetBool("Testing", "Enabled", false)) return true;
    LOG_ERROR("[pilot] test: needs [Testing] Enabled=1");
    return false;
}
void OnFrame() {
    if (g_hitchMs <= 0) return;
    if (g_hitchFire) {   // once per shot, from just before its release until after it
        const uint32_t end = g_run.FireEnd();
        if (!end || end == g_hitched || Clock() / kTickMs + 3 < end) return;
        g_hitched = end;
    }
    LOG_WARN("[pilot] test: a %d ms hitch at t=%u", g_hitchMs, Clock());
    Sleep(static_cast<DWORD>(g_hitchMs));
    if (!g_hitchFire) g_hitchMs = 0;
}
// pilot.hitch <ms> [fire]: the next frame sleeps that long; with fire, one frame of every shot does, across its release. 0: off.
bool VerbHitch(std::string_view args, void*) {
    char word[8] = {};
    int ms = 0;
    if (!Testing() || sscanf_s(std::string(args).c_str(), "%d %7s", &ms, word, static_cast<unsigned>(sizeof word)) < 1 || ms < 0 || ms > 2000) return false;
    g_hitchMs = ms;
    g_hitchFire = std::string(word) == "fire";
    return true;
}
// pilot.test lock|margin 0|1: the input lock, or the margin a hold keeps before the turn's end, off and on again.
bool VerbTest(std::string_view args, void*) {
    char word[8] = {};
    int v = 1;
    if (!Testing() || sscanf_s(std::string(args).c_str(), "%7s %d", word, static_cast<unsigned>(sizeof word), &v) != 2) return false;
    if (std::string(word) == "lock") g_lockOff = !v;
    else if (std::string(word) == "margin") g_noMargin = !v;
    else return false;
    LOG_WARN("[pilot] test: %s %s", word, v ? "on" : "OFF");
    return true;
}
// pilot.raw <poster> <Message> [a] [b]: one post as a person's key, mouse or pad makes it (not marked as the pilot's). Refused
// outside this machine's turn, where it would desync the match.
bool VerbRaw(std::string_view args, void*) {
    char poster[12] = {}, msg[64] = {}, a[24] = {}, b[24] = {};
    if (!Testing() || sscanf_s(std::string(args).c_str(), "%11s %63s %23s %23s", poster, static_cast<unsigned>(sizeof poster), msg,
                               static_cast<unsigned>(sizeof msg), a, static_cast<unsigned>(sizeof a), b, static_cast<unsigned>(sizeof b)) < 2)
        return false;
    const bus::MsgId id = bus::IdOf(msg);
    const uint32_t svc = Svc();
    if (id == bus::kInvalidId || !svc || !CanSend(Look(false))) return false;
    for (int i = 0; i < 6; ++i) {
        if (std::string(poster) != kPosterNames[i]) continue;
        const uintptr_t f = kPosters[i];
        const int ia = atoi(a), ib = atoi(b);
        const float x = static_cast<float>(atof(a)), y = static_cast<float>(atof(b));
        return Guard([&] {
            switch (i) {
                case kButton: reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t)>(f)(svc, id); break;
                case kString: reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t, const char*)>(f)(svc, id, a); break;
                case kInt: reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t, int)>(f)(svc, id, ia); break;
                case kMouse: reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t, int, int)>(f)(svc, id, ia, ib); break;
                case kFloat: reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t, float)>(f)(svc, id, x); break;
                default: reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t, float, float)>(f)(svc, id, x, y); break;
            }
        });
    }
    return false;
}
bool VerbStatus(std::string_view, void*) {
    const GateIn g = Look(false);
    const uint8_t* d = reinterpret_cast<const uint8_t*>(kGateDrop);
    LOG_INFO("[pilot] status: %s, available %s, locked %d, t=%u team %d phase %d online %d local %d window %d inputOff %d, %zu signals queued; "
             "0x505270 holds %02x %02x %02x %02x %02x (vanilla a1 30 d0 96 00)",
             g_on ? "on" : "off (no roster)", WhyName(Gate(g, Need::Play)), Locked() ? 1 : 0, Clock(), Facts().Current(), static_cast<int>(g.phase),
             g.online, g.local, g.window, g.inputOff, g_queue.size(), d[0], d[1], d[2], d[3], d[4]);
    return true;
}

int Refuse(const char** out, const char* why) {
    *out = why;
    return 0;
}
bool Allowed(Need need, const char** why) {
    const Why w = Gate(Look(false), need);
    if (w == Why::Ok) return true;
    *why = WhyName(w);
    return false;
}
}  // namespace

void Install() {
    testcmd::Register("pilot.status", &VerbStatus);
    testcmd::Register("pilot.hitch", &VerbHitch);
    testcmd::Register("pilot.test", &VerbTest);
    testcmd::Register("pilot.raw", &VerbRaw);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
}

void OnRoster() {
    Remove();
    if (!teams::cpu::Active()) return;
    const std::shared_ptr<const rules::MatchRules> m = rules::Applied();
    g_replay = m && m->source == "replay";
    if (!EngineOk()) {
        LOG_ERROR("[pilot] the input code is not the one this Melange knows: wum.pilot is off and there is no input lock");
        return;
    }
    using gamestate::TurnMsg;
    const std::pair<const char*, TurnMsg> msgs[] = {{"GameLogic.Turn.Started", TurnMsg::TurnStarted},   {"GameLogic.Turn.Ended", TurnMsg::TurnEnded},
                                                    {"Timer.StartHotSeatTimer", TurnMsg::HotSeatStart}, {"Timer.EndHotSeatTimer", TurnMsg::HotSeatEnd},
                                                    {"Timer.HotSeatTimedOut", TurnMsg::HotSeatEnd},     {"Timer.StartRetreatTimer", TurnMsg::RetreatStart},
                                                    {"Timer.StartPostActivity", TurnMsg::PostActivityStart}};
    for (const auto& [name, msg] : msgs) Sub(name, &OnTurnMsg, reinterpret_cast<void*>(static_cast<uintptr_t>(msg)));
    Sub("Net.DisableAllInput", &OnDisable);
    Sub("Input.FirePressed", &OnFireApplied);
    Sub("Input.FireReleased", &OnFireApplied);
    ResolvePass(kPassAlways, std::size(kPassAlways), &g_passAlways);
    ResolvePass(kPassMenu, std::size(kPassMenu), &g_passMenu);
    if (auto h = safetyhook::create_inline(reinterpret_cast<void*>(kGateDrop), reinterpret_cast<void*>(&HkDrop))) g_hDrop = std::move(h);
    if (auto h = safetyhook::create_inline(reinterpret_cast<void*>(kPanelPick), reinterpret_cast<void*>(&HkPick))) g_hPick = std::move(h);
    if (auto h = safetyhook::create_inline(reinterpret_cast<void*>(kPanelOpen), reinterpret_cast<void*>(&HkOpen))) g_hOpen = std::move(h);
    if (!g_hDrop || !g_hPick || !g_hOpen)
        LOG_ERROR("[pilot] the input lock is NOT complete: posters %d, panel pick %d, panel opening %d", g_hDrop ? 1 : 0, g_hPick ? 1 : 0, g_hOpen ? 1 : 0);
    g_tickHook = sim::AddTickHook(&OnTick, nullptr, 90);
    g_on = true;
    LOG_INFO("[pilot] installed for this match%s: %zu subscriptions, %zu + %zu messages pass the input lock", g_replay ? " (a replay: nothing is posted)" : "",
             g_subs.size(), g_passAlways.size(), g_passMenu.size());
}

void OnVmClosed() {
    if (!g_on) return;
    LOG_INFO("[pilot] removed");
    Remove();
}

Why Available(Need need) { return Gate(Look(false), need); }

int Ready(const char** why) {
    if (!Allowed(Need::Intro, why)) return 0;
    const bus::MsgId id = bus::IdOf("Input.SomeInputFrom");
    const uint32_t svc = Svc();
    if (id == bus::kInvalidId || !svc) return Refuse(why, "post-failed");
    PostScope tag;
    if (!Guard([&] { reinterpret_cast<void(__thiscall*)(uint32_t, uint32_t, const char*)>(kPosters[kString])(svc, id, "WormMoving"); }))
        return Refuse(why, "post-failed");
    Audit("Input.SomeInputFrom", 0, 0);
    return 1;
}

int WeaponOf(const std::string& name) {
    const auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string want = lower(name);
    const auto is = [&](const std::string& n) { return !n.empty() && (n == want || n == "kweapon" + want || n == "kutility" + want); };
    weapons::CloneInfo c[weapons::kMaxClones];
    const int n = weapons::Enabled() ? weapons::Declared(c, weapons::kMaxClones) : 0;
    for (int i = 0; i < n && i < weapons::kMaxClones; ++i)
        if (is(lower(c[i].name))) return c[i].vid;
    for (int i = 1; i < eng::kEnumCount; ++i)
        if (const char* e = eng::EnumName(i); e && is(lower(e))) return i;
    return -1;
}

int Select(int weapon, const char** why) {
    if (!Allowed(Need::Play, why)) return 0;
    // An id the engine does not know crashes it (0x6a2d68): only the panel's items and this match's clones.
    weapons::CloneInfo c;
    int base = weapon;
    if (weapon >= weapons::kVidBase) {
        if (!FindClone(weapon, &c)) return Refuse(why, "unknown-weapon");
        base = c.base;
    } else if (!gamestate::reads::PanelItem(weapon)) {
        return Refuse(why, "unknown-weapon");
    }
    if (Ammo(base) == 0) return Refuse(why, "no-ammo");
    if (g_run.Firing() || g_run.Skipping()) return Refuse(why, "busy");
    g_run.ViewReset();
    return g_run.StartSelect(weapon);
}

int AimAt(const AimGoal& g, const char* call, const char** why) {
    if (!Allowed(Need::PlayOrRetreat, why)) return 0;
    return g_run.StartAim(g, call);
}

int HoldInputs(const std::vector<int>& inputs, int ticks, int* granted, const char** why) {
    if (!Allowed(Need::PlayOrRetreat, why)) return 0;
    for (const int in : inputs) {
        if (g_run.SeqUses(in)) return Refuse(why, "busy");
        if (g_io.Gone(in)) return Refuse(why, "gone");
    }
    *granted = Runner::Grant(ticks, MsLeft());
    if (*granted < 1) return Refuse(why, "time");
    return g_run.StartHold(inputs, *granted);
}

int Fire(int ticks, const char** why) {
    if (!Allowed(Need::PlayOrRetreat, why)) return 0;
    if (g_run.Firing() || g_run.Skipping()) return Refuse(why, "busy");
    if (ticks <= 0) {
        gamestate::reads::VarValue v{};
        if (!gamestate::reads::ReadVar("Tweaks.MaxPowerUpTime", &v) || v.num <= 0 || v.num > 20000) v.num = 2000;
        ticks = static_cast<int>(v.num / kTickMs) + 5;
    }
    // A shot cut short is another shot: without the time for all of it there is none.
    if (Runner::Grant(ticks, MsLeft()) < ticks) return Refuse(why, "time");
    return g_run.StartFire(ticks);
}

int Skip(const char** why) {
    if (!Allowed(Need::Play, why)) return 0;
    if (g_run.Firing() || g_run.Skipping()) return Refuse(why, "busy");
    const int w = testtools::SkipWeapon(Ammo(testtools::kSkipGo), Ammo(testtools::kProd));
    if (w < 0) return Refuse(why, "no-ammo");
    return g_run.StartSkip(w);
}

namespace {
// The container's name of the weapon the active worm holds (a clone's own), "" when none.
std::string HeldWeapon(int* base) {
    const uint32_t w = ActiveWorm();
    const int held = w ? Rd<int32_t>(w + 0xf4) : 0, clone = weapons::Live() ? weapons::ActiveClone() : -1;
    *base = held;
    weapons::CloneInfo c[weapons::kMaxClones];
    const int n = clone >= 0 ? weapons::Declared(c, weapons::kMaxClones) : 0;
    for (int i = 0; i < n && i < weapons::kMaxClones; ++i)
        if (c[i].live && c[i].k == clone && c[i].base == held) return c[i].name;
    const char* e = held > 0 && held < eng::kEnumCount ? eng::EnumName(held) : nullptr;
    return e ? e : "";
}
bool HeldHas(const char* field, int* base) {
    const std::string name = HeldWeapon(base);
    gamestate::reads::FieldValue v{};
    return !name.empty() && !gamestate::reads::WeaponField(name.c_str(), field, &v) && v.type == gamestate::reads::FieldValue::Type::Bool && v.b;
}
}  // namespace

int SetFuse(int seconds, const char** why) {
    int base = 0;
    if (!Allowed(Need::Play, why)) return 0;
    if (!HeldHas("HasAdjustableFuse", &base)) return Refuse(why, "no-fuse");
    if (g_run.Firing() || g_run.Skipping()) return Refuse(why, "busy");
    return g_run.StartSet(Set::Fuse, seconds);
}

int SetHerd(int n, const char** why) {
    int base = 0;
    if (!Allowed(Need::Play, why)) return 0;
    if (!HeldHas("HasAdjustableHerd", &base)) return Refuse(why, "no-herd");
    const int ammo = Ammo(base);
    if (ammo >= 0 && n > ammo) return Refuse(why, "no-ammo");
    if (g_run.Firing() || g_run.Skipping()) return Refuse(why, "busy");
    return g_run.StartSet(Set::Herd, n);
}

int SelectWorm(int slot, const char** why) {
    if (!Allowed(Need::Play, why)) return 0;
    if (!Rd<uint32_t>(kWormSelect)) return Refuse(why, "no-select");
    gamestate::Snapshot s;
    bool ok = false;
    if (gamestate::Read(&s))
        for (int i = 0; i < s.wormCount; ++i) ok |= s.worms[i].slot == slot && s.worms[i].alive && s.worms[i].team == Facts().Current();
    if (!ok) return Refuse(why, "bad-worm");
    if (g_run.Busy()) return Refuse(why, "busy");
    return g_run.StartSet(Set::Worm, slot);
}

int Detonate(const char** why) {
    if (!Allowed(Need::PlayOrRetreat, why)) return 0;
    const Payload p = LivePayload();
    if (!p.any) return Refuse(why, p.sea ? "water" : "gone");
    if (p.scouser) return Refuse(why, "no-effect");
    if (p.starburst && p.expiry > gamestate::SimTimeMs() + kStarburstLifeMs - kStarburstFuseMs) return Refuse(why, "fuse");
    if (g_run.Firing() || g_run.Skipping()) return Refuse(why, "busy");
    if (Runner::Grant(kDetonateTicks, MsLeft()) < kDetonateTicks) return Refuse(why, "time");
    return g_run.StartHold({kFire}, kDetonateTicks, "detonate");
}

int Sequence(const std::vector<SeqStep>& steps, const char** why) {
    if (!Allowed(Need::PlayOrRetreat, why)) return 0;
    if (g_run.Sequence() || g_run.Skipping()) return Refuse(why, "busy");
    int last = 0;
    for (const SeqStep& s : steps) {
        if (g_run.Holding(s.input)) return Refuse(why, "busy");
        last = std::max(last, s.at + s.ticks);
    }
    if (Runner::Grant(last, MsLeft()) < last) return Refuse(why, "time");
    return g_run.StartSequence(steps);
}

// The panel id of the item the active worm holds (a clone's base), 0 none.
int HeldItem() {
    const uint32_t w = ActiveWorm();
    return w ? Rd<int32_t>(w + 0xf4) : 0;
}

int Target(TargetGoal g, const char** why) {
    if (!Allowed(Need::Play, why)) return 0;
    g.weapon = HeldItem();
    const Item it = ItemOf(g.weapon);
    if (it == Item::None) return Refuse(why, "not-a-cursor-item");
    if (g_run.Busy()) return Refuse(why, "busy");
    const bool scope = it == Item::Sniper || it == Item::Bino;
    if (!scope && std::hypot(g.p.x, g.p.z) > kBoundsRadius) return Refuse(why, "out-of-bounds");
    if (g.tol <= 0) g.tol = scope ? 0.004f : 3.f;
    return g_run.StartTarget(g);
}

int Girder(const GirderGoal& g, float angle, const char** why) {
    if (!Allowed(Need::Play, why)) return 0;
    if (HeldItem() != kGirderItem) return Refuse(why, "not-a-girder");
    if (g_run.Busy()) return Refuse(why, "busy");
    V3 w;
    if (!g_io.WormPos(&w)) return Refuse(why, "no-worm");
    // the kit's reach is a cube of 300 around the worm (docs/re/hands-girder.md); a step of margin keeps the ghost off the clamp
    if (std::fabs(g.p.x - w.x) > kGirderReach - kGirderStep || std::fabs(g.p.y - w.y) > kGirderReach - kGirderStep ||
        std::fabs(g.p.z - w.z) > kGirderReach - kGirderStep)
        return Refuse(why, "reach");
    double v = 0;
    if (g_io.Num("Water.Level", &v) && g.p.y - 20.f <= static_cast<float>(v)) return Refuse(why, "water");
    if (g_io.Num("Land.InitialMaxHeight", &v) && g.p.y + 20.f >= static_cast<float>(v) + 750.f) return Refuse(why, "ceiling");
    if (g_io.Num("Girder.TotalNumberPlaced", &v) && v >= kGirderLimit) return Refuse(why, "limit");
    // the one angle PC allows is 0 (no input rotates the slab); any other is answered with it
    const bool snapped = std::fabs(std::remainder(angle, 360.f)) > 0.01f;
    return g_run.StartGirder(g, snapped);
}

bool Cancel() {
    if (!g_run.Busy()) return false;
    g_run.Cancel("cancelled");
    return true;
}

Sent Signal(const std::string& name, const std::string& text, const char** why) {
    const GateIn g = Look(false);
    if (!g.roster) return *why = WhyName(Why::NoRoster), Sent::Refused;
    if (g.replay) return *why = WhyName(Why::Replay), Sent::Refused;
    if (std::find(g_signals.begin(), g_signals.end(), name) == g_signals.end() || bus::IdOf(name) == bus::kInvalidId)
        return *why = "unknown-signal", Sent::Refused;
    for (const Pending& p : g_queue)
        if (p.name == name && p.text == text) return Sent::Queued;
    if (g_queue.empty() && SignalGate(g)) {
        if (SendStr(name.c_str(), text.c_str())) return Sent::Now;
        return *why = "post-failed", Sent::Refused;
    }
    if (g_queue.size() >= kMaxQueue) return *why = "full", Sent::Refused;
    g_queue.push_back({name, text});
    LOG_INFO("[pilot] t=%u team=%d signal %s '%s' queued for this machine's next turn", Clock(), Facts().Current(), name.c_str(), text.c_str());
    return Sent::Queued;
}

bool SignalNow() { return SignalGate(Look(false)); }
Sent CoreSignal(const char* name, const std::string& text, const char** why) {
    if (SignalNow() && SendStr(name, text.c_str())) return Sent::Now;
    return *why = "not-now", Sent::Refused;
}

void AddSignal(const char* name) {
    if (std::find(g_signals.begin(), g_signals.end(), name) == g_signals.end()) g_signals.push_back(name);
}

Status Now() {
    Status s;
    s.firing = g_run.Firing();
    s.busy = g_run.Busy();
    s.choosing = Rd<uint32_t>(kWormSelect) != 0;
    if (const GateIn g = Look(false); g.computer && g.local) {
        s.fuse = g_io.Value(Set::Fuse);
        s.herd = g_io.Value(Set::Herd);
    }
    g_run.EachHeld([&](int in, bool down) {
        if (down) s.held.push_back(InputName(in));
    });
    s.queued = static_cast<int>(g_queue.size());
    return s;
}
}  // namespace melange::pilot
