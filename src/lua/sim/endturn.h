#pragma once
#include <cstddef>
#include <cstdint>

#include "lua/engine50.h"

// wum.sim.endTurn (endturn_core.cpp): a sim mod ends the turn playing now, the engine's own way. In the current tick
// it sends Timer.EndTurn (TimerLogicEntity stops the turn clock, as at a fire press) and then Timer.TurnTimedOut, the
// turn timer's own message (the one level.test.endTurn queues, and the one the timer sends when it runs out, after
// stopping itself). Every machine runs the same sim code at the same tick, so every machine sends them at the same
// tick and ends the turn through its own match script, as it does when the timer runs out (proved on LocalNet by va-08
// for Timer.TurnTimedOut and by st-03 for the pair: the active player's turn-end validation stamp matches every
// spectator's). Without the Timer.EndTurn the turn clock runs on through a turn-start hold (no hot-seat timer takes
// precedence there) and its own Timer.TurnTimedOut fires between turns once it reaches 0.
//
// It is refused (nil, reason) when there is no turn in play to end:
//   "no turn"     outside a match VM; before the turn's Timer.HotSeatTimedOut (the "Ready?" intro) or between turns;
//                 after anything that ended the play phase (Weapon.Fired, Timer.TurnTimedOut, Timer.RetreatTimedOut,
//                 Timer.PostActivityTimedOut, GameLogic.EndTurn.Immediate, GameLogic.Turn.Ended), so a second call
//                 in the same turn too; with ActiveWormIndex -1; and while the turn clock stands still after it ran
//                 in this turn (the fire press stops it before Weapon.Fired: a shot is being charged or launched) or
//                 reads 0 (the timer's own Timer.TurnTimedOut is on its way).
//   "halted"      the level script is halted.
//   "in hit"      inside a wum.sim.melee "hit" handler (the engine strike loop): call it from the next tick.
//   "unavailable" the engine would refuse either message (not registered or denied; nothing is sent then), or
//                 ActiveWormIndex is unreadable.
//
// The play phase is followed from the forwarded messages the sim bridge sees on every machine (simcore::Message), and
// the turn clock from one TurnTimeRemaining read at the end of each tick while a turn is in play.
namespace melange::endturn {
int __cdecl LEndTurn(lua50::State* L);  // wum.sim.endTurn() -> true | nil, reason (upvalue 1 = mod index)

// Called by the sim core (sim_events.cpp) on every machine alike.
void NoteMessage(const char* name);  // a forwarded engine message, before the mods' subscribers get it
void NoteTick(uint32_t tick);        // the end of each tick of a match with sim mods

// Notified after a call ended a turn (endturn.cpp writes the JSONL record).
struct Event {
    const char* mod;  // the calling mod's id ("?" when unknown)
    uint32_t turn;    // wum.sim.turn() of the ended turn
    uint32_t tick;    // sim tick of the call
    int32_t turnMsLeft;  // TurnTimeRemaining at the call, -1 when unreadable
};
using NotifyFn = void (*)(const Event& e, void* user);
void SetNotify(NotifyFn fn, void* user);

// The "melange.endturn" Wormsign contributor: calls that ended a turn this match, the tick and the turn of the last
// one, as uint32. All zero outside a match. Returns the count, or 0 when `cap` is too small.
constexpr size_t kHashBytes = 3 * 4;
size_t HashBytes(uint8_t* out, size_t cap);

// The state of the running match (all zero/false outside one), for tests and diagnostics.
struct Status {
    bool playing;       // Timer.HotSeatTimedOut came and nothing has ended the play phase since
    bool clockRan;      // TurnTimeRemaining went down in this play phase
    uint32_t still;     // consecutive tick ends at which TurnTimeRemaining did not change
    uint32_t calls, lastTick, lastTurn;
};
Status GetStatus();
}  // namespace melange::endturn
