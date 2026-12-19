// See takeover.h. What each hook is for: docs/developer-guide.md "Seat takeover".
#include "teams/takeover/takeover.h"

#include <windows.h>

#include <safetyhook.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "lua/engine50.h"
#include "lua/event_names.h"
#include "lua/sandbox_core.h"
#include "melange/bus.h"
#include "melange/gamestate.h"
#include "melange/jlog.h"
#include "melange/sim.h"
#include "melange/testcmd.h"
#include "mods/lobby.h"
#include "net/net.h"
#include "net/peerbus.h"
#include "net/peerbus_api.h"
#include "pilot/pilot.h"
#include "teams/cpu/cpu.h"
#include "teams/nostats.h"
#include "teams/t8/t8.h"
#include "teams/t8/t8_init.h"
#include "teams/takeover/logic.h"
#include "weapons/engine.h"

namespace melange::teams::takeover {
namespace {
namespace lobby = handshake::lobby;
namespace wire = peerbus::wire;
using cpu::Facts;

constexpr uintptr_t kSurrenderPlayer = wum::addr::SurrenderPlayer;  // thiscall(ns, index): a player's machine is gone
constexpr uintptr_t kSurrenderInTurn = 0x7088ef;   // thiscall(ns, NetPlayer*): Turn.Started of a player who is gone (or 0)
constexpr uintptr_t kTurnEnded = 0x707bc5;         // thiscall(ns, event): GameLogic.Turn.Ended
constexpr uintptr_t kDisableInput = 0x709a3e;      // thiscall(ns): Net.DisableAllInput, the turn-end validation
constexpr uintptr_t kDiscardLatest = 0x540ea0;     // thiscall(store): a host migration throws the turn's messages away
constexpr uintptr_t kSetLead = 0x7065d7;           // thiscall(ns, ms)
constexpr uintptr_t kFifoErase = 0x63ac76;         // thiscall(vector, first, last): releases and removes
constexpr uintptr_t kMsgAlloc = 0x691705;          // thiscall([0x96d14c], bytes)
constexpr uintptr_t kMsgVtable = 0x81aa14;         // a message without a payload
constexpr uintptr_t kScheduleAt = 0x69a55e;        // cdecl(message, sim time)
constexpr uintptr_t kTeamData = 0x50bf60;          // cdecl(team); +0x18 the player's key
constexpr int kKeyOff[4] = {0x30, 0x98, 0xf8, 0x150};   // GameInitData: T1_Player..T4_Player
constexpr const char* kChannel = "melange-seats";
constexpr double kReportEveryMs = 300, kRequestEveryMs = 1000, kRepostMs = 3000;

bool g_on = false, g_hooked = false;
int g_level = 3, g_afkTurns = 2;
std::string g_me;                 // this machine's player key
Orders g_orders;
std::vector<bus::SubId> g_subs;
int g_tickHook = 0;
peerbus::ChannelId g_ch = 0;
SafetyHookInline g_hSurr, g_hInTurn, g_hEnded, g_hDisable, g_hDiscard;
std::set<int> g_asked;            // the host's policy wants the computer to play these teams
std::vector<std::pair<int, std::string>> g_rewrites;   // key writes that wait for NetService's Turn.Ended

// The turn whose player is gone.
struct Dead {
    enum Mode : uint8_t { None, Hold, Runs } mode = None;   // Hold: the sim waits; Runs: to the turn's end
    uint32_t turn = 0;
    std::string key;
    uint32_t lead = 0;            // Hold
    double since = 0;
    bool ends = false;            // Runs: by the decision d
    bool posted = false;
    Decision d;
} g_dead;
int g_testLag = 0;  // seats.testlag: this machine missed the last time sync of a player who left (ms its lead is behind)
Decision g_last;                  // the last decision of this match (turn 0: none), for a machine that missed it
std::map<std::string, Heard> g_heard;
bool g_inTurn = false, g_settle = false, g_online = false, g_alone = false;
double g_lastReport = 0, g_lastRequest = 0, g_lastAnswer = 0, g_postedAt = 0;
uint32_t g_posted = 0;

// ---------------------------------------------------------------- the engine
template <class T>
T Rd(uintptr_t a, T def = T{}) {
    T v = def;
    return a && mem::SafeRead(a, &v, sizeof v) ? v : def;
}
uint32_t Clock() { return Rd<uint32_t>(Rd<uint32_t>(wum::addr::TaskManagerPtr) + 0x38); }
uintptr_t Throttle() {
    const uintptr_t ns = wum::NetService();
    return ns ? Rd<uintptr_t>(ns + wum::off::Throttle) : 0;
}
bool InGame() {
    const uintptr_t ns = wum::NetService();
    return ns && Rd<uint8_t>(ns + wum::off::InGameFlag) == 1 && Rd<uint8_t>(ns + wum::off::GameEnded) == 0;
}
bool Migrating() { return Rd<uint8_t>(wum::NetService() + 0x4c3) != 0; }

template <class Fn>
bool Guard(Fn f) {   // no object with a destructor in f
    __try {
        f();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void SetLead(int32_t ms) {
    const uintptr_t ns = wum::NetService();
    if (ns) Guard([=] { reinterpret_cast<void(__thiscall*)(uintptr_t, int32_t)>(kSetLead)(ns, ms); });
}
void SetPaused(bool on) {
    const uintptr_t th = Throttle();
    if (!th || (Rd<uint8_t>(th + wum::off::ThrottlePaused) != 0) == on) return;
    Guard([=] { reinterpret_cast<void(__thiscall*)(uintptr_t, uint32_t)>(wum::addr::ThrottleSetPaused)(th, on ? 1u : 0u); });
}
uintptr_t TeamAt(int team) {
    uintptr_t p = 0;
    Guard([&] { p = reinterpret_cast<uintptr_t(__cdecl*)(uint32_t)>(kTeamData)(static_cast<uint32_t>(team)); });
    return p;
}
uintptr_t InitData() {
    gamestate::Var v;
    if (!gamestate::Var1("GM.GameInitData", &v) || v.type != gamestate::VarType::Container) return 0;
    const char* a = std::strstr(v.value, "\"addr\":");
    return a ? static_cast<uintptr_t>(std::strtoull(a + 7, nullptr, 10)) : 0;
}
std::string PlayerKey(uintptr_t player) { return player ? weapons::engine::XStringValue(player + 0x14) : std::string(); }

struct NetPlayer {
    std::string key;
    bool local = false, leaving = false;
};
std::vector<NetPlayer> Players() {
    std::vector<NetPlayer> out;
    const uintptr_t ns = wum::NetService();
    if (!ns || !InGame()) return out;
    const int n = wum::PlayerCount(ns);
    for (int i = 0; i < n && i < 16; ++i) {
        const uintptr_t p = wum::PlayerAt(ns, i);
        if (p) out.push_back({PlayerKey(p), Rd<uint8_t>(p + wum::off::PlayerIsLocal) != 0, Rd<uint8_t>(p + wum::off::PlayerSurrenderNext) == 1});
    }
    return out;
}
std::string KeyOfSteam(uint64_t id) {
    char b[16];
    snprintf(b, sizeof b, "ST:%x", static_cast<unsigned>(id & 0xffffffffu));
    return id ? b : "";
}
std::string HostKey() { return KeyOfSteam(lobby::Owner()); }
std::vector<std::string> Survivors() {
    std::vector<std::string> out;
    for (const NetPlayer& p : Players())
        if (!p.local && !p.leaving) out.push_back(p.key);
    return out;
}
bool Gone(const std::string& key, const std::vector<NetPlayer>& players) {
    if (g_alone) return key != g_me;
    if (players.empty()) return false;
    for (const NetPlayer& p : players)
        if (p.key == key) return p.leaving && !p.local;
    return true;
}

bool ScheduleEndTurn(uint32_t at) {
    const bus::MsgId id = bus::IdOf("GameLogic.EndTurn.Immediate");
    const uintptr_t pool = Rd<uintptr_t>(0x96d14c);
    if (id == bus::kInvalidId || !pool) return false;
    return Guard([=] {
        auto* m = reinterpret_cast<uint32_t*(__thiscall*)(uintptr_t, uint32_t)>(kMsgAlloc)(pool, 8);
        if (!m) return;
        m[0] = static_cast<uint32_t>(kMsgVtable);
        *reinterpret_cast<uint16_t*>(m + 1) = id;
        reinterpret_cast<void(__cdecl*)(void*, uint32_t)>(kScheduleAt)(m, at);
    });
}

// The turn-end checks the dead player's machine sent: nobody compares with them once its turn ends another way, and one that
// stays in the list aborts the match when the clock has passed it.
void PurgeChecks(const char* when) {
    const uintptr_t ns = wum::NetService();
    const uint32_t now = Clock();
    int out = 0;
    for (int i = static_cast<int>(Rd<uint32_t>(ns + wum::off::ValidationFifoCount)) - 1; i >= 0; --i) {
        const uintptr_t first = Rd<uintptr_t>(ns + wum::off::ValidationFifo);
        if (!first) break;
        const uintptr_t at = first + 4 * static_cast<uintptr_t>(i);
        const uint32_t t = Rd<uint32_t>(Rd<uintptr_t>(at) + wum::off::ValidationTime);
        if (t > now && !(g_dead.ends && t > g_dead.d.at)) continue;
        if (Guard([=] { reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t, uintptr_t)>(kFifoErase)(ns + wum::off::ValidationFifoCount, at, at + 4); })) ++out;
    }
    if (out) LOG_INFO("[takeover] %d validation message(s) of the player who left were dropped (%s)", out, when);
}

// ---------------------------------------------------------------- melange.seats
void Tell(const char* type, int team, const std::string& player) {
    const auto str = [](const std::string& s) {
        json::Value v;
        v.type = json::Type::String;
        v.string = s;
        return v;
    };
    json::Value p;
    p.type = json::Type::Object;
    p.members.emplace_back("type", str(type));
    if (team >= 0) {
        json::Value v;
        v.type = json::Type::Number;
        v.number = team;
        p.members.emplace_back("team", std::move(v));
    }
    if (!player.empty()) p.members.emplace_back("player", str(player));
    sandbox::QueueEvent(sandbox::ev::kSeats, std::move(p));
}

// ---------------------------------------------------------------- the peer channel
void Say(const std::string& text) {
    if (!g_ch) return;
    wire::Value v;
    v.type = wire::Value::Type::Str;
    v.s = text;
    std::vector<uint8_t> b;
    if (wire::EncodeValue(v, &b, nullptr)) peerbus::Broadcast(g_ch, b, true);
}

Report Mine() {
    Report r;
    r.turn = Facts().Turn();
    r.clock = Clock();
    r.lead = g_dead.lead;
    r.host = HostKey();
    r.decided = g_last.turn;
    const bool here = g_dead.mode != Dead::None && g_dead.turn == r.turn;
    if (here && g_dead.mode == Dead::Hold) r.st = Migrating() ? Standing::Live : Standing::Hold;
    else if (here && !g_dead.ends) r.st = Standing::Natural;
    else if (!here && g_inTurn && Throttle() && Rd<int32_t>(Throttle() + wum::off::ThrottleLead) < 0) r.st = Standing::Natural;
    return r;
}

// ---------------------------------------------------------------- a turn whose player is gone
void RunOn(const char* why) {
    const uintptr_t th = Throttle();
    if (th && Rd<uint8_t>(th + wum::off::ThrottleMask) != 0x3f) {
        // A host migration waits for the turn's messages from the turn's player, who is gone.
        LOG_INFO("[takeover] the throttle's mask was %02x: filled", Rd<uint8_t>(th + wum::off::ThrottleMask));
        wum::WriteByte(th + wum::off::ThrottleMask, 0x3f);
    }
    g_dead.mode = Dead::Runs;
    SetLead(-1);
    SetPaused(false);
    LOG_INFO("[takeover] turn %u runs to its end: %s, simT=%u", g_dead.turn, why, Clock());
}

void Begin(const std::string& key, const char* from) {
    if (g_dead.mode != Dead::None && g_dead.turn == Facts().Turn()) return;
    const uintptr_t th = Throttle();
    int32_t lead = th ? Rd<int32_t>(th + wum::off::ThrottleLead) : -1;
    if (g_testLag > 0 && lead > static_cast<int32_t>(Clock())) lead = (std::max)(lead - g_testLag, static_cast<int32_t>(Clock()));
    g_dead = Dead{};
    g_dead.turn = Facts().Turn();
    g_dead.key = key;
    g_dead.since = peerbus::NowMs();
    g_heard.clear();
    g_lastReport = 0;
    LOG_WARN("[takeover] %s: the player of turn %u, %s, is gone; team %d, lead %d, simT=%u, host %s", from, g_dead.turn, key.c_str(), Facts().Current(),
             lead, Clock(), HostKey().c_str());
    jlog::Rec("takeover", jlog::Level::Info, "owner_gone").Uint("turn", g_dead.turn).Str("key", key).Int("lead", lead).Uint("simT", Clock());
    if (lead < 0 || !g_inTurn) return RunOn(g_inTurn ? "its player had finished it" : "it is over");
    g_dead.mode = Dead::Hold;
    g_dead.lead = lead > 0 ? static_cast<uint32_t>(lead) : Clock();
    SetPaused(true);
    Tell("holding", Facts().Current(), key);
}

void End(const Decision& d, const char* from) {
    g_last = d;
    g_dead.ends = true;
    g_dead.d = d;
    LOG_INFO("[takeover] decision (%s): turn %u ends at simT=%u (now %u, lead %u), %s's teams go to %s", from, d.turn, d.at, Clock(), g_dead.lead,
             d.key.c_str(), d.to.c_str());
    jlog::Rec("takeover", jlog::Level::Info, "decision").Uint("turn", d.turn).Uint("at", d.at).Uint("simT", Clock()).Str("key", d.key).Str("to", d.to);
    PurgeChecks("decision");
    RunOn("decided");
}

void HoldFrame(double now) {
    SetPaused(true);
    const Report mine = Mine();
    if (now - g_lastReport >= kReportEveryMs) {
        g_lastReport = now;
        Say(Encode(mine));
    }
    if (mine.st != Standing::Hold) return;
    const Verdict v = Decide(g_me, mine, g_heard, Survivors(), now, now - g_dead.since);
    if (v.what == Verdict::Natural) return RunOn("another machine has seen it end");
    if (v.what != Verdict::End) return;
    if (v.late) LOG_WARN("[takeover] a machine had run past the earliest lead: the machines may differ from here on");
    if (v.missing) LOG_WARN("[takeover] decided without every machine's report");
    Decision d;
    d.turn = g_dead.turn;
    d.at = v.at;
    d.key = g_dead.key;
    d.to = g_me;
    d.level = g_level;
    Say(Encode(d));
    End(d, "made here");
}

bool Post(const Order& o, const char* who, double now) {
    if (g_posted == o.epoch && now - g_postedAt < kRepostMs) return true;   // on its way to this machine's next tick
    const char* why = "";
    const bool ok = pilot::CoreSignal(kTakeMessage, Encode(o), &why) == pilot::Sent::Now;
    LOG_INFO("[takeover] %s: '%s' %s", who, Encode(o).c_str(), ok ? "posted" : why);
    if (ok) g_posted = o.epoch, g_postedAt = now;
    return ok;
}

void OnPeer(const peerbus::Delivery& m) {
    wire::Value v;
    if (!g_on || !wire::DecodeValue(m.payload.data(), m.payload.size(), &v) || v.type != wire::Value::Type::Str) return;
    const double now = peerbus::NowMs();
    const std::string from = KeyOfSteam(m.from);
    Report r;
    Decision d;
    Order o;
    if (Decode(v.s, &r)) {
        g_heard[from] = {r, now};
        if (r.st != Standing::Hold || now - g_lastAnswer < kReportEveryMs / 2) return;
        g_lastAnswer = now;
        if (g_last.turn && g_last.turn == r.turn) Say(Encode(g_last));
        else if (g_dead.mode != Dead::Hold) Say(Encode(Mine()));   // a machine that holds reports anyway
    } else if (Decode(v.s, &d)) {
        if (g_dead.mode == Dead::Hold && d.turn == g_dead.turn && d.key == g_dead.key) End(d, ("from " + from).c_str());
    } else if (v.s.rfind("R;", 0) == 0 && Decode(std::string_view(v.s).substr(2), &o)) {
        // The host's request: the machine whose turn it is posts it into the match.
        if (from == HostKey() && o.epoch > g_orders.Last() && pilot::SignalNow()) Post(o, "relay for the host", now);
    }
}

// ---------------------------------------------------------------- the host's wants
bool Human(int team) {
    const cpu::Team& t = Facts().t[team];
    return t.plays && !t.Computer();
}
bool NextWant(Order* o) {
    const std::vector<NetPlayer> players = Players();
    o->level = g_level;
    for (int i = 0; i < cpu::kTeams; ++i) {
        const cpu::Team& t = Facts().t[i];
        if (!t.plays || !Gone(t.player, players) || g_orders.WaitsDrop(t.player)) continue;
        if (g_dead.mode == Dead::Runs && g_dead.ends && g_dead.key == t.player) continue;   // the decision moves it
        o->kind = Order::Kind::Drop;
        o->key = t.player;
        o->to = g_me;
        return true;
    }
    for (auto it = g_asked.begin(); it != g_asked.end();) {
        if (!Human(*it)) {
            it = g_asked.erase(it);
            continue;
        }
        if (!g_orders.WaitsAfk(*it)) {
            o->kind = Order::Kind::Afk;
            o->team = *it;
            return true;
        }
        ++it;
    }
    return false;
}
void HostFrame(double now) {
    if (now - g_lastRequest < kRequestEveryMs) return;
    g_lastRequest = now;
    if (g_alone || g_me.empty() || !g_hooked || Migrating() || g_dead.mode == Dead::Hold || HostKey() != g_me) return;
    Order o;
    if (!NextWant(&o)) return;
    o.epoch = g_orders.Last() + 1;
    if (pilot::SignalNow()) {
        Post(o, "host", now);
        return;
    }
    Say("R;" + Encode(o));
    LOG_INFO("[takeover] host: asked the turn's machine for '%s'", Encode(o).c_str());
}

// ---------------------------------------------------------------- applying, at the turn's end on every machine
// The slot's player key: CurrentPlayer (0x706432) compares the team's with the start data's and the players'.
// Teams 4..7 have no start data of the engine's: theirs is t8::start's.
void Rewrite(int team, const std::string& key) {
    const uintptr_t in = InitData(), t = TeamAt(team);
    bool ok = t && weapons::engine::AssignXString(t + 0x18, key.c_str());
    if (team < t8::kVanillaTeams) ok = in && weapons::engine::AssignXString(in + kKeyOff[team], key.c_str()) && ok;
    else ok = t8::start::SetPlayer(team, key.c_str()) && ok;
    LOG_INFO("[takeover] team %d's player key is now %s%s", team, key.c_str(), ok ? "" : " (WRITE FAILED)");
}
void Drop(const std::string& key, const std::string& to, int level, const char* why) {
    for (int i = 0; i < cpu::kTeams; ++i) {
        const cpu::Team t = Facts().t[i];
        if (!t.plays || t.player != key) continue;
        if (t.Computer()) cpu::Move(i, to);
        else cpu::Take(i, level, "", 0, to);
        g_rewrites.emplace_back(i, to);
        g_asked.erase(i);
        nostats::MarkTakeover();
        LOG_INFO("[takeover] team %d (%s) goes from %s to %s, level %d, after turn %u (%s), simT=%u", i, t.roster ? "AI" : t.taken ? "taken" : "human",
                 key.c_str(), to.c_str(), Facts().t[i].level, Facts().Turn(), why, Clock());
        jlog::Rec("takeover", jlog::Level::Info, "moved").Int("team", i).Str("from", key).Str("to", to).Int("level", Facts().t[i].level)
            .Uint("turn", Facts().Turn()).Uint("simT", Clock());
        Tell(t.Computer() ? "moved" : "taken", i, to);
    }
}
void Apply() {
    const Orders::Due due = g_orders.TurnEnded();
    for (const int team : due.back) {
        const cpu::Team t = Facts().t[team];
        if (!t.taken || t.player != t.owner) continue;
        cpu::GiveBack(team);
        LOG_INFO("[takeover] team %d goes back to %s after turn %u, simT=%u", team, t.owner.c_str(), Facts().Turn(), Clock());
        jlog::Rec("takeover", jlog::Level::Info, "returned").Int("team", team).Uint("turn", Facts().Turn()).Uint("simT", Clock());
        Tell("returned", team, t.owner);
    }
    for (const Order& o : due.orders) {
        if (o.kind == Order::Kind::Drop) {
            Drop(o.key, o.to, o.level, "order");
        } else if (Human(o.team)) {
            const std::string player = Facts().t[o.team].player;
            cpu::Take(o.team, o.level, "", 0, player);
            g_asked.erase(o.team);
            nostats::MarkTakeover();
            LOG_INFO("[takeover] the computer plays team %d on its own machine, %s, level %d, after turn %u, simT=%u", o.team, player.c_str(), o.level,
                     Facts().Turn(), Clock());
            jlog::Rec("takeover", jlog::Level::Info, "afk").Int("team", o.team).Int("level", o.level).Uint("turn", Facts().Turn()).Uint("simT", Clock());
            Tell("taken", o.team, player);
        }
    }
    if (g_dead.mode == Dead::Runs && g_dead.ends) Drop(g_dead.d.key, g_dead.d.to, g_dead.d.level, "decision");
}

// ---------------------------------------------------------------- messages (applied, the same on every machine)
std::string Text(const bus::MessageView& m) {
    std::string s;
    uintptr_t p = 0;
    char c = 0;
    if (!m.Get(8, p) || !p) return s;
    while (s.size() < 160 && mem::SafeRead(p + s.size(), &c, 1) && c) s += c;
    return s;
}
void OnTake(const bus::MessageView& m, void*) {
    Order o;
    const std::string s = Text(m);
    if (DropsInputs() || !Decode(s, &o)) return;
    const bool fresh = g_orders.Note(o);
    LOG_INFO("[takeover] order '%s' at simT=%u turn %u: %s", Encode(o).c_str(), Clock(), Facts().Turn(), fresh ? "applies at this turn's end" : "seen before");
}
void OnReclaim(const bus::MessageView& m, void*) {
    int team = -1;
    const int cur = Facts().Current();
    if (DropsInputs() || !Num(Text(m), &team) || team < 0 || team >= cpu::kTeams || cur < 0) return;
    const cpu::Team& t = Facts().t[team];
    const bool ok = t.taken && t.player == t.owner && Facts().t[cur].player == t.owner;
    if (ok) g_orders.Reclaim(team);
    LOG_INFO("[takeover] reclaim of team %d at simT=%u turn %u: %s", team, Clock(), Facts().Turn(), ok ? "applies at this turn's end" : "refused");
}
void OnStarted(const bus::MessageView&, void*) {
    g_inTurn = true;
    g_settle = false;
    g_dead = Dead{};
}
void OnEnded(const bus::MessageView&, void*) {
    if (!g_inTurn) return;
    g_inTurn = false;
    Apply();
    if (!g_hooked || !InGame()) g_rewrites.clear();   // else HkEnded, in this same message, writes the keys
}
void OnSettle(const bus::MessageView&, void*) { g_settle = true; }

// The engine's "player left" box (WXNETP.MessageBox) opens when the net session ends under a pair's match, and its OK button
// leaves the match (Net.Close, GotoFrontEnd). The match goes on here alone and a pilot waits while any front-end layer is open,
// so the box is taken away without its OK: what the OK handler posts before the Net.Close (gt-takeover T1).
constexpr uintptr_t kPost = 0x6910e4, kStringMsgInit = 0x69151a, kFrontendLayers = 0x97a614;
int g_boxFrames = 0;

bool PostMsg(const char* name, const char* text) {
    const bus::MsgId id = bus::IdOf(name);
    const uintptr_t pool = Rd<uintptr_t>(0x96d14c);
    if (id == bus::kInvalidId || !pool) return false;
    return Guard([=] {
        if (text) {
            const uintptr_t m = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t)>(kMsgAlloc)(pool, 0xc);
            if (!m) return;
            reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t, const char*)>(kStringMsgInit)(m, id, text);
            reinterpret_cast<int(__cdecl*)(uintptr_t)>(kPost)(m);
        } else {
            auto* m = reinterpret_cast<uint32_t*(__thiscall*)(uintptr_t, uint32_t)>(kMsgAlloc)(pool, 8);
            if (!m) return;
            m[0] = static_cast<uint32_t>(kMsgVtable);
            *reinterpret_cast<uint16_t*>(m + 1) = id;
            reinterpret_cast<int(__cdecl*)(void*)>(kPost)(m);
        }
    });
}

void DismissPlayerLeftBox() {
    if (!g_alone || g_boxFrames <= 0 || Rd<int32_t>(kFrontendLayers) == 0) return;
    --g_boxFrames;
    static const char kBox[] = "WXNETP.MessageBox";
    PostMsg("WXMsg.KillPopUpNamed", kBox);
    PostMsg("WXMsg.HideMenu", kBox);
    PostMsg("WXMsg.KillMenuNamed", kBox);
    PostMsg("HUD.Show", nullptr);
    PostMsg("App.Resume", nullptr);
    if (Rd<int32_t>(kFrontendLayers) == 0) {
        g_boxFrames = 0;
        LOG_INFO("[takeover] the engine's player-left box is closed without leaving the match, simT=%u", Clock());
    }
}

void OnTick(uint32_t, void*) {
    if (!g_on || g_dead.mode != Dead::Runs || !g_dead.ends || g_dead.posted || Clock() < g_dead.d.at) return;
    g_dead.posted = true;
    const bool ok = !g_settle && ScheduleEndTurn(Clock() + 20);   // in the settle the turn is already ending
    LOG_INFO("[takeover] turn %u: %s at simT=%u", g_dead.turn, g_settle ? "it was settling, left alone" : ok ? "ended" : "could NOT be ended", Clock());
}

void OnFrame() {
    if (!g_on) return;
    const double now = peerbus::NowMs();
    if (g_me.empty())
        for (const NetPlayer& p : Players())
            if (p.local) {
                g_me = p.key;
                LOG_INFO("[takeover] this machine's player is %s, the lobby's host %s", g_me.c_str(), HostKey().c_str());
            }
    if (InGame()) {
        g_online = true;
    } else if (g_online && !g_alone && !g_me.empty() && sim::InMatch() && Rd<uint8_t>(wum::NetService() + wum::off::GameEnded) == 0) {
        // Two players and one left: the engine drops the net session and the match goes on here alone.
        g_alone = true;
        g_boxFrames = 600;
        wum::SetAlone(true);
        g_dead = Dead{};
        LOG_INFO("[takeover] the net session is over: the match goes on here alone, simT=%u", Clock());
        for (int i = 0; i < cpu::kTeams; ++i) {
            const cpu::Team t = Facts().t[i];
            if (t.plays && t.player != g_me) Drop(t.player, g_me, g_level, "alone");
        }
        // No net session is left to keep in step: the seats' player keys become this machine's now, so the reads see the taken team
        // as one this machine plays (the honesty gate looks at the key; gt-takeover T1: viewer 'no-viewer', 0 inputs for 11 turns).
        for (const auto& r : g_rewrites) Rewrite(r.first, r.second);
        g_rewrites.clear();
    }
    DismissPlayerLeftBox();
    if (g_dead.mode == Dead::Hold) HoldFrame(now);
    HostFrame(now);
}

// ---------------------------------------------------------------- the NetService hooks
void __fastcall HkSurr(uintptr_t ns, void*, int index) {
    if (g_on && InGame()) {
        const uintptr_t p = wum::PlayerAt(ns, index);
        const std::string key = PlayerKey(p);
        const int cur = Facts().Current();
        if (p && !key.empty() && Rd<uint8_t>(p + wum::off::PlayerIsLocal) == 0 && cur >= 0) {
            if (Facts().t[cur].player == key) return Begin(key, "SurrenderPlayer");   // no surrender, no end of the turn
            LOG_INFO("[takeover] %s is gone, not in its turn; simT=%u turn %u", key.c_str(), Clock(), Facts().Turn());
            Tell("gone", -1, key);
        }
    }
    g_hSurr.thiscall<void>(ns, index);
}
void __fastcall HkInTurn(uintptr_t ns, void*, uintptr_t player) {
    const int cur = Facts().Current();
    if (g_on && InGame() && cur >= 0 && (!player || Rd<uint8_t>(player + wum::off::PlayerIsLocal) == 0))
        return Begin(Facts().t[cur].player, "Turn.Started");
    g_hInTurn.thiscall<void>(ns, player);
}
void __fastcall HkDisable(uintptr_t ns, void*) {
    if (g_on && g_dead.mode == Dead::Runs && InGame()) {
        PurgeChecks("turn end");
        wum::WriteByte(ns + wum::off::CurrentSurrendered, 1);   // no validation is expected; this call clears it again
    }
    g_hDisable.thiscall<void>(ns);
}
void __fastcall HkEnded(uintptr_t ns, void*, uintptr_t ev) {
    g_hEnded.thiscall<void>(ns, ev);   // first: it looks at the player of the turn that ended
    if (!g_on) return;
    for (const auto& [team, key] : g_rewrites) Rewrite(team, key);
    g_rewrites.clear();
}
void __fastcall HkDiscard(uintptr_t store, void*) {
    // A host migration: every machine but the turn's throws the turn's messages away, and the turn's player sends them again.
    // When that player is the host who left, nobody does, and each machine would lose a different part of them.
    if (g_on && InGame()) {
        const uintptr_t p = wum::CurrentPlayer(wum::NetService());
        if (p && Rd<uint8_t>(p + wum::off::PlayerIsLocal) == 0) {
            const std::string key = PlayerKey(p);
            bool here = false;
            for (const uint64_t id : lobby::Members()) here |= KeyOfSteam(id) == key;
            if (!here) {
                LOG_INFO("[takeover] host migration in the turn of %s, who left: the turn's messages are kept, simT=%u", key.c_str(), Clock());
                return;
            }
        }
    }
    g_hDiscard.thiscall<void>(store);
}

bool EngineOk() {
    // SurrenderPlayer is checked past the bytes net_session.cpp hooks.
    return mem::Expect(kSurrenderPlayer + 0x13, {0x8d, 0x45, 0xec, 0x50, 0x8d, 0x45, 0xe4, 0x8b, 0xd9}) &&
           mem::Expect(kFifoErase, {0x55, 0x8b, 0xec, 0x51, 0x8b, 0x01, 0x53, 0x8b, 0x5d, 0x08}) &&
           mem::Expect(kSetLead, {0x8b, 0x89, 0xd8, 0x04, 0x00, 0x00, 0x85, 0xc9, 0x74, 0x05, 0xe9}) &&
           mem::Expect(kScheduleAt, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x70, 0x6a, 0x0c}) &&
           mem::Expect(kDiscardLatest, {0xa1, 0x30, 0xd0, 0x96, 0x00, 0x81, 0xec, 0x10, 0x01}) &&
           mem::Expect(kTeamData, {0x56, 0x8b, 0x74, 0x24, 0x08});
}
template <class F>
bool Hook(SafetyHookInline* h, uintptr_t at, F fn) {
    auto x = safetyhook::create_inline(reinterpret_cast<void*>(at), reinterpret_cast<void*>(fn));
    if (!x) return false;
    *h = std::move(x);
    return true;
}
void Sub(const char* name, bus::Handler fn) {
    bus::MsgId id = std::strncmp(name, "Melange.", 8) == 0 ? lua50::Lookup(name) : bus::IdOf(name);
    if (id == bus::kInvalidId && std::strncmp(name, "Melange.", 8) == 0 && lua50::Register(name)) id = lua50::Lookup(name);
    const bus::SubId s = id != bus::kInvalidId ? bus::Subscribe(id, bus::Path::Post, fn) : 0;
    if (s) g_subs.push_back(s);
    else LOG_ERROR("[takeover] no message %s", name);
}

