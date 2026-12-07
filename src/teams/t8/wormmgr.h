// The live WXWormManagerService objects of the 8-team layer (Melange 0.21, task t8-wormmgr; docs/teams8-re.md
// "WormManager layer"). The WormManager set (wormmgr_patches.inc) changes where the game's code looks for the alliance
// vectors: +0x9c in #1077, +0x24 in mode 8 (free since the w32 layer moved m_pLogicalWorm), so that the team vectors at
// +0x6c can be 8. The game builds the object in the load frame, before the match VM, and a mode switch can come
// after that (rules.test, the VM close). Move() brings every live object to the layout the code is about to use.
#pragma once
#include <cstdint>
#include <string>

namespace melange::teams::t8::wormmgr {

constexpr uint32_t kTeamVectors = 0x6c, kAllianceVanilla = 0x9c, kAlliance8 = 0x24, kVector = 12;

// The game-free part: moves one object (0xcc bytes or more) between the layouts. freeVector frees a vector's buffer.
// To 8: the alliance vectors go to +0x24, team vectors 4..7 start empty. To 4: team vectors 4..7 are freed, the alliance
// vectors go back to +0x9c.
void MoveObject(uint8_t* obj, bool to8, void (*freeVector)(uint8_t* vec));

// Every live object, main thread, right after the set was written (to8) or put back. Returns how many there were.
int Move(bool to8);
// [{"addr":"..","teams":[[worms]...],"alliances":[[teams]...]}], read with the layout of `mode8`.
std::string Json(bool mode8);

// The live WormManagers (a match's scene is still there, even when its VM is closed).
int LiveCount();
}  // namespace melange::teams::t8::wormmgr
