// The nav graph builder (nav_build.h). The movement numbers are re-nav's measurements (docs/re/hands-nav.md 2 and 3).
#include "game/nav/nav_build.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace melange::nav {
namespace {
constexpr float kGravity = 0.00025f;                         // units per ms^2
constexpr float kWalkSpeed = 0.06125f;                       // units per ms along the ground plan, on any slope
constexpr float kFallSpeed = 0.05f;                          // the horizontal speed of a fall begun by walking
constexpr float kJumpVh = 0.063246f, kJumpVy = 0.158114f;    // forward jump
constexpr float kFlipVh = 0.031623f, kFlipVy = 0.2f;         // backflip (the worm faces the other way)
constexpr float kSafeSpeed = 0.3f;                           // a faster landing hurts
constexpr float kWindupMs = 300.f;                           // the jump leaves 15 ticks after the press
constexpr float kStandNy = 0.5f, kSafeNy = 0.643f;           // cos 60 (the slide angle), cos 50 (the steepest walk measured)
constexpr float kHead = 15.f;                                // a worm is about 17.8 tall
constexpr float kMarch = 5.f, kMarchRise = 6.f, kLedge = 8.f;  // march step, the steepest rise in one (50 degrees), an edge
constexpr float kFlyMs = 80.f, kFlyMax = 4000.f;
constexpr float kPi = 3.14159265f;

uint64_t Key(int x, int z) { return static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32 | static_cast<uint32_t>(z); }

// How far a launch carries to a landing dy above (or below) it; < 0: it does not get there, or lands too hard.
float Reach(float vh, float vy, float dy) {
    const float d = vy * vy - 2.f * kGravity * dy;
    if (d < 0.f) return -1.f;
    const float end = std::sqrt(d);
    return end > kSafeSpeed ? -1.f : vh * (vy + end) / kGravity;
}
}  // namespace

Builder::Builder(Source src, Land* land) : src_(std::move(src)), land_(land) { g_.cell = src_.cell; }

float Builder::Progress() const {
    const size_t n = phase_ == Phase::Nodes ? src_.cells.size() : g_.nodes.size();
    const float f = n ? static_cast<float>(i_) / static_cast<float>(n) : 0.f;
    switch (phase_) {
        case Phase::Nodes: return 0.1f * f;
        case Phase::Walk: return 0.1f + 0.5f * f;
        case Phase::Jump: return 0.6f + 0.4f * f;
        case Phase::Done: return 1.f;
        default: return 0.f;
    }
}

bool Builder::Step() {
    switch (phase_) {
        case Phase::Nodes:
            if (i_ < src_.cells.size()) {
                MakeNode(src_.cells[i_++]);
                break;
            }
            out_.resize(g_.nodes.size());
            seen_.assign(g_.nodes.size(), 0);
            phase_ = Phase::Walk;
            i_ = 0;
            break;
        case Phase::Walk:
            if (i_ < g_.nodes.size()) {
                WalkFrom(static_cast<uint32_t>(i_++));
                break;
            }
            phase_ = Phase::Jump;
            i_ = 0;
            break;
        case Phase::Jump:
            if (i_ < g_.nodes.size()) JumpFrom(static_cast<uint32_t>(i_++));
            else phase_ = Phase::Done;
            break;
        default: break;
    }
    return phase_ != Phase::Done && phase_ != Phase::Failed;
}

bool Builder::Cast(const V3& a, const V3& b, float* t, float* ny) {
    if (phase_ == Phase::Failed) return false;
    ++rays_;
    switch (land_->Ray(a, b, t, ny)) {
        case Land::Hit::Hit: return true;
        case Land::Hit::Miss: return false;
        default: phase_ = Phase::Failed; return false;
    }
}

const std::vector<uint32_t>* Builder::At(int x, int z) const {
    const auto it = at_.find(Key(x, z));
    return it == at_.end() ? nullptr : &it->second;
}

bool Builder::Linked(uint32_t a, uint32_t b) const { return std::find(out_[a].begin(), out_[a].end(), b) != out_[a].end(); }

