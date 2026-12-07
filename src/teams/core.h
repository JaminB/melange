// Worms per team, the game-free part (Melange 0.19; docs/rules.md "Teams", docs/teams-re.md): the GameInitData counts
// with their one backup, the write and the restore, the names of worms 7 and 8, the teams fnv of mlg.rules.applied and
// the Lua 5.0 set-up wrap chunk. The game glue (src/teams/apply.cpp) gives it memory access through Mem, so the
// selftest runs it on a fake GameInitData buffer.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "rules/teams_plan.h"

namespace melange::teams {

// GM.GameInitData (0x190, build #1077; docs/teams-re.md Q9): NumberOfTeams u32 at +0x14; per team NumOfWorms u32 and
// FirstWorm i32 (the team's start-worm index, rotated per match by SetUpStartGame; no engine read in the match VM).
constexpr uint32_t kTeamsAt = 0x14;
constexpr uint32_t kWormsAt[kEngineTeams] = {0x34, 0x9c, 0xfc, 0x154};
constexpr uint32_t kFirstAt[kEngineTeams] = {0x6c, 0xd4, 0x12c, 0x184};
constexpr int kVanillaPerTeam = 6;          // vanilla lib_SetupMultiplayerTeam creates worms 1..6; the frontend never holds more
constexpr size_t kMaxWormNameBytes = 31;    // Melange's readers keep 31 bytes (WormInfo.name[32]; teams-re.md Q10)

struct Mem {
    virtual bool Read32(uintptr_t addr, int32_t* v) = 0;
    virtual bool Write32(uintptr_t addr, int32_t v) = 0;
    virtual ~Mem() = default;
};

// The frozen document's "teams" member as the apply reads it.
struct Spec {
    bool has = false;                        // the document has a teams member
    int worms[kMaxTeams] = {};                // 0 = the lobby's count
    bool safeSpawns = false;                 // spawns "safe"
    int slots = 16;                          // the plan cap: 16, or 32 (teams.slots; the caller checks w32::Ready)
    int maxTeams = 4;                        // teams.max: 4, or 8 (0.21; the caller checks t8::Ready)
    bool teams8 = false;                     // the match runs with the 8-team tables: the entry swap is needed whatever the counts
    int extra = 0;                           // teams 5..8 that Melange adds after GameInitData's four; their counts are worms[4..]
};

// One backup of the frontend's counts (review a): it survives across match VMs and documents until a restore put it
// back. An entry that differs from our last write is a new original from the frontend.
struct Backup {
    uintptr_t init = 0;                      // the GameInitData written
    int32_t orig[kEngineTeams] = {}, wrote[kEngineTeams] = {};
    bool touched[kEngineTeams] = {};            // we wrote this count and have not put it back
    int32_t origFirst[kEngineTeams] = {}, wroteFirst[kEngineTeams] = {};
    bool touchedFirst[kEngineTeams] = {};
    bool Held() const;
};

// What one match VM got.
struct VmResult {
    bool hasTeams = false;                   // the document has teams: the counts were planned (maybe unchanged)
    bool ok = false;                         // GameInitData was read and written
    int n = 0;                               // the teams that start: NumberOfTeams, plus Spec::extra
    int lobby[kMaxTeams] = {};                // the frontend's counts (the originals); a team 5..8 has its asked count
    int was[kMaxTeams] = {};                    // what GameInitData held at this VM's creation
    PlanResult plan;                         // requested, counts (before the 6-cap), clamped
    int counts[kMaxTeams] = {};                 // what was written (what plays)
    bool needWrap = false;                   // the plan has a count over 6, safe spawns or 32 slots: the entry swap was asked for
    bool wrapTeams = false;                  // the team wrap (worms 7..8) is in place
    bool capped6 = false;                    // the wrap was needed for a count over 6 but is not in place: counts held to 6
    int firstFixed = 0;                      // FirstWorm entries moved into range
    std::string error;
};

struct RestoreResult {
    bool any = false;                        // something was held
    int restored = 0, kept = 0;              // entries put back; entries the frontend changed since (left alone)
    int32_t now[kEngineTeams] = {};             // the counts after
};

// The counts' state machine: driven at match VM creation and close and when the frozen document changes.
class Machine {
public:
    explicit Machine(Mem* m) : m_(m) {}
    // At match VM creation, for a document with teams. `swap(wrapTeams, user)` is called when the plan needs the
    // melangeInitialise entry (a count over 6, or safe spawns); it returns whether the wrap is in place for this VM.
    using SwapFn = bool (*)(bool wrapTeams, void* user);
    VmResult Apply(uintptr_t init, const Spec& s, SwapFn swap, void* user);
    // Puts the originals back where GameInitData still holds our write (every match VM close; a VM without teams; the
    // document dropped while no match VM is up). Restored counts are held to 6 or fewer.
    RestoreResult Restore();
    const Backup& State() const { return b_; }
    void Forget() { b_ = Backup{}; }           // the caller put the counts back itself (the roster's restore)

private:
    Mem* m_;
    Backup b_;
};

// Worm k (7 or 8) of a team set up with names W1..W6: W1 (k 7) or W2 (k 8) + " II", "Worm k" when that name is empty;
// at most 31 bytes, cut on a UTF-8 boundary before the suffix so the suffix always shows.
std::string WormName(int k, std::string_view w1, std::string_view w2);
std::string Utf8Cut(std::string_view s, size_t maxBytes);

// The teams fnv of mlg.rules.applied and the melange.rules contributor: FNV-1a 64 over n, the final counts (u8; four, or n
// with 5 to 8 teams; counts holds that many) and
// the solver's pass-1 digest (u64 little-endian; 0 until the solver exists). With slots 32 (0.20) it also folds the slots
// byte and the w32 patch-set fnv (u32 little-endian), so a peer with a different patch table shows as a mismatch; with
// slots 16 the bytes are exactly 0.19's. A teams8Fnv (0.21: the t8 storage set's fnv, passed only when the match runs
// with 8-team tables, teams.max 8) folds the byte 8 and that fnv after them; 0 adds nothing (4 or fewer teams: 0.20's).
uint64_t TeamsFnv(int n, const int* counts, uint64_t solverDigest, int slots = 16, uint32_t patchSetFnv = 0,
                  uint32_t teams8Fnv = 0);
std::string Hex16(uint64_t v);

// The Lua 5.0 chunk, run on the match VM at its creation, that defines melangeInitialise (the entry Init calls instead of
// Initialise). It needs the C function `melangeTeams` (op, ...) defined first:
//   "name", k, W1, W2 -> the name of worm k;  "team", NumWorms, WormIndex;  "mines" (before lib_SetupMinesAndOildrums);
//   "leave", ok, hasPcall;  "noinit";  "noteam" (no lib_SetupMultiplayerTeam to wrap);
//   "w32", survivorWrapped(0/1), kind (0 none, 1 MultiplayerDestruction, 2 StatueDefend);  "clamp" (SetSpecialistTeam wrapped);
//   "t8", haveBlanks (the 8-team part is installed);  "extra" -> how many teams 5..8 to add;  "extra", i, k -> argument
//   k (1..20) of lib_SetupMultiplayerTeam for team 4 + i (i from 1);  "added", TeamIndex, WormIndex;  "nosetup" (no
//   lib_SetupMultiplayerWormsAndTeams to add them to).
// `wrapTeams`: wrap lib_SetupMultiplayerTeam for counts 7..8, and clamp Wormpot's SetSpecialistTeam(NumWorms, Team) to 6
// worms (its 6x6 table raises at 7 or 8; 0.19 too). The mines wrap is always installed.
// `w32` (0.20, the match walks 32 slots): the three name helpers become 32-slot versions (they stay for the match),
// Survivor deactivates the extra worms of slots 16..31 after lib_SetupMultiplayer, and MultiplayerDestruction/StatueDefend
// get a DoOncePerTurnFunctions wrap that unspawns a dead team's worms in 16..31.
// `teams8` (0.21, the match runs with the 8-team tables): the team name helpers know 8 teams (for the match), the containers
// of teams 5..8 are reset (an unused one: alliance 1, inactive, surrendered), and lib_SetupMultiplayerWormsAndTeams sets up
// the teams that "extra" gives after the game's four.
std::string WrapChunk(bool wrapTeams, bool w32 = false, bool teams8 = false);
constexpr const char* kEntryName = "melangeInitialise";
constexpr const char* kHookName = "melangeTeams";

}  // namespace melange::teams
