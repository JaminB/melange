// Seat takeover at run time (Melange 0.21; docs/developer-guide.md "Seat takeover"): the glue between the game and
// takeover/logic.h. It exists only in a match whose rules document has teams.takeover.on: the NetService hooks, the peer
// channel and the subscriptions go in at that match VM's creation and out at its close. Main thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace melange::teams::takeover {

constexpr const char* kTakeMessage = "Melange.Takeover";      // a string: Encode(Order)
constexpr const char* kReclaimMessage = "Melange.Reclaim";    // a string: the engine's team index, 0-based

void Install();                                  // the verbs; once
void OnRoster(bool on, int level, int afkTurns); // after cpu::OnRoster and pilot::OnRoster
void OnVmClosed();                               // before theirs

// The turn in play is ended by an agreement and the sim is past its end: its dead player's later inputs are dropped.
bool DropsInputs();

// This machine's player key once the match goes on alone (the net session is over and the net service lists no player); "" before.
// The reads' local teams are this key's (gt-takeover T1: with no key every team read as not local, and no brain had a viewer).
std::string AloneKey();

struct Seat {
    int team = -1;
    std::string owner, player;
    bool computer = false, roster = false, taken = false;
    bool here = false;         // its player is this machine's
    bool gone = false;         // its player left the match
    bool taking = false;       // an order for it waits for the turn's end, or was asked for
    bool returning = false;    // it goes back at the turn's end
    bool reclaimable = false;  // this machine's person may take it back
    uint32_t idleTurns = 0;
    int level = 0;
};
struct Info {
    bool host = false, holding = false;
    int level = 3, afkTurns = 2;
    std::vector<Seat> seats;
};
bool Get(Info* out);                             // false: no takeover in this match
// The host only: the computer plays `team`, a person's, on that person's machine. False: *why.
bool Take(int team, const char** why);
// This machine's person wants `team` back. 0: *why; 1 sent, 2 queued for this machine's next turn.
int Reclaim(int team, const char** why);

}  // namespace melange::teams::takeover
