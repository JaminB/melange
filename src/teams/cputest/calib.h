// Two test-only keys of the Mentat calibration (Melange 0.21). Both act only with `[Testing] Enabled=1` and offline.
//
// `[CpuTest] Seed=<n>`: every random seed the game sets becomes a value made of n, so a set-up (a map and a seed) starts
// alike in every run: the same spawns and the same first wind. Never over a replay's own seeds. The seed used is the one
// Wormsign records.
// `[CpuTest] HoldEnd=1`: the messages that end a match (GameLogic.Win, Draw, DrawImmediately) are not given to the engine,
// so a decided match stands still at its last turn's end: no results screen, no statistics, until the test kills the game.
#pragma once

namespace melange::teams::cputest {
// Called by teams::Install. Installs nothing without the keys.
void InstallCalib();
}  // namespace melange::teams::cputest
