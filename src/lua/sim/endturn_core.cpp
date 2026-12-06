// wum.sim.endTurn: see endturn.h. This file follows the sim bridge's Lua 5.0 rules: the trampoline keeps no object
// with a destructor alive across a call that can raise (it never raises: every failure is a nil, reason answer).
#include "lua/sim/endturn.h"

#include <cstring>

#include "core/log.h"
#include "lua/sim/bridge_internal.h"
#include "lua/sim/sim_internal.h"
#include "lua/sim/sim_melee.h"
#include "melange/sim.h"

namespace melange::endturn {
namespace {
namespace l5 = lua50;
using simcore::g;

struct State {
    uint32_t serial = 0;       // the match VM this state belongs to (simcore::Match::serial)
    bool playing = false;      // Timer.HotSeatTimedOut came; no message has ended the play phase since
    bool ttrKnown = false;     // `ttr` holds the previous tick end's TurnTimeRemaining
    bool clockRan = false;     // TurnTimeRemaining went down in this play phase
    float ttr = 0;
    uint32_t still = 0;        // consecutive tick ends without a change of TurnTimeRemaining
    uint32_t calls = 0;        // calls that ended a turn this match (hashed)
    uint32_t lastTick = 0;     // tick of the last one (hashed)
    uint32_t lastTurn = 0;     // wum.sim.turn() of the last one (hashed)
    uint32_t refusedTurn = 0;  // the refusal log: one line per turn and reason
    const char* refusedWhy = nullptr;
};
State s;
NotifyFn g_notify = nullptr;
void* g_notifyUser = nullptr;

// A stopped clock is one that did not change over this many tick ends after it ran in this play phase. Two, not one:
// a single tick whose sim step was shorter than a clock step must not read as the fire press.
constexpr uint32_t kStillTicks = 2;

void Sync() {
    if (!g.L) {
        s = State{};
        return;
    }
    if (s.serial != g.serial) {
        s = State{};
        s.serial = g.serial;
    }
}

void EndPlay() {
    s.playing = false;
    s.ttrKnown = false;
    s.clockRan = false;
    s.still = 0;
}

int NilReason(l5::State* L, const char* reason, const char* detail) {
    // One log line per turn and reason: a mod that asks every tick does not flood the log.
    if (s.refusedTurn != g.turns || s.refusedWhy != detail) {
        s.refusedTurn = g.turns;
        s.refusedWhy = detail;
        const char* mod = simbridge::CurrentMod();
        LOG_INFO("[sim] end turn: %s refused at tick %u (turn %u): %s (%s)", mod ? mod : "?", g.tick, g.turns, reason,
                 detail);
    }
    l5::A().pushnil(L);
    l5::A().pushstring(L, reason);
    return 2;
}
}  // namespace

void SetNotify(NotifyFn fn, void* user) {
    g_notify = fn;
    g_notifyUser = user;
}

void NoteMessage(const char* name) {
    Sync();
    if (!g.L || !name) return;
    if (std::strcmp(name, "Timer.HotSeatTimedOut") == 0) {
        EndPlay();  // a fresh clock watch: the timer was just set to the turn time
        s.playing = true;
        return;
    }
    static const char* const kEnds[] = {"Weapon.Fired",          "Timer.TurnTimedOut",          "Timer.RetreatTimedOut",
                                        "Timer.PostActivityTimedOut", "GameLogic.EndTurn.Immediate", "GameLogic.Turn.Ended"};
    for (const char* e : kEnds)
        if (std::strcmp(name, e) == 0) {
            EndPlay();
            return;
        }
}

void NoteTick(uint32_t) {
    Sync();
    if (!g.L || !s.playing) return;
    float v = 0;
    if (simcore::GetDataNumber("TurnTimeRemaining", &v)) {
        s.ttrKnown = false;
        s.still = 0;
        return;
    }
    if (s.ttrKnown) {
        if (v < s.ttr) {
            s.clockRan = true;
            s.still = 0;
        } else if (v == s.ttr) {
            ++s.still;
        } else {
            s.still = 0;  // set back up (a mod's setData): watch it run again
        }
    }
    s.ttr = v;
    s.ttrKnown = true;
}

size_t HashBytes(uint8_t* out, size_t cap) {
    if (cap < kHashBytes) return 0;
    const bool live = g.L && s.serial == g.serial;
    const uint32_t v[3] = {live ? s.calls : 0, live ? s.lastTick : 0, live ? s.lastTurn : 0};
    memcpy(out, v, sizeof v);
    return kHashBytes;
}

Status GetStatus() {
    Status t{};
    if (!g.L || s.serial != g.serial) return t;
    t.playing = s.playing;
    t.clockRan = s.clockRan;
    t.still = s.still;
    t.calls = s.calls;
    t.lastTick = s.lastTick;
    t.lastTurn = s.lastTurn;
    return t;
}

int __cdecl LEndTurn(l5::State* L) {
    Sync();
    if (!g.L || L != g.L) return NilReason(L, "no turn", "not in a match");
    if (l5::RunState() != 1) return NilReason(L, l5::RunState() == 2 ? "halted" : "no turn", "the level script is not running");
    // A wum.sim.melee "hit" handler runs inside the engine strike loop: end the turn from the next tick instead.
    if (simmelee::InHit()) return NilReason(L, "in hit", "inside a melee hit");
    if (!s.playing) return NilReason(L, "no turn", "no turn in play (intro, between turns, or its play already ended)");
    float awi = -1;
    if (const char* why = simcore::GetDataNumber("ActiveWormIndex", &awi)) return NilReason(L, "unavailable", why);
    if (awi < 0) return NilReason(L, "no turn", "ActiveWormIndex is -1");
    float ttr = -1;
    const bool ttrRead = simcore::GetDataNumber("TurnTimeRemaining", &ttr) == nullptr;
    if (s.clockRan && s.still >= kStillTicks) return NilReason(L, "no turn", "the turn clock stopped (a shot is under way)");
    if (s.clockRan && ttrRead && ttr <= 0) return NilReason(L, "no turn", "the turn clock ran out");
    // Both messages are checked before either is sent, so a refusal never leaves the clock stopped on a live turn.
    for (const char* m : {"Timer.EndTurn", "Timer.TurnTimedOut"}) {
        if (l5::Lookup(m) == 0xffff) return NilReason(L, "unavailable", "a message is not registered");
        if (!l5::AllowAll() && l5::EngineWouldDenySend(m, nullptr)) return NilReason(L, "unavailable", "a message is denied");
    }
    // Timer.EndTurn first: the turn clock's own stop (TimerLogicEntity clears its turn-timer flag on it, as at a fire
    // press). Timer.TurnTimedOut alone leaves that flag set, and the clock then runs on wherever no other timer takes
    // precedence: through a turn-start hold, where it would reach 0 and send a second Timer.TurnTimedOut between turns.
    // The timer running out clears the flag itself before it sends Timer.TurnTimedOut, so the pair is that path.
    sim::SendResult r = sim::Send("Timer.EndTurn");
    if (r == sim::SendResult::Ok) r = sim::Send("Timer.TurnTimedOut");
    if (r == sim::SendResult::Halted) return NilReason(L, "halted", "sending the turn end halted");
    if (r != sim::SendResult::Ok) return NilReason(L, "unavailable", simcore::SendResultText(r));
    EndPlay();  // the message ends the play phase; the forwarded copy says so again on its way through
    ++s.calls;
    s.lastTick = g.tick;
    s.lastTurn = g.turns;
    const char* mod = simbridge::CurrentMod();
    const int32_t left = ttrRead ? static_cast<int32_t>(ttr) : -1;
    LOG_INFO("[sim] end turn: %s ended turn %u at tick %u (Timer.EndTurn and Timer.TurnTimedOut sent, %d ms of turn time left)",
             mod ? mod : "?", g.turns, g.tick, left);
    if (g_notify) {
        try {
            g_notify(Event{mod ? mod : "?", g.turns, g.tick, left}, g_notifyUser);
        } catch (...) {
            LOG_ERROR("[sim] end turn: the notifier threw");
        }
    }
    l5::A().pushboolean(L, 1);
    return 1;
}
}  // namespace melange::endturn
