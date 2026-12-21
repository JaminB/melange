// The spawn solver (Melange 0.19; MASTER 2.5, docs/rules.md "Safe spawns", docs/teams-re.md Q4-Q7, Q10, Q11): checks
// where the engine put every worm at the match start and moves the invalid ones to a valid place, the same way on
// every machine and in replays. Pure logic: everything that touches the game comes in through Backend, so the offline
// self-test (tests/spawns_selftest.cpp) drives it against a fake land; spawns/engine.cpp supplies the game one.
//
// Determinism. Every input is simulation state (worm containers, the land's own sweep, the AI grid, the knot list,
// the logic entities, GM data). Ties break with the solver's own xorshift32 seeded from the logic seed and the rules
// hash; the engine RNG is never touched. The work is bounded by a COUNTED sweep budget, never by a clock, so a slow
// machine makes exactly the same choices as a fast one.
//
// Validity of a worm position P (world units, +Y up), each a reason code bit:
//   G1 ground   a down sweep of the whole column from P.y + 20 finds ground g, and the drop P.y - g is at most
//               Params::fall. G2..G7 are judged at the landing point (x, g, z), so a knot in the air over ground
//               stays valid designer intent.
//   G2 room     an up sweep from g + 2 to g + 2 + headroom misses (a hit at t 0 means inside solid), and the feet
//               are not inside solid (ground over the feet whose sweep from P.y + 2 starts in land: sunk in a floor).
//   G3 dry      g - Water.Level >= dry (a worm drowns once the water is 7 above its feet).
//   G4 ledge    at least ledgeNeed of 8 bearings at radius ledgeR have ground within 20 below g + 10, and no two
//               opposite bearings both miss.
//   G5 spacing  at least D from every worm accepted before it (D: 40, then 30, then 20).
//   G6 hazard   at least `hazard` from every mine, oil drum and sentry (when the backend has a reader).
//   G7 bounds   inside Land.MinBounds..MaxBounds (x, z) by `margin`, finite.
//   (soft)      camera: solid between 32 and 120 above the ground, or room: ground under fewer than 5 of 8 bearings
//               at radius 24 (a post top), costs `softPenalty` in the ranking.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace melange::spawns {
// Melange 0.20 (w32): the solver holds 32 worm slots and walks Params::slots of them (16, or 32 in a 32-worm match).
// A 16-slot match is judged exactly as in 0.19 (tests/spawns_selftest.cpp Goldens16).
constexpr int kMaxWorms = 32;
constexpr int kSlots16 = 16;

struct V3 {
    float x = 0, y = 0, z = 0;
};

enum class Ray : uint8_t { Hit, Miss, Fail };

struct World {
    V3 min, max;           // Land.MinBounds, Land.MaxBounds
    float water = 0;       // Water.Level (absolute)
    float top = 0;         // Land.MaxHeight (the column scan starts 50 above it); max.y when unreadable
};

struct WormIn {
    bool active = false;
    int team = 0, posInTeam = 0;
    uint32_t state = 0;    // physics state (8 = drowning)
    V3 pos;                // feet
};

struct Knot {
    std::string name;      // "WORM<n>"
    V3 pos;
};

struct Box {
    V3 c, h;               // centre and half-extents (x, z used)
};

class Backend {
public:
    virtual ~Backend() = default;
    // The land's own sweep a -> b (landscape and heightmap; not water, worms or objects). t: 0..1 along a -> b; a
    // sweep that starts inside solid hits at t 0. Fail: the sweep could not run.
    virtual Ray Sweep(const V3& a, const V3& b, float* t) = 0;
    virtual bool GetWorld(World* out) = 0;
    virtual void Worms(WormIn out[kMaxWorms]) = 0;        // every slot the match walks; the others (and inactive ones) active false
    virtual void GridCells(std::vector<V3>* out) = 0;      // the AI's standable cells (height = the cell's), fixed order
    virtual void Knots(std::vector<Knot>* out) = 0;        // the level's WORM<n> knots, fixed order
    virtual bool SpawnBox(int team, Box* out) = 0;         // the team's RAND SPAWN VOLUME; false: none (the whole land)
    virtual bool Hazards(std::vector<V3>* out) = 0;        // mines, drums, sentries; false: no reader
    virtual bool Place(int slot, const V3& feet) = 0;      // container position, zero velocity
};

