// The nav graph builder (src/game/nav/nav_build.*) over a fake land: a height field with optional extra rock.
#include <cmath>
#include <cstdio>
#include <functional>

#include "game/nav/nav_build.h"

using namespace melange::nav;

namespace {
int g_pass = 0, g_fail = 0;
void Check(bool ok, const char* what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        std::printf("FAIL: %s\n", what);
    }
}

struct FakeLand final : Land {
    std::function<float(float, float)> h;
    std::function<bool(const V3&)> rock;
    bool fail = false;
    bool In(const V3& p) const { return p.y < h(p.x, p.z) || (rock && rock(p)); }
    Hit Ray(const V3& a, const V3& b, float* t, float* ny) override {
        if (fail) return Hit::Fail;
        for (int k = 0; k <= 400; ++k) {
            const float f = static_cast<float>(k) / 400.f;
            const V3 p{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f};
            if (!In(p)) continue;
            *t = k == 0 ? 0.f : k == 1 ? 1e-4f : static_cast<float>(k - 1) / 400.f;   // the last point outside the land
            const float gx = (h(p.x + .1f, p.z) - h(p.x - .1f, p.z)) * 5.f, gz = (h(p.x, p.z + .1f) - h(p.x, p.z - .1f)) * 5.f;
            *ny = 1.f / std::sqrt(1.f + gx * gx + gz * gz);
            return Hit::Hit;
        }
        return Hit::Miss;
    }
};

Source Grid(int nx, int nz, const FakeLand& l) {
    Source s;
    s.cell = 20.f;
    for (int z = 0; z < nz; ++z)
        for (int x = 0; x < nx; ++x) {
            const float y = l.h(static_cast<float>(x) * 20.f, static_cast<float>(z) * 20.f);
            if (y > -900.f) s.cells.push_back({x, z, y, y, 0});
        }
    return s;
}
int Count(const Graph& g, Kind k) {
    int n = 0;
    for (const Link& l : g.links) n += l.kind == k;
    return n;
}
Graph Run(const Source& s, FakeLand& l) {
    Builder b(s, &l);
    while (b.Step()) {}
    Check(b.Done() && b.Progress() == 1.f, "the build ends");
    return b.Result();
}
}  // namespace

int main() {
    {
        FakeLand l;
        l.h = [](float, float) { return 5.f; };
        const Graph g = Run(Grid(6, 6, l), l);
        Check(g.nodes.size() == 36, "flat: every cell is a node");
        Check(Count(g, Kind::Walk) == 2 * 6 * 5 + 2 * 5 * 5, "flat: each neighbour pair once");
        Check(g.links.size() == static_cast<size_t>(Count(g, Kind::Walk)), "flat: nothing else");
        Check(std::fabs(g.nodes[0].p.y - 5.f) < 0.2f, "a node stands on the land");
    }
    {   // heights that are off, a low ceiling, a cell with no land under it, the same ground twice
        FakeLand l;
        l.h = [](float x, float) { return x > 50.f ? -1000.f : 0.f; };
        l.rock = [](const V3& p) { return p.x < 10.f && p.y > 8.f && p.y < 30.f; };
        Source s;
        s.cell = 20.f;
        s.cells = {{0, 0, 0, 0, 0}, {1, 0, 6, 9, 0}, {3, 0, 0, 0, 0}, {1, 0, 1, 1, 1}};
        Builder b(s, &l);
        while (b.Step()) {}
        Check(b.Result().nodes.size() == 1 && b.Dropped() == 2, "ceiling and void left out, the double merged");
        Check(std::fabs(b.Result().nodes[0].p.y) < 0.3f, "the height comes from the land");
    }
    {
        FakeLand l;
        l.h = [](float x, float) { return x; };
        Check(Count(Run(Grid(4, 1, l), l), Kind::Walk) == 3, "a 45 degree slope is walked");
        l.h = [](float x, float) { return x < 30.f ? 0.f : x > 34.f ? 200.f : (x - 30.f) * 50.f; };
        const Graph g = Run(Grid(4, 1, l), l);
        Check(g.links.size() == 2, "a 200 unit wall stops every move, up and down");
    }
    {   // a gap 50 wide: the jump carries 80 units
        FakeLand l;
        l.h = [](float x, float) { return x > 105.f && x < 155.f ? -1000.f : 0.f; };
        const Graph g = Run(Grid(14, 1, l), l);
        bool right = false, left = false;
        for (const Link& k : g.links) {
            const float a = g.nodes[k.a].p.x, b = g.nodes[k.b].p.x;
            if (k.kind == Kind::Jump) {
                right = right || (a < 105.f && b > 155.f);
                left = left || (a > 155.f && b < 105.f);
                Check(std::fabs(std::fabs(a - b) - 80.f) < 15.f && k.cost > 1500.f && k.cost < 1700.f, "jump reach and cost");
            }
            if (k.kind == Kind::Walk) Check((a < 105.f) == (b < 105.f), "no walk over the gap");
        }
        Check(right && left, "jumps over the gap both ways");
    }
    {   // a step of 60: only the backflip (apex 80) gets up it; a walk off the top falls down it
        FakeLand l;
        l.h = [](float x, float) { return x > 110.f ? 60.f : 0.f; };
        const Graph g = Run(Grid(14, 1, l), l);
        bool flip = false, other = false, down = false;
        for (const Link& k : g.links) {
            const float dy = g.nodes[k.b].p.y - g.nodes[k.a].p.y;
            flip = flip || (dy > 30.f && k.kind == Kind::Backflip);
            other = other || (dy > 30.f && k.kind != Kind::Backflip);
            down = down || (dy < -30.f && k.kind == Kind::Drop);
        }
        Check(flip && !other && down, "60 up by backflip, down by a drop");
        l.h = [](float x, float) { return x > 110.f ? 300.f : 0.f; };
        const Graph h = Run(Grid(14, 1, l), l);
        Check(h.links.size() == static_cast<size_t>(Count(h, Kind::Walk)), "a 300 unit fall hurts: no link");
    }
    {
        FakeLand l;
        l.h = [](float, float) { return 0.f; };
        const Source s = Grid(3, 3, l);
        l.fail = true;
        Builder b(s, &l);
        while (b.Step()) {}
        Check(b.Failed() && !b.Done(), "a land that cannot be read fails the build");
    }
    std::printf("nav_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
