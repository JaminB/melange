#include "rules/teams_plan.h"

namespace melange::teams {

PlanResult Plan(const int* worms, const int* lobby, int nTeams, int cap) {
    if (cap != kMaxSlots) cap = kMaxTotal;
    PlanResult r;
    const int n = nTeams < 1 ? 1 : nTeams > kMaxTeams ? kMaxTeams : nTeams;
    for (int i = 0; i < n; ++i) {
        int c = worms && worms[i] > 0 ? worms[i] : lobby ? lobby[i] : 0;
        c = c < 1 ? 1 : c > kMaxPerTeam ? kMaxPerTeam : c;
        r.requested[i] = r.counts[i] = c;
        r.total += c;
    }
    while (r.total > cap) {
        int big = 0;
        for (int i = 1; i < n; ++i)
            if (r.counts[i] >= r.counts[big]) big = i;   // >=: ties go to the highest index
        if (r.counts[big] <= 1) break;
        --r.counts[big];
        --r.total;
        r.clamped = true;
    }
    return r;
}

const char* LevelRefusal(int levelType, int teams) {
    if (teams <= kEngineTeams) return nullptr;
    switch (levelType) {
        case 1: return "Destruction maps have structures for 4 teams only: play 4 teams or fewer, or pick another mode";
        case 2: return "Statue Defend maps have statues for 4 teams only: play 4 teams or fewer, or pick another mode";
        case 3: return "Survivor keeps score for 4 teams only: play 4 teams or fewer, or pick another mode";
        case 11: return "Fort maps have forts for 4 teams only: play 4 teams or fewer, or pick another mode";
        default: return nullptr;
    }
}

}  // namespace melange::teams
