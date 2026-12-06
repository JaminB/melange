// The spawn solver (src/spawns/solver.*) against a fake land: a heightfield plus solid boxes, water, fake AI cells
// and knots: the core cases (AllValid..Watchdog) and the broad suite (every check code, the ladder levels, the budget,
// determinism, team spread, the spawn box, knots, hazards, the watchdog and the pass-1 fallback), the 16-slot goldens
// of 0.19 and the 32-slot cases of Melange 0.20 (w32).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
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
    std::function<float(float, float)> heightFn;   // ground height by (x, z); empty: the flat `ground`
    std::function<bool(float, float)> hole;        // true: no ground at (x, z) (inside the island's rectangle)
    std::function<bool(int)> placeFails;           // Place fails for these slots
    bool worldFails = false;
    int spin = 0;                                  // busy work per sweep (a slow machine)

    float Height(float x, float z) const { return heightFn ? heightFn(x, z) : ground; }
    bool Solid(float x, float y, float z) const {
        if (x >= islandMin && x <= islandMax && z >= islandMin && z <= islandMax && y <= Height(x, z) && !(hole && hole(x, z)))
            return true;
        for (const auto& b : boxes)
            if (x >= b.lo.x && x <= b.hi.x && y >= b.lo.y && y <= b.hi.y && z >= b.lo.z && z <= b.hi.z) return true;
        return false;
    }
    Ray Sweep(const V3& a, const V3& b, float* t) override {
        ++sweeps;
        for (volatile int w = 0; w < spin; ++w) {}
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
        if (worldFails) return false;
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
        if (placeFails && placeFails(slot)) return false;
        ++places;
        worms[slot].pos = feet;
        return true;
    }
    void Cells(float step) {
        cells.clear();
        for (float z = islandMin + 20; z <= islandMax - 20; z += step)
            for (float x = islandMin + 20; x <= islandMax - 20; x += step) cells.push_back({x, Height(x, z), z});
    }
    void Worm(int slot, int team, float x, float y, float z) {
        worms[slot].active = true;
        worms[slot].team = team;
        worms[slot].posInTeam = 0;
        worms[slot].state = 9;   // before turn 1 every worm is in the spawn drop (Params::fallState)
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
        for (int i = 8; i < 16; ++i) f.Worm(i, 1, 0, 900, 0);   // all in the air over the same place, far above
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

// ------------------------------------------------------------------------------------------------ helpers
bool Placed(const WormOut& w) { return w.level != Level::Absent && w.level != Level::L6 && w.level != Level::Skipped; }
V3 Landing(const WormOut& w) { return {w.after.x, w.g, w.after.z}; }
// The land's own ground under (x, z), found independently of the solver (a fine scan from above).
float GroundAt(const FakeLand& f, float x, float z) {
    for (float y = 400.f; y > -100.f; y -= 0.125f)
        if (f.Solid(x, y, z)) return y;
    return -1e9f;
}
// Independent check of a finished report: every placed worm stands on real ground, dry, inside the bounds, and at least
// its spacing from every other placed worm (the later of any pair passed its own D, so the smaller of the two is the floor).
bool Valid(const FakeLand& f, const Report& r, float minSpacing = 0.f) {
    bool ok = true;
    for (int i = 0; i < kMaxWorms; ++i) {
        const WormOut& a = r.worms[i];
        if (!Placed(a)) continue;
        const V3 la = Landing(a);
        if (std::fabs(GroundAt(f, la.x, la.z) - la.y) > 1.f) ok = false;
        if (la.y - f.world.water < 39.f) ok = false;
        if (la.x < f.world.min.x + 10.f || la.x > f.world.max.x - 10.f || la.z < f.world.min.z + 10.f || la.z > f.world.max.z - 10.f) ok = false;
        for (int j = i + 1; j < kMaxWorms; ++j) {
            const WormOut& b = r.worms[j];
            if (!Placed(b)) continue;
            const float need = std::max(minSpacing, std::min(a.spacing, b.spacing));
            if (D(la, Landing(b)) < need - 0.01f) ok = false;
        }
    }
    return ok;
}
// n worms hanging in the air over the same spot, every one invalid (G1).
void AirWorms(FakeLand* f, int n, int teams = 2) {
    for (int i = 0; i < n; ++i) f->Worm(i, i * teams / n, 0, 900, 0);
}
// The report without its "pass1At" field (the only difference of the fallback path).
std::string NoAt(std::string j) {
    const size_t a = j.find("\"pass1At\":");
    const size_t b = j.find(',', a);
    if (a != std::string::npos && b != std::string::npos) j.erase(a, b - a + 1);
    return j;
}

// ------------------------------------------------------------------------------------------------ the check codes
void AllCodes() {
    FakeLand f;
    f.islandMin = -500;
    f.islandMax = 500;
    f.hole = [](float x, float) { return x > 420.f && x < 470.f; };   // a sea strip inside the world
    f.Cells(40);
    f.boxes.push_back({{-20, 100, -20}, {20, 200, 20}});            // a solid block
    f.boxes.push_back({{-303, 100, -103}, {-297, 160, -97}});       // a thin pillar, top at 160
    f.hazardReader = true;
    f.hazards.push_back({-200, 100, 200});
    f.Worm(0, 0, 200, 110, 200);      // valid
    f.Worm(1, 0, 0, 150, 0);          // inside the block: G2
    f.Worm(2, 0, 445, 110, 0);        // over the sea strip: G1
    f.Worm(3, 0, -300, 160, -100);    // on the pillar top: G4
    f.Worm(4, 1, 200, 110, 210);      // 10 from slot 0: G5
    f.Worm(5, 1, 495, 110, 0);        // 5 from the world's edge: G7
    f.Worm(6, 1, -200, 110, 200);     // on a mine: G6
    Solver s(&f, Params{}, 21);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.worms[0].level == Level::Kept && r.worms[0].codes == 0, "codes: slot 0 valid, kept");
    Check(r.worms[1].moved && (r.worms[1].codes & kG2), "codes: G2 inside solid");
    Check(r.worms[2].moved && (r.worms[2].codes & kG1), "codes: G1 over the sea");
    Check(r.worms[3].moved && (r.worms[3].codes & kG4), "codes: G4 on a pillar top");
    Check(r.worms[4].moved && (r.worms[4].codes & kG5) && !(r.worms[4].codes & (kG1 | kG2 | kG4)), "codes: G5 alone for the overlapping worm");
    Check(r.worms[5].moved && (r.worms[5].codes & kG7), "codes: G7 at the world's edge");
    Check(r.worms[6].moved && (r.worms[6].codes & kG6) && !(r.worms[6].codes & (kG1 | kG2 | kG4 | kG5)), "codes: G6 alone on a mine");
    Check(r.kept == 1 && r.moved == 6 && r.unsolved == 0, "codes: 1 kept, 6 moved");
    Check(Valid(f, r), "codes: every final place is valid (independent check)");
    bool lift = true;
    for (int i = 1; i < 7; ++i) lift = lift && std::fabs(r.worms[i].after.y - (r.worms[i].g + 10.f)) < 0.01f;
    Check(lift, "codes: a move lands at g + lift");
    Check(D(Landing(r.worms[6]), {-200, 100, 200}) >= 40.f, "codes: the mine worm ended 40+ from the mine");
    Check(s.Sweeps() == f.sweeps, "codes: every sweep is counted");
    Check(CodesText(0) == "-" && CodesText(kG1 | kG4) == "G1,G4" && CodesText(kBudget) == "budget", "codes: CodesText");
    Check(std::strcmp(LevelName(Level::L1b), "L1b") == 0 && std::strcmp(LevelName(Level::Absent), "-") == 0, "codes: LevelName");
}

