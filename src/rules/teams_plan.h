// Worms per team: the one deterministic count plan (docs/rules.md, "Teams"). Pure; the apply and the Lua preview share it.
#pragma once

namespace melange::teams {

constexpr int kMaxPerTeam = 8;   // one team's worms
constexpr int kMaxTotal = 16;    // the default cap: the engine's 16 worm slots
constexpr int kMaxSlots = 32;    // the cap with teams.slots 32 (Melange 0.20)
constexpr int kMaxTeams = 8;     // the teams a plan covers (Melange 0.21: humans then AI teams, up to 8 with teams.max 8)
constexpr int kEngineTeams = 4;  // GameInitData's team blocks: the 0.20 layout the apply, the teams fnv and Wormsign walk

struct PlanResult {
    int counts[kMaxTeams] = {};      // what plays; entries at and after nTeams are 0
    int requested[kMaxTeams] = {};   // the counts asked for, each held to 1..8, before the cap; 0 after nTeams
    bool clamped = false;            // the cap changed at least one count
    int total = 0;                   // sum(counts)
};

// worms: the teams' asked counts (0 = keep the lobby's count); lobby: the lobby's own counts (may be null: then 1). Each
// holds at least nTeams entries (null = none). nTeams: 1..8, the teams that start (start order: humans, then the roster's
// AI teams); it is held to 1..8. Each count is held to 1..8, then while the sum exceeds cap (16 or 32; any other value
// counts as 16) the largest count drops by one (ties to the highest team index), never below 1. 8/8/8 -> 6/5/5,
// 8/8/8/8 -> 4/4/4/4. The algorithm is 0.20's: for nTeams <= 4 the result is byte-for-byte 0.20's (selftested exhaustively).
PlanResult Plan(const int* worms, const int* lobby, int nTeams, int cap = kMaxTotal);

// Why a match of `teams` teams can't be played on a level of this Level_Type, for the lobby to show; null: it can. The modes
// whose map has places, statues or scores for four teams only take at most 4 (docs/rules.md "AI teams"): Destruction (1),
// Statue Defend (2), Survivor (3) and Fort (11).
const char* LevelRefusal(int levelType, int teams);

}  // namespace melange::teams
