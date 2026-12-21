// The start of a match with 5 to 8 teams (Melange 0.21, task t8-init; docs/teams8-re.md "Init layer"): the patch set that
// gives the game's GameInitData readers an answer for teams 4..7 and keeps those teams out of its 4-entry arrays. The teams
// themselves are set up by teams/apply.cpp through the match's own Lua (core.h WrapChunk).
#pragma once
#include "teams/roster.h"
#include "teams/w32/patcher.h"

namespace melange::teams::t8::start {

w32::PatchSet Set();   // init_patches.inc, bound to t8_init.cpp's tables
void Begin();          // the set was just written: no team 4..7, no sentry
// Teams 4..4+n-1 of this match, for the GameInitData accessors (main thread).
void SetTeams(const TeamBlock* blocks, int n);
// Seat takeover: `team` (4..7) now belongs to the player with this key. False: this match has no such team.
bool SetPlayer(int team, const char* key);

}  // namespace melange::teams::t8::start