struct Params {
    float fall = 600.f;        // G1: the largest drop kept. The engine deals no fall damage to a drop at the match start:
                               // knots 0..600 over Multi.DinerMight's floor all landed at 100 HP (gt-lw-local-test)
    float probeUp = 20.f;      // G1: the column sweep starts this far above P
    float headroom = 30.f;     // G2
    float dry = 40.f;          // G3
    float ledgeR = 8.f;        // G4
    int ledgeNeed = 6, ledgeRelaxed = 5;
    float spacing[3] = {40.f, 30.f, 20.f};  // G5 ladder
    float hazard = 40.f;       // G6
    float margin = 10.f;       // G7
    float lift = 10.f;         // passes 1 and 1b place a falling worm at g + lift (the engine's own random-spawn lift)
    float watchLift = 1.f;     // the watchdog, and passes 1 and 1b for a worm not in fallState, place at g + watchLift
                               // (a worm written at rest does not fall: it would hang at g + lift)
    float cellAbove = 8.f;     // an AI cell more than this over the land under it stands on a prop: not a candidate
    uint32_t fallState = 9;    // the physics state of the spawn drop (before turn 1); others are at rest
    float ringR[3] = {20.f, 40.f, 60.f};    // L3
    int slots = kSlots16;      // the worm slots this match walks: 16, or 32 in a 32-worm match (w32); see ParamsFor
    uint32_t budget = 8000;    // sweeps per match, counted (BudgetFor(slots): 8000 per 16 slots)
    uint32_t minShare = 200;   // fair share floor per invalid worm
    uint32_t l4Max = 1500;     // L4's own cap
    float l4MinStride = 20.f;
    float camLow = 32.f, camHigh = 120.f;   // soft: solid between these heights over g (the turn camera's place)
    float roomR = 24.f;        // soft: ground under 5 of 8 bearings at this radius (not a post top or a lone ledge)
    int roomNeed = 5;
    float softPenalty = 50.f;  // a place failing a soft check ranks this much lower
    float scoreCap = 250.f;    // ranking distances saturate here: past it, places tie and the solver's PRNG picks
    float allyWeight = 0.5f;   // ranking: an ally's distance counts as d / allyWeight
    float watchFell = 60.f;    // watchdog: resting this far under the predicted landing
    float drownFeet = 7.f;     // watchdog: feet under water + this
    int watchMoves = 2;        // watchdog moves per worm
    uint32_t watchTicks = 300; // watchdog length cap (sim ticks)
    uint32_t hangTicks = 25;   // watchdog: a worm still exactly where pass 1 left it this many ticks in, and
    float hangAbove = 5.f;     // more than this over its landing, hangs (it never fell)
};

// The sweep budget for a match of `slots` slots: 8000 x slots / 16 (exactly 8000 at 16, 16000 at 32). Counted, never
// timed. minShare and l4Max do not scale.
constexpr uint32_t kBudget16 = 8000;
constexpr uint32_t BudgetFor(int slots) {
    return kBudget16 * static_cast<uint32_t>(slots < 1 ? 1 : slots > kMaxWorms ? kMaxWorms : slots) / kSlots16;
}
// The defaults for a match of `slots` slots (16 or 32): slots and budget set, everything else as Params{}.
inline Params ParamsFor(int slots) {
    Params p;
    p.slots = slots < 1 ? 1 : slots > kMaxWorms ? kMaxWorms : slots;
    p.budget = BudgetFor(p.slots);
    return p;
}

// Reason codes.
enum : uint8_t { kG1 = 1, kG2 = 2, kG3 = 4, kG4 = 8, kG5 = 16, kG6 = 32, kG7 = 64, kBudget = 128 };
std::string CodesText(uint8_t codes);    // "G1,G4" or "-"

// The ladder level a worm's final place came from.
enum class Level : uint8_t { Kept = 0, L1, L2, L3, L1b, L4, L5, L6, Skipped, Absent };
const char* LevelName(Level l);           // "kept", "L1", "L2", "L3", "L1b", "L4", "L5", "L6", "skipped", "-"

struct WormOut {
    int slot = -1, team = 0, posInTeam = 0;
    V3 before, after;          // feet before and after (after = before when not moved)
    float g = 0;               // the predicted landing height
    uint8_t codes = 0;         // what the engine's place failed (0: valid)
    Level level = Level::Absent;
    bool moved = false;
    float spacing = 0;         // the D the final place passed (0: not checked)
    uint8_t ledge = 0;         // bearings with ground at the final place
    uint32_t sweeps = 0;       // sweeps spent on this worm
    uint32_t state = 0;        // its physics state when pass 1 read it (fallState: still in the spawn drop)
};

struct Move {                  // one placement write (pass 1, 1b or the watchdog)
    int pass = 1;              // 1, 2 (1b) or 3 (watchdog)
    int slot = -1;
    uint32_t tick = 0;         // watchdog: the sim tick
    V3 from, to;
    Level level = Level::Absent;
    uint8_t why = 0;           // codes (watchdog: 1 drowning, 2 under water, 4 fell)
};

