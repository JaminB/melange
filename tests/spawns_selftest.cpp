// The spawn solver (src/spawns/solver.*) against a fake land: a heightfield plus solid boxes, water, fake AI cells
// and knots. Core cases (lw-solver); the broad suite is lw-solver-tests.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "spawns/solver.h"

using namespace melange::spawns;

namespace {
int g_pass = 0, g_fail = 0;
void Check(bool ok, const char* what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        std::printf("FAIL: %s\n", what);
    }
}

struct SolidBox {
    V3 lo, hi;
};

class FakeLand final : public Backend {
public:
    float ground = 100.f;               // flat ground height inside the island
    float islandMin = -400, islandMax = 400;   // x and z extent of the island (outside: no ground)
    std::vector<SolidBox> boxes;
    World world{{-500, -50, -500}, {500, 300, 500}, 20.f, 300.f};
    WormIn worms[kMaxWorms] = {};
    std::vector<V3> cells;
    std::vector<Knot> knots;
    std::vector<V3> hazards;
    bool hazardReader = false;
    bool haveBox[4] = {};
    Box box[4] = {};
    uint32_t sweeps = 0, places = 0;

    bool Solid(float x, float y, float z) const {
        if (x >= islandMin && x <= islandMax && z >= islandMin && z <= islandMax && y <= ground) return true;
        for (const auto& b : boxes)
            if (x >= b.lo.x && x <= b.hi.x && y >= b.lo.y && y <= b.hi.y && z >= b.lo.z && z <= b.hi.z) return true;
        return false;
    }
    Ray Sweep(const V3& a, const V3& b, float* t) override {
        ++sweeps;
        for (int k = 0; k <= 1000; ++k) {
            const float f = static_cast<float>(k) / 1000.f;
            if (Solid(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f)) {
                *t = f;
                return Ray::Hit;
            }
        }
        return Ray::Miss;
    }
    bool GetWorld(World* out) override {
        *out = world;
        return true;
    }
    void Worms(WormIn out[kMaxWorms]) override { std::memcpy(out, worms, sizeof worms); }
    void GridCells(std::vector<V3>* out) override { *out = cells; }
    void Knots(std::vector<Knot>* out) override { *out = knots; }
    bool SpawnBox(int team, Box* out) override {
        if (team < 0 || team > 3 || !haveBox[team]) return false;
        *out = box[team];
        return true;
    }
    bool Hazards(std::vector<V3>* out) override {
        *out = hazards;
        return hazardReader;
    }
    bool Place(int slot, const V3& feet) override {
        ++places;
        worms[slot].pos = feet;
        return true;
    }
    void Cells(float step) {
        cells.clear();
        for (float z = islandMin + 20; z <= islandMax - 20; z += step)
            for (float x = islandMin + 20; x <= islandMax - 20; x += step) cells.push_back({x, ground, z});
    }
    void Worm(int slot, int team, float x, float y, float z) {
        worms[slot].active = true;
        worms[slot].team = team;
        worms[slot].posInTeam = 0;
        worms[slot].pos = {x, y, z};
    }
};

float D(const V3& a, const V3& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

void Spread(FakeLand* f, int n) {
    for (int i = 0; i < n; ++i) f->Worm(i, i < n / 2 ? 0 : 1, -300.f + 80.f * static_cast<float>(i % 8), 110.f, i < 8 ? -150.f : 150.f);
}

void AllValid() {
    FakeLand f;
    f.Cells(40);
    Spread(&f, 16);
    Solver s(&f, Params{}, 1234);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.active == 16, "all valid: 16 active");
    Check(r.kept == 16 && r.moved == 0 && r.unsolved == 0, "all valid: 16 kept, 0 moved");
    Check(f.places == 0, "all valid: no write");
    Check(s.RandomDraws() == 0, "all valid: the solver PRNG is untouched beyond seeding");
    Check(r.digest == 0, "all valid: digest 0");
    for (int i = 0; i < 16; ++i) Check(std::fabs(r.worms[i].g - 100.f) < 1.5f, "all valid: landing g is the ground");
}

