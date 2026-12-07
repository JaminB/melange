// The core test_* MCP tools (Melange 0.18): test_state, test_select_weapon, test_fire, test_skip_turn, test_shot and
// test_quit_now, for any MCP client (Melange.exe --mcp, an external Claude Code, erg-mcp's fleet) to play and check a
// match on this machine. They exist only while [Testing] Enabled=1 (a live key, default 0, in public builds too): the
// Frame event adds them through melange::mcp::AddTool (kToolTesting, so the registry also hides them when the key is 0)
// and removes them when the key goes back to 0. level.test.* and input.drive are separate and unchanged.
//
// NET SAFETY. A network match is lockstep: every machine runs the same simulation from the same replicated inputs, and
// anything one machine does to the simulation alone desyncs it (Wormsign's desync check, the turn-end validation and
// the time-sync check all end such a match). So, in a network match:
// 1. No sim Lua, ever. The offline paths (test_select_weapon's and test_skip_turn's sim-tick queue, simbridge::EvalMatch
//    from a sim tick hook, as level.test.* does) are refused and their queue is dropped whenever the session is online.
// 2. Input tools act only on the machine that owns the active turn: the engine's own answer (NetPlayer +0x4e of the
//    current player, the test behind its replication gate 0x539c00), checked when the tool is called and again before
//    every post, and never for a CPU team. A replicated send from a machine that does not own the turn is applied on
//    that machine alone (the record never reaches the network queue), which is exactly a desync; so on any other
//    machine the tools refuse and post nothing.
// 3. They send only what a player's own input sends. test_select_weapon is the weapon panel's pick:
//    Weapon.DelayedPanelChanged <id> through the ReplayMessageStore int sender 0x5427f0, stamped for the next tick, as
//    the panel does at 0x600d0c (and with no frontend layer open, so FixPanelSelectUnderMenu's case never arises).
//    test_fire and test_skip_turn hold the engine's Input.* messages through the Controls drive
//    (controls::DriveActiveTurn: the input service's button poster 0x5056b0, the path a bound key takes), which the
//    engine replicates as a key press. Wormsign records both like live input.
// 4. Nothing touches timers, the camera or the turn order: test_skip_turn online is Skip Go fired by its owner (the
//    Prod when the worm has no Skip Go), never Timer.TurnTimedOut; test_shot reads the back buffer and never sets a
//    camera override (render.camera's FlyCam/turn-end hazard, wum-net-timesync-abort, stays out of network matches).
// 5. test_state only reads, and its digest (hp, deaths, every team's ammo) is latched at each turn start, so a harness
//    compares peers turn by turn instead of trusting this argument.
// 6. test_quit_now terminates the process (logs flushed first): no quit message, no Steam save, no match result.
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "input/controls.h"
#include "lua/sandbox_core.h"
#include "lua/sim/bridge_internal.h"
#include "melange/bus.h"
#include "melange/gamestate.h"
#include "melange/jlog.h"
#include "melange/mcp.h"
#include "melange/sim.h"
#include "mods/lobby.h"
#include "net/net.h"
#include "oasis/providers.h"
#include "oasis/rpc/test_tools_logic.h"
#include "teams/w32/w32.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"
#include "weapons/engine.h"