void WaterMargin() {
    // g - water must reach 40. The fake's sweep samples 1000 steps, so g reads up to 0.2 under the real ground: test 0.5 either side.
    for (int k = 0; k < 2; ++k) {
        FakeLand f;
        f.ground = k ? 60.5f : 59.5f;
        f.Cells(40);
        f.Worm(0, 0, 0, f.ground + 10.f, 0);
        Solver s(&f, Params{}, 4);
        s.Pass1(1);
        const WormOut& w = s.Result().worms[0];
        if (k) Check(w.level == Level::Kept && w.codes == 0, "water margin: 40.5 over the water is dry enough");
        else Check((w.codes & kG3) && w.level != Level::Kept && !w.moved, "water margin: 39.5 over the water is G3 (no dry place: unsolved)");
    }
}

void LedgeFive() {
    FakeLand f;
    f.Cells(40);
    f.boxes.push_back({{-100, 100, -100}, {0, 160, 100}});   // a block whose east face is the cliff edge
    f.Worm(0, 0, 0, 160, 0);                                 // on the edge: 5 of 8 bearings have ground
    Solver s(&f, Params{}, 6);
    s.Pass1(1);
    Check((s.Result().worms[0].codes & kG4) && s.Result().worms[0].moved, "ledge: 5 of 8 fails G4 and is moved");
    FakeLand f2;
    f2.Cells(40);
    f2.boxes.push_back({{-100, 100, -100}, {0, 160, 100}});
    f2.Worm(0, 0, 0, 160, 0);
    Params p;
    p.ledgeNeed = 5;
    Solver s2(&f2, p, 6);
    s2.Pass1(1);
    Check(s2.Result().worms[0].level == Level::Kept && f2.places == 0, "ledge: the same worm is valid at the relaxed need of 5");
}

void DropRule() {
    FakeLand f;
    f.Cells(40);
    // F = 600 by default: the engine deals no fall damage to a drop at the match start (0..600 measured in the game)
    f.Worm(0, 0, 0, 138.f, 0);        // 38 above the ground: kept
    f.Worm(1, 0, 100, 250.f, 100);    // a knot 150 above flat ground: kept (the bad-knot level's 150 drop)
    f.Worm(2, 1, -100, 690.f, 100);   // 590 above: kept
    f.Worm(3, 1, 100, 750.f, -100);   // 650 above: G1
    Solver s(&f, Params{}, 8);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.worms[0].level == Level::Kept, "drop: 38 above the ground is kept");
    Check(r.worms[1].level == Level::Kept && !r.worms[1].moved, "drop: a knot 150 above is kept at the default F");
    Check(std::fabs(r.worms[1].g - 100.f) < 1.f, "drop: its landing is the ground under it");
    Check(r.worms[2].level == Level::Kept, "drop: 590 above is kept");
    Check(r.worms[3].moved && (r.worms[3].codes & kG1), "drop: 650 above is moved (G1)");
    FakeLand f2;
    f2.Cells(40);
    f2.Worm(0, 0, 0, 145.f, 0);       // 45 above
    Params p;
    p.fall = 40.f;
    Solver s2(&f2, p, 8);
    s2.Pass1(1);
    Check(s2.Result().worms[0].moved && (s2.Result().worms[0].codes & kG1), "drop: 45 above is moved when F is 40");
}

// Feet sunk into a floor slab: the column sweep from P + 20 starts in the air and finds the surface over the feet, the
// sweep from P + 2 starts in land (t 0). Before the fix the worm was kept on the surface it never reaches (the
// bad-knot level, gt-lw-local-test: a knot 10 under Multi.DinerMight's floor kept, SOLID + HEAD in the game).
void SunkFeet() {
    FakeLand f;
    f.Cells(40);
    f.Worm(0, 0, 0, 90.f, 0);         // 10 under the ground (100)
    f.Worm(1, 0, 200, 98.5f, 0);      // 1.5 under: within the 3-unit tolerance, kept
    f.Worm(2, 1, -200, 110.f, 0);     // valid
    Solver s(&f, Params{}, 31);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.worms[0].moved && (r.worms[0].codes & kG2) && !(r.worms[0].codes & kG1), "sunk: feet 10 inside the floor -> G2, moved");
    Check(r.worms[0].level != Level::L6 && f.worms[0].pos.y > 100.f, "sunk: placed over the ground");
    Check(r.worms[1].level == Level::Kept && r.worms[2].level == Level::Kept, "sunk: 1.5 under and a valid worm are kept");
}

// A worm already at rest when pass 1 runs (the game: a knot worm off the land, a worm on a cramped map's ledge) does
// not fall when written: it hung at g + lift in game test A. It is placed at g + watchLift instead.
void RestingLift() {
    FakeLand f;
    f.Cells(40);
    f.Worm(0, 0, 0, 900, 0);          // invalid (G1), falling: g + lift
    f.Worm(1, 1, 50, 900, 50);        // invalid (G1), at rest: g + watchLift
    f.worms[1].state = 0;
    Solver s(&f, Params{}, 41);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.worms[0].moved && std::fabs(f.worms[0].pos.y - (r.worms[0].g + 10.f)) < 0.01f, "rest lift: a falling worm is placed at g + lift");
    Check(r.worms[1].moved && std::fabs(f.worms[1].pos.y - (r.worms[1].g + 1.f)) < 0.01f, "rest lift: a worm at rest is placed at g + watchLift");
    Check(r.worms[0].state == 9 && r.worms[1].state == 0, "rest lift: the report keeps each worm's state");
    Check(ReportJson(r, 0).find("\"state\":0") != std::string::npos, "rest lift: the JSON has the state");
}

// An AI cell on a prop: its surface is 15 over the land the sweep sees (a cone, a W3D mesh). The worm was written at
// the land's g + lift, inside the prop, and hung (gt-lw-local-test). Such cells are no candidates.
void PropCells() {
    FakeLand f;
    for (int i = 0; i < 20; ++i) f.cells.push_back({-300.f + 20.f * static_cast<float>(i), 115.f, -300.f});   // on props
    f.cells.push_back({200.f, 100.f, 200.f});                                                                  // on land
    f.Worm(0, 0, 0, 900, 0);
    Solver s(&f, Params{}, 51);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.worms[0].moved && r.worms[0].level == Level::L1, "prop cells: the worm is placed from L1");
    Check(std::fabs(f.worms[0].pos.x - 200.f) < 0.01f && std::fabs(f.worms[0].pos.z - 200.f) < 0.01f, "prop cells: on the land cell, not a prop's");
}

void Knots() {
    // L2: a knot in the air over ground is a valid candidate (designer intent, no drop rule).
    FakeLand f;
    f.knots.push_back({"WORM1", {100, 250, 100}});
    f.Worm(0, 0, 0, 900, 0);
    Solver s(&f, Params{}, 9);
    s.Pass1(1);
    const WormOut& w = s.Result().worms[0];
    Check(w.level == Level::L2 && w.moved, "knots: the worm goes to the knot (L2)");
    Check(std::fabs(w.after.x - 100.f) < 0.01f && std::fabs(w.after.z - 100.f) < 0.01f && std::fabs(w.g - 100.f) < 1.f, "knots: it lands on the ground under the knot");
    Check(std::fabs(w.after.y - (w.g + 10.f)) < 0.01f, "knots: placed at the landing + lift, not at the knot's height");
    // L3: the knot itself is inside solid; the ring at 40 is clear.
    FakeLand f3;
    f3.boxes.push_back({{-20, 100, -20}, {20, 200, 20}});
    f3.knots.push_back({"WORM1", {0, 150, 0}});
    f3.Worm(0, 0, 0, 900, 0);
    Solver s3(&f3, Params{}, 9);
    s3.Pass1(1);
    const WormOut& w3 = s3.Result().worms[0];
    Check(w3.level == Level::L3 && w3.moved, "knots: a knot inside solid gives its ring (L3)");
    Check(D({w3.after.x, 0, w3.after.z}, {0, 0, 0}) > 39.f, "knots: the ring place is clear of the block");
    Check(s3.Result().knots == 1, "knots: the report counts the knots");
}

