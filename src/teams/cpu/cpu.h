// AI teams at run time (Melange 0.21; docs/developer-guide.md "AI teams"): the glue between the game and cpu/state.h. It
// exists only in a match whose rules document has a roster: the Activate hook, the bus subscriptions, the Wormsign
// contributor and the Melange.PilotAlive message are put in at that match VM's creation and the hook, the subscriptions and
// the contributor come out at its close. Main thread.
#pragma once
#include "teams/cpu/state.h"

namespace melange::teams {
struct Roster;
}

namespace melange::teams::cpu {

constexpr const char* kAliveMessage = "Melange.PilotAlive";   // a string: the engine's team index, 0-based

void Install();                          // the sim function wum.sim.cpu and the verbs; once
void OnRoster(const Roster& r);          // the match VM was created and its roster is in the start data
void OnVmClosed();                       // everything out, AIParams and team flags back

bool Active();                           // this match has a roster
const State& Facts();                    // all defaults when !Active()
bool Computer(int team);                 // a roster AI team or a taken seat
// This machine plays `team` now and its brain may (no roster: false; [CpuTest] StockRoster: false).
bool PilotHere(int team);
// This machine plays `team`'s turns, whosever turn it is now.
bool PlaysHere(int team);
bool Stock();                            // [CpuTest] StockRoster: the game's own AI plays every AI team of this match
bool Fallback(int team);                 // the game's own AI plays the computer team's turns now

// Says the brain of `team` is alive again: ends (or cancels) its stock fallback at its next own turn, on every machine.
// Only from the machine that plays the team, in a turn it owns, while the engine sends inputs. False: *why.
bool PostAlive(int team, const char** why);

// For the takeover, at the same sim tick on every machine.
void Take(int team, int level, const std::string& persona, int64_t seed, const std::string& player);
void GiveBack(int team);
void Move(int team, const std::string& player);

}  // namespace melange::teams::cpu