void Remove() {
    if (g_dead.mode == Dead::Hold) SetPaused(false);
    g_on = g_hooked = false;
    for (const bus::SubId s : g_subs) bus::Unsubscribe(s);
    g_subs.clear();
    if (g_tickHook) sim::RemoveTickHook(g_tickHook);
    g_tickHook = 0;
    if (g_ch) peerbus::Close(g_ch);
    g_ch = 0;
    g_hSurr = {}, g_hInTurn = {}, g_hEnded = {}, g_hDisable = {}, g_hDiscard = {};
    g_orders = Orders{};
    g_dead = Dead{};
    g_last = Decision{};
    g_heard.clear();
    g_asked.clear();
    g_rewrites.clear();
    g_me.clear();
    g_inTurn = g_settle = g_online = g_alone = false;
    wum::SetAlone(false);
    g_posted = 0;
}

bool VerbLag(std::string_view args, void*) {
    g_testLag = atoi(std::string(args).c_str());
    LOG_INFO("[takeover] verb seats.testlag: %d ms", g_testLag);
    return true;
}
bool VerbStatus(std::string_view, void*) {
    const uint8_t* e = reinterpret_cast<const uint8_t*>(kSurrenderInTurn);
    Info in;
    if (!Get(&in)) {
        LOG_INFO("[teams] seats.status: no takeover in this match; %08x holds %02x %02x %02x", static_cast<unsigned>(kSurrenderInTurn), e[0], e[1], e[2]);
        return true;
    }
    LOG_INFO("[takeover] status: me %s host %s hooks %d, dead turn mode %d, epoch %u, %zu machine(s) reachable, simT=%u", g_me.c_str(), HostKey().c_str(),
             g_hooked ? 1 : 0, static_cast<int>(g_dead.mode), g_orders.Last(), g_ch ? peerbus::Peers(g_ch).size() : size_t{0}, Clock());
    for (const Seat& s : in.seats)
        LOG_INFO("[takeover] status: team %d owner %s player %s roster %d taken %d gone %d taking %d returning %d idle %u", s.team, s.owner.c_str(),
                 s.player.c_str(), s.roster, s.taken, s.gone, s.taking, s.returning, s.idleTurns);
    return true;
}
bool VerbTake(std::string_view args, void*) {
    const char* why = "";
    const bool ok = Take(atoi(std::string(args).c_str()), &why);
    LOG_INFO("[takeover] verb seats.take: %s", ok ? "asked" : why);
    return ok;
}
bool VerbReclaim(std::string_view args, void*) {
    const char* why = "";
    const int r = Reclaim(atoi(std::string(args).c_str()), &why);
    LOG_INFO("[takeover] verb seats.reclaim: %s", r == 1 ? "sent" : r == 2 ? "queued" : why);
    return r != 0;
}
}  // namespace