void FakeSlope() {
    FakeLand f;
    f.heightFn = [](float x, float) { return 100.f + 0.5f * x; };
    f.world.top = 320.f;
    f.world.max.y = 320.f;
    f.Cells(40);
    AirWorms(&f, 8);
    Solver s(&f, Params{}, 12);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.moved == 8, "slope: the worms are placed");
    bool lifted = true;
    for (int i = 0; i < 8; ++i) {
        const WormOut& w = r.worms[i];
        const float h = f.Height(w.after.x, w.after.z);
        if (!w.moved || w.after.y - h < 9.f || w.after.y - h > 10.5f || std::fabs(w.g - h) > 1.f) lifted = false;
    }
    Check(lifted, "slope: placement is g + lift on the slope, clear of the ground (no sphere in the slope)");
    Check(Valid(f, r), "slope: every final place is valid");
}

// ------------------------------------------------------------------------------------------------ ladder and spread
void BoxClip() {
    FakeLand f;
    f.Cells(40);
    f.haveBox[0] = true;
    f.box[0] = {{-200, 100, -200}, {60, 0, 60}};
    f.haveBox[1] = true;
    f.box[1] = {{200, 100, 200}, {60, 0, 60}};
    for (int i = 0; i < 8; ++i) f.Worm(i, i / 4, 0, 900, 0);
    f.Worm(8, 0, 300, 110, -300);    // valid and outside its team's box: stays
    Solver s(&f, Params{}, 31);
    s.Pass1(1);
    const Report& r = s.Result();
    bool inside = true;
    for (int i = 0; i < 8; ++i) {
        const Box& b = f.box[i / 4];
        const V3 l = Landing(r.worms[i]);
        if (!r.worms[i].moved || r.worms[i].level != Level::L1) inside = false;
        if (std::fabs(l.x - b.c.x) > b.h.x || std::fabs(l.z - b.c.z) > b.h.z) inside = false;
    }
    Check(inside, "box: every moved worm landed inside its own team's RAND SPAWN VOLUME at L1");
    Check(r.worms[8].level == Level::Kept && !r.worms[8].moved, "box: a valid worm outside its box is never moved");
    Check(r.hasBox[0] && r.hasBox[1] && !r.hasBox[2] && r.box, "box: the report carries the boxes");
    Check(Valid(f, r), "box: valid finals");
}

void BoxMiss() {
    FakeLand f;
    f.Cells(40);
    f.haveBox[0] = true;
    f.box[0] = {{450, 100, 0}, {30, 0, 30}};   // no AI cell is inside (the cells end at 380)
    for (int i = 0; i < 4; ++i) f.Worm(i, 0, 0, 900, 0);
    Solver s(&f, Params{}, 32);
    s.Pass1(1);
    const Report& r = s.Result();
    bool all = true;
    for (int i = 0; i < 4; ++i) all = all && r.worms[i].level == Level::L1b && r.worms[i].moved;
    Check(all, "box: a spawn box with no valid cell falls to L1b (the cells outside the box)");
    Check(Valid(f, r), "box: L1b finals are valid");
}

void TeamSpread() {
    // 2 teams x 4 on a big symmetric island, every worm invalid: enemies end farther than allies on average, for every seed.
    int good = 0;
    for (uint32_t seed = 1; seed <= 6; ++seed) {
        FakeLand f;
        f.Cells(40);
        for (int i = 0; i < 8; ++i) f.Worm(i, i / 4, 0, 900, 0);
        Solver s(&f, Params{}, seed * 7919u);
        s.Pass1(1);
        const Report& r = s.Result();
        double ally = 0, enemy = 0;
        for (int i = 0; i < 8; ++i) {
            float a = 1e9f, e = 1e9f;
            for (int j = 0; j < 8; ++j) {
                if (i == j) continue;
                const float d = D(Landing(r.worms[i]), Landing(r.worms[j]));
                if (r.worms[i].team == r.worms[j].team) a = std::min(a, d);
                else e = std::min(e, d);
            }
            ally += a;
            enemy += e;
        }
        if (enemy >= ally) ++good;
    }
    Check(good == 6, "spread: nearest enemy is farther than the nearest ally (mean) for every seed");
}

void CrampedL5() {
    FakeLand f;
    f.islandMin = -90;
    f.islandMax = 90;
    f.world = {{-120, -50, -120}, {120, 300, 120}, 20.f, 300.f};
    f.Cells(10);
    for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 0, 110, 0);
    Solver s(&f, Params{}, 11);
    s.Pass1(1);
    const Report& r = s.Result();
    int l5 = 0, placed = 0;
    for (const WormOut& w : r.worms) {
        l5 += w.level == Level::L5;
        placed += Placed(w);
    }
    std::printf("cramped L5: %d placed, %d at L5, %u sweeps\n", placed, l5, s.Sweeps());
    Check(r.active == 16 && placed == 16 && r.unsolved == 0, "cramped: all 16 placed");
    Check(l5 > 0, "cramped: the ladder reached L5 (a relaxed spacing)");
    Check(Valid(f, r, 20.f), "cramped: every pair is at least 20 apart");
    Check(s.Sweeps() <= 8000 && s.Sweeps() == f.sweeps, "cramped: counted, within budget");
}

void CrampedHopeless() {
    FakeLand f;
    f.islandMin = -30;
    f.islandMax = 30;
    f.world = {{-60, -50, -60}, {60, 300, 60}, 20.f, 300.f};
    f.Cells(5);
    for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 0, 110, 0);   // 16 worms cannot all stand 20 apart on 60 x 60 with ledges
    Solver s(&f, Params{}, 13);
    s.Pass1(1);
    const Report& r = s.Result();
    int placed = 0;
    for (const WormOut& w : r.worms) placed += Placed(w);
    Check(placed + r.unsolved == 16, "hopeless island: every worm placed or reported unsolved, no crash");
    Check(r.unsolved > 0, "hopeless island: some worms are unsolved (nothing valid is left)");
    Check(Valid(f, r), "hopeless island: whoever was placed is valid");
    Check(s.Sweeps() <= 8000 && s.Sweeps() == f.sweeps, "hopeless island: the budget holds");
}

void NoCandidatesL6() {
    FakeLand f;
    f.islandMin = 1000;
    f.islandMax = 1001;
    for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, static_cast<float>(i) * 20.f, 100, 0);
    Solver s(&f, Params{}, 3);
    s.Pass1(1);
    const Report& r = s.Result();
    bool all = true;
    for (const WormOut& w : r.worms)
        if (w.level != Level::Absent) all = all && w.level == Level::L6 && !w.moved && w.after.x == w.before.x;
    Check(all && r.unsolved == 16 && f.places == 0, "no land: L6 for every worm, nothing written");
    Check(r.moves.size() == 16 && s.Sweeps() == f.sweeps && s.Sweeps() <= 8000, "no land: 16 L6 records, counted, within budget");
}