namespace melange::oasis::providers {
namespace {
namespace tt = melange::testtools;
namespace gs = melange::gamestate;
using melange::mcp::ToolResult;

constexpr uintptr_t kIntSender = 0x5427f0;       // ReplayMessageStore int sender, cdecl(id, value, time)
constexpr uintptr_t kWormAmmo = 0x50d640;        // cdecl(wormIndex, weaponId) -> ammo: 0 none or delayed, -1 unlimited
constexpr uintptr_t kTaskManagerPtr = 0x96d030;  // TaskManager*; +0x38 the logical (sim) clock, ms
constexpr uintptr_t kFrontendLayers = 0x97a614;  // frontend layers open (the pause menu, popups)
constexpr size_t kMaxImageBase64 = 900 * 1024;   // an Oasis message is at most 1 MB

int g_handles[std::size(tt::kTools)] = {};
bool g_registered = false;

// ---- engine access (main thread)
bool CodeOk(uintptr_t at, std::initializer_list<int> bytes) {
    static std::vector<std::pair<uintptr_t, bool>> s_seen;
    for (const auto& [a, ok] : s_seen)
        if (a == at) return ok;
    const bool ok = mem::Expect(at, bytes);
    if (!ok) LOG_WARN("[testtools] the code at %08x is not build #1077's: that part of the test tools is off", static_cast<unsigned>(at));
    s_seen.push_back({at, ok});
    return ok;
}

bool Online() {
    return wum::Phase() != wum::SessionPhase::None || handshake::lobby::Current() != 0;
}

// INT_MIN when it can not be read
int CallAmmo(int worm, int weapon) {
    __try {
        return reinterpret_cast<int(__cdecl*)(int, int)>(kWormAmmo)(worm, weapon);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return INT_MIN;
    }
}
int Ammo(int worm, int weapon) {
    if (worm < 0 || worm >= teams::w32::Slots() || weapon < 1 || weapon >= weapons::engine::kEnumCount || weapon == 0x43) return INT_MIN;
    // The worm bound at 0x50d643 is 0x10 in #1077 and 0x20 once the 32-worm layer is installed (in every mode).
    static const bool ok = mem::Expect(kWormAmmo, {0x83, 0xec, 0x1c, 0x83, 0x7c, 0x24, 0x20, -1, 0x53, 0x8b, 0x5c, 0x24}) &&
                           (mem::Expect(kWormAmmo + 7, {0x10}) || mem::Expect(kWormAmmo + 7, {0x20}));
    if (!ok) {
        CodeOk(kWormAmmo, {0x83, 0xec, 0x1c, 0x83, 0x7c, 0x24, 0x20, 0x10, 0x53, 0x8b, 0x5c, 0x24});   // logs once
        return INT_MIN;
    }
    return CallAmmo(worm, weapon);
}

bool CallIntSender(uint16_t id, int value, uint32_t time) {
    __try {
        reinterpret_cast<void(__cdecl*)(uint32_t, uint32_t, uint32_t)>(kIntSender)(id, static_cast<uint32_t>(value), time);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool MenuOpen() {
    int32_t n = 0;
    return mem::SafeRead(kFrontendLayers, &n, sizeof n) && n != 0;
}

// The panel's own items (the grid at weapons::engine::kPanel); 67 is an empty cell.
bool OnPanel(int id) {
    if (id == 0x43) return false;
    const auto* cells = reinterpret_cast<const int32_t*>(weapons::engine::kPanel);
    for (int k = 0; k < 7 * 6; ++k)
        if (cells[k * 2] == id) return true;
    return false;
}
std::vector<int> PanelIds() {
    std::vector<int> ids;
    for (int i = 1; i < weapons::engine::kEnumCount; ++i)
        if (OnPanel(i)) ids.push_back(i);
    return ids;
}
std::string WeaponName(int id) {
    const char* n = id >= 0 ? weapons::engine::EnumName(id) : nullptr;
    return n ? n : "";
}

// An id or a name (kWeaponBazooka, bazooka, kUtilitySkipGo, skipgo), on the panel. -1 with *why.
int ResolveWeapon(const json::Value& w, std::string* why) {
    int id = -1;
    if (w.IsNumber()) {
        id = static_cast<int>(w.number);
    } else if (w.IsString()) {
        auto lower = [](std::string s) {
            for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            return s;
        };
        const std::string want = lower(w.string);
        for (int i = 1; i < weapons::engine::kEnumCount && id < 0; ++i) {
            const std::string n = lower(WeaponName(i));
            if (!n.empty() && (n == want || n == "kweapon" + want || n == "kutility" + want)) id = i;
        }
        if (id < 0) return *why = "weapon: unknown name '" + w.string + "' (an engine name such as kWeaponBazooka, or bazooka)", -1;
    }
    if (id < 1 || id >= weapons::engine::kEnumCount || !OnPanel(id))
        return *why = "weapon: only the weapon panel's items can be taken (ids 1-29 and 34-43)", -1;
    return id;
}

// ---- state shared by the tools (main thread)
struct View {
    gs::Snapshot snap{};
    bool ok = false;
    tt::ActCtx ctx;
    const gs::Worm* active = nullptr;
};
View ReadNow() {
    View r;
    r.ok = gs::Read(&r.snap);
    const sandbox::GameState& g = sandbox::Game();
    tt::ActCtx& c = r.ctx;
    c.inMatch = sim::InMatch() && r.ok && r.snap.match.inMatch;
    c.online = Online();
    c.netInGame = wum::Phase() == wum::SessionPhase::Match;
    c.phase = g.phase ? g.phase : "none";
    c.menuOpen = MenuOpen();
    const wum::Tri cur = wum::CurrentPlayerIsLocal();
    c.currentLocal = cur == wum::Tri::Yes ? 2 : cur == wum::Tri::No ? 1 : 0;
    if (c.inMatch && r.snap.match.currentTeam >= 0) {
        c.team = r.snap.match.currentTeam;
        c.worm = r.snap.match.activeWorm;
        for (int i = 0; i < r.snap.TeamTotal(); ++i)
            if (r.snap.TeamAt(i).slot == c.team) {
                c.teamAi = r.snap.TeamAt(i).ai;
                c.teamLocal = r.snap.TeamAt(i).local;
            }
        for (int i = 0; i < r.snap.wormCount; ++i)
            if (r.snap.worms[i].slot == c.worm) r.active = &r.snap.worms[i];
    }
    return r;
}

std::string DigestOf(const gs::Snapshot& s) {
    std::vector<tt::DigestWorm> worms;
    std::vector<tt::DigestAmmo> ammo;
    for (int i = 0; i < s.wormCount; ++i) {
        const gs::Worm& w = s.worms[i];
        worms.push_back({w.slot, w.team, w.health, w.alive});
    }
    std::sort(worms.begin(), worms.end(), [](const tt::DigestWorm& a, const tt::DigestWorm& b) { return a.slot < b.slot; });
    const std::vector<int> ids = PanelIds();
    for (int t = 0; t < gs::kMaxTeams; ++t) {
        int slot = -1;
        for (const tt::DigestWorm& w : worms)
            if (w.team == t) {
                slot = w.slot;
                break;
            }
        if (slot < 0) continue;
        for (int id : ids) {
            const int a = Ammo(slot, id);
            ammo.push_back({t, id, a == INT_MIN ? -2 : a});
        }
    }
    return tt::Digest(worms, ammo);
}

struct TurnDigest {
    uint32_t turn, tick;
    int team;
    std::string digest;
};
std::deque<TurnDigest> g_turnDigests;   // the last 32 turn starts of this match
uint32_t g_digestSerial = 0, g_lastTurn = 0;

// The sim-tick queue: engine Lua for the match VM, run at the next tick (offline only; dropped online).
std::mutex g_mx;
std::deque<std::string> g_queue;
int g_hook = 0;

void OnTick(uint32_t tick, void*) {
    std::deque<std::string> q;
    {
        std::lock_guard lk(g_mx);
        q.swap(g_queue);
    }
    if (q.empty()) return;
    if (Online()) {
        LOG_WARN("[testtools] tick %u: %zu queued sim message(s) dropped: the session is online", tick, q.size());
        return;
    }
    for (const std::string& code : q) {
        const sandbox::EvalOut r = simbridge::EvalMatch(code);
        if (!r.ok) LOG_WARN("[testtools] tick %u: %s -> %s", tick, code.c_str(), r.text.c_str());
        else LOG_INFO("[testtools] tick %u: %s", tick, code.c_str());
    }
}

bool QueueSim(const std::string& code, std::string* why) {
    if (Online()) return *why = "the sim-tick path is offline only", false;
    if (!g_hook) g_hook = sim::AddTickHook(&OnTick, nullptr, 51);
    if (!g_hook) return *why = "the sim tick hook is unavailable", false;
    std::lock_guard lk(g_mx);
    g_queue.push_back(code);
    return true;
}

// The panel's pick: offline through the sim-tick queue, online as the panel itself sends it.
bool SelectNow(int weapon, std::string* how, std::string* why) {
    if (!Online()) {
        char code[96];
        snprintf(code, sizeof code, "SendIntMessage('Weapon.DelayedPanelChanged', %d)", weapon);
        *how = "sim-tick";
        return QueueSim(code, why);
    }
    // online: recheck the owner right before the send (the gate the engine itself applies to its network queue)
    if (wum::CurrentPlayerIsLocal() != wum::Tri::Yes) return *why = "this machine does not own the active turn", false;
    if (MenuOpen()) return *why = "a menu is open on this machine", false;
    // safetyhook may have replaced the first instruction (Wormsign's capture hook): check the bytes after it
    if (!CodeOk(kIntSender + 5, {0x83, 0xec, 0x10, 0x56, 0x8b, 0x74, 0x24, 0x20, 0x3b, 0x70, 0x38}))
        return *why = "the panel's send is unavailable on this game build", false;
    const bus::MsgId id = bus::IdOf("Weapon.DelayedPanelChanged");
    if (id == bus::kInvalidId) return *why = "Weapon.DelayedPanelChanged is not registered", false;
    uint32_t tm = 0, now = 0;
    if (!mem::SafeRead(kTaskManagerPtr, &tm, sizeof tm) || !tm || !mem::SafeRead(tm + 0x38, &now, sizeof now))
        return *why = "the sim clock is unreadable", false;
    const uint32_t stamp = (now / 20 + 1) * 20;   // the panel's own stamp: the next tick
    if (!CallIntSender(id, weapon, stamp)) return *why = "the send faulted", false;
    *how = "panel";
    LOG_INFO("[testtools] Weapon.DelayedPanelChanged %d sent as the panel does (stamp %u)", weapon, stamp);
    return true;
}

// ---- the fire sequencer and its last outcome
tt::Sequencer g_seq;
std::string g_seqTool;            // "test_fire" | "test_skip_turn"
std::string g_lastFire = "{}";    // test_state's `fire`
uint32_t g_seqTurn = 0;

std::string FireJson() {
    if (!g_seq.Active()) return g_lastFire;
    const tt::FirePlan& p = g_seq.Plan();
    return jsonmini::Obj().Str("tool", g_seqTool).Str("stage", g_seq.StageName()).Int("weapon", p.weapon)
        .Str("weaponName", WeaponName(p.weapon)).UInt("turn", g_seqTurn).End();
}

void FinishSeq(bool ok) {
    const tt::FirePlan& p = g_seq.Plan();
    jsonmini::Obj o;
    o.Str("tool", g_seqTool).Str("stage", ok ? "done" : "failed").Int("weapon", p.weapon).Str("weaponName", WeaponName(p.weapon))
        .UInt("turn", g_seqTurn);
    if (!ok) o.Str("why", g_seq.Why());
    g_lastFire = o.End();
    LOG_INFO("[testtools] %s %s%s%s", g_seqTool.c_str(), ok ? "done" : "failed", ok ? "" : ": ", ok ? "" : g_seq.Why().c_str());
}

void StepSeq() {
    if (!g_seq.Active()) return;
    const View r = ReadNow();
    const char* why = tt::WhyCannotAct(r.ctx);
    int ms = 0;
    const tt::Act a = g_seq.Step(GetTickCount64(), why == nullptr, why, r.active ? r.active->weapon : -1, &ms);
    std::string err, how;
    switch (a) {
        case tt::Act::Select:
            if (!SelectNow(g_seq.Plan().weapon, &how, &err)) g_seq.Cancel("the weapon was not taken: " + err);
            break;
        case tt::Act::AimUp:
            if (!controls::DriveActiveTurn({"Input.AimUp"}, ms, &err)) g_seq.Cancel("aim: " + err);
            break;
        case tt::Act::AimDown:
            if (!controls::DriveActiveTurn({"Input.AimDown"}, ms, &err)) g_seq.Cancel("aim: " + err);
            break;
        case tt::Act::Fire:
            if (!controls::DriveActiveTurn({g_seq.Plan().fireInput}, ms, &err)) g_seq.Cancel("fire: " + err);
            break;
        case tt::Act::Done: FinishSeq(true); return;
        case tt::Act::Fail: FinishSeq(false); return;
        case tt::Act::None: return;
    }
    if (!g_seq.Active()) FinishSeq(false);
}

// ---- results
void Structured(ToolResult& out, const std::string& json) {
    out.structuredJson = json;
    out.text = json;
}
void Error(ToolResult& out, const std::string& why) {
    out.isError = true;
    out.text = why;
}
bool ParseArgs(std::string_view argsJson, json::Value* v, ToolResult& out) {
    json::Error e;
    if (json::Parse(argsJson, v, &e) && v->IsObject()) return true;
    Error(out, "arguments: not a JSON object");
    return false;
}
int IntArg(const json::Value& v, const char* key, int def) {
    const json::Value* x = v.Get(key);
    return x && x->IsNumber() ? static_cast<int>(x->number) : def;
}

// Refuses a weapon the active worm has none of (0: none, or delayed). Unknown counts never refuse.
bool CheckAmmo(const View& r, int weapon, ToolResult& out) {
    const int a = Ammo(r.ctx.worm, weapon);
    if (a == 0) {
        Error(out, "the active worm has no " + WeaponName(weapon) + " (none left, or it is delayed this turn)");
        return false;
    }
    return true;
}

// ---- the tools
void State(std::string_view, ToolResult& out, void*) {
    const View r = ReadNow();
    const sandbox::GameState& g = sandbox::Game();
    const char* phase = (g.inMatch || wum::Phase() == wum::SessionPhase::Match) ? "match"
                        : (wum::Phase() == wum::SessionPhase::Lobby || handshake::lobby::Current() != 0) ? "lobby"
                                                                                                          : "menu";
    jsonmini::Obj o;
    o.Str("scene", g.scene).Str("phase", phase).Str("net", wum::PhaseName(wum::Phase())).Bool("online", r.ctx.online);
    if (const uint64_t lobby = handshake::lobby::Current()) {
        const uint64_t me = handshake::lobby::Me(), owner = handshake::lobby::Owner();
        std::vector<uint64_t> ids = handshake::lobby::Members();
        ids.insert(ids.begin(), me);
        jsonmini::Arr ms;
        for (uint64_t m : ids)
            ms.Raw(jsonmini::Obj().Str("id", std::to_string(m)).Str("name", handshake::lobby::Name(m)).Bool("me", m == me)
                       .Bool("owner", m == owner).End());
        o.Raw("members", ms.End());
    } else {
        o.Raw("members", "[]");
    }
    o.Bool("inMatch", r.ctx.inMatch);
    if (r.ctx.inMatch) {
        const gs::Match& m = r.snap.match;
        const char* why = tt::WhyCannotAct(r.ctx);
        o.UInt("turn", m.turnsStarted).Str("turnPhase", r.ctx.phase).Int("team", m.currentTeam).Int("worm", m.activeWorm)
            .Bool("localTurn", tt::LocalTurn(r.ctx)).Bool("canAct", why == nullptr);
        if (why) o.Str("whyNot", why);
        o.Int("turnMsLeft", m.turnMsLeft).Int("roundMsLeft", m.roundMsLeft).Bool("suddenDeath", m.suddenDeath)
            .Float("water", m.waterLevel).UInt("tick", sim::Tick());
        jsonmini::Arr teams;
        for (int i = 0; i < r.snap.TeamTotal(); ++i) {
            const gs::Team& t = r.snap.TeamAt(i);
            teams.Raw(jsonmini::Obj().Int("team", t.slot).Str("name", t.name).Bool("ai", t.ai).Bool("local", t.local).End());
        }
        o.Raw("teams", teams.End());
        jsonmini::Arr worms;
        for (int i = 0; i < r.snap.wormCount; ++i) {
            const gs::Worm& w = r.snap.worms[i];
            char pos[96];
            snprintf(pos, sizeof pos, "[%.2f,%.2f,%.2f]", w.pos.x, w.pos.y, w.pos.z);
            worms.Raw(jsonmini::Obj().Int("slot", w.slot).Int("team", w.team).Str("name", w.name).Int("hp", w.health)
                          .Bool("alive", w.alive).Raw("pos", pos).Int("weapon", w.weapon).Str("weaponName", WeaponName(w.weapon)).End());
        }
        o.Raw("worms", worms.End());
        jsonmini::Arr inv;
        if (r.ctx.worm >= 0)
            for (int id : PanelIds()) {
                const int a = Ammo(r.ctx.worm, id);
                if (a != 0 && a != INT_MIN) inv.Raw(jsonmini::Obj().Int("id", id).Str("name", WeaponName(id)).Int("ammo", a).End());
            }
        o.Raw("inventory", inv.End()).Str("digest", DigestOf(r.snap));
    }
    jsonmini::Arr tds;
    for (const TurnDigest& d : g_turnDigests)
        tds.Raw(jsonmini::Obj().UInt("turn", d.turn).Int("team", d.team).UInt("tick", d.tick).Str("digest", d.digest).End());
    o.Raw("turnDigests", tds.End()).Raw("fire", FireJson());
    Structured(out, o.End());
}

void SelectWeapon(std::string_view args, ToolResult& out, void*) {
    json::Value v;
    if (!ParseArgs(args, &v, out)) return;
    std::string why;
    const json::Value* w = v.Get("weapon");
    const int id = w ? ResolveWeapon(*w, &why) : -1;
    if (id < 0) return Error(out, why.empty() ? "weapon is required" : why);
    const View r = ReadNow();
    if (const char* no = tt::WhyCannotAct(r.ctx)) return Error(out, no);
    if (g_seq.Active()) return Error(out, g_seqTool + " is still running (test_state's fire)");
    if (!CheckAmmo(r, id, out)) return;
    std::string how;
    if (!SelectNow(id, &how, &why)) return Error(out, why);
    Structured(out, jsonmini::Obj().Bool("sent", true).Int("weapon", id).Str("name", WeaponName(id)).Str("via", how)
                        .UInt("turn", r.snap.match.turnsStarted).End());
}

bool StartSeq(const char* tool, const tt::FirePlan& plan, const View& r, ToolResult& out) {
    if (g_seq.Active()) {
        Error(out, g_seqTool + " is still running (test_state's fire)");
        return false;
    }
    if (!controls::Available()) {
        Error(out, "the Controls module is not installed ([Controls] Enabled, a known game build)");
        return false;
    }
    g_seqTool = tool;
    g_seqTurn = r.snap.match.turnsStarted;
    g_seq.Start(plan, GetTickCount64());
    return true;
}

void Fire(std::string_view args, ToolResult& out, void*) {
    json::Value v;
    if (!ParseArgs(args, &v, out)) return;
    tt::FirePlan p;
    std::string why;
    if (const json::Value* w = v.Get("weapon"); w && !w->IsNull()) {
        p.weapon = ResolveWeapon(*w, &why);
        if (p.weapon < 0) return Error(out, why);
    }
    p.aimUpMs = IntArg(v, "aimUpMs", 0);
    p.aimDownMs = IntArg(v, "aimDownMs", 0);
    p.fireMs = IntArg(v, "fireMs", 300);
    const View r = ReadNow();
    if (const char* no = tt::WhyCannotAct(r.ctx)) return Error(out, no);
    if (p.weapon >= 0 && !CheckAmmo(r, p.weapon, out)) return;
    if (!StartSeq("test_fire", p, r, out)) return;
    StepSeq();   // the first step now: a select goes out with this call
    Structured(out, jsonmini::Obj().Bool("started", true).Int("weapon", p.weapon).Str("weaponName", WeaponName(p.weapon))
                        .Int("aimUpMs", p.aimUpMs).Int("aimDownMs", p.aimDownMs).Int("fireMs", p.fireMs)
                        .Bool("online", r.ctx.online).Raw("fire", FireJson()).End());
}

void SkipTurn(std::string_view, ToolResult& out, void*) {
    const View r = ReadNow();
    if (const char* no = tt::WhyCannotAct(r.ctx)) return Error(out, no);
    std::string why;
    if (!r.ctx.online) {
        if (g_seq.Active()) return Error(out, g_seqTool + " is still running (test_state's fire)");
        if (!QueueSim("SendMessage('Timer.TurnTimedOut')", &why)) return Error(out, why);
        Structured(out, jsonmini::Obj().Bool("sent", true).Str("via", "Timer.TurnTimedOut").UInt("turn", r.snap.match.turnsStarted).End());
        return;
    }
    const int weapon = tt::SkipWeapon(Ammo(r.ctx.worm, tt::kSkipGo), Ammo(r.ctx.worm, tt::kProd));
    if (weapon < 0) return Error(out, "the active worm has neither Skip Go nor the Prod: use test_fire with another weapon");
    tt::FirePlan p;
    p.weapon = weapon;
    p.fireMs = 120;
    if (!StartSeq("test_skip_turn", p, r, out)) return;
    StepSeq();
    Structured(out, jsonmini::Obj().Bool("started", true).Str("via", weapon == tt::kSkipGo ? "Skip Go" : "Prod")
                        .UInt("turn", r.snap.match.turnsStarted).Raw("fire", FireJson()).End());
}

void Shot(std::string_view args, ToolResult& out, void*) {
    json::Value v;
    if (!ParseArgs(args, &v, out)) return;
    const json::Value* n = v.Get("name");
    const std::string name = "test_" + (n && n->IsString() ? n->string : std::string());
    int width = IntArg(v, "width", 960);
    std::string png, path, why;
    int w = 0, h = 0;
    for (;;) {
        if (!ShotPng(name, width, &png, &path, &w, &h, &why)) return Error(out, why);
        if (tt::Base64(png).size() <= kMaxImageBase64 || width <= 160) break;
        width = std::max(160, width * 3 / 4);   // too big for one Oasis message: smaller
    }
    melange::mcp::Image img;
    img.data = tt::Base64(png);
    img.mimeType = "image/png";
    out.images.push_back(std::move(img));
    out.structuredJson = jsonmini::Obj().Str("path", path).Int("width", w).Int("height", h).UInt("bytes", png.size()).End();
    out.text = out.structuredJson;
}

DWORD WINAPI QuitThread(LPVOID) {
    Sleep(500);   // the answer goes out first
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

void QuitNow(std::string_view args, ToolResult& out, void*) {
    json::Value v;
    if (!ParseArgs(args, &v, out)) return;
    const json::Value* reason = v.Get("reason");
    LOG_WARN("[testtools] test_quit_now (%s): flushing the logs and terminating the process; nothing else is written",
             reason && reason->IsString() ? reason->string.c_str() : "no reason given");
    sandbox::FlushAllStorage();
    jlog::Flush(1500);
    HANDLE t = CreateThread(nullptr, 0, &QuitThread, nullptr, 0, nullptr);
    if (!t) TerminateProcess(GetCurrentProcess(), 0);
    else CloseHandle(t);
    Structured(out, jsonmini::Obj().Bool("quitting", true).UInt("pid", GetCurrentProcessId()).End());
}

const melange::mcp::ToolFn kFns[] = {&State, &SelectWeapon, &Fire, &SkipTurn, &Shot, &QuitNow};
const uint32_t kFlags[] = {
    melange::mcp::kToolReadOnly | melange::mcp::kToolIdempotent,
    melange::mcp::kToolMutating,
    melange::mcp::kToolMutating,
    melange::mcp::kToolMutating,
    melange::mcp::kToolMutating,
    melange::mcp::kToolMutating | melange::mcp::kToolDestructive,
};
static_assert(std::size(kFns) == std::size(tt::kTools) && std::size(kFlags) == std::size(tt::kTools));

void Register(bool on) {
    if (on == g_registered) return;
    if (on) {
        int n = 0;
        for (size_t i = 0; i < std::size(tt::kTools); ++i) {
            const tt::ToolDecl& d = tt::kTools[i];
            g_handles[i] = melange::mcp::AddTool(d.name, d.title, d.description, d.schema, kFns[i], nullptr,
                                                 kFlags[i] | melange::mcp::kToolTesting);
            if (g_handles[i]) ++n;
            else LOG_WARN("[testtools] %s was refused by the tool registry", d.name);
        }
        LOG_INFO("[testtools] [Testing] Enabled=1: %d test tools registered", n);
    } else {
        for (int& h : g_handles) {
            if (h) melange::mcp::RemoveTool(h);
            h = 0;
        }
        g_seq.Cancel("[Testing] Enabled was turned off");
        {
            std::lock_guard lk(g_mx);
            g_queue.clear();
        }
        LOG_INFO("[testtools] [Testing] Enabled=0: the test tools are removed");
    }
    g_registered = on;
}

void OnFrame() {
    static uint64_t s_frame = 0;
    if ((s_frame++ % 15) == 0) Register(config::GetBool("Testing", "Enabled", false));
    if (!g_registered) return;
    // a new match: the digests and any queued sim message belong to the old one
    if (sim::MatchSerial() != g_digestSerial) {
        g_digestSerial = sim::MatchSerial();
        g_turnDigests.clear();
        g_lastTurn = 0;
        g_lastFire = "{}";
        g_seq.Cancel("the match ended");
        std::lock_guard lk(g_mx);
        g_queue.clear();
    }
    if (g_seq.Active()) StepSeq();
    if (!sim::InMatch()) return;
    gs::Snapshot s;
    if (!gs::Read(&s) || !s.match.inMatch || s.match.turnsStarted == g_lastTurn) return;
    g_lastTurn = s.match.turnsStarted;
    g_turnDigests.push_back({s.match.turnsStarted, sim::Tick(), s.match.currentTeam, DigestOf(s)});
    if (g_turnDigests.size() > 32) g_turnDigests.pop_front();
    LOG_INFO("[testtools] turn %u started (team %d): digest %s", s.match.turnsStarted, s.match.currentTeam,
             g_turnDigests.back().digest.c_str());
}
}  // namespace

void InstallTestTools() { events::Subscribe(events::Event::Frame, [] { OnFrame(); }); }
}  // namespace melange::oasis::providers