void Install() {
    testcmd::Register("seats.status", &VerbStatus);
    testcmd::Register("seats.take", &VerbTake);
    testcmd::Register("seats.reclaim", &VerbReclaim);
    testcmd::Register("seats.testlag", &VerbLag);
    pilot::AddSignal(kReclaimMessage);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
}

void OnRoster(bool on, int level, int afkTurns) {
    Remove();
    if (!on || !cpu::Active()) return;
    g_level = level;
    g_afkTurns = afkTurns;
    Sub(kTakeMessage, &OnTake);
    Sub(kReclaimMessage, &OnReclaim);
    Sub("GameLogic.Turn.Started", &OnStarted);
    Sub("GameLogic.Turn.Ended", &OnEnded);
    Sub("Timer.StartPostActivity", &OnSettle);
    g_tickHook = sim::AddTickHook(&OnTick, nullptr, 80);
    g_on = true;
    const bool online = wum::Phase() != wum::SessionPhase::None;
    if (online && EngineOk()) {
        g_hooked = Hook(&g_hSurr, kSurrenderPlayer, &HkSurr) && Hook(&g_hInTurn, kSurrenderInTurn, &HkInTurn) && Hook(&g_hEnded, kTurnEnded, &HkEnded) &&
                   Hook(&g_hDisable, kDisableInput, &HkDisable) && Hook(&g_hDiscard, kDiscardLatest, &HkDiscard);
        std::string why;
        g_ch = peerbus::Open(kChannel, 1, &why);
        if (g_ch) peerbus::SetCoreHandler(g_ch, &OnPeer);
        else LOG_ERROR("[takeover] no peer channel (%s): a seat is taken over only in the host's own turns", why.c_str());
    }
    if (online && !g_hooked) {
        g_hSurr = {}, g_hInTurn = {}, g_hEnded = {}, g_hDisable = {}, g_hDiscard = {};
        LOG_ERROR("[takeover] the NetService hooks are NOT in: a player who leaves surrenders as in the game");
    }
    LOG_INFO("[takeover] installed for this match: level %d, afkTurns %d, %s, hooks %d, channel %u", level, afkTurns, online ? "online" : "offline",
             g_hooked ? 1 : 0, static_cast<unsigned>(g_ch));
}

