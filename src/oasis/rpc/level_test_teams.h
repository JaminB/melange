// level.test's teams, spawns and spawnsDebug parameters, parsed with no game dependency so a selftest can run them
// (tests/level_test_teams_selftest.cpp). The Quick Game starts 2-4 human teams or a human team then a computer team; 5-8 human
// teams (Melange 0.21) start as four, and the match adds the others (team k is team k - 4 again, in its alliance).
#pragma once
#include <array>
#include <cstdint>
#include <string>

#include "tools/json_read.h"

namespace melange::oasis::testteams {

struct Ask {
    bool hasTeams = false;
    int n = 0;                          // teams asked (2..8); 0 without teams
    int humans = 0;
    bool secondIsComputer = false;      // 2 teams: a human then a computer team
    std::array<uint8_t, 8> worms{};     // 0 = the Quick Game's own count
    std::string spawns;                 // "", "safe" or "engine" ("" = not given: the engine's own)
    int slots = 16;                     // slots: 16 (default) or 32; the worm cap of this Test
    uint32_t skipPass1 = 0;             // spawnsDebug.skipPass1 as a slot mask (bit s = slot s, 0..slots-1)
    bool wantsTeamsFeature() const;     // worms, safe spawns, slots 32 or over 4 teams: the teams:: apply is needed
};

// `online`: a net session is up (spawnsDebug is offline only). `w32Ready`: this machine can hold 32 worms (slots 32 is
// refused otherwise). `t8Ready`: it can hold 8 teams (5 or more are refused otherwise). Returns false with `err` set.
bool Parse(const json::Value& p, bool online, Ask* out, std::string* err, bool w32Ready = true, bool t8Ready = true);

}  // namespace melange::oasis::testteams