void L4Big() {
    FakeLand f;
    f.islandMin = -2000;
    f.islandMax = 2000;
    f.world = {{-2000, -50, -2000}, {2000, 300, 2000}, 20.f, 300.f};
    AirWorms(&f, 16);   // no AI cells, no knots: the ladder goes straight to L4
    Solver s(&f, Params{}, 17);
    s.Pass1(1);
    const Report& r = s.Result();
    Check(r.l4Sweeps > 0 && r.l4Sweeps <= 1500, "L4 4000x4000: the surface scan stays within 1500 sweeps");
    Check(r.l4Surfaces > 20, "L4 4000x4000: the scan found surfaces");
    int l4 = 0;
    for (const WormOut& w : r.worms) l4 += w.level == Level::L4;
    Check(l4 == 16 && r.unsolved == 0, "L4 4000x4000: all 16 worms placed by L4");
    Check(Valid(f, r), "L4 4000x4000: valid finals");
    Check(s.Sweeps() <= 8000 && s.Sweeps() == f.sweeps, "L4 4000x4000: total within budget");
}

void FairShare() {
    // 4000 phantom cells inside the team box (they claim ground that is not there: 1 sweep each to refute). The real
    // cells lie outside the box, so only L1b reaches them. The first workers burn their share on phantoms and give up;
    // the phantoms are cached bad for everyone after, so the last 8 find the real cells with what is left.
    FakeLand f;
    f.hole = [](float x, float z) { return x > 0.f && z > 0.f; };
    for (float z = -380; z <= 380; z += 40)
        for (float x = -380; x <= -20; x += 40) f.cells.push_back({x, 100, z});   // real
    int phantoms = 0;
    for (float z = 2; z < 400 && phantoms < 4000; z += 6)
        for (float x = 2; x < 400 && phantoms < 4000; x += 6, ++phantoms) f.cells.push_back({x, 100, z});
    for (int t = 0; t < 2; ++t) {
        f.haveBox[t] = true;
        f.box[t] = {{200, 100, 200}, {200, 0, 200}};
    }
    for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 200, 110, 200);   // all in the hole: G1, 1 sweep each
    Solver s(&f, Params{}, 41);
    s.Pass1(1);
    const Report& r = s.Result();
    int firstUnsolved = 0, lastPlaced = 0;
    for (int i = 0; i < 8; ++i) firstUnsolved += r.worms[i].level == Level::L6;
    for (int i = 8; i < 16; ++i) lastPlaced += Placed(r.worms[i]);
    std::printf("fair share: %d of the first 8 unsolved, %d of the last 8 placed, %u sweeps\n", firstUnsolved, lastPlaced, s.Sweeps());
    Check(firstUnsolved >= 6, "fair share: the first workers could not finish inside their share");
    Check(lastPlaced == 8, "fair share: the last 8 are placed");
    Check(s.Sweeps() <= 8000 && s.Sweeps() == f.sweeps, "fair share: counted, within budget");
    Check(Valid(f, r), "fair share: whoever was placed is valid");
}

void SmallBudget() {
    FakeLand f;
    f.Cells(20);
    AirWorms(&f, 16);
    Params p;
    p.budget = 60;
    p.minShare = 5;
    Solver s(&f, p, 51);
    s.Pass1(1);
    s.Pass1b();
    Check(s.Sweeps() <= 60 && s.Sweeps() == f.sweeps, "small budget: never spends more than the budget");
    Check(s.Result().moved + s.Result().unsolved + s.Result().kept == 16, "small budget: every worm accounted for");
}

// ------------------------------------------------------------------------------------------------ determinism, budget
void DeterminismFull() {
    std::string a, b, c;
    uint64_t da = 0, dc = 0;
    for (int k = 0; k < 3; ++k) {
        FakeLand f;
        f.Cells(30);
        f.hazardReader = true;
        f.hazards.push_back({100, 100, 100});
        f.knots.push_back({"WORM1", {-150, 130, -150}});
        Spread(&f, 8);
        for (int i = 8; i < 16; ++i) f.Worm(i, 1, 0, 900, 0);
        f.Worm(7, 1, 100, 110, 100);     // on the mine
        Solver s(&f, Params{}, k == 2 ? 777u : 4321u);
        s.Pass1(1);
        s.Pass1b();
        f.worms[3].state = 8;
        f.worms[3].pos.y = 10;
        s.Watch(1, false);
        (k == 0 ? a : k == 1 ? b : c) = ReportJson(s.Result(), 0);
        if (k == 0) da = s.Result().digest;
        if (k == 2) dc = s.Result().digest;
        if (k == 2) Check(Valid(f, s.Result()), "determinism: another seed's placements are valid too");
    }
    Check(a == b, "determinism: passes 1, 1b and the watchdog are byte-identical for the same inputs");
    Check(a != c && da != dc, "determinism: another seed moves worms elsewhere (report and digest differ)");
}

void SlowBackend() {
    std::string j[2];
    double ms[2] = {};
    for (int k = 0; k < 2; ++k) {
        FakeLand f;
        f.spin = k ? 30000 : 0;   // a slow machine: each sweep costs far more wall time
        f.islandMin = -90;
        f.islandMax = 90;
        f.world = {{-120, -50, -120}, {120, 300, 120}, 20.f, 300.f};
        f.Cells(10);
        for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 0, 110, 0);
        const auto t0 = std::chrono::steady_clock::now();
        Solver s(&f, Params{}, 61);
        s.Pass1(1);
        s.Pass1b();
        ms[k] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        j[k] = ReportJson(s.Result(), 0);
        Check(s.Sweeps() <= 8000, "slow backend: within the sweep budget");
    }
    Check(ms[1] > ms[0], "slow backend: the injected slowness took effect");
    Check(j[0] == j[1], "slow backend: the result is identical however slow the sweeps are (no clock is read)");
}

void FallbackPath() {
    Report rep[2];
    for (int k = 0; k < 2; ++k) {
        FakeLand f;
        f.Cells(40);
        f.hazardReader = true;
        f.hazards.push_back({200, 100, 200});
        Spread(&f, 8);
        f.boxes.push_back({{-20, 100, -20}, {20, 200, 20}});
        f.Worm(8, 1, 0, 150, 0);
        f.Worm(9, 1, 450, 110, 0);
        f.Worm(10, 0, 200, 110, 210);
        Solver s(&f, Params{}, 71);
        s.Pass1(k ? 2 : 1);   // 1: inside the mines wrap (the normal path); 2: after Initialise (OnBeforeMines never fired)
        s.Pass1b();
        rep[k] = s.Result();
    }
    bool same = rep[0].digest == rep[1].digest && rep[0].moves.size() == rep[1].moves.size() && rep[0].moved == rep[1].moved;
    for (int i = 0; i < kMaxWorms; ++i)
        same = same && rep[0].worms[i].after.x == rep[1].worms[i].after.x && rep[0].worms[i].after.y == rep[1].worms[i].after.y &&
               rep[0].worms[i].after.z == rep[1].worms[i].after.z && rep[0].worms[i].level == rep[1].worms[i].level;
    Check(same && rep[0].moved >= 3, "fallback: Pass1(2) places every worm exactly as Pass1(1) does, with the same digest");
    Check(rep[0].pass1At == 1 && rep[1].pass1At == 2, "fallback: only pass1At tells the paths apart");
    Check(NoAt(ReportJson(rep[0], 0)) == NoAt(ReportJson(rep[1], 0)), "fallback: the reports are byte-identical apart from pass1At");
}