void OnVmClosed() {
    if (!g_on) return;
    Remove();
    LOG_INFO("[takeover] removed");
}

std::string AloneKey() { return g_on && g_alone ? g_me : std::string(); }

bool DropsInputs() { return g_on && g_dead.mode == Dead::Runs && g_dead.ends && Clock() > g_dead.d.at; }

bool Get(Info* out) {
    if (!g_on) return false;
    *out = Info{};
    out->host = g_alone || (!g_me.empty() && HostKey() == g_me);
    out->holding = g_dead.mode == Dead::Hold;
    out->level = g_level;
    out->afkTurns = g_afkTurns;
    const std::vector<NetPlayer> players = Players();
    for (int i = 0; i < cpu::kTeams; ++i) {
        const cpu::Team& t = Facts().t[i];
        if (!t.plays) continue;
        Seat s;
        s.team = i;
        s.owner = t.owner;
        s.player = t.player;
        s.computer = t.Computer();
        s.roster = t.roster;
        s.taken = t.taken;
        s.here = !g_me.empty() && t.player == g_me;
        s.gone = Gone(t.player, players);
        s.taking = g_orders.WaitsDrop(t.player) || g_orders.WaitsAfk(i) || g_asked.count(i) != 0;
        s.returning = g_orders.WaitsBack(i);
        s.reclaimable = t.taken && s.here && t.owner == t.player && !s.returning;
        s.idleTurns = t.idleTurns;
        s.level = t.level;
        out->seats.push_back(std::move(s));
    }
    return true;
}

bool Take(int team, const char** why) {
    if (!g_on) return *why = "off", false;
    if (team < 0 || team >= cpu::kTeams || !Facts().t[team].plays) return *why = "no-team", false;
    if (g_alone || g_me.empty() || HostKey() != g_me) return *why = "not-host", false;
    if (!Human(team)) return *why = "not-human", false;
    g_asked.insert(team);
    return true;
}

int Reclaim(int team, const char** why) {
    if (!g_on) return *why = "off", 0;
    if (team < 0 || team >= cpu::kTeams || !Facts().t[team].plays) return *why = "no-team", 0;
    const cpu::Team& t = Facts().t[team];
    if (!t.taken || t.player != t.owner || t.player != g_me) return *why = "not-yours", 0;
    const pilot::Sent s = pilot::Signal(kReclaimMessage, std::to_string(team), why);
    return s == pilot::Sent::Now ? 1 : s == pilot::Sent::Queued ? 2 : 0;
}

}  // namespace melange::teams::takeover
