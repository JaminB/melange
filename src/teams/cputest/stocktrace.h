// The stock AI intent tracer (Melange 0.21, test only; DESIGN 3.6.2, C12): `[CpuTest] StockTrace=1` logs what the
// game's own CPU AI decided and did, as `[aitrace]` lines in Melange.log, for the calibration reference (calib-stock)
// and the Mentat fit (mentat-calibrate). tools/playtest/lib/aitrace.mjs turns the lines into per-turn intent records;
// docs/developer-guide.md "Stock AI trace" has the line format.
//
// Five logging mid hooks on WormsMayhem.exe #1077, installed only under the key (none of them writes game memory,
// posts a message or draws from the sim RNG):
// - think start, FUN_004b2fe0 at 0x4b2ff0 (after the reset of the thinking state): worm, team, simT, the sim RNG;
// - think done, AIService::Update 0x4b3da0 at 0x4b3f03 (the first frame the think reads finished): the same;
// - the chosen plan, FUN_0049a7d0 at 0x49ad9d (the call of the plan's Action, vtable +0x14): class, score, weapon,
//   target index and worm, target point, best-miss and move-first flags, move destination, crate type;
// - the no-plan branch, FUN_00499ad0 at its entry: skip turn, locked-weapon refire or wait, worm placement;
// - every applied action, AITurnEntity FUN_004b5de0 at 0x4b5f82 (before the action's ApplyAction, vtable +0x10):
//   its class and parameters (weapon id, angle, fuse, vectors, strike point and direction, path nodes, target worm).
// The sites are not in any patch set's checked ranges: their bytes are checked here, and a site that differs gets no
// hook (an ERROR line). The addresses differ from [Teams] W32Trace=1's 0x4b2feb / 0x4b3edc, so both keys can be on.
//
// `[CpuTest] AiTestLog=1` (test only, with StockTrace=1): sets the game's /AITEST flag (0x959ac0 = 2), exactly what
// the command-line switch does at 0x4dac84, so the game also writes its own AIPlanLog.txt (every plan and score).
//
// Main thread (the hooks run inside the sim).
#pragma once

namespace melange::teams::cputest {
// Called by teams::Install (known builds) at ASI start. Reads [CpuTest] StockTrace / AiTestLog (never written to the
// ini: test-only keys); installs nothing when StockTrace is off.
void InstallStockTrace();
// The tracer's hooks are live (for teams.status and the self-check).
bool StockTraceOn();
}  // namespace melange::teams::cputest