// ------------------------------------------------------------------------------------------------ passes
void Hazards() {
    // Pass 1 with a reader.
    FakeLand f;
    f.Cells(40);
    f.hazardReader = true;
    f.hazards.push_back({-100, 100, -100});
    f.Worm(0, 0, -100, 110, -110);
    f.Worm(1, 0, 200, 110, 200);
    Solver s(&f, Params{}, 81);
    s.Pass1(1);
    Check(s.Result().worms[0].moved && (s.Result().worms[0].codes & kG6) && s.Result().worms[1].level == Level::Kept, "hazard: a worm 10 from a mine is moved (G6), the other kept");
    Check(D(Landing(s.Result().worms[0]), {-100, 100, -100}) >= 40.f, "hazard: the final place is 40+ from the mine");
    // Pass 1b: the reader appears after pass 1 (mines are placed by Initialise).
    FakeLand g;
    g.Cells(40);
    g.Worm(0, 0, 100, 110, 100);
    g.Worm(1, 1, -200, 110, 100);
    Solver t(&g, Params{}, 82);
    t.Pass1(1);
    Check(t.Result().moved == 0 && t.Result().digest == 0, "hazard 1b: nothing moves while there is no reader");
    g.hazardReader = true;
    g.hazards.push_back({100, 100, 100});
    t.Pass1b();
    const Report& r = t.Result();
    Check(r.worms[0].moved && r.worms[0].level != Level::Kept && r.moves.size() == 1 && r.moves[0].pass == 2 && r.moves[0].why == kG6, "hazard 1b: the worm on a mine is moved (G6, pass 1b)");
    Check(!r.worms[1].moved && r.moved == 1 && r.kept == 1, "hazard 1b: the other worm stays; counters follow");
    Check(r.digest != 0 && D(Landing(r.worms[0]), {100, 100, 100}) >= 40.f, "hazard 1b: digest set, the new place is clear of the mine");
    // A reader with nothing in it: no change.
    FakeLand h;
    h.Cells(40);
    h.Worm(0, 0, 100, 110, 100);
    Solver u(&h, Params{}, 83);
    u.Pass1(1);
    h.hazardReader = true;
    u.Pass1b();
    Check(u.Result().moved == 0 && u.Result().digest == 0 && h.places == 0, "hazard 1b: an empty reader moves nothing");
}

void SkipMask() {
    FakeLand f;
    f.Cells(40);
    f.boxes.push_back({{-20, 100, -20}, {20, 200, 20}});
    f.Worm(0, 0, 0, 150, 0);      // inside solid
    f.Worm(1, 0, 450, 110, 0);    // over the sea
    Solver s(&f, Params{}, 91);
    s.Pass1(1, 1u << 0);
    const Report& r = s.Result();
    Check(r.worms[0].level == Level::Skipped && !r.worms[0].moved && (r.worms[0].codes & kG2), "skip: a skipped slot is judged but left alone");
    Check(r.worms[1].moved, "skip: the other slot is solved");
    Check(f.worms[0].pos.y == 150.f, "skip: the skipped worm was never written");
}

void BackendFailures() {
    FakeLand f;
    f.worldFails = true;
    f.Cells(40);
    Spread(&f, 4);
    Solver s(&f, Params{}, 5);
    s.Pass1(1);
    s.Pass1b();
    Check(s.Result().unsolved == 4 && f.places == 0 && s.Sweeps() == 0, "no world: nothing judged, nothing written, no sweep");
    Check(!s.Watch(1, false), "no world: the watchdog stays off");
    // Place refused: the worm is reported unsolved, not crashed over.
    FakeLand g;
    g.Cells(40);
    g.placeFails = [](int slot) { return slot == 1; };
    g.Worm(0, 0, 0, 900, 0);
    g.Worm(1, 0, 10, 900, 10);
    Solver t(&g, Params{}, 6);
    t.Pass1(1);
    Check(t.Result().worms[0].moved && !t.Result().worms[1].moved && t.Result().worms[1].level == Level::L6 && t.Result().unsolved == 1, "place refused: that worm is L6, the rest go on");
    // No active worm at all.
    FakeLand h;
    Solver u(&h, Params{}, 7);
    u.Pass1(1);
    u.Pass1b();
    Check(u.Result().active == 0 && h.places == 0 && u.Result().digest == 0, "no worms: nothing to do");
    // One worm in a high slot: the other slots stay absent.
    FakeLand k;
    k.Cells(40);
    k.Worm(5, 2, 0, 110, 0);
    Solver v(&k, Params{}, 8);
    v.Pass1(1);
    Check(v.Result().active == 1 && v.Result().worms[5].level == Level::Kept && v.Result().worms[4].level == Level::Absent, "one worm: kept; the empty slots are absent");
}

// ------------------------------------------------------------------------------------------------ the watchdog
// A worm that stays exactly where pass 1 wrote it, over its landing, hangs (its sphere caught on a prop the land sweep
// cannot see: a bollard on Multi.Saboteurs in gt-lw-local-test). The fake land never moves a worm by itself.
void WatchdogHung() {
    FakeLand f;
    f.Cells(40);
    Spread(&f, 4);
    f.Worm(4, 1, 0, 900, 0);       // invalid: pass 1 writes it at g + 10, and it stays there
    f.Worm(5, 1, 200, 900, 0);     // invalid: written at g + 10, then comes down onto a prop at g + 7
    Solver s(&f, Params{}, 61);
    s.Pass1(1);
    s.Pass1b();
    Check(s.Result().worms[4].moved && s.Result().worms[5].moved, "hung: both moved by pass 1");
    const float g5 = s.Result().worms[5].g;
    const uint32_t p0 = f.places;
    for (uint32_t t = 1; t < 25; ++t) s.Watch(t, false);
    Check(f.places == p0, "hung: nothing moves before the spawn drop is over (24 ticks)");
    f.worms[5].pos.y = g5 + 7.f;
    for (int i = 0; i < 4; ++i) f.worms[i].pos.y = 100.f;   // the kept worms came down from their spawn drop
    s.Watch(26, false);
    Check(f.places == p0 + 1 && s.Result().moves.back().slot == 4 && s.Result().moves.back().why == 8, "hung: the worm still at its write is moved (why = hung)");
    Check(std::fabs(f.worms[4].pos.y - (s.Result().worms[4].g + 1.f)) < 0.01f, "hung: placed at g + 1");
    for (uint32_t t = 27; t < 60; ++t) s.Watch(t, false);
    Check(f.places == p0 + 1, "hung: the worm that came down onto a prop, and the moved one at g + 1, stay");
    Check(ReportJson(s.Result(), 0).find("\"why\":\"hung\"") != std::string::npos, "hung: the report says why");
}

void WatchdogFall() {
    FakeLand f;
    f.Cells(40);
    Spread(&f, 4);
    f.Worm(4, 1, 200, 250, 200);   // a kept knot: 150 above the ground
    Params p;
    p.fall = 200.f;
    Solver s(&f, p, 101);
    s.Pass1(1);
    s.Pass1b();
    Check(s.Result().worms[4].level == Level::Kept && s.Result().moved == 0, "watchdog fall: the knot worm is kept in pass 1");
    Check(s.Watch(1, false) && f.places == 0, "watchdog fall: a worm still in the air at its knot does not trip it");
    f.worms[4].pos.y = 100.4f;
    Check(s.Watch(2, false) && f.places == 0, "watchdog fall: a worm that has landed from the knot (a 150 drop) does not trip it");
    f.worms[4].pos.y = 30.f;       // fell through to 70 under the predicted landing (and above the water + 7)
    Check(s.Watch(3, false) && f.places == 1 && f.worms[4].pos.y > 90.f, "watchdog fall: 70 under the predicted landing trips it and the worm is moved to ground");
    Check(std::fabs(f.worms[4].pos.y - (s.Result().worms[4].g + 1.f)) < 0.01f, "watchdog fall: placed at g + 1");
    Check(s.Result().moves.back().pass == 3 && s.Result().moves.back().why == 4 && s.Result().moves.back().tick == 3, "watchdog fall: the move is recorded (why = fell, tick 3)");
}

