// A match with AI teams, with more than 4 teams or with a taken-over seat writes no stats and no save (Melange 0.21;
// docs/rules.md "No stats or save"). Hooks on WormsMayhem.exe #1077, live only while such a match (or one whose document
// allows a takeover) is up and shortly after it, so every other match runs the game's own bytes:
//   0x4d62c0  the writer of SaveGame.xom (every save of the game goes through it)
//   0x6107b0  StatsCollectorService: the round's stats into the saved ones (PersistStats, which asserts for slots 16+)
//   0x61b260  AchievementsTrackingService: progress (OnlineMatchesCompleted, ...) and Steam achievements
//   0x62fc30  LeaderboardsService: the records of LB.WriteStats (the Steam leaderboards)
//   0x633400  RankedMatchStatService: its per-team sums (0x6334e7, an array of 4)
// The in-memory ones are needed too: the menu and Quit save the same data after the match.
// Main thread.
#pragma once

namespace melange::teams::nostats {

struct Doc {                 // what the applied document's teams member says
    bool ai = false;         // AI teams
    bool max8 = false;       // teams.max 8
    bool takeover = false;   // a seat may be taken over
};
// The hooks are live for this document.
constexpr bool Armed(const Doc& d) { return d.ai || d.max8 || d.takeover; }
// Nothing is written. A document that only allows takeovers plays a normal match until one happens.
constexpr bool Skips(const Doc& d, bool takenOver) { return d.ai || d.max8 || (d.takeover && takenOver); }
// The hold after the match VM's close: the end of the match posts its last messages around then.
constexpr unsigned kHoldMs = 10000;

void OnVmCreated(const Doc& d);
void OnVmClosed();
void OnFrame();
// A seat of this match was taken over by the AI: from now on nothing of it is written (a no-op without a live match whose
// document allows it).
void MarkTakeover();
bool Skipping();
bool HooksLive();
}  // namespace melange::teams::nostats
