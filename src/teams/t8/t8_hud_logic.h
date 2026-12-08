// The Melange-drawn HUD of teams 5..8 (task t8-hud), without the game: what a team's bar shows and where it goes, and the
// order of the results overlay. The vanilla bars (EnergyBarManager, 4 teams) stay at teams 1..4; a worm of team 5..8 is left
// out of their sums (init_patches.inc), so nothing here overlaps them.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace melange::teams::t8::hud {

constexpr int kFirstTeam = 4;  // slot index of team 5: the first one Melange draws
constexpr int kMaxTeams = 8;

// One team's numbers, from the snapshot's worms.
struct Energy {
    int slot = -1;
    int alliance = 0;
    int colour = 0;
    int alive = 0;       // worms alive
    int worms = 0;       // worms the team has (alive or not)
    int health = 0;      // the sum of the alive worms' health: the bar
    bool active = false;
};

// Alliance (the game's colour) -> 0xAABBGGRR. The vanilla colours of alliances 0..3 (the worm labels and bars).
inline uint32_t AllianceColour(int alliance) {
    static const uint32_t k[4] = {0xff3a3ad8u /* red */, 0xffd8802eu /* blue */, 0xff3cae3cu /* green */, 0xff28c8e6u /* yellow */};
    return k[alliance & 3];
}

// The bar's fill, 0..1: the team's health against the most it has had this match (a team that never lost a worm shows full).
inline float Fill(int health, int maxHealth) {
    if (maxHealth <= 0 || health <= 0) return 0.f;
    return std::min(1.f, static_cast<float>(health) / static_cast<float>(maxHealth));
}

struct Rect { float x0, y0, x1, y1; };

// The bar of the i-th Melange-drawn team (i = slot - 4, 0..3) in a window w x h: a column on the right under the vanilla
// bars, scaled with the window height (the game's own HUD scales with it). anchor* are the column's top-left corner.
struct Layout {
    float scale;
    Rect bar[4];   // the bar track
    Rect label[4]; // the text row above each bar
};
inline Layout MakeLayout(int w, int h, float topOffset) {
    Layout l{};
    l.scale = std::max(0.5f, static_cast<float>(h) / 720.f);
    const float s = l.scale;
    const float barW = 118.f * s, barH = 10.f * s, row = 26.f * s;
    const float right = static_cast<float>(w) - 56.f * s;
    for (int i = 0; i < 4; ++i) {
        const float y = topOffset + static_cast<float>(i) * row;
        l.label[i] = {right - barW, y, right, y + 14.f * s};
        l.bar[i] = {right - barW, y + 15.f * s, right, y + 15.f * s + barH};
    }
    return l;
}

// The results overlay order: the alliance that still has a worm first (the winners), then by health left, then by
// worms alive, then by slot. Fills idx with slot indices 0..n-1.
inline void Standings(const Energy* e, int n, int* idx) {
    for (int i = 0; i < n; ++i) idx[i] = i;
    int allianceAlive[4] = {0, 0, 0, 0};
    for (int i = 0; i < n; ++i) if (e[i].alive > 0) allianceAlive[e[i].alliance & 3] = 1;
    std::stable_sort(idx, idx + n, [&](int a, int b) {
        const int wa = allianceAlive[e[a].alliance & 3], wb = allianceAlive[e[b].alliance & 3];
        if (wa != wb) return wa > wb;
        if (e[a].health != e[b].health) return e[a].health > e[b].health;
        if (e[a].alive != e[b].alive) return e[a].alive > e[b].alive;
        return e[a].slot < e[b].slot;
    });
}

// How many alliances still have a worm alive. A match is decided at 1 or fewer: only then is the overlay a results list
// (leaving a running match through the pause menu closes its VM too).
inline int AlliancesAlive(const Energy* e, int n) {
    bool a[4] = {false, false, false, false};
    for (int i = 0; i < n; ++i) if (e[i].alive > 0) a[e[i].alliance & 3] = true;
    return int(a[0]) + int(a[1]) + int(a[2]) + int(a[3]);
}

// Is this team one the game's own HUD does not draw?
inline bool MelangeDrawn(int slot) { return slot >= kFirstTeam && slot < kMaxTeams; }

}  // namespace melange::teams::t8::hud
