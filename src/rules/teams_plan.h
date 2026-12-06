// Worms per team: the one deterministic count plan (docs/rules.md, "Teams"). Pure; the apply and the Lua preview share it.
#pragma once

namespace melange::teams {

constexpr int kMaxPerTeam = 8;   // one team's worms
constexpr int kMaxTotal = 16;    // the default cap: the engine's 16 worm slots
constexpr int kMaxSlots = 32;    // the cap with teams.slots 32 (Melange 0.20)
constexpr int kMaxTeams = 4;

struct PlanResult {
    int counts[kMaxTeams] = {0, 0, 0, 0};      // what plays; entries at and after nTeams are 0
    int requested[kMaxTeams] = {0, 0, 0, 0};   // worms (0 = the lobby's count), before the cap; 0 after nTeams
    bool clamped = false;                      // the cap changed at least one count
    int total = 0;                             // sum(counts)
};

// worms: the document's four entries (0 = keep the lobby's count). lobby: the lobby's own counts (may be null: then 1).
// nTeams: 1..4, the teams that start; the rest are ignored. Each count is held to 1..8, then while the sum exceeds cap (16 or 32; any other value counts as 16)
// the largest count drops by one (ties to the highest team index), never below 1. 8/8/8 -> 6/5/5, 8/8/8/8 -> 4/4/4/4.
PlanResult Plan(const int worms[kMaxTeams], const int lobby[kMaxTeams], int nTeams, int cap = kMaxTotal);

}  // namespace melange::teams
