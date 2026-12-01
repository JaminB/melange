// level.test's teams, spawns and spawnsDebug parameters, parsed with no game dependency so a selftest can run them
// (tests/level_test_teams_selftest.cpp). The Quick Game starts 2-4 human teams or a human team then a computer team.
#pragma once
#include <array>
#include <cstdint>
#include <string>

#include "tools/json_read.h"

namespace melange::oasis::testteams {

struct Ask {
    bool hasTeams = false;
    int n = 0;                          // teams asked (2..4); 0 without teams
    int humans = 0;
    bool secondIsComputer = false;      // 2 teams: a human then a computer team
    std::array<uint8_t, 4> worms{};     // 0 = the Quick Game's own count
    std::string spawns;                 // "", "safe" or "engine" ("" = not given: the engine's own)
    uint16_t skipPass1 = 0;             // spawnsDebug.skipPass1 as a slot mask
    bool wantsTeamsFeature() const;     // worms or safe spawns: the teams:: apply is needed
};

// `online`: a net session is up (spawnsDebug is offline only). Returns false with `err` set.
bool Parse(const json::Value& p, bool online, Ask* out, std::string* err);

}  // namespace melange::oasis::testteams
