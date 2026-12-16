// Worms per team at match VM creation (Melange 0.19; MASTER 2.4, docs/rules.md "Teams", docs/teams-re.md). Driven by
// the rules apply (rules/apply.cpp) on every machine and in Wormsign replays:
// - at the match VM's creation, after the scheme apply: GM.GameInitData's NumOfWorms are planned (teams::Plan, the
//   16-worm cap) and written, and, for a count over 6, safe spawns or 32 slots (0.20), the engine's Init is made to
//   call melangeInitialise, which wraps lib_SetupMultiplayerTeam (worms 7..8) and lib_SetupMinesAndOildrums (the solver's
//   pass-1 point) around the level's Initialise;
// - at every match VM close, and when the frozen document is dropped with no match VM up, the counts go back (never
//   more than 6 at the frontend: the team table asserts on more);
// - mlg.rules.applied carries a teams fnv (n, final counts, solver digest), written once after the spawn pass.
// Main thread.
#pragma once
#include <cstdint>
#include <string>

#include "lua/engine50.h"
#include "rules/teams_plan.h"

namespace melange::teams {

// Called by rules::apply::Install (known builds): the Init hooks, the frame poll and the verb teams.status.
void Install();
// The frozen rules document changed (canonical: null for none). Keeps the Init hook on while it has teams; a document
// dropped while no match VM is up puts the counts back.
void OnFrozen(const std::string* canonical);
// The match VM was created and the rules apply ran (canonical: the applied document; null: none on this VM).
void OnVmCreated(lua50::State* L, const std::string* canonical);
// The match VM is closing: the counts go back.
void OnVmClosed();

// A Test's own teams (level.test teams[].worms / spawns; Oasis, offline): used for the next match VM in place of the
// frozen rules document's teams member (the Test wins, logged; the two are never mixed). One-shot: the VM's creation
// consumes it; null (or Fail/Disarm of the Test) clears it. worms 0 = the lobby's count.
struct TestSpec {
    int teams = 0;               // 5..8: teams past the four of the start data (the 8-team tables are asked for); 0: the start data's
    int worms[kMaxTeams] = {};
    bool safeSpawns = false;
    int slots = 16;              // 16 or 32 (level.test slots); the plan cap and the w32 mode of this VM
    uint32_t skipPass1 = 0;      // spawnsDebug.skipPass1 slot mask (slots 0..cap-1; handed to spawns::SetDebugSkip at this VM)
};
void SetTestOverride(const TestSpec* t);
bool TestOverrideArmed();

// This VM's teams, for the spawn solver, the lobby report, the Wormsign contributor and the recorder.
struct Policy {
    bool hasTeams = false;       // the applied document has a teams member
    int slots = 16;              // the plan cap and the w32 mode this VM runs with (32 only when w32 is ready)
    bool safeSpawns = false;     // spawns "safe": the solver is armed
    int n = 0;                   // the teams that start (NumberOfTeams, plus teams 5..8)
    int counts[kMaxTeams] = {};  // the final counts (what plays)
    bool wrap = false;           // melangeInitialise ran in place of Initialise for this VM
    uint32_t vm = 0;             // lua50::ContextSerial() of the VM
};
Policy Current();
bool SpawnsArmed();              // Current().hasTeams && safeSpawns

// The solver's points (no-op defaults): before lib_SetupMinesAndOildrums (inside the mines wrap) and after Initialise
// (HkInit's post-call, before the sim mods load). Both on the main thread inside the match VM.
using Hook = void (*)(lua50::State* L, void* user);
void SetOnBeforeMines(Hook fn, void* user);
void SetOnAfterInitialise(Hook fn, void* user);
bool MinesHookFired();           // this VM's mines wrap ran (else the solver falls back to after Initialise)

// mlg.rules.applied with teams: written once per VM, after the solver's pass 1 (until lw-solver: at OnAfterInitialise,
// with digest 0). The lobby's sink receives the teams fnv; the contributor folds the digest from then on.
void PublishApplied(uint64_t solverDigest);
struct Report {
    bool hasTeams = false, published = false;
    int n = 0;
    int counts[kMaxTeams] = {};
    uint64_t digest = 0;
    int slots = 16;
    std::string fnv16;           // TeamsFnv(n, counts, digest[, slots, patch fnv]) once published
};
Report Applied();
using PublishFn = void (*)(const std::string& teamsFnv16);
void SetPublishSink(PublishFn fn);

// Recordings of a match with teams carry this core feature in their HEAD "fixes", so an older Melange refuses them.
constexpr const char* kRecordingFeature = "teams-1";
bool RecordingFeature();         // this match VM plays with teams
// 0.20: a match that runs with 32 worm slots lists this core feature too (an older Melange refuses the recording).
constexpr const char* kRecordingFeature32 = "worms-32";
bool RecordingFeature32();       // this match VM plays with 32 slots (the w32 mode when the VM was created)
// 0.21: a match with more than 4 teams lists this one too.
constexpr const char* kRecordingFeature8 = "teams-8";
bool RecordingFeature8();        // this match VM plays with more than 4 teams

// The roster of this match VM (Melange 0.21; docs/rules.md "AI teams"): the document has ai, sides, max or takeover. Set
// at the VM's creation, the same on every machine.
struct RosterSlot {
    bool ai = false;             // a roster AI team; else a human (or a frontend CPU) team
    bool stock = false;          // test only ([CpuTest] StockTeams): an AI team of the roster that the game's own AI plays
    std::string name, player;    // the team name and Ti_Player, the key of the machine that owns its turns
    int worms = 0, alliance = 0;
    int level = 0;               // 1..6 for an AI team, 0 otherwise
    std::string persona, brain;  // AI teams
    int64_t seed = 0;
};
struct Roster {
    bool has = false;            // the applied document has a roster
    bool ok = false;             // the start data was written (else the match plays as the frontend set it up)
    unsigned stockMask = 0;      // [CpuTest] StockTeams: the roster teams (bit k = the k-th AI team) the game's own AI plays
    bool stock = false, only = false;   // the [CpuTest] modes this match runs with (offline, test only)
    int start = -1;              // [CpuTest] StartAlly (with RosterOnly), -1 without
    int n = 0;
    RosterSlot slots[kMaxTeams];
    std::string error;           // why it is not ok ("" when it is)
    std::string fnv16;           // the roster's fold alone (the teams fnv folds the same bytes)
};
Roster CurrentRoster();
// The roster as the Wormsign setup capture holds it, "" without one (a recording without a roster keeps 0.20's bytes).
std::string RosterJson();
// A replay is armed: the test modes its recording was made with, used in place of [CpuTest] while the replay's rules are
// the frozen ones.
void SetReplayRosterModes(bool stock, bool only, int start);
// [CpuTest] StockRoster=1 with [Testing] Enabled=1: the rules accept a roster without its brain mod on this machine (the
// lobby's ack gate does not; the mode acts offline only).
bool StockRosterWaiver();

}  // namespace melange::teams
