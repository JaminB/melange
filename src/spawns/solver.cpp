// The spawn solver: see solver.h. No game code here.
#include "spawns/solver.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace melange::spawns {
namespace {
// Candidate keys: kind << 24 | index. The terrain of a key is evaluated once per match (the cache), so a candidate
// looked at again (another worm, a relaxed spacing, the watchdog) costs no sweep.
enum Kind : uint32_t { kOrig = 1, kGrid = 2, kKnot = 3, kRing = 4, kCol = 5 };
constexpr uint32_t Key(Kind k, uint32_t i) { return static_cast<uint32_t>(k) << 24 | (i & 0xffffff); }

// The 8 bearings (cos, sin of k * 45 degrees), as constants so every machine uses the same bits.
constexpr float kDir[8][2] = {{1.f, 0.f},          {0.70710678f, 0.70710678f},   {0.f, 1.f},  {-0.70710678f, 0.70710678f},
                              {-1.f, 0.f},         {-0.70710678f, -0.70710678f}, {0.f, -1.f}, {0.70710678f, -0.70710678f}};

bool Finite(const V3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

float Dist(const V3& a, const V3& b) {
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

bool Near(const V3& a, const std::vector<V3>& list, float r) {
    for (const V3& v : list)
        if (Dist(a, v) < r) return true;
    return false;
}

void AppendF(std::string* s, float v) {
    char b[32];
    if (std::isfinite(v)) snprintf(b, sizeof b, "%.2f", static_cast<double>(v));
    else snprintf(b, sizeof b, "null");
    *s += b;
}

void AppendV(std::string* s, const V3& v) {
    *s += '[';
    AppendF(s, v.x);
    *s += ',';
    AppendF(s, v.y);
    *s += ',';
    AppendF(s, v.z);
    *s += ']';
}

template <class... A>
void Appendf(std::string* s, const char* fmt, A... a) {
    char b[160];
    snprintf(b, sizeof b, fmt, a...);
    *s += b;
}
}  // namespace

uint64_t Fnv64(const void* p, size_t n, uint64_t h) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}

uint32_t Fnv32(const char* s) {
    uint32_t h = 0x811c9dc5u;
    for (; s && *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 0x01000193u;
    return h;
}

uint32_t Seed(uint32_t logicSeed, const std::string& hash16) {
    const uint32_t s = logicSeed ^ Fnv32(hash16.c_str());
    return s ? s : 0x9e3779b9u;
}

std::string CodesText(uint8_t c) {
    static const char* const kNames[8] = {"G1", "G2", "G3", "G4", "G5", "G6", "G7", "budget"};
    std::string s;
    for (int i = 0; i < 8; ++i)
        if (c & (1u << i)) s += (s.empty() ? "" : ",") + std::string(kNames[i]);
    return s.empty() ? "-" : s;
}

const char* LevelName(Level l) {
    switch (l) {
        case Level::Kept: return "kept";
        case Level::L1: return "L1";
        case Level::L2: return "L2";
        case Level::L3: return "L3";
        case Level::L1b: return "L1b";
        case Level::L4: return "L4";
        case Level::L5: return "L5";
        case Level::L6: return "L6";
        case Level::Skipped: return "skipped";
        default: return "-";
    }
}

Solver::Solver(Backend* b, const Params& p, uint32_t seed)
    : b_(b), p_(p), n_(p.slots < 1 ? 1 : p.slots > kMaxWorms ? kMaxWorms : p.slots), rng_(seed ? seed : 0x9e3779b9u) {
    rep_.seed = rng_;
}

// ------------------------------------------------------------------------------------------------ budget, sweeps
bool Solver::Take(uint32_t n) {
    if (sweeps_ + n > p_.budget) return false;
    if (shareOn_ && shareLeft_ < n) return false;
    sweeps_ += n;
    if (shareOn_) shareLeft_ -= n;
    return true;
}

Ray Solver::Sweep(const V3& a, const V3& b, float* t) {
    if (!Take()) return Ray::Fail;   // the caller tells the budget from a failed sweep through Take's state
    float tt = 0;
    const Ray r = b_->Sweep(a, b, &tt);
    if (r == Ray::Hit) *t = std::isfinite(tt) ? std::clamp(tt, 0.f, 1.f) : 0.f;
    return r == Ray::Fail ? Ray::Miss : r;   // a sweep the backend could not run sees no land
}

uint32_t Solver::Next() {
    uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_ = x;
    ++draws_;
    return x;
}

// ------------------------------------------------------------------------------------------------ terrain
Solver::Eval Solver::Terrain(const Cand& c) {
    Eval e;
    e.done = true;
    const V3& p = c.p;
    const bool full = (c.key >> 24) == kOrig;   // the engine's own place: every code, for the report
    if (!Finite(p) || p.x < w_.min.x + p_.margin || p.x > w_.max.x - p_.margin || p.z < w_.min.z + p_.margin ||
        p.z > w_.max.z - p_.margin)
        e.codes |= kG7;
    if (!Finite(p)) return e;
    if ((e.codes & kG7) && !full) return e;
    const float bottom = w_.min.y - 10.f;
    float g = p.y;
    float t = 0;
    if (!c.knownG) {
        const V3 a{p.x, p.y + p_.probeUp, p.z}, bt{p.x, bottom, p.z};
        if (!(a.y > bt.y)) {
            e.codes |= kG1;
            return e;
        }
        const uint32_t before = sweeps_;
        const Ray r = Sweep(a, bt, &t);
        if (sweeps_ == before) {
            e.budgetOut = true;
            return e;
        }
        if (r != Ray::Hit) {
            e.codes |= kG1;
            return e;
        }
        g = a.y + (bt.y - a.y) * t;
        if (g > p.y + 3.f) {
            // The surface found is above the feet: an overhang (the floor is lower) or feet sunk into the ground.
            const V3 a2{p.x, p.y + 2.f, p.z};
            float t2 = 0;
            const uint32_t b2 = sweeps_;
            const Ray r2 = Sweep(a2, bt, &t2);
            if (sweeps_ == b2) {
                e.budgetOut = true;
                return e;
            }
            if (r2 == Ray::Hit && t2 > 0.f) g = a2.y + (bt.y - a2.y) * t2;
            else if (r2 == Ray::Miss) {
                e.codes |= kG1;
                return e;
            } else {
                // a hit at t 0: the feet are inside the land under that surface (a knot sunk into a floor slab). The
                // surface over them is not where the worm lands: it is stuck there (gt-lw-local-test, bad-knot level).
                e.codes |= kG2;
            }
        }
        if (c.checkDrop && p.y - g > p_.fall) e.codes |= kG1;
        // An AI cell whose surface is well above the land under it stands on something the land sweep cannot see (a
        // prop or a mesh: DinerMight's cones, the W3D maps' structures). Placed at the land's g + lift, the worm was
        // written inside it and hung there (gt-lw-local-test); such a cell is no candidate.
        if ((c.key >> 24) == kGrid && (p.y - 5.f) - g > p_.cellAbove) e.codes |= kG1;
    }
    e.g = g;
    e.haveG = true;
    if (g - w_.water < p_.dry) e.codes |= kG3;
    if ((e.codes & (kG1 | kG3 | kG7)) && !full) return e;
    // G2: headroom (a hit at t 0: the landing point is inside solid)
    {
        const uint32_t before = sweeps_;
        const Ray r = Sweep({p.x, g + 2.f, p.z}, {p.x, g + 2.f + p_.headroom, p.z}, &t);
        if (sweeps_ == before) {
            e.budgetOut = true;
            return e;
        }
        if (r == Ray::Hit) e.codes |= kG2;
    }
    if ((e.codes & kG2) && !full) return e;
    // G4: the ledge
    bool missAt[8] = {};
    int hits = 0, miss = 0;
    for (int k = 0; k < 8; ++k) {
        const float x = p.x + kDir[k][0] * p_.ledgeR, z = p.z + kDir[k][1] * p_.ledgeR;
        const uint32_t before = sweeps_;
        const Ray r = Sweep({x, g + 10.f, z}, {x, g - 10.f, z}, &t);
        if (sweeps_ == before) {
            e.budgetOut = true;
            return e;
        }
        if (r == Ray::Hit) ++hits;
        else missAt[k] = true, ++miss;
        if (!full && miss > 8 - p_.ledgeRelaxed) break;   // fails even the relaxed ledge
    }
    e.ledge = static_cast<uint8_t>(hits);
    for (int k = 0; k < 4; ++k) e.opposite = e.opposite || (missAt[k] && missAt[k + 4]);
    if (hits < p_.ledgeNeed || e.opposite) e.codes |= kG4;
    return e;
}

const Solver::Eval& Solver::Cached(const Cand& c) {
    auto it = cache_.find(c.key);
    if (it != cache_.end()) return it->second;
    static Eval out;
    Eval e = Terrain(c);
    if (e.budgetOut) {   // not cached: nothing was decided
        out = e;
        return out;
    }
    return cache_.emplace(c.key, e).first->second;
}

// The soft checks of a place that passed the hard ones: the camera's room over it and the ground around it at roomR.
// A sweep the budget refuses leaves the place unjudged (not bad).
void Solver::Soft(const V3& at, Eval* e) {
    float t = 0;
    uint32_t before = sweeps_;
    const Ray cr = Sweep({at.x, at.y + p_.camLow, at.z}, {at.x, at.y + p_.camHigh, at.z}, &t);
    if (sweeps_ == before) return;
    bool bad = cr == Ray::Hit;
    int miss = 0;
    for (int k = 0; k < 8 && !bad; ++k) {
        const float x = at.x + kDir[k][0] * p_.roomR, z = at.z + kDir[k][1] * p_.roomR;
        before = sweeps_;
        const Ray r = Sweep({x, at.y + 15.f, z}, {x, at.y - 15.f, z}, &t);
        if (sweeps_ == before) return;
        if (r != Ray::Hit && ++miss > 8 - p_.roomNeed) bad = true;
    }
    e->softDone = true;
    e->softBad = bad;
}

bool Solver::TerrainOk(const Eval& e, int ledgeNeed) const {
    return !(e.codes & (kG1 | kG2 | kG3 | kG7)) && e.ledge >= ledgeNeed && !e.opposite;
}

bool Solver::Spaced(const V3& at, float d, int self) const {
    for (int j = 0; j < n_; ++j)
        if (j != self && placed_[j].on && Dist(at, placed_[j].at) < d) return false;
    return true;
}

bool Solver::HazardFree(const V3& at) const { return !haveHazards_ || !Near(at, hazards_, p_.hazard); }

float Solver::Score(const V3& p, int team, int self) const {
    float best = 1e9f;
    for (int j = 0; j < n_; ++j) {
        if (j == self || !placed_[j].on) continue;
        float d = Dist(p, placed_[j].at);
        if (placed_[j].team == team) d /= p_.allyWeight;
        best = std::min(best, d);
    }
    return std::min(best, p_.scoreCap);
}

// ------------------------------------------------------------------------------------------------ candidates
void Solver::BuildStatic() {
    if (built_) return;
    built_ = true;
    b_->GridCells(&grid_);
    b_->Knots(&knots_);
    haveHazards_ = b_->Hazards(&hazards_);
    rep_.gridCells = static_cast<uint32_t>(grid_.size());
    rep_.knots = static_cast<uint32_t>(knots_.size());
    rep_.hazardReader = haveHazards_;
}

// L4: top-down sweeps over the land on a grid whose stride keeps the scan near l4Max sweeps; each column steps on
// through what it hits (2 under the solid's exit) for up to 3 surfaces, so floors under roofs and bridges count too.
void Solver::BuildL4() {
    if (builtL4_) return;
    builtL4_ = true;
    const float x0 = w_.min.x + p_.margin, x1 = w_.max.x - p_.margin, z0 = w_.min.z + p_.margin, z1 = w_.max.z - p_.margin;
    if (!(x1 > x0) || !(z1 > z0)) return;
    const float area = (x1 - x0) * (z1 - z0);
    // about 4 sweeps per column on average (a top hit, then the exit probes and the next floor)
    const float cols = std::max(1.f, static_cast<float>(p_.l4Max) / 4.f);
    const float stride = std::max(p_.l4MinStride, std::sqrt(area / cols));
    const float top = std::max(w_.top, w_.max.y) + 50.f, bottom = w_.min.y - 10.f;
    const bool shareWas = shareOn_;
    shareOn_ = false;   // L4 is built once per match and shared by every worm: the global budget pays, capped
    const uint32_t start = sweeps_;
    auto room = [&] { return sweeps_ - start < p_.l4Max && sweeps_ < p_.budget; };
    float t = 0;
    for (float z = z0 + stride * 0.5f; z < z1 && room(); z += stride) {
        for (float x = x0 + stride * 0.5f; x < x1 && room(); x += stride) {
            float from = top;
            for (int surf = 0; surf < 3 && room() && from > bottom; ++surf) {
                const Ray r = Sweep({x, from, z}, {x, bottom, z}, &t);
                if (r != Ray::Hit) break;
                const float g = from + (bottom - from) * t;
                if (t > 0.f) l4_.push_back({x, g, z});
                // the exit of this solid: probe up-sweeps 30 at a time from below g
                float y = g - 2.f;
                bool exitFound = false;
                for (int k = 0; k < 3 && room() && y - 30.f > bottom; ++k) {
                    const Ray u = Sweep({x, y - 30.f, z}, {x, y, z}, &t);
                    if (u == Ray::Miss) {   // y itself is air: the solid ended above
                        exitFound = true;
                        break;
                    }
                    if (u == Ray::Hit && t > 0.f) {   // came up from air into the solid's underside
                        y = (y - 30.f) + 30.f * t;
                        exitFound = true;
                        break;
                    }
                    y -= 30.f;   // still inside
                }
                if (!exitFound) break;
                from = y - 2.f;
            }
        }
    }
    shareOn_ = shareWas;
    rep_.l4Sweeps = sweeps_ - start;
    rep_.l4Surfaces = static_cast<uint32_t>(l4_.size());
}

std::vector<Solver::Cand> Solver::LevelCands(Level l, int team) {
    std::vector<Cand> out;
    Box box{};
    const bool haveBox = b_->SpawnBox(team, &box);
    auto inBox = [&](const V3& v) { return std::fabs(v.x - box.c.x) <= box.h.x && std::fabs(v.z - box.c.z) <= box.h.z; };
    switch (l) {
        case Level::L1:
        case Level::L1b:
            if (l == Level::L1b && !haveBox) break;   // L1 already had every cell
            for (uint32_t i = 0; i < grid_.size(); ++i) {
                const V3& v = grid_[i];
                const bool in = !haveBox || inBox(v);
                if ((l == Level::L1) != in) continue;
                out.push_back({{v.x, v.y + 5.f, v.z}, false, false, Key(kGrid, i)});
            }
            break;
        case Level::L2:
            for (uint32_t i = 0; i < knots_.size(); ++i) out.push_back({knots_[i].pos, false, false, Key(kKnot, i)});
            break;
        case Level::L3:
            for (uint32_t i = 0; i < knots_.size(); ++i)
                for (int r = 0; r < 3; ++r)
                    for (int k = 0; k < 8; ++k) {
                        const V3& v = knots_[i].pos;
                        const V3 p{v.x + kDir[k][0] * p_.ringR[r], v.y, v.z + kDir[k][1] * p_.ringR[r]};
                        out.push_back({p, false, false, Key(kRing, i * 24 + static_cast<uint32_t>(r * 8 + k))});
                    }
            break;
        case Level::L4:
            BuildL4();
            for (uint32_t i = 0; i < l4_.size(); ++i) out.push_back({l4_[i], true, false, Key(kCol, i)});
            break;
        default: break;
    }
    return out;
}

bool Solver::Pick(int self, int team, Level l, const Relax& r, bool useHazards, const std::vector<V3>& avoid, V3* landing,
                  uint8_t* ledge) {
    const std::vector<Cand> cands = LevelCands(l, team);
    if (cands.empty()) return false;
    struct Ranked {
        float score;
        uint32_t tie, idx;
    };
    std::vector<Ranked> rank;
    rank.reserve(cands.size());
    for (uint32_t i = 0; i < cands.size(); ++i) {
        const Cand& c = cands[i];
        const V3& p = c.p;
        if (!Finite(p) || p.x < w_.min.x + p_.margin || p.x > w_.max.x - p_.margin || p.z < w_.min.z + p_.margin ||
            p.z > w_.max.z - p_.margin)
            continue;
        const uint32_t kind = c.key >> 24;
        // cheap filters before any sweep: a grid cell or column surface too near the water, a place near a worm
        if (kind == kGrid && (p.y - 5.f) - w_.water < p_.dry - 10.f) continue;
        if (kind == kCol && p.y - w_.water < p_.dry) continue;
        if (kind == kGrid || kind == kCol) {
            if (!Spaced(p, r.d - 15.f, self)) continue;
            if (!avoid.empty() && Near(p, avoid, 20.f)) continue;
        }
        const auto it = cache_.find(c.key);
        if (it != cache_.end() && it->second.done && !TerrainOk(it->second, r.ledge)) continue;   // known bad: no draw
        float s = Score(p, team, self);
        if (it != cache_.end() && it->second.softDone && it->second.softBad) s -= p_.softPenalty;
        rank.push_back({std::floor(s), Next(), i});
    }
    std::sort(rank.begin(), rank.end(), [](const Ranked& a, const Ranked& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.tie != b.tie) return a.tie > b.tie;
        return a.idx < b.idx;
    });
    int fallback = -1;
    float fallbackG = 0;
    uint8_t fallbackLedge = 0;
    int extra = 0;
    for (const Ranked& rk : rank) {
        const Cand& c = cands[rk.idx];
        const Eval& e0 = Cached(c);
        if (e0.budgetOut) break;
        if (!TerrainOk(e0, r.ledge)) continue;
        const V3 at{c.p.x, e0.g, c.p.z};
        if (!Spaced(at, r.d, self)) continue;
        if (useHazards && !HazardFree(at)) continue;
        if (!avoid.empty() && Near(at, avoid, 20.f)) continue;
        auto it = cache_.find(c.key);
        if (it == cache_.end()) continue;
        Eval& e = it->second;
        if (!e.softDone) Soft(at, &e);
        if (!e.softBad) {
            *landing = at;
            *ledge = e.ledge;
            return true;
        }
        if (fallback < 0) {
            fallback = static_cast<int>(rk.idx);
            fallbackG = at.y;
            fallbackLedge = e.ledge;
        } else if (++extra > 8) {
            break;
        }
    }
    if (fallback >= 0) {
        const Cand& c = cands[static_cast<uint32_t>(fallback)];
        *landing = {c.p.x, fallbackG, c.p.z};
        *ledge = fallbackLedge;
        return true;
    }
    return false;
}

Level Solver::Solve(int self, int team, const Cand* original, bool useHazards, V3* landing, Relax* used, uint8_t* ledge,
                    const std::vector<V3>& avoid) {
    static constexpr Level kLadder[5] = {Level::L1, Level::L2, Level::L3, Level::L1b, Level::L4};
    auto outOfBudget = [&] { return sweeps_ >= p_.budget || (shareOn_ && shareLeft_ == 0); };
    const Relax r0{p_.spacing[0], p_.ledgeNeed};
    for (Level l : kLadder) {
        if (Pick(self, team, l, r0, useHazards, avoid, landing, ledge)) {
            *used = r0;
            return l;
        }
        if (outOfBudget()) return Level::L6;
    }
    // L5: relax the spacing, then the ledge. The engine's own place is tried first at each step: when it passes the
    // relaxed rule it is kept (a move would gain nothing).
    const Relax relax[3] = {{p_.spacing[1], p_.ledgeNeed}, {p_.spacing[2], p_.ledgeNeed}, {p_.spacing[2], p_.ledgeRelaxed}};
    for (const Relax& r : relax) {
        if (original) {
            const Eval& e = Cached(*original);
            const V3 at{original->p.x, e.g, original->p.z};
            if (!e.budgetOut && TerrainOk(e, r.ledge) && Spaced(at, r.d, self) && (!useHazards || HazardFree(at))) {
                *landing = at;
                *ledge = e.ledge;
                *used = r;
                return Level::Kept;   // the caller reports it as L5, not moved
            }
        }
        for (Level l : kLadder) {
            if (Pick(self, team, l, r, useHazards, avoid, landing, ledge)) {
                *used = r;
                return Level::L5;
            }
            if (outOfBudget()) return Level::L6;
        }
    }
    return Level::L6;
}

void Solver::Fold(uint64_t* h, const Move& m) const {
    uint8_t b[40] = {};
    b[0] = static_cast<uint8_t>(m.pass);
    b[1] = static_cast<uint8_t>(m.slot);
    b[2] = static_cast<uint8_t>(m.level);
    b[3] = m.why;
    std::memcpy(b + 4, &m.tick, 4);
    std::memcpy(b + 8, &m.from, 12);
    std::memcpy(b + 20, &m.to, 12);
    *h = Fnv64(b, 32, *h ? *h : kFnvBasis);
}

// ------------------------------------------------------------------------------------------------ passes
void Solver::Pass1(int at, uint32_t skipMask) {
    rep_.ran = true;
    rep_.pass1At = at;
    WormIn in[kMaxWorms] = {};
    b_->Worms(in);
    haveWorld_ = b_->GetWorld(&w_);
    rep_.world = w_;
    for (int s = 0; s < n_; ++s) {
        WormOut& o = rep_.worms[s];
        o.slot = s;
        o.team = in[s].team;
        o.posInTeam = in[s].posInTeam;
        o.before = o.after = in[s].pos;
        o.state = in[s].state;
        o.level = in[s].active ? Level::Kept : Level::Absent;
        if (in[s].active) ++rep_.active;
    }
    if (!haveWorld_) {   // nothing can be judged: every worm stays, unsolved
        for (int s = 0; s < n_; ++s)
            if (in[s].active) {
                rep_.worms[s].level = Level::L6;
                rep_.worms[s].codes = kBudget;
                ++rep_.unsolved;
                placed_[s] = {in[s].pos, in[s].team, true};
            }
        rep_.sweeps = rep_.sweepsPass1 = sweeps_;
        return;
    }
    BuildStatic();
    for (int t = 0; t < kBoxTeams; ++t) {
        rep_.hasBox[t] = b_->SpawnBox(t, &rep_.boxes[t]);
        rep_.box = rep_.box || rep_.hasBox[t];
    }
    // 1. the engine's places, in slot order; a valid worm is never moved
    std::vector<int> invalid;
    for (int s = 0; s < n_; ++s) {
        if (!in[s].active) continue;
        WormOut& o = rep_.worms[s];
        const uint32_t before = sweeps_;
        const Cand c{in[s].pos, false, true, Key(kOrig, static_cast<uint32_t>(s))};
        const Eval& e = Cached(c);
        o.sweeps = sweeps_ - before;
        o.g = e.haveG ? e.g : in[s].pos.y;
        o.ledge = e.ledge;
        const V3 landing{in[s].pos.x, o.g, in[s].pos.z};
        if (skipMask & (1u << s)) {
            o.level = Level::Skipped;
            o.codes = e.codes;
            placed_[s] = {landing, in[s].team, true};
            continue;
        }
        uint8_t codes = e.budgetOut ? kBudget : e.codes;
        if (!(codes & (kG1 | kBudget)) && !Spaced(landing, p_.spacing[0], s)) codes |= kG5;
        if (!(codes & (kG1 | kBudget)) && haveHazards_ && !HazardFree(landing)) codes |= kG6;
        o.codes = codes;
        if (!codes) {
            o.spacing = p_.spacing[0];
            placed_[s] = {landing, in[s].team, true};
            ++rep_.kept;
        } else {
            invalid.push_back(s);
        }
    }
    // 2. the invalid ones, in slot order, each with a fair share of what is left
    size_t left = invalid.size();
    for (int s : invalid) {
        WormOut& o = rep_.worms[s];
        const uint32_t remaining = p_.budget > sweeps_ ? p_.budget - sweeps_ : 0;
        shareLeft_ = std::min(remaining, std::max(p_.minShare, static_cast<uint32_t>(remaining / (left ? left : 1))));
        shareOn_ = true;
        --left;
        const uint32_t before = sweeps_;
        const Cand orig{in[s].pos, false, true, Key(kOrig, static_cast<uint32_t>(s))};
        V3 landing{};
        Relax used{0, 0};
        uint8_t ledge = 0;
        static const std::vector<V3> kNone;
        const Level l = Solve(s, in[s].team, &orig, haveHazards_, &landing, &used, &ledge, kNone);
        shareOn_ = false;
        o.sweeps += sweeps_ - before;
        Move m;
        m.pass = 1;
        m.slot = s;
        m.from = in[s].pos;
        m.why = o.codes;
        if (l == Level::Kept) {   // the engine's place passed a relaxed rule (L5): not moved
            o.level = Level::L5;
            o.spacing = used.d;
            o.ledge = ledge;
            placed_[s] = {landing, in[s].team, true};
            ++rep_.kept;
            continue;
        }
        if (l == Level::L6) {
            o.level = Level::L6;
            m.level = Level::L6;
            m.to = in[s].pos;
            rep_.moves.push_back(m);
            Fold(&rep_.digest, m);
            placed_[s] = {{in[s].pos.x, o.g, in[s].pos.z}, in[s].team, true};
            ++rep_.unsolved;
            continue;
        }
        const V3 to{landing.x, landing.y + LiftFor(in[s]), landing.z};
        if (!b_->Place(s, to)) {
            o.level = Level::L6;
            o.codes |= kBudget;
            m.level = Level::L6;
            m.to = in[s].pos;
            rep_.moves.push_back(m);
            Fold(&rep_.digest, m);
            placed_[s] = {{in[s].pos.x, o.g, in[s].pos.z}, in[s].team, true};
            ++rep_.unsolved;
            continue;
        }
        o.level = l;
        o.moved = true;
        o.after = to;
        o.g = landing.y;
        o.spacing = used.d;
        o.ledge = ledge;
        m.level = l;
        m.to = to;
        rep_.moves.push_back(m);
        Fold(&rep_.digest, m);
        placed_[s] = {landing, in[s].team, true};
        ++rep_.moved;
    }
    rep_.sweeps = rep_.sweepsPass1 = sweeps_;
}

void Solver::Pass1b(uint32_t skipMask) {
    if (!rep_.ran || !haveWorld_) return;
    std::vector<V3> hz;
    const bool reader = b_->Hazards(&hz);
    rep_.hazardReader = rep_.hazardReader || reader;
    rep_.hazards1b = static_cast<uint32_t>(hz.size());
    if (!reader || hz.empty()) return;
    hazards_ = hz;
    haveHazards_ = true;
    WormIn in[kMaxWorms] = {};
    b_->Worms(in);
    std::vector<int> bad;
    for (int s = 0; s < n_; ++s)
        if (in[s].active && placed_[s].on && !(skipMask & (1u << s)) && rep_.worms[s].level != Level::L6 &&
            !HazardFree(placed_[s].at))
            bad.push_back(s);
    size_t left = bad.size();
    for (int s : bad) {
        WormOut& o = rep_.worms[s];
        o.codes |= kG6;
        const uint32_t remaining = p_.budget > sweeps_ ? p_.budget - sweeps_ : 0;
        shareLeft_ = std::min(remaining, std::max(p_.minShare, static_cast<uint32_t>(remaining / (left ? left : 1))));
        shareOn_ = true;
        --left;
        const uint32_t before = sweeps_;
        V3 landing{};
        Relax used{0, 0};
        uint8_t ledge = 0;
        static const std::vector<V3> kNone;
        const Level l = Solve(s, in[s].team, nullptr, true, &landing, &used, &ledge, kNone);
        shareOn_ = false;
        o.sweeps += sweeps_ - before;
        Move m;
        m.pass = 2;
        m.slot = s;
        m.from = in[s].pos;
        m.why = kG6;
        if (l == Level::L6 || l == Level::Kept) {
            m.level = Level::L6;
            m.to = in[s].pos;
            rep_.moves.push_back(m);
            Fold(&rep_.digest, m);
            if (o.level != Level::L6) {
                if (o.moved) --rep_.moved;
                else --rep_.kept;
                ++rep_.unsolved;
            }
            o.level = Level::L6;
            continue;
        }
        const V3 to{landing.x, landing.y + LiftFor(in[s]), landing.z};
        if (!b_->Place(s, to)) continue;
        if (!o.moved) {
            --rep_.kept;
            ++rep_.moved;
        }
        o.level = l;
        o.moved = true;
        o.after = to;
        o.g = landing.y;
        o.spacing = used.d;
        o.ledge = ledge;
        m.level = l;
        m.to = to;
        rep_.moves.push_back(m);
        Fold(&rep_.digest, m);
        placed_[s].at = landing;
    }
    rep_.sweeps = sweeps_;
}

bool Solver::Watch(uint32_t tick, bool playPhase) {
    if (watchOver_ || !rep_.ran || !haveWorld_) return false;
    if (!watchStarted_) {
        watchStarted_ = true;
        watchStart_ = tick;
    }
    if (playPhase || tick - watchStart_ >= p_.watchTicks) {
        watchOver_ = rep_.watchOver = true;
        rep_.watchEnd = playPhase ? "play" : "ticks";
        return false;
    }
    ++rep_.watchTicks;
    World w{};
    if (b_->GetWorld(&w) && w.water != w_.water) {
        w_.water = w.water;
        cache_.clear();   // G3 changed for every place
    }
    WormIn in[kMaxWorms] = {};
    b_->Worms(in);
    for (int s = 0; s < n_; ++s) {
        if (!in[s].active || !placed_[s].on || trips_[s] >= p_.watchMoves) continue;
        uint8_t why = 0;
        if (in[s].state == 8) why |= 1;
        if (in[s].pos.y < w_.water + p_.drownFeet) why |= 2;
        if (in[s].pos.y < placed_[s].at.y - p_.watchFell) why |= 4;
        // hung: still exactly where pass 1 left it, well over its landing, once the spawn drop is over. A worm whose
        // sphere touches a prop (a boat's bollard on Multi.Saboteurs, gt-lw-local-test) or one the engine itself spawned
        // inside a mesh stays in the air with no velocity; a worm that came down onto a prop is not "exactly there".
        {
            const V3& at = rep_.worms[s].after;
            if (tick - watchStart_ >= p_.hangTicks && std::fabs(in[s].pos.x - at.x) < 0.25f && std::fabs(in[s].pos.z - at.z) < 0.25f &&
                std::fabs(in[s].pos.y - at.y) < 0.25f && in[s].pos.y - placed_[s].at.y > p_.hangAbove)
                why |= 8;
        }
        if (!why) continue;
        ++trips_[s];
        bad_[s].push_back(in[s].pos);
        bad_[s].push_back(placed_[s].at);
        // the others where they are now
        Placed saved[kMaxWorms];
        std::memcpy(saved, placed_, sizeof saved);
        for (int j = 0; j < n_; ++j)
            if (j != s && in[j].active && placed_[j].on) placed_[j].at = in[j].pos;
        const uint32_t remaining = p_.budget > sweeps_ ? p_.budget - sweeps_ : 0;
        shareLeft_ = std::min(remaining, std::max(p_.minShare, remaining / 2));
        shareOn_ = true;
        V3 landing{};
        Relax used{0, 0};
        uint8_t ledge = 0;
        const Level l = Solve(s, in[s].team, nullptr, haveHazards_, &landing, &used, &ledge, bad_[s]);
        shareOn_ = false;
        std::memcpy(placed_, saved, sizeof saved);
        Move m;
        m.pass = 3;
        m.slot = s;
        m.tick = tick;
        m.from = in[s].pos;
        m.why = why;
        WormOut& o = rep_.worms[s];
        if (l == Level::L6 || l == Level::Kept) {
            m.level = Level::L6;
            m.to = in[s].pos;
            rep_.moves.push_back(m);
            Fold(&rep_.watchDigest, m);
            continue;
        }
        const V3 to{landing.x, landing.y + p_.watchLift, landing.z};
        if (!b_->Place(s, to)) continue;
        m.level = l;
        m.to = to;
        rep_.moves.push_back(m);
        Fold(&rep_.watchDigest, m);
        placed_[s].at = landing;
        o.after = to;
        o.g = landing.y;
    }
    rep_.sweeps = sweeps_;
    return true;
}

// ------------------------------------------------------------------------------------------------ report
std::string ReportJson(const Report& r, double ms) {
    std::string s = "{";
    Appendf(&s, "\"ran\":%s,\"pass1At\":\"%s\",\"seed\":\"%08x\",", r.ran ? "true" : "false",
            r.pass1At == 1 ? "mines" : r.pass1At == 2 ? "afterInitialise" : "-", r.seed);
    s += "\"world\":{\"min\":";
    AppendV(&s, r.world.min);
    s += ",\"max\":";
    AppendV(&s, r.world.max);
    s += ",\"water\":";
    AppendF(&s, r.world.water);
    s += ",\"top\":";
    AppendF(&s, r.world.top);
    s += "},";
    Appendf(&s, "\"gridCells\":%u,\"knots\":%u,\"l4Surfaces\":%u,\"box\":%s,\"hazardReader\":%s,\"hazards\":%u,", r.gridCells, r.knots,
            r.l4Surfaces, r.box ? "true" : "false", r.hazardReader ? "true" : "false", r.hazards1b);
    s += "\"boxes\":[";
    for (int t = 0; t < kBoxTeams; ++t) {
        if (t) s += ',';
        if (!r.hasBox[t]) {
            s += "null";
            continue;
        }
        s += "{\"c\":";
        AppendV(&s, r.boxes[t].c);
        s += ",\"h\":";
        AppendV(&s, r.boxes[t].h);
        s += '}';
    }
    s += "],";
    Appendf(&s, "\"active\":%d,\"kept\":%d,\"moved\":%d,\"unsolved\":%d,\"sweeps\":%u,\"sweepsPass1\":%u,\"l4Sweeps\":%u,", r.active,
            r.kept, r.moved, r.unsolved, r.sweeps, r.sweepsPass1, r.l4Sweeps);
    Appendf(&s, "\"ms\":%.2f,\"digest\":\"%016llx\",\"watchDigest\":\"%016llx\",", ms, static_cast<unsigned long long>(r.digest),
            static_cast<unsigned long long>(r.watchDigest));
    Appendf(&s, "\"watch\":{\"ticks\":%u,\"over\":%s,\"end\":\"%s\"},", r.watchTicks, r.watchOver ? "true" : "false",
            r.watchEnd.empty() ? "-" : r.watchEnd.c_str());
    s += "\"worms\":[";
    bool first = true;
    for (const WormOut& w : r.worms) {
        if (w.level == Level::Absent) continue;
        if (!first) s += ',';
        first = false;
        Appendf(&s, "{\"slot\":%d,\"team\":%d,\"posInTeam\":%d,\"before\":", w.slot, w.team, w.posInTeam);
        AppendV(&s, w.before);
        s += ",\"after\":";
        AppendV(&s, w.after);
        s += ",\"g\":";
        AppendF(&s, w.g);
        Appendf(&s, ",\"codes\":\"%s\",\"level\":\"%s\",\"moved\":%s,\"spacing\":%.0f,\"ledge\":%u,\"sweeps\":%u,\"state\":%u}", CodesText(w.codes).c_str(),
                LevelName(w.level), w.moved ? "true" : "false", static_cast<double>(w.spacing), static_cast<unsigned>(w.ledge),
                w.sweeps, static_cast<unsigned>(w.state));
    }
    s += "],\"moves\":[";
    first = true;
    for (const Move& m : r.moves) {
        if (!first) s += ',';
        first = false;
        Appendf(&s, "{\"pass\":\"%s\",\"slot\":%d,\"tick\":%u,\"from\":", m.pass == 1 ? "1" : m.pass == 2 ? "1b" : "watch", m.slot, m.tick);
        AppendV(&s, m.from);
        s += ",\"to\":";
        AppendV(&s, m.to);
        Appendf(&s, ",\"level\":\"%s\",\"why\":\"%s\"}", LevelName(m.level),
                m.pass == 3 ? ((m.why & 1 ? std::string("drowning ") : std::string()) + (m.why & 2 ? "underwater " : "") +
                               (m.why & 4 ? "fell " : "") + (m.why & 8 ? "hung" : ""))
                                  .c_str()
                            : CodesText(m.why).c_str());
    }
    s += "]}";
    return s;
}
}  // namespace melange::spawns