void WatchdogLimits() {
    FakeLand f;
    f.Cells(40);
    Spread(&f, 4);
    Solver s(&f, Params{}, 111);
    s.Pass1(1);
    for (uint32_t t = 1; t <= 4; ++t) {
        f.worms[2].state = 8;       // drowning again every tick
        f.worms[2].pos.y = 10;
        s.Watch(t, false);
    }
    int watch = 0;
    for (const Move& m : s.Result().moves) watch += m.pass == 3 && m.slot == 2;
    Check(watch == 2 && f.places == 2, "watchdog: at most 2 moves per worm");
    FakeLand g;
    g.Cells(40);
    Spread(&g, 2);
    Solver u(&g, Params{}, 112);
    u.Pass1(1);
    Check(u.Watch(10, false) && u.Watch(309, false), "watchdog: runs inside its tick cap");
    Check(!u.Watch(310, false) && u.Result().watchOver && u.Result().watchEnd == "ticks", "watchdog: ends at 300 ticks");
    Check(!u.Watch(311, false), "watchdog: stays over");
    FakeLand h;
    h.Cells(40);
    Spread(&h, 2);
    Solver w(&h, Params{}, 113);
    w.Pass1(1);
    Check(w.Watch(1, false) && !w.Watch(2, true) && w.Result().watchEnd == "play", "watchdog: ends when the play phase starts");
}

void WatchdogWater() {
    FakeLand f;
    f.Cells(40);
    Spread(&f, 4);
    Solver s(&f, Params{}, 121);
    s.Pass1(1);
    f.world.water = 105.f;             // the sea rose over everything: no dry place exists
    s.Watch(1, false);
    Check(f.places == 0 && s.Result().watchDigest != 0, "watchdog water: worms under the risen water and nowhere dry: recorded as unsolved, nothing written");
    Check(s.Result().moves.back().level == Level::L6 && s.Result().moves.back().pass == 3, "watchdog water: the record is an L6 pass-3 move");
}

void Helpers() {
    Check(Seed(0, "") != 0 && Seed(5, "abc") == (5u ^ Fnv32("abc")), "seed: logic seed xor the rules hash, never 0");
    Check(Fnv32("") == 0x811c9dc5u && Fnv32("a") == 0xe40c292cu, "fnv32: the standard values");
    Check(Fnv64("a", 1, kFnvBasis) == 0xaf63dc4c8601ec8cull, "fnv64: the standard value of 'a'");
    FakeLand f;
    f.Cells(40);
    Spread(&f, 4);
    Solver s(&f, Params{}, 2);
    s.Pass1(1);
    const std::string j = ReportJson(s.Result(), 1.5);
    Check(j.size() > 100 && j.front() == '{' && j.back() == '}' && j.find("\"worms\":[") != std::string::npos && j.find("\"digest\"") != std::string::npos, "report json: one object with worms and digest");
}

// ------------------------------------------------------------------------------------------------ 16-slot goldens (w32)
// Melange 0.20 grows the solver to 32 slots. A match with 16 slots must give the same report, digest, watchdog digest,
// sweep count and PRNG draws as 0.19 for the same inputs. These values were captured from the 0.19 solver
// (release-0.19.0 70e00f4, tests/spawns_selftest.cpp with this block only, x86 RelWithDebInfo flags) before any w32
// change. Params{} and ParamsFor(16) must both give them.
struct GoldenOut {
    uint64_t json = 0, digest = 0, watch = 0;
    uint32_t sweeps = 0, draws = 0;
};
GoldenOut GoldenRun(int which, const Params& params = Params{}) {
    FakeLand f;
    uint32_t seed = 1;
    bool watch = false;
    switch (which) {
        case 0:   // mixed: valid, inside solid, over the sea, stacked, a mine, a knot, air worms; passes 1, 1b, watchdog
            f.Cells(30);
            f.hazardReader = true;
            f.hazards.push_back({100, 100, 100});
            f.knots.push_back({"WORM1", {-150, 130, -150}});
            Spread(&f, 8);
            for (int i = 8; i < 16; ++i) f.Worm(i, 1, 0, 900, 0);
            f.Worm(7, 1, 100, 110, 100);
            seed = 4321;
            watch = true;
            break;
        case 1:   // 4 teams x 4 in boxes, every worm in the air
            f.Cells(40);
            for (int t = 0; t < 4; ++t) {
                f.haveBox[t] = true;
                f.box[t] = {{t % 2 ? 200.f : -200.f, 100, t / 2 ? 200.f : -200.f}, {120, 0, 120}};
            }
            for (int i = 0; i < 16; ++i) f.Worm(i, i / 4, 0, 900, 0);
            seed = 0x5eed;
            break;
        case 2:   // cramped: the ladder reaches L5
            f.islandMin = -90;
            f.islandMax = 90;
            f.world = {{-120, -50, -120}, {120, 300, 120}, 20.f, 300.f};
            f.Cells(10);
            for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 0, 110, 0);
            seed = 11;
            break;
        case 3:   // hopeless island: L6
            f.islandMin = -30;
            f.islandMax = 30;
            f.world = {{-60, -50, -60}, {60, 300, 60}, 20.f, 300.f};
            f.Cells(5);
            for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 0, 110, 0);
            seed = 13;
            break;
        case 4:   // L4 on a big land with no cells or knots
            f.islandMin = -2000;
            f.islandMax = 2000;
            f.world = {{-2000, -50, -2000}, {2000, 300, 2000}, 20.f, 300.f};
            AirWorms(&f, 16);
            seed = 17;
            break;
        default:  // fair share against phantom cells
            f.hole = [](float x, float z) { return x > 0.f && z > 0.f; };
            for (float z = -380; z <= 380; z += 40)
                for (float x = -380; x <= -20; x += 40) f.cells.push_back({x, 100, z});
            {
                int phantoms = 0;
                for (float z = 2; z < 400 && phantoms < 4000; z += 6)
                    for (float x = 2; x < 400 && phantoms < 4000; x += 6, ++phantoms) f.cells.push_back({x, 100, z});
            }
            for (int t = 0; t < 2; ++t) {
                f.haveBox[t] = true;
                f.box[t] = {{200, 100, 200}, {200, 0, 200}};
            }
            for (int i = 0; i < 16; ++i) f.Worm(i, i / 8, 200, 110, 200);
            seed = 41;
            break;
    }
    Solver s(&f, params, seed);
    s.Pass1(1);
    s.Pass1b();
    if (watch) {
        f.worms[3].state = 8;
        f.worms[3].pos.y = 10;
        for (uint32_t t = 1; t <= 4; ++t) s.Watch(t, false);
    }
    const std::string j = ReportJson(s.Result(), 0);
    GoldenOut o;
    o.json = Fnv64(j.data(), j.size(), kFnvBasis);
    o.digest = s.Result().digest;
    o.watch = s.Result().watchDigest;
    o.sweeps = s.Sweeps();
    o.draws = s.RandomDraws();
    return o;
}
void Goldens16() {
    static const GoldenOut kWant[6] = {
        {0x63c51d298ea5807eull, 0x45d4f68283658feaull, 0x17f5b16dc46a8749ull, 369, 7176},   // 0
        {0x04e12c76b88dfc47ull, 0x252c253150860d71ull, 0x0000000000000000ull, 464, 552},   // 1
        {0xf86fee405da3a2f9ull, 0x5ccd4608591edf24ull, 0x0000000000000000ull, 1502, 2420},   // 2
        {0x2e3994cd598a4668ull, 0x4117e16f9a88ca43ull, 0x0000000000000000ull, 597, 688},   // 3
        {0x7e145f141ce9843bull, 0x77be5f4ea4ffd77aull, 0x0000000000000000ull, 1892, 5656},   // 4
        {0xdd55cc9c737cf7fdull, 0xb706a651f927fdc7ull, 0x0000000000000000ull, 4143, 19484},   // 5
    };
    for (int i = 0; i < 6; ++i) {
        const GoldenOut g = GoldenRun(i);
        std::printf("golden16 %d: json %016llx digest %016llx watch %016llx sweeps %u draws %u\n", i, static_cast<unsigned long long>(g.json),
                    static_cast<unsigned long long>(g.digest), static_cast<unsigned long long>(g.watch), g.sweeps, g.draws);
        const GoldenOut& w = kWant[i];
        Check(g.json == w.json && g.digest == w.digest && g.watch == w.watch && g.sweeps == w.sweeps && g.draws == w.draws,
              "16-slot golden: the report, digests, sweeps and draws equal 0.19's");
        const GoldenOut p = GoldenRun(i, ParamsFor(16));
        Check(p.json == w.json && p.digest == w.digest && p.sweeps == w.sweeps && p.draws == w.draws, "16-slot golden: ParamsFor(16) is Params{}");
    }
}