// The engine's cell heights can sit off sloped ground by a few units, so the node stands where a ray finds the land.
void Builder::MakeNode(const Cell& c) {
    const float x = static_cast<float>(c.x) * src_.cell + src_.ox, z = static_cast<float>(c.z) * src_.cell + src_.oz;
    float t = 0, ny = 0;
    const float top = c.hi + 15.f, bottom = c.lo - 15.f;
    if (!Cast({x, top, z}, {x, bottom, z}, &t, &ny) || t <= 0.f || ny < kStandNy) {
        ++dropped_;
        return;
    }
    const float y = top + (bottom - top) * t;
    float ct = 0, cn = 0;
    if (Cast({x, y + 2.f, z}, {x, y + kHead, z}, &ct, &cn)) {   // no room for a worm
        ++dropped_;
        return;
    }
    if (phase_ == Phase::Failed) return;
    std::vector<uint32_t>& here = at_[Key(c.x, c.z)];
    for (const uint32_t n : here)
        if (std::fabs(g_.nodes[n].p.y - y) < 3.f) return;   // two grids, or two layers, on the same ground
    here.push_back(static_cast<uint32_t>(g_.nodes.size()));
    Node n;
    n.p = {x, y, z};
    n.flags = static_cast<uint8_t>((c.layer ? kUpper : 0) | (ny < kSafeNy ? kSteep : 0));
    g_.nodes.push_back(n);
    cellOf_.push_back(c);
}

// Follows the ground from a point towards (tx, tz) a few units at a time, as a walk does.
Builder::March Builder::MarchTo(const V3& from, float tx, float tz, V3* end) {
    const float dx = tx - from.x, dz = tz - from.z, dist = std::sqrt(dx * dx + dz * dz);
    const int n = (std::max)(1, static_cast<int>(std::ceil(dist / kMarch)));
    V3 p = from;
    for (int k = 1; k <= n; ++k) {
        const float f = static_cast<float>(k) / static_cast<float>(n);
        const V3 q{from.x + dx * f, p.y, from.z + dz * f};
        float t = 0, ny = 0;
        // the body, over the highest step it may take; then the ground under it
        const float body = p.y + kMarchRise + 3.f;
        if (Cast({p.x, body, p.z}, {q.x, body, q.z}, &t, &ny)) return March::Blocked;
        const float top = p.y + kMarchRise + 2.f, bottom = p.y - kLedge;
        if (!Cast({q.x, top, q.z}, {q.x, bottom, q.z}, &t, &ny)) {
            *end = q;
            return phase_ == Phase::Failed ? March::Blocked : March::Ledge;
        }
        if (t <= 0.f || ny < kStandNy) return March::Blocked;
        p = {q.x, top + (bottom - top) * t, q.z};
        if (Cast({p.x, p.y + 2.f, p.z}, {p.x, p.y + kHead, p.z}, &t, &ny)) return March::Blocked;
    }
    *end = p;
    return March::Arrived;
}

// The arc of a launch along the unit (dx, dz): true with the landing and the flight time when it comes down, at a safe
// speed, on ground that can be stood on. The feet's and the head's line must both be clear until then.
bool Builder::Fly(const V3& from, float dx, float dz, float vh, float vy, V3* at, float* ms) {
    auto pos = [&](float t) {
        return V3{from.x + dx * vh * t, from.y + 1.f + vy * t - 0.5f * kGravity * t * t, from.z + dz * vh * t};
    };
    for (float t0 = 0.f; t0 < kFlyMax; t0 += kFlyMs) {
        const V3 p = pos(t0), q = pos(t0 + kFlyMs);
        float t = 0, ny = 0, ht = 0, hn = 0;
        const bool feet = Cast(p, q, &t, &ny);
        const bool head = Cast({p.x, p.y + kHead, p.z}, {q.x, q.y + kHead, q.z}, &ht, &hn);
        if (phase_ == Phase::Failed || (head && (!feet || ht < t))) return false;
        if (feet) {
            const float when = t0 + kFlyMs * t, v = vy - kGravity * when;
            if (v >= 0.f || v < -kSafeSpeed || ny < kStandNy) return false;
            *at = {p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t};
            *ms = when;
            return true;
        }
        if (vy - kGravity * (t0 + kFlyMs) < -kSafeSpeed) return false;
    }
    return false;
}

// The node at a landing point: within three quarters of a cell along the plan and 10 units of height.
int Builder::Near(const V3& p) const {
    const int cx = static_cast<int>(std::lround((p.x - src_.ox) / src_.cell));
    const int cz = static_cast<int>(std::lround((p.z - src_.oz) / src_.cell));
    int best = -1;
    float bestD = 0.75f * src_.cell * 0.75f * src_.cell;
    for (int z = cz - 1; z <= cz + 1; ++z)
        for (int x = cx - 1; x <= cx + 1; ++x)
            if (const auto* v = At(x, z))
                for (const uint32_t n : *v) {
                    const V3& q = g_.nodes[n].p;
                    const float d = (q.x - p.x) * (q.x - p.x) + (q.z - p.z) * (q.z - p.z);
                    if (std::fabs(q.y - p.y) > 10.f || d >= bestD) continue;
                    bestD = d;
                    best = static_cast<int>(n);
                }
    return best;
}

