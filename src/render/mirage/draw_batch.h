#pragma once
// Batched HUD geometry (Melange 0.18), free of GL, Lua and engine access: polylines, segments and rect lists expanded
// on the CPU into one triangle list of {x, y, rgba}. wum_render.cpp calls it, draw_queue_selftest checks it.
//
// Strokes are anti-aliased with a 1 px feather: the solid core is (width - 1) wide, and a fringe of 0.5 px each side
// fades to alpha 0. Smooth joins (a turn under ~20 degrees) are stitched with shared miter points and cost no extra
// vertices; a sharper corner ends both segments flat and adds a round, miter (limit 4, else bevel) or bevel wedge.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "melange/draw.h"

namespace melange::mirage::drawbatch {

using Vtx = draw::BatchVertex;
using Rgba = draw::Rgba;

constexpr size_t kMaxVertsPerMod = 262144;  // expanded vertices per mod and frame, across all four calls
constexpr size_t kMaxPolylinePoints = 8192;
constexpr size_t kMaxSegments = 16384;
constexpr size_t kMaxRects = 16384;
constexpr size_t kMaxTriVerts = 49152;
constexpr float kMiterLimit = 4.f;
constexpr float kStitchTurn = 0.35f;  // radians; a smaller turn is stitched, never given a join of its own

enum class Join : uint8_t { Round, Miter, Bevel };
enum class Cap : uint8_t { Round, Butt };

namespace detail {
struct V2 {
    float x, y;
};
inline V2 operator+(V2 a, V2 b) { return {a.x + b.x, a.y + b.y}; }
inline V2 operator-(V2 a, V2 b) { return {a.x - b.x, a.y - b.y}; }
inline V2 operator*(V2 a, float s) { return {a.x * s, a.y * s}; }
inline float Dot(V2 a, V2 b) { return a.x * b.x + a.y * b.y; }
inline float Cross(V2 a, V2 b) { return a.x * b.y - a.y * b.x; }
inline V2 Rot(V2 a, float c, float s) { return {a.x * c - a.y * s, a.x * s + a.y * c}; }

inline Rgba Clear(Rgba c) { return c & 0x00ffffffu; }
inline Rgba ScaleAlpha(Rgba c, float k) {
    const float a = static_cast<float>(c >> 24) * k + 0.5f;
    return (c & 0x00ffffffu) | (static_cast<uint32_t>(std::clamp(a, 0.f, 255.f)) << 24);
}
inline bool Finite(V2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

// Appends n vertices and returns where they start (the vertex writers below fill them without per-vertex growth checks).
inline Vtx* Grow(std::vector<Vtx>& o, size_t n) {
    const size_t at = o.size();
    o.resize(at + n);
    return o.data() + at;
}
inline void Tri(std::vector<Vtx>& o, V2 a, Rgba ca, V2 b, Rgba cb, V2 c, Rgba cc) {
    Vtx* p = Grow(o, 3);
    p[0] = {a.x, a.y, ca};
    p[1] = {b.x, b.y, cb};
    p[2] = {c.x, c.y, cc};
}
inline void Quad(std::vector<Vtx>& o, V2 a, Rgba ca, V2 b, Rgba cb, V2 c, Rgba cc, V2 d, Rgba cd) {
    Vtx* p = Grow(o, 6);
    p[0] = {a.x, a.y, ca};
    p[1] = {b.x, b.y, cb};
    p[2] = {c.x, c.y, cc};
    p[3] = {a.x, a.y, ca};
    p[4] = {c.x, c.y, cc};
    p[5] = {d.x, d.y, cd};
}

// Angular step that keeps a circle of radius r within ~0.25 px of its polygon.
inline float ArcStep(float r) {
    if (!(r > 0.3f)) return 1.5707963f;
    return std::clamp(2.f * std::acos(std::max(0.f, 1.f - 0.25f / r)), 0.2f, 0.8f);
}

struct Style {
    Rgba core, clear;
    float hi, ho;  // core and fringe half widths
    float step;
};

// A fan around `c`: unit offsets u[0..n), the core out to hi, the fringe from hi to ho.
inline void Fan(std::vector<Vtx>& o, V2 c, const V2* u, size_t n, const Style& s) {
    for (size_t k = 0; k + 1 < n; ++k) {
        const V2 q0 = c + u[k] * s.ho, q1 = c + u[k + 1] * s.ho;
        if (s.hi > 0.f) {
            const V2 p0 = c + u[k] * s.hi, p1 = c + u[k + 1] * s.hi;
            Tri(o, c, s.core, p0, s.core, p1, s.core);
            Quad(o, p0, s.core, q0, s.clear, q1, s.clear, p1, s.core);
        } else {
            Tri(o, c, s.core, q0, s.clear, q1, s.clear);
        }
    }
}

// Unit offsets of the arc that starts at `from` and turns by `angle` radians (sign = direction).
inline void Arc(std::vector<V2>& u, V2 from, float angle, float step) {
    u.clear();
    const int n = std::max(1, static_cast<int>(std::ceil(std::fabs(angle) / step)));
    for (int k = 0; k <= n; ++k) {
        const float a = angle * static_cast<float>(k) / static_cast<float>(n);
        u.push_back(Rot(from, std::cos(a), std::sin(a)));
    }
}

inline Style MakeStyle(Rgba color, float width) {
    const float h = width * 0.5f;
    Style s;
    s.hi = h >= 0.5f ? h - 0.5f : 0.f;
    s.ho = h + 0.5f;
    s.core = ScaleAlpha(color, h >= 0.5f ? 1.f : width);
    s.clear = Clear(color);
    s.step = ArcStep(s.ho);
    return s;
}

// The stroke body from a to b: offsets oa and ob are unit-ish side vectors at each end (the segment normal, or a shared
// miter vector). Three bands (fringe, core, fringe) of two triangles, or two bands when the core has no width.
inline void Band(std::vector<Vtx>& out, V2 a, V2 oa, V2 b, V2 ob, const Style& s) {
    const V2 a0 = a + oa * s.ho, a1 = a + oa * s.hi, a2 = a - oa * s.hi, a3 = a - oa * s.ho;
    const V2 b0 = b + ob * s.ho, b1 = b + ob * s.hi, b2 = b - ob * s.hi, b3 = b - ob * s.ho;
    const Rgba cc = s.core, cl = s.clear;
    if (s.hi > 0.f) {
        Vtx* w = Grow(out, 18);
        w[0] = {a0.x, a0.y, cl}; w[1] = {a1.x, a1.y, cc}; w[2] = {b1.x, b1.y, cc};
        w[3] = {a0.x, a0.y, cl}; w[4] = {b1.x, b1.y, cc}; w[5] = {b0.x, b0.y, cl};
        w[6] = {a1.x, a1.y, cc}; w[7] = {a2.x, a2.y, cc}; w[8] = {b2.x, b2.y, cc};
        w[9] = {a1.x, a1.y, cc}; w[10] = {b2.x, b2.y, cc}; w[11] = {b1.x, b1.y, cc};
        w[12] = {a2.x, a2.y, cc}; w[13] = {a3.x, a3.y, cl}; w[14] = {b3.x, b3.y, cl};
        w[15] = {a2.x, a2.y, cc}; w[16] = {b3.x, b3.y, cl}; w[17] = {b2.x, b2.y, cc};
    } else {
        Vtx* w = Grow(out, 12);
        w[0] = {a0.x, a0.y, cl}; w[1] = {a1.x, a1.y, cc}; w[2] = {b1.x, b1.y, cc};
        w[3] = {a0.x, a0.y, cl}; w[4] = {b1.x, b1.y, cc}; w[5] = {b0.x, b0.y, cl};
        w[6] = {a2.x, a2.y, cc}; w[7] = {a3.x, a3.y, cl}; w[8] = {b3.x, b3.y, cl};
        w[9] = {a2.x, a2.y, cc}; w[10] = {b3.x, b3.y, cl}; w[11] = {b2.x, b2.y, cc};
    }
}
}  // namespace detail

// One stroked polyline of `pts` (x, y pairs; non-finite and repeated points are skipped) appended to `out`. False (and
// `out` left partly filled) once out->size() passes `capVerts`.
inline bool AppendPolyline(std::vector<Vtx>& out, const float* pts, size_t count, Rgba color, float width, Join join,
                           Cap cap, bool closed, size_t capVerts = kMaxVertsPerMod) {
    using namespace detail;
    static thread_local std::vector<V2> P, nrm, off, u, dirs;
    static thread_local std::vector<char> stitch;
    P.clear();
    for (size_t i = 0; i < count; ++i) {
        const V2 p{pts[2 * i], pts[2 * i + 1]};
        if (!Finite(p)) continue;
        if (!P.empty() && std::fabs(p.x - P.back().x) < 1e-3f && std::fabs(p.y - P.back().y) < 1e-3f) continue;
        P.push_back(p);
    }
    if (closed && P.size() > 1 && std::fabs(P.front().x - P.back().x) < 1e-3f && std::fabs(P.front().y - P.back().y) < 1e-3f)
        P.pop_back();
    if (P.empty() || !(width > 0.f) || !std::isfinite(width)) return true;
    const Style s = MakeStyle(color, width);

    if (P.size() == 1) {  // a dot
        if (cap != Cap::Round || closed) return true;
        Arc(u, {1.f, 0.f}, 6.2831853f, s.step);
        Fan(out, P[0], u.data(), u.size(), s);
        return out.size() <= capVerts;
    }

    const size_t n = P.size();
    const bool loop = closed && n >= 3;
    const size_t segs = loop ? n : n - 1;
    nrm.resize(segs);
    dirs.resize(segs);
    for (size_t i = 0; i < segs; ++i) {
        V2 d = P[(i + 1) % n] - P[i];
        d = d * (1.f / std::sqrt(Dot(d, d)));
        dirs[i] = d;
        nrm[i] = {-d.y, d.x};
    }
    // Per vertex: stitched (shared miter offset) or not. cos(kStitchTurn) bounds the dot product of the two directions.
    off.resize(n);
    stitch.assign(n, 0);
    constexpr float kStitchDot = 0.93937f;  // cos(0.35)
    static_assert(kStitchTurn > 0.349f && kStitchTurn < 0.351f, "kStitchDot is cos(kStitchTurn)");
    for (size_t v = 0; v < n; ++v) {
        if (!loop && (v == 0 || v == n - 1)) continue;
        const size_t a = v == 0 ? segs - 1 : v - 1, b = v % segs;
        const float dt = Dot(dirs[a], dirs[b]);
        if (dt <= kStitchDot) continue;
        off[v] = (nrm[a] + nrm[b]) * (1.f / (1.f + dt));  // the miter vector: (n_a + n_b) / (1 + cos turn)
        stitch[v] = 1;
    }

    for (size_t i = 0; i < segs; ++i) {
        const size_t va = i, vb = (i + 1) % n;
        const V2 oa = stitch[va] ? off[va] : nrm[i], ob = stitch[vb] ? off[vb] : nrm[i];
        const V2 a = P[va], b = P[vb];
        Band(out, a, oa, b, ob, s);
        if (out.size() > capVerts) return false;
    }

    // Joins of the unstitched vertices.
    for (size_t v = 0; v < n; ++v) {
        if ((!loop && (v == 0 || v == n - 1)) || stitch[v]) continue;
        const size_t a = v == 0 ? segs - 1 : v - 1, b = v % segs;
        const float cr = Cross(dirs[a], dirs[b]), dt = Dot(dirs[a], dirs[b]);
        const float phi = std::atan2(std::fabs(cr), dt);
        const float so = cr > 0.f ? -1.f : 1.f;  // the outer side is the side of so * normal
        const V2 A = nrm[a] * so, B = nrm[b] * so;
        const float sweep = cr > 0.f ? phi : -phi;
        if (join == Join::Round) {
            Arc(u, A, sweep, s.step);
            Fan(out, P[v], u.data(), u.size(), s);
        } else {
            const float cosHalf = std::cos(phi * 0.5f);
            if (join == Join::Miter && cosHalf >= 1.f / kMiterLimit) {
                const V2 m = A + B;
                const V2 tip = m * (2.f / Dot(m, m));
                const V2 fan[3] = {A, tip, B};
                Fan(out, P[v], fan, 3, s);
            } else {
                const V2 fan[2] = {A, B};
                Fan(out, P[v], fan, 2, s);
            }
        }
        if (out.size() > capVerts) return false;
    }

    // Round caps.
    if (!loop && cap == Cap::Round) {
        const float half = 3.14159265f;
        Arc(u, nrm[0], half, s.step);
        Fan(out, P[0], u.data(), u.size(), s);
        Arc(u, nrm[segs - 1] * -1.f, half, s.step);
        Fan(out, P[n - 1], u.data(), u.size(), s);
    }
    return out.size() <= capVerts;
}

// Independent segments (x0, y0, x1, y1 each), butt caps. Zero-length and non-finite segments are skipped.
inline bool AppendSegments(std::vector<Vtx>& out, const float* segs, size_t count, Rgba color, float width,
                           size_t capVerts = kMaxVertsPerMod) {
    using namespace detail;
    if (!(width > 0.f) || !std::isfinite(width)) return true;
    const Style s = MakeStyle(color, width);
    for (size_t i = 0; i < count; ++i) {
        const V2 a{segs[4 * i], segs[4 * i + 1]}, b{segs[4 * i + 2], segs[4 * i + 3]};
        const V2 d = b - a;
        const float len2 = Dot(d, d);
        if (!(len2 > 1e-6f) || !std::isfinite(len2)) continue;  // also catches NaN and infinity
        const float inv = 1.f / std::sqrt(len2);
        const V2 n{-d.y * inv, d.x * inv};
        Band(out, a, n, b, n, s);
        if (out.size() > capVerts) return false;
    }
    return true;
}

// One rectangle: the fill, then (outline alpha > 0 and ow > 0) a border of width ow drawn inside it, so the fill is
// inset and never overlaps it. Coordinates in either order; non-finite rectangles are skipped.
inline void AppendRect(std::vector<Vtx>& out, float x0, float y0, float x1, float y1, Rgba fill, Rgba outline, float ow) {
    using namespace detail;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return;
    if (x1 < x0) std::swap(x0, x1);
    if (y1 < y0) std::swap(y0, y1);
    auto box = [&](float ax, float ay, float bx, float by, Rgba c) {
        if (!(bx > ax) || !(by > ay) || (c >> 24) == 0) return;
        Quad(out, {ax, ay}, c, {bx, ay}, c, {bx, by}, c, {ax, by}, c);
    };
    if ((outline >> 24) == 0 || !(ow > 0.f)) {
        box(x0, y0, x1, y1, fill);
        return;
    }
    if (2.f * ow >= std::min(x1 - x0, y1 - y0)) {
        box(x0, y0, x1, y1, outline);
        return;
    }
    box(x0 + ow, y0 + ow, x1 - ow, y1 - ow, fill);
    box(x0, y0, x1, y0 + ow, outline);
    box(x0, y1 - ow, x1, y1, outline);
    box(x0, y0 + ow, x0 + ow, y1 - ow, outline);
    box(x1 - ow, y0 + ow, x1, y1 - ow, outline);
}

// A triangle with a colour per vertex; skipped when any coordinate is not finite.
inline void AppendTri(std::vector<Vtx>& out, const Vtx& a, const Vtx& b, const Vtx& c) {
    for (const Vtx* v : {&a, &b, &c})
        if (!std::isfinite(v->x) || !std::isfinite(v->y)) return;
    out.push_back(a);
    out.push_back(b);
    out.push_back(c);
}

}  // namespace melange::mirage::drawbatch