// ------------------------------------------------------------------------------------------------ 32 slots (w32)
void Budget32() {
    Check(kMaxWorms == 32 && BudgetFor(16) == 8000 && BudgetFor(32) == 16000, "w32: the budget is 8000 per 16 slots (exactly 8000 at 16)");
    const Params p16 = ParamsFor(16), p32 = ParamsFor(32), d{};
    Check(p16.slots == 16 && p16.budget == d.budget && d.slots == 16 && d.budget == 8000, "w32: ParamsFor(16) is the 0.19 default");
    Check(p32.slots == 32 && p32.budget == 16000 && p32.minShare == 200 && p32.l4Max == 1500, "w32: 32 slots: 16000, fair share 200 and l4Max 1500 unchanged");
    Check(ParamsFor(40).slots == 32 && ParamsFor(0).slots == 1, "w32: ParamsFor clamps to 1..32");
}

// 32 worms, 4 teams x 8, valid and 80 apart on the open island.
void Spread32(FakeLand* f) {
    for (int i = 0; i < 32; ++i) f->Worm(i, i / 8, -340.f + 80.f * static_cast<float>(i % 8), 110.f, -300.f + 200.f * static_cast<float>(i / 8));
}

void Slots16Ignores16Plus() {
    // A 16-slot match never looks at slots 16..31, even when the backend says they are active: the report, digest and
    // sweeps are those of the same world without them.
    std::string j[2];
    uint32_t sw[2] = {};
    for (int k = 0; k < 2; ++k) {
        FakeLand f;
        f.Cells(40);
        AirWorms(&f, 16);
        if (k)
            for (int i = 16; i < 32; ++i) f.Worm(i, i / 8, 0, 900, 0);
        Solver s(&f, Params{}, 202);
        s.Pass1(1);
        s.Pass1b();
        j[k] = ReportJson(s.Result(), 0);
        sw[k] = s.Sweeps();
        if (k) Check(f.worms[20].pos.y == 900.f && s.Result().worms[20].level == Level::Absent, "w32 16-mode: slot 20 is never written or reported");
    }
    Check(j[0] == j[1] && sw[0] == sw[1], "w32 16-mode: active slots past 15 change nothing");
}

void AllValid32() {
    FakeLand f;
    f.Cells(40);
    Spread32(&f);
    Solver s(&f, ParamsFor(32), 1234);
    s.Pass1(1);
    s.Pass1b();
    const Report& r = s.Result();
    Check(r.active == 32 && r.kept == 32 && r.moved == 0 && r.unsolved == 0 && f.places == 0 && r.digest == 0, "w32 all valid: 32 kept, nothing written, digest 0");
}

void Open32() {
    // Open map: 32 worms (4 x 8) all in the air over one spot, every one invalid (G1): all placed, 0 unsolved.
    for (uint32_t seed : {7u, 70001u}) {
        FakeLand f;
        f.Cells(40);
        f.knots.clear();
        for (int i = 0; i < 32; ++i) f.knots.push_back({"WORM" + std::to_string(i), {-300.f + 20.f * static_cast<float>(i), 130, 0}});
        AirWorms(&f, 32, 4);
        Solver s(&f, ParamsFor(32), seed);
        s.Pass1(1);
        s.Pass1b();
        const Report& r = s.Result();
        int teamOk = 0;
        for (int i = 0; i < 32; ++i) teamOk += r.worms[i].team == i / 8 && r.worms[i].slot == i;
        std::printf("w32 open (seed %u): %d moved, %d unsolved, %u sweeps\n", seed, r.moved, r.unsolved, s.Sweeps());
        Check(r.active == 32 && r.moved == 32 && r.unsolved == 0, "w32 open: all 32 placed, 0 unsolved");
        Check(teamOk == 32, "w32 open: slots 0..31 reported with their teams");
        Check(Valid(f, r, 40.f), "w32 open: every final place is valid and 40 apart");
        Check(s.Sweeps() <= 16000 && s.Sweeps() == f.sweeps, "w32 open: counted, within 16000");
        const std::string j = ReportJson(r, 0);
        Check(j.find("\"slot\":31,") != std::string::npos && j.find("\"slot\":32,") == std::string::npos, "w32 open: the report lists slot 31 (same format)");
    }
}

void Skip32() {
    FakeLand f;
    f.Cells(40);
    Spread32(&f);
    f.boxes.push_back({{-20, 100, -20}, {20, 200, 20}});
    f.Worm(31, 3, 0, 150, 0);      // inside solid
    f.Worm(30, 3, 0, 150, 0);
    Solver s(&f, ParamsFor(32), 91);
    s.Pass1(1, 1u << 31);
    const Report& r = s.Result();
    Check(r.worms[31].level == Level::Skipped && f.worms[31].pos.y == 150.f, "w32 skip: slot 31 (bit 31) is left alone");
    Check(r.worms[30].moved, "w32 skip: slot 30 is solved");
}

void Determinism32() {
    std::string a, b;
    for (int k = 0; k < 2; ++k) {
        FakeLand f;
        f.Cells(30);
        f.hazardReader = true;
        f.hazards.push_back({100, 100, 100});
        AirWorms(&f, 32, 4);
        Solver s(&f, ParamsFor(32), 4321);
        s.Pass1(1);
        s.Pass1b();
        f.worms[27].state = 8;
        f.worms[27].pos.y = 10;
        s.Watch(1, false);
        (k ? b : a) = ReportJson(s.Result(), 0);
        if (!k) Check(s.Result().watchDigest != 0 && f.worms[27].pos.y > 90.f, "w32 watchdog: slot 27 drowning is moved");
    }
    Check(a == b, "w32 determinism: 32 slots, passes 1, 1b and the watchdog are byte-identical for the same inputs");
}

