#include "rules/teams_plan.h"

namespace melange::teams {

PlanResult Plan(const int worms[kMaxTeams], const int lobby[kMaxTeams], int nTeams, int cap) {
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

}  // namespace melange::teams
