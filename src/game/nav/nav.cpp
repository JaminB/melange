// The game side of wum.game.nav (nav.h): the AISceneGraphService's grids (docs/re/hands-nav.md 5.2) and the land sweep.
#include "game/nav/nav.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "core/events.h"
#include "core/log.h"
#include "melange/gamestate.h"
#include "melange/sim.h"

namespace melange::nav {
namespace {
namespace gs = melange::gamestate;
constexpr uintptr_t kService = 0x959a5c, kServiceVt = 0x825a7c;
constexpr size_t kMaxCells = 1u << 16;

template <class T>
T Rd(uintptr_t a) {
    T v{};
    return gs::Peek(a, &v, sizeof v) ? v : T{};
}

// An engine vector: begin and end pointers.
template <class T>
bool RdVec(uintptr_t at, std::vector<T>* out) {
    const uintptr_t b = Rd<uintptr_t>(at), e = Rd<uintptr_t>(at + 4);
    if (!b || e <= b || (e - b) / sizeof(T) > (1u << 20)) return false;
    out->resize((e - b) / sizeof(T));
    auto* to = reinterpret_cast<uint8_t*>(out->data());
    const size_t bytes = out->size() * sizeof(T);
    for (size_t at = 0; at < bytes; at += 4096)   // the most one Peek reads
        if (!gs::Peek(b + at, to + at, static_cast<uint32_t>((std::min)(bytes - at, size_t{4096})))) return false;
    return true;
}

bool ReadSource(Source* out) {
    const uintptr_t s = Rd<uintptr_t>(kService);
    if (!s || Rd<uintptr_t>(s) != kServiceVt) return false;
    out->cell = Rd<float>(s + 0x6c), out->ox = Rd<float>(s + 0x78), out->oz = Rd<float>(s + 0x80);
    if (!std::isfinite(out->cell) || out->cell < 5.f || !std::isfinite(out->ox) || !std::isfinite(out->oz)) return false;
    std::vector<uintptr_t> grids;
    if (!RdVec(s + 0x60, &grids) || grids.size() > 256) return false;
    std::vector<uint8_t> occ;
    std::vector<float> a, b;
    for (const uintptr_t g : grids) {
        if (!g) continue;
        const int x0 = Rd<int16_t>(g + 0x18), z0 = Rd<int16_t>(g + 0x1a), x1 = Rd<int16_t>(g + 0x1c), z1 = Rd<int16_t>(g + 0x1e);
        if (x1 <= x0 || z1 <= z0) continue;
        for (uint8_t layer = 0; layer < 2; ++layer) {
            const uintptr_t o = 0x18u * layer;
            if (!RdVec(g + 0x2c + o, &occ) || !RdVec(g + 0x5c + o, &a) || !RdVec(g + 0x8c + o, &b)) continue;
            for (int z = z0; z < z1; ++z)
                for (int x = x0; x < x1; ++x) {
                    const size_t i = static_cast<size_t>((z - z0) * (x1 - x0) + x - x0);
                    if (i >= occ.size() || i >= a.size() || i >= b.size() || occ[i] != 0) continue;   // 0: clear
                    if (!std::isfinite(a[i]) || !std::isfinite(b[i])) continue;
                    if (out->cells.size() >= kMaxCells) return true;
                    out->cells.push_back({x, z, (std::min)(a[i], b[i]), (std::max)(a[i], b[i]), layer});
                }
        }
    }
    return !out->cells.empty();
}

class GameLand final : public Land {
public:
    Hit Ray(const V3& a, const V3& b, float* t, float* ny) override {
        gs::LandHit h{};
        switch (gs::LandRaySim({a.x, a.y, a.z}, {b.x, b.y, b.z}, &h)) {
            case gs::LandRayResult::Hit: *t = h.t; *ny = h.normal.y; return Hit::Hit;
            case gs::LandRayResult::Miss: return Hit::Miss;
            default: return Hit::Fail;
        }
    }
};

GameLand g_land;
std::unique_ptr<Builder> g_b;
uint32_t g_serial = 0, g_id = 0, g_frames = 0;
uint64_t g_frame = 0;
double g_ms = 0, g_maxMs = 0;

double NowMs() {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return 1e3 * static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}

void LogDone() {
    const Graph& g = g_b->Result();
    uint32_t n[4] = {};
    for (const Link& l : g.links) ++n[static_cast<int>(l.kind)];
    LOG_INFO("[nav] graph: %u nodes (%u cells left out), links: %u walk, %u drop, %u jump, %u backflip; %u rays, %.0f ms over "
             "%u frames, %.1f ms max", static_cast<unsigned>(g.nodes.size()), g_b->Dropped(), n[0], n[1], n[2], n[3],
             g_b->Rays(), g_ms, g_frames, g_maxMs);
}
}  // namespace

const Graph* Get(uint32_t* id, const char** why, float* progress) {
    *progress = 0.f;
    *why = "unavailable";
    static gs::Snapshot s;   // large; main thread only
    if (!gs::Available()) return nullptr;
    if (g_b && (!sim::InMatch() || g_serial != sim::MatchSerial())) g_b.reset();
    if (!sim::InMatch()) {
        *why = "not-in-match";
        return nullptr;
    }
    if (!g_b) {
        if (!gs::Read(&s)) return nullptr;
        // The engine fills the grids while the match is set up: before the first turn they may still be the last match's.
        if (s.match.turnsStarted == 0) {
            *why = "building";
            return nullptr;
        }
        Source src;
        if (!ReadSource(&src)) return nullptr;
        g_b = std::make_unique<Builder>(std::move(src), &g_land);
        g_serial = sim::MatchSerial();
        ++g_id;
        g_frames = 0;
        g_frame = 0;
        g_ms = g_maxMs = 0;
    }
    *id = g_id;
    if (g_b->Done()) return &g_b->Result();
    if (g_b->Failed()) return nullptr;
    const uint64_t frame = events::FrameCount();
    if (frame != g_frame) {
        g_frame = frame;
        ++g_frames;
        const double t0 = NowMs();
        while (g_b->Step() && NowMs() - t0 < kBudgetMs) {}
        const double ms = NowMs() - t0;
        g_ms += ms;
        g_maxMs = (std::max)(g_maxMs, ms);
        if (g_b->Failed()) {
            LOG_WARN("[nav] the land could not be read: wum.game.nav is off for this match");
            return nullptr;
        }
        if (g_b->Done()) LogDone();
    }
    *why = "building";
    *progress = g_b->Progress();
    return nullptr;
}
}  // namespace melange::nav