// Cramped and starving: 32 worms in a hole, phantom cells in the team boxes (1 sweep each to refute), the real cells
// outside the boxes. The first workers burn their share on phantoms; the fair share keeps budget for the later ones.
void FairShare32(double* ms) {
    FakeLand f;
    f.hole = [](float x, float z) { return x > 0.f && z > 0.f; };
    for (float z = -380; z <= 380; z += 40)
        for (float x = -380; x <= -20; x += 40) f.cells.push_back({x, 100, z});   // real
    int phantoms = 0;
    for (float z = 2; z < 400 && phantoms < 8000; z += 4)
        for (float x = 2; x < 400 && phantoms < 8000; x += 4, ++phantoms) f.cells.push_back({x, 100, z});
    for (int t = 0; t < 4; ++t) {
        f.haveBox[t] = true;
        f.box[t] = {{200, 100, 200}, {200, 0, 200}};
    }
    for (int i = 0; i < 32; ++i) f.Worm(i, i / 8, 200, 110, 200);
    const auto t0 = std::chrono::steady_clock::now();
    Solver s(&f, ParamsFor(32), 41);
    s.Pass1(1);
    s.Pass1b();
    *ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const Report& r = s.Result();
    int firstUnsolved = 0, lastPlaced = 0, placed = 0;
    for (int i = 0; i < 8; ++i) firstUnsolved += r.worms[i].level == Level::L6;
    for (int i = 24; i < 32; ++i) lastPlaced += Placed(r.worms[i]);
    for (int i = 0; i < 32; ++i) placed += Placed(r.worms[i]);
    std::printf("w32 fair share: %d of the first 8 unsolved, %d of the last 8 placed, %d of 32 placed, %d unsolved, %u sweeps, %.1f ms\n",
                firstUnsolved, lastPlaced, placed, r.unsolved, s.Sweeps(), *ms);
    Check(firstUnsolved >= 6, "w32 fair share: the first workers could not finish inside their share");
    Check(lastPlaced == 8, "w32 fair share: the last 8 (slots 24-31) are placed: no starvation");
    Check(placed + r.unsolved == 32, "w32 fair share: every worm placed or reported unsolved");
    Check(s.Sweeps() <= 16000 && s.Sweeps() == f.sweeps, "w32 fair share: counted, within 16000");
    Check(Valid(f, r), "w32 fair share: whoever was placed is valid");
}

void Cramped32() {
    // 32 worms on one spot of a 180 x 180 island: the ladder relaxes to L5, and what cannot fit is L6, reported.
    FakeLand f;
    f.islandMin = -90;
    f.islandMax = 90;
    f.world = {{-120, -50, -120}, {120, 300, 120}, 20.f, 300.f};
    f.Cells(10);
    for (int i = 0; i < 32; ++i) f.Worm(i, i / 8, 0, 110, 0);
    Solver s(&f, ParamsFor(32), 11);
    s.Pass1(1);
    s.Pass1b();
    const Report& r = s.Result();
    int l5 = 0, placed = 0, l6 = 0;
    for (const WormOut& w : r.worms) {
        l5 += w.level == Level::L5;
        l6 += w.level == Level::L6;
        placed += Placed(w);
    }
    std::printf("w32 cramped: %d placed, %d at L5, %d L6, %u sweeps\n", placed, l5, l6, s.Sweeps());
    Check(r.active == 32 && placed + r.unsolved == 32 && l6 == r.unsolved, "w32 cramped: every worm placed or L6");
    Check(l5 > 0, "w32 cramped: the ladder reached L5");
    Check(Valid(f, r, 20.f), "w32 cramped: every placed pair at least 20 apart");
    Check(s.Sweeps() <= 16000 && s.Sweeps() == f.sweeps, "w32 cramped: counted, within 16000");
}

void Hopeless32() {
    // A map that cannot hold 32 worms at spacing 20: the rest end in L6 "unsolved", reported (a map limit, as in 0.19).
    FakeLand f;
    f.islandMin = -40;
    f.islandMax = 40;
    f.world = {{-70, -50, -70}, {70, 300, 70}, 20.f, 300.f};
    f.Cells(5);
    for (int i = 0; i < 32; ++i) f.Worm(i, i / 8, 0, 110, 0);
    Solver s(&f, ParamsFor(32), 13);
    s.Pass1(1);
    s.Pass1b();
    const Report& r = s.Result();
    int placed = 0;
    for (const WormOut& w : r.worms) placed += Placed(w);
    const std::string j = ReportJson(r, 0);
    std::printf("w32 hopeless: %d placed, %d unsolved, %u sweeps\n", placed, r.unsolved, s.Sweeps());
    Check(placed + r.unsolved == 32 && r.unsolved > 0, "w32 hopeless: L6 unsolved is reported, every worm accounted for");
    Check(j.find("\"level\":\"L6\"") != std::string::npos && j.find("\"unsolved\":" + std::to_string(r.unsolved)) != std::string::npos,
          "w32 hopeless: the report carries the L6 worms");
    Check(Valid(f, r), "w32 hopeless: whoever was placed is valid");
    Check(s.Sweeps() <= 16000 && s.Sweeps() == f.sweeps, "w32 hopeless: the budget holds");
}

void Timing32(double fairMs) {
    // The worst case: the whole 16000-sweep budget spent. 32 worms in a hole, 25600 phantom cells in the team boxes
    // (every worker burns its full share refuting them, and ranks all of them on every pick), the few real cells far
    // off. Wall time of passes 1 and 1b on the synthetic sweep backend (each sweep a 1001-step march).
    FakeLand f;
    f.hole = [](float x, float z) { return x > -360.f || z > -360.f; };   // ground only in the corner x, z < -360
    for (float z = -380; z <= -362; z += 9)
        for (float x = -380; x <= -362; x += 9) f.cells.push_back({x, 100, z});   // real, room for few
    for (float z = 0; z < 400; z += 2.5f)
        for (float x = 0; x < 400; x += 2.5f) f.cells.push_back({x, 100, z});      // phantoms
    for (int t = 0; t < 4; ++t) {
        f.haveBox[t] = true;
        f.box[t] = {{200, 100, 200}, {200, 0, 200}};
    }
    for (int i = 0; i < 32; ++i) f.Worm(i, i / 8, 200, 110, 200);
    const auto t0 = std::chrono::steady_clock::now();
    Solver s(&f, ParamsFor(32), 99);
    s.Pass1(1);
    s.Pass1b();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const Report& r = s.Result();
    int placed = 0;
    for (const WormOut& w : r.worms) placed += Placed(w);
    const double worst = std::max(ms, fairMs);
    std::printf("w32 timing: worst case %u of 16000 sweeps (%zu cells, %d placed, %d unsolved) in %.1f ms; fair share case %.1f ms; "
                "target < 300 ms: %s\n",
                s.Sweeps(), f.cells.size(), placed, r.unsolved, ms, fairMs, worst < 300.0 ? "met" : "MISSED");
    Check(placed + r.unsolved == 32 && s.Sweeps() <= 16000 && s.Sweeps() == f.sweeps, "w32 timing: every worm accounted for within 16000 sweeps");
    Check(s.Sweeps() > 15000, "w32 timing: the worst case spends (nearly) the whole budget");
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
    AllCodes();
    WaterMargin();
    LedgeFive();
    DropRule();
    SunkFeet();
    RestingLift();
    PropCells();
    Knots();
    FakeSlope();
    BoxClip();
    BoxMiss();
    TeamSpread();
    CrampedL5();
    CrampedHopeless();
    NoCandidatesL6();
    L4Big();
    FairShare();
    SmallBudget();
    DeterminismFull();
    SlowBackend();
    FallbackPath();
    Hazards();
    SkipMask();
    BackendFailures();
    WatchdogFall();
    WatchdogHung();
    WatchdogLimits();
    WatchdogWater();
    Helpers();
    Goldens16();
    Budget32();
    Slots16Ignores16Plus();
    AllValid32();
    Open32();
    Skip32();
    Determinism32();
    double fairMs = 0;
    FairShare32(&fairMs);
    Cramped32();
    Hopeless32();
    Timing32(fairMs);
    std::printf("spawns_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