void Invalids() {
    FakeLand f;
    f.Cells(40);
    Spread(&f, 8);
    f.boxes.push_back({{-20, 100, -20}, {20, 200, 20}});    // a solid block
    f.Worm(8, 1, 0, 150, 0);                                 // inside it
    f.Worm(9, 1, 450, 110, 0);                               // off the island, over the sea
    f.Worm(10, 1, -300, 110, -150);                          // on slot 0
    Solver s(&f, Params{}, 99);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.worms[0].level == Level::Kept, "invalids: slot 0 kept");
    Check(r.worms[8].moved && (r.worms[8].codes & kG2), "invalids: inside solid -> moved, G2");
    Check(r.worms[9].moved && (r.worms[9].codes & kG1), "invalids: over the sea -> moved, G1");
    Check(r.worms[10].moved && (r.worms[10].codes & kG5), "invalids: on top of slot 0 -> the later slot moved, G5");
    Check(r.moved == 3 && r.unsolved == 0, "invalids: 3 moved");
    for (int i = 0; i < 11; ++i)
        for (int j = i + 1; j < 11; ++j)
            if (r.worms[i].level != Level::Absent && r.worms[j].level != Level::Absent)
                Check(D({r.worms[i].after.x, r.worms[i].g, r.worms[i].after.z}, {r.worms[j].after.x, r.worms[j].g, r.worms[j].after.z}) >= 40.f,
                      "invalids: every pair 40 apart");
    Check(std::fabs(r.worms[8].after.y - (r.worms[8].g + 10.f)) < 0.01f, "invalids: placed at g + lift");
    Check(s.Sweeps() <= 8000, "invalids: budget");
}

void Water() {
    FakeLand f;
    f.ground = 50.f;   // 30 over the water: not dry
    f.Cells(40);
    f.boxes.push_back({{100, 50, 100}, {300, 120, 300}});   // a plateau 100 over the water
    for (int i = 0; i < 4; ++i) f.Worm(i, i / 2, -200.f + 60.f * static_cast<float>(i), 60, -200);
    Solver s(&f, Params{}, 7);
    s.Pass1(1);
    const Report& r = s.Result();
    bool all = true;
    for (int i = 0; i < 4; ++i) all = all && (r.worms[i].codes & kG3) && r.worms[i].moved && r.worms[i].g >= 119.f;
    Check(all, "water: low worms moved onto the plateau (G3)");
}

void Determinism() {
    std::string a, b, c;
    uint64_t da = 0, db = 0;
    for (int k = 0; k < 3; ++k) {
        FakeLand f;
        f.Cells(30);
        Spread(&f, 8);
        for (int i = 8; i < 16; ++i) f.Worm(i, 1, 0, 400, 0);   // all in the air over the same place, far above
        Solver s(&f, Params{}, k == 2 ? 555u : 1234u);
        s.Pass1(1);
        const std::string j = ReportJson(s.Result(), 0);
        (k == 0 ? a : k == 1 ? b : c) = j;
        if (k < 2) (k == 0 ? da : db) = s.Result().digest;
    }
    Check(a == b && da == db, "determinism: the same inputs give the same report and digest");
    if (a != b) std::printf("A=%s\nB=%s\n", a.c_str(), b.c_str());
    Check(a != c, "determinism: another seed gives another report");
}

void NoCandidates() {
    FakeLand f;
    f.islandMin = 1000;   // no land at all
    f.islandMax = 1001;
    for (int i = 0; i < 4; ++i) f.Worm(i, 0, static_cast<float>(i) * 50.f, 100, 0);
    Solver s(&f, Params{}, 3);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.unsolved == 4 && r.moved == 0, "no candidates: every worm L6, no crash");
    Check(s.Sweeps() <= 8000, "no candidates: budget");
}

void Cramped() {
    FakeLand f;
    f.islandMin = -60;
    f.islandMax = 60;
    f.Cells(10);
    for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 0, 110, 0);   // 16 on one spot of a 120 x 120 island
    Solver s(&f, Params{}, 11);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.active == 16, "cramped: 16 active");
    Check(s.Sweeps() <= 8000, "cramped: the budget holds");
    int placedOk = 0;
    for (int i = 0; i < 16; ++i) placedOk += r.worms[i].level != Level::L6;
    std::printf("cramped: %d kept, %d moved, %d unsolved, %u sweeps\n", r.kept, r.moved, r.unsolved, s.Sweeps());
    Check(placedOk + r.unsolved == 16, "cramped: every worm placed or reported unsolved");
}

void Watchdog() {
    FakeLand f;
    f.Cells(40);
    Spread(&f, 4);
    Solver s(&f, Params{}, 5);
    s.Pass1(1);
    s.Pass1b();
    Check(s.Result().moved == 0, "watchdog: nothing moved in pass 1");
    f.worms[2].pos.y = 10;   // sank into the water
    f.worms[2].state = 8;
    Check(s.Watch(1, false), "watchdog: running");
    Check(s.Result().watchDigest != 0 && f.worms[2].pos.y > 90.f, "watchdog: the drowning worm is moved to ground");
    Check(std::fabs(f.worms[2].pos.y - 101.f) < 1.5f, "watchdog: placed at g + 1");
    Check(!s.Watch(2, true), "watchdog: ends at the play phase");
}
}  // namespace

int main() {
    AllValid();
    Invalids();
    Water();
    Determinism();
    NoCandidates();
    Cramped();
    Watchdog();
    std::printf("spawns_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
