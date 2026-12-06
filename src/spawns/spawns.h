// Safe spawns in the game (Melange 0.19; MASTER 2.5; docs/rules.md "Safe spawns"). The solver (spawns/solver.h) runs
// on every machine and in replays when the match's rules have a teams member with spawns "safe" (teams::SpawnsArmed):
// - pass 1 inside the lib_SetupMinesAndOildrums wrap (teams' OnBeforeMines: the worms are placed, the mines are not),
//   or at HkInit's post-call when the mode never calls it;
// - pass 1b at HkInit's post-call (G6 against the mines and drums now placed); then teams::PublishApplied(digest);
// - pass 2, the watchdog, on a core sim tick hook (not behind the sim-mod gate) until the first turn's play phase
//   (TurnTimeRemaining starts running) or 300 ticks.
// Telemetry: Melange.log [spawns], jlog cat "spawns" ("report", "move", "unsolved"), Oasis spawns.report.
#pragma once
#include <cstdint>
#include <string>

namespace melange::spawns {
// Called by rules::apply::Install with teams::Install: the teams hooks and the VM observer.
void Install();
// The report of the match VM playing, else of the last one ("" when no match ran the solver this session). JSON.
std::string ReportJson();
// The watchdog's digest of this match VM (0 when none): the melange.rules contributor folds it with teams.
uint64_t WatchDigest();
// Test only (level.test spawnsDebug.skipPass1, offline): pass 1 and 1b leave these slots alone in the next match VM
// that runs the solver, so a bad place reaches the watchdog. Consumed by that VM.
void SetDebugSkip(uint32_t slotMask);
}  // namespace melange::spawns
