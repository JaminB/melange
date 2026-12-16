// The roster's team injection, the game-free part (Melange 0.21; docs/rules.md "AI teams", DESIGN C2). An image of
// GM.GameInitData's four team blocks goes in; ComposeRoster adds the document's AI teams after the humans, sets the
// alliances and the turn-order fields, and gives the image back. WriteInit writes the differences and RestoreInit puts
// them back. The glue (teams/apply.cpp) gives memory access through InitMem; the selftest runs it on a fake.
//
// A roster AI team is an ordinary human-flagged team (Skill 0) of its owner's player key: the owner's brain mod plays it
// through replicated inputs, and the game's own AI ignores it. Only `stock` (a test mode, never online) sets Skill.
// GameInitData has four blocks. With the 8-team tables (maxTeams 8) an image holds up to 8 teams: teams 5..8 (t[4..7]) stay
// in Melange, which adds them in the match's set-up (core.h WrapChunk), and NumberOfTeams stays at 4. Without them an AI team
// past the fourth block is reported and left out, as is one for which none of the 4 alliances is free.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "teams/core.h"

namespace melange::teams {

// The text and number fields of one team block: every field lib_SetupMultiplayerWormsAndTeams reads (lib_help proto 41),
// plus SWeapon and FirstWorm, which engine code reads. T<i>_InvertX/Y/YFP have no storage in the object.
enum InitStr { kIsName, kIsPlayer, kIsW1, kIsW2, kIsW3, kIsW4, kIsW5, kIsW6, kIsFlag, kIsSpeech, kIsHat, kIsGloves, kIsGlasses, kIsTash, kInitStrs };
enum InitNum { kInWorms, kInSkill, kInGrave, kInSWeapon, kInAlly, kInFirst, kInHandicap, kInitNums };

struct TeamBlock {
    std::string str[kInitStrs];
    int32_t num[kInitNums] = {};
    uint8_t isLocal = 0;
    uintptr_t custom = 0;        // T<i>_CustomWeapon, an object reference the engine dereferences unchecked (0x4f7c0b, 0x597fe9)
    bool operator==(const TeamBlock&) const = default;
};
struct InitImage {
    int32_t n = 0;               // the teams that start; NumberOfTeams holds at most 4
    int32_t allyToStart = 0;     // the alliance that plays first
    int32_t allyTeam[4] = {};    // per alliance: the 0-based team first in its queue, or -1
    TeamBlock t[kMaxTeams];      // 0..3 are GameInitData's, 4..7 Melange's
    bool operator==(const InitImage&) const = default;
};

struct InitMem : Mem {
    virtual bool ReadStr(uintptr_t addr, std::string* s) = 0;
    virtual bool WriteStr(uintptr_t addr, const std::string& s) = 0;
    virtual bool Read8(uintptr_t addr, uint8_t* v) = 0;
    virtual bool Write8(uintptr_t addr, uint8_t v) = 0;
    virtual void AddRef(uintptr_t obj) = 0;
    virtual void Release(uintptr_t obj) = 0;
};

bool ReadInit(InitMem* m, uintptr_t init, InitImage* out);   // teams 1..4
// Writes what differs between `was` (what the object holds) and `now`. A replaced custom-weapon reference is kept alive
// for RestoreInit. False when a write failed (the rest is still tried).
bool WriteInit(InitMem* m, uintptr_t init, const InitImage& was, const InitImage& now);
// Puts `orig` back in every field that still holds `ours`; a field with another value is the frontend's and is left.
struct InitRestore {
    int restored = 0, kept = 0;
};
InitRestore RestoreInit(InitMem* m, uintptr_t init, const InitImage& orig, const InitImage& ours);

// One AI team with its persona preset looked up (every machine has the brain mod at the same version).
struct RosterAi {
    std::string name, owner, persona, brain;
    int level = 0, worms = 0, side = 0;   // side 0: one of its own
    bool seat = false;                    // plays its owner's own team: no team is added, nothing of the block changes
    int64_t seed = 0;
    std::string speech;                   // "" = the owner's
    std::string wormNames[6];             // "" = "Worm k"
    std::vector<std::pair<std::string, std::string>> cosmetics;   // grave (a number), flag, hat, glasses, tash, gloves
};
struct RosterSpec {
    bool has = false;                     // the document has ai, sides, max 8 or takeover
    std::vector<RosterAi> ai;
    std::vector<std::vector<std::string>> sides;
    bool sidesNumeric = false;            // sides hold frontend team numbers "1".."4" (offline)
    struct {
        bool on = false;
        int level = 3, afkTurns = 2;
    } takeover;                           // see rules::TakeoverSpec
    int worms[kEngineTeams] = {};         // the document's counts for the human teams (0 = the lobby's)
};
struct RosterOptions {
    bool online = false;
    bool stock = false;                   // test only: Skill = the level (God 5), so the game's own AI plays the team
    bool only = false;                    // test only: the frontend's teams are dropped
    int maxTeams = kEngineTeams;          // 8 when the match runs with the 8-team tables
    int start = -1;                       // test only, with `only`: the alliance that plays first (-1: as it is)
    int keep = -1;                        // offline: only the frontend's first `keep` teams play (-1: all of them)
};
struct RosterResult {
    InitImage img;
    int humans = 0;                       // the frontend's teams that play, slots 0..humans-1
    int ai[kMaxTeams] = {-1, -1, -1, -1, -1, -1, -1, -1};   // per slot the roster index, -1 for a human
    int worms[kMaxTeams] = {};            // the counts to plan with (teams::Plan's `worms`)
    std::vector<std::string> errors;      // AI teams that were left out, and why
};
RosterResult ComposeRoster(const InitImage& in, const RosterSpec& spec, const RosterOptions& o);
// The image grown to `teams` teams (5..8) for a Test with no roster: team k is team k - 4 again, with its alliance.
void GrowTeams(InitImage* g, int teams);

// Argument k (1..20) of lib_SetupMultiplayerTeam for a block, in its order (lib_help proto 42): text, number or IsLocal.
struct SetupArg {
    enum Kind { None, Text, Number, Flag } kind = None;
    std::string text;
    int32_t number = 0;
};
SetupArg TeamSetupArg(const TeamBlock& b, int k);

// `count` names of `pool` in an order drawn from `seed`, skipping names in *used while others are left; "" when the pool
// runs out. The names given are added to *used. The same on every machine.
void PickNames(const std::vector<std::string>& pool, int64_t seed, std::vector<std::string>* used, std::string* out, int count);

// The roster's part of the teams fnv (only for a document with ai, sides, max or takeover): the byte 'R', the team count
// and per team the player key (with a terminating 0), worms, alliance and level (0 for a human), folded onto `h`.
uint64_t FoldRoster(uint64_t h, int n, const InitImage& img, const int counts[kMaxTeams], const int levels[kMaxTeams]);

}  // namespace melange::teams