constexpr int kBoxTeams = 4;   // a level has spawn boxes for teams 0..3; teams 4..7 (Melange 0.21) have the whole map
struct Report {
    bool ran = false;
    int pass1At = 0;           // 1: inside the mines wrap, 2: at HkInit's post-call (fallback)
    uint32_t seed = 0;
    World world;
    uint32_t gridCells = 0, knots = 0, l4Surfaces = 0;
    bool box = false, hazardReader = false;
    bool hasBox[kBoxTeams] = {};
    Box boxes[kBoxTeams];       // the teams' RAND SPAWN VOLUME (where hasBox)
    uint32_t hazards1b = 0;
    WormOut worms[kMaxWorms];
    int active = 0, kept = 0, moved = 0, unsolved = 0;
    std::vector<Move> moves;
    uint32_t sweeps = 0, sweepsPass1 = 0, l4Sweeps = 0;
    uint64_t digest = 0;       // passes 1 and 1b: what teams' applied fnv carries
    uint64_t watchDigest = 0;  // the watchdog's moves (Wormsign only)
    uint32_t watchTicks = 0;   // ticks the watchdog ran
    bool watchOver = false;
    std::string watchEnd;      // "play", "ticks", "vm"
};

class Solver {
public:
    Solver(Backend* b, const Params& p, uint32_t seed);
    // Pass 1: validate every active worm where it stands and re-place the invalid ones. Slots in skipMask are left
    // alone (Test-only spawnsDebug). at: 1 mines wrap, 2 post-Initialise fallback.
    void Pass1(int at, uint32_t skipMask = 0);
    // Pass 1b (after Initialise, mines and drums placed): re-checks G6 only and moves a worm that fails it.
    void Pass1b(uint32_t skipMask = 0);
    // Pass 2, once per sim tick until the first turn's play phase or Params::watchTicks: moves a worm that drowns,
    // stands in the water or fell far under its predicted landing to its next candidate, at most watchMoves times.
    // Returns false once the watchdog is over (playPhase, the tick cap).
    bool Watch(uint32_t tick, bool playPhase);
    const Report& Result() const { return rep_; }
    uint32_t Sweeps() const { return sweeps_; }
    uint32_t RandomDraws() const { return draws_; }

private:
    struct Eval {
        bool done = false, budgetOut = false, haveG = false;
        uint8_t codes = 0;     // G1/G2/G3/G4(at ledgeNeed)/G7
        float g = 0;
        uint8_t ledge = 0;
        bool opposite = false; // two opposite bearings both miss
        bool softBad = false, softDone = false;
    };
    struct Cand {
        V3 p;
        bool knownG = false;   // p.y is the ground (L4 surfaces)
        bool checkDrop = false;
        uint32_t key = 0;
    };
    struct Placed {
        V3 at;                 // landing point
        int team = 0;
        bool on = false;
    };
    struct Relax {
        float d;
        int ledge;
    };

    bool Take(uint32_t n = 1);
    Ray Sweep(const V3& a, const V3& b, float* t);
    uint32_t Next();
    Eval Terrain(const Cand& c);
    const Eval& Cached(const Cand& c);
    bool TerrainOk(const Eval& e, int ledgeNeed) const;
    void Soft(const V3& at, Eval* e);
    bool Spaced(const V3& at, float d, int self) const;
    bool HazardFree(const V3& at) const;
    float Score(const V3& p, int team, int self) const;
    // passes 1 and 1b: g + lift for a worm still in the spawn drop, g + watchLift for one at rest (it would hang)
    float LiftFor(const WormIn& w) const { return w.state == p_.fallState ? p_.lift : p_.watchLift; }
    void BuildStatic();
    void BuildL4();
    std::vector<Cand> LevelCands(Level l, int team);
    // Finds the best valid place for `self` (team) by the ladder; returns its level (L6: none) and the landing.
    Level Solve(int self, int team, const Cand* original, bool useHazards, V3* landing, Relax* used, uint8_t* ledge,
                const std::vector<V3>& avoid);
    bool Pick(int self, int team, Level l, const Relax& r, bool useHazards, const std::vector<V3>& avoid, V3* landing,
              uint8_t* ledge);
    void Fold(uint64_t* h, const Move& m) const;

    Backend* b_;
    Params p_;
    int n_ = kSlots16;         // the slots walked: Params::slots clamped to 1..kMaxWorms
    uint32_t rng_, draws_ = 0;
    uint32_t sweeps_ = 0, shareLeft_ = 0;
    bool shareOn_ = false;
    World w_{};
    bool haveWorld_ = false, built_ = false, builtL4_ = false;
    std::vector<V3> grid_;
    std::vector<Knot> knots_;
    std::vector<V3> l4_;
    std::vector<V3> hazards_;
    bool haveHazards_ = false;
    std::map<uint32_t, Eval> cache_;
    Placed placed_[kMaxWorms];
    Report rep_;
    // watchdog
    int trips_[kMaxWorms] = {};
    std::vector<V3> bad_[kMaxWorms];
    uint32_t watchStart_ = 0;
    bool watchStarted_ = false, watchOver_ = false;
};

// FNV-1a 64 helpers (the digest).
uint64_t Fnv64(const void* p, size_t n, uint64_t h);
constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ull;
uint32_t Fnv32(const char* s);
// The solver's seed: LogicSeed() ^ fnv32(rules hash16); never 0.
uint32_t Seed(uint32_t logicSeed, const std::string& hash16);
// The report as one JSON object (spawns.report, the jlog record).
std::string ReportJson(const Report& r, double ms);
}  // namespace melange::spawns
