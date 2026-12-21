// The per-team data containers of the 8-team layer (Melange 0.21, task t8-containers; docs/teams8-re.md "Containers
// layer"): Inventory0..7.WeaponDelays where the game names them or keeps handles for 4 teams only, and the custom weapon
// that GameInitData holds for 4 teams. t8.cpp owns the Patcher, the mode and the boot clones.
#pragma once
#include <cstdint>
#include <string>

#include "teams/w32/patcher.h"

namespace melange::teams::t8::containers {

uintptr_t CustomTable();   // &fn, cdecl (GameInitData*, team) -> the team's custom weapon or 0 (for the init set)
w32::PatchSet Set();   // containers_patches.inc, bound to this file's tables
// Resolves the 8 WeaponDelays handles afresh (before the set is written); false names the first missing one in *why.
bool Refresh(bool (*resolve)(const char* name, uint32_t* out), void (*release)(uint32_t), std::string* why);
void Release(void (*release)(uint32_t));
int CountHandles();
// For the status dump. handles = ours; panel = the weapon panel's own four members, panelSame = equal to our handles 0..3;
// girder / bubble = the delay of that item in each team's container (-1: no container); custom = CustomWeapon per team;
// customCalls / customHigh / customNone = calls from the game, those for teams 4..7, those that found none.
std::string Json();

}  // namespace melange::teams::t8::containers
