// The 8-team engine layer, the interface (Melange 0.21; docs/teams8-re.md "Storage layer"). Up to 8 teams in at most 4
// alliances: the alliance table and GameInitData keep 4, teams 5..8 come in through Melange.
//
// The storage part (task t8-storage, t8.cpp) moves the three Rm team handle tables (Team.Data, TeamPersist.Data,
// Inventory.Team) to Melange u32[8] and raises the accessors' bound to 8, ONLY while a match asks for 8 teams (the
// frozen document's teams.max 8, decided before the load frame like the w32 mode). A match with 4 or fewer teams runs
// on #1077's own bytes: the set is not written, or was put back. At boot (the first frame the game's containers are
// loaded) Team.Data04..07, TeamPersist.Data04..07 and Inventory.Team04..07 are cloned from slot 03 and their handles
// resolved, so mode 8 never has to create a resource during a match.
//
// t8_state.cpp holds the game-free state (ready, mode, the parts, the capability flag) the selftests link.
#pragma once
#include <cstdint>
#include <string>

namespace melange::teams::t8 {

constexpr int kMaxTeams = 8;
constexpr int kVanillaTeams = 4;
// Clones of slot 03 made at boot, before any match: blanks the 8-team set-up (t8-init) copies into slots 04..07,
// because the level load renews only the containers the game itself sets up (teams 0..3).
constexpr char kBlankTeam[] = "Team.Data.T8Blank";
constexpr char kBlankPersist[] = "TeamPersist.Data.T8Blank";
constexpr char kBlankInventory[] = "Inventory.Team.T8Blank";

// The parts of the 8-team layer (docs/teams8-re.md section 7 and 9). The capability flag "8-team layer ready"
// (rules/roster_caps.h Teams8Ready, read by the lobby's ack gate and wum.rules.registry().teams.maxTeams) is published
// true only when EVERY part says it is ready on this machine, so a build with a part missing acks a max-8 document
// err:teams8_unavailable instead of playing 8 teams with a gap. Each t8 task sets its own part.
enum class Part : int {
    Storage = 0,   // t8-storage: the team tables, the accessor bounds, the containers 04..07 (this file's layer)
    Bounds,        // t8-bounds: the loops and asserts (B rows)
    WormManager,   // the WormManager per-team / per-alliance vector arrays and uTeamPending (re-t8 4.3)
    Arrays,        // t8-arrays: stack and member arrays, sentry u8[4], HUD / stats guards
    Containers,    // Inventory4..7.WeaponDelays and its switches (re-t8 4.2)
    Init,          // t8-init: teams 5..8 from the roster, GameInitData accessors, spawns
    State,         // t8-state: gamestate, SDK, Wormsign, wum.game.teams
    Net,           // t8-net: the net loops for team indexes 4..7
    Hud,           // t8-hud: Melange-drawn bars for teams 5..8
    kCount
};
const char* PartName(Part p);
void SetPartReady(Part p, bool ready);
bool PartReady(Part p);
// Every part ready: what the capability flag says.
bool LayerReady();
// {"storage":true,"bounds":false,...}
std::string PartsJson();

// True once the storage part is installed and its containers and handles exist: SetMode(8) can succeed.
bool Ready();
// The teams the engine's tables hold this match: 4 (#1077's bytes) or 8 (the sets written).
int Mode();
// Chooses the mode for the next match (main thread, never under a running match). False, and the mode stays, when
// teams is not 4 or 8, the layer is not ready (8), or the switch is refused (bytes, thread, handles).
bool SetMode(int teams);
// The Team.Data handle table the game uses now and its entries: #1077's (4), or in mode 8 Melange's (8). Main thread.
constexpr uintptr_t kGameTeamTable = 0x95b528;
uintptr_t TeamTable(int* entries);
// Fnv of the storage, bounds and containers sets' tables (0 when not installed), for the agreed-rules check of a max-8 match.
uint32_t PatchSetFnv();
// The live bytes of every checked range equal #1077's (BytesFnv(live) == BytesFnv(orig)). In mode 4 this must hold.
bool BytesVanilla();
// The GameInitData team block that holds a team's custom weapon (block +0x14 the weapon, +0x18 its second reference), 0
// for none. GameInitData has four: team 0..3 its own; team 4..7 that of team - 4, or the next lower team that has one.
uintptr_t CustomWeaponBlock(uintptr_t gameInit, int team);
// Installs the storage part at ASI start (idempotent; t8.cpp only: the selftests link t8_state.cpp and never call it).
void Install();
// A match's scene is still live (its WormManager): the HUD keeps drawing the worms for a moment after the match VM closes.
bool SceneLive();
// Selftests only: forces Ready() and Mode().
void ForTestsForce(bool ready, int mode);

}  // namespace melange::teams::t8
