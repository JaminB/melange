#pragma once
// wum.game.nav (Melange 0.21): the walking graph a client brain routes on, built from the engine's own AI path grids
// (AISceneGraphService, docs/re/hands-nav.md section 5) and checked against the land. This half needs no game: the land
// is a ray caster the caller passes in (tests/nav_selftest.cpp has a fake one).
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace melange::nav {
struct V3 {
    float x = 0, y = 0, z = 0;
};

// One clear cell of the engine's grids. Cells of every grid share one lattice: world x = x * cell + ox, z the same.
struct Cell {
    int x = 0, z = 0;
    float lo = 0, hi = 0;   // the cell's two heights (A and B), ordered
    uint8_t layer = 0;      // 0 ground, 1 the surface over it
};
struct Source {
    float cell = 0, ox = 0, oz = 0;
    std::vector<Cell> cells;
};

class Land {
public:
    virtual ~Land() = default;
    enum class Hit : uint8_t { Miss, Hit, Fail };
    // The first land on a -> b: t in [0, 1] along it (0: a is inside land) and the surface normal's y.
    virtual Hit Ray(const V3& a, const V3& b, float* t, float* ny) = 0;
};

enum NodeFlags : uint8_t { kUpper = 1, kSteep = 2 };   // the second layer; steeper than the 50 degrees measured as safe
struct Node {
    V3 p;                // a worm's feet, on the land
    uint8_t flags = 0;
};
enum class Kind : uint8_t { Walk, Drop, Jump, Backflip };
struct Link {
    uint32_t a = 0, b = 0;   // node indexes; Walk goes both ways, the others a -> b only
    Kind kind = Kind::Walk;
    float cost = 0;          // estimated ms
};
struct Graph {
    float cell = 0;
    std::vector<Node> nodes;
    std::vector<Link> links;
};

class Builder {
public:
    Builder(Source src, Land* land);
    // One small unit of work (a node's rays). False once done or failed.
    bool Step();
    bool Done() const { return phase_ == Phase::Done; }
    bool Failed() const { return phase_ == Phase::Failed; }   // a ray could not run
    float Progress() const;                                   // 0..1
    const Graph& Result() const { return g_; }
    uint32_t Rays() const { return rays_; }
    uint32_t Dropped() const { return dropped_; }             // cells that were not on standable land

private:
    enum class Phase : uint8_t { Nodes, Walk, Jump, Done, Failed };
    enum class March : uint8_t { Arrived, Ledge, Blocked };
    bool Cast(const V3& a, const V3& b, float* t, float* ny);
    void MakeNode(const Cell& c);
    void WalkFrom(uint32_t a);
    void JumpFrom(uint32_t a);
    March MarchTo(const V3& from, float tx, float tz, V3* end);
    bool Fly(const V3& from, float dx, float dz, float vh, float vy, V3* at, float* ms);
    int Near(const V3& p) const;
    const std::vector<uint32_t>* At(int x, int z) const;
    void Add(uint32_t a, uint32_t b, Kind k, float cost);
    bool Linked(uint32_t a, uint32_t b) const;   // a walk or a drop leads from a to b

    Source src_;
    Land* land_;
    Graph g_;
    Phase phase_ = Phase::Nodes;
    size_t i_ = 0;
    uint32_t rays_ = 0, dropped_ = 0;
    std::unordered_map<uint64_t, std::vector<uint32_t>> at_;   // lattice cell -> its nodes
    std::vector<Cell> cellOf_;                                 // node -> its cell
    std::vector<std::vector<uint32_t>> out_;                   // node -> nodes a walk or a drop reaches
    std::vector<uint32_t> seen_;                               // JumpFrom's search: 1 + the node that searched last
};
}  // namespace melange::nav