void Builder::Add(uint32_t a, uint32_t b, Kind k, float cost) {
    g_.links.push_back({a, b, k, std::round(cost)});
    if (k != Kind::Walk && k != Kind::Drop) return;
    out_[a].push_back(b);
    if (k == Kind::Walk) out_[b].push_back(a);
}

void Builder::WalkFrom(uint32_t a) {
    const V3 from = g_.nodes[a].p;
    const Cell c = cellOf_[a];
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dz) continue;
            const auto* there = At(c.x + dx, c.z + dz);
            bool have = false;   // the neighbour already found the walk between them
            if (there)
                for (const uint32_t n : *there) have = have || (Linked(a, n) && Linked(n, a));
            if (have) continue;
            V3 end;
            const float tx = static_cast<float>(c.x + dx) * src_.cell + src_.ox;
            const float tz = static_cast<float>(c.z + dz) * src_.cell + src_.oz;
            const March m = MarchTo(from, tx, tz, &end);
            if (phase_ == Phase::Failed) return;
            if (m == March::Blocked) continue;
            const float ex = end.x - from.x, ez = end.z - from.z, dist = std::sqrt(ex * ex + ez * ez);
            if (m == March::Arrived) {
                if (!there) continue;
                for (const uint32_t n : *there) {
                    if (std::fabs(g_.nodes[n].p.y - end.y) > 4.f) continue;
                    Add(a, n, Kind::Walk, dist / kWalkSpeed);
                    break;
                }
                continue;
            }
            V3 at;
            float ms = 0;
            if (!(dist > 0.f) || !Fly(end, ex / dist, ez / dist, kFallSpeed, 0.f, &at, &ms)) continue;
            const int b = Near(at);
            if (b < 0 || static_cast<uint32_t>(b) == a || Linked(a, static_cast<uint32_t>(b))) continue;
            Add(a, static_cast<uint32_t>(b), Kind::Drop, dist / kWalkSpeed + ms);
        }
}

// Jumps and backflips, only to ground a short walk does not already reach: at most one of a kind per eighth of the circle.
void Builder::JumpFrom(uint32_t a) {
    const V3 from = g_.nodes[a].p;
    const Cell c = cellOf_[a];
    const int r = static_cast<int>(std::ceil(125.f / src_.cell)), hops = static_cast<int>(std::ceil(240.f / src_.cell));
    bool searched = false;
    bool have[2][8] = {};
    std::vector<uint32_t> jumped;
    for (int kind = 0; kind < 2; ++kind) {
        const float vh = kind ? kFlipVh : kJumpVh, vy = kind ? kFlipVy : kJumpVy;
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx) {
                const auto* there = dx || dz ? At(c.x + dx, c.z + dz) : nullptr;
                if (!there) continue;
                const float ex = static_cast<float>(dx) * src_.cell, ez = static_cast<float>(dz) * src_.cell;
                const float dist = std::sqrt(ex * ex + ez * ez);
                const int oct = static_cast<int>(std::floor((std::atan2(ez, ex) + kPi) / (kPi / 4.f))) & 7;
                for (const uint32_t b : *there) {
                    if (have[kind][oct]) break;
                    const float reach = Reach(vh, vy, g_.nodes[b].p.y - from.y);
                    if (reach < 0.f || std::fabs(reach - dist) > 0.5f * src_.cell) continue;
                    if (!searched) {   // what `hops` walks and drops reach
                        searched = true;
                        std::vector<uint32_t> cur{a}, next;
                        seen_[a] = a + 1;
                        for (int h = 0; h < hops && !cur.empty(); ++h) {
                            next.clear();
                            for (const uint32_t n : cur)
                                for (const uint32_t m : out_[n])
                                    if (seen_[m] != a + 1) {
                                        seen_[m] = a + 1;
                                        next.push_back(m);
                                    }
                            cur.swap(next);
                        }
                    }
                    if (seen_[b] == a + 1) continue;
                    V3 at;
                    float ms = 0;
                    const bool lands = Fly(from, ex / dist, ez / dist, vh, vy, &at, &ms);
                    if (phase_ == Phase::Failed) return;
                    const int n = lands ? Near(at) : -1;
                    if (n < 0 || seen_[static_cast<size_t>(n)] == a + 1) continue;
                    if (std::find(jumped.begin(), jumped.end(), static_cast<uint32_t>(n)) != jumped.end()) continue;
                    jumped.push_back(static_cast<uint32_t>(n));
                    have[kind][oct] = true;
                    Add(a, static_cast<uint32_t>(n), kind ? Kind::Backflip : Kind::Jump, kWindupMs + ms);
                }
            }
    }
}
}  // namespace melange::nav
