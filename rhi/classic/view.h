// The camera of the classic mode, as numbers (docs\classic\DESIGN.md). No Windows, no game: tested by view_test.cpp.
//
// It looks at a point (the player's middle) from far away through a long lens, so that lines hardly converge, as in a parallel
// projection, while the game's culling, shadows, DLSS and ray tracing go on seeing an ordinary perspective camera.
// World: x east, y north, z up, units (about 70 to the metre). Heading: clockwise from north, as the game counts.
#pragma once
#include "hexgrid.h"
namespace view {
using hexes::V3;
static const float kRad = 0.01745329252f;
inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 a, float f) { return { a.x * f, a.y * f, a.z * f }; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float Turn(float a) { a = std::fmod(a, 360.f); return a < 0 ? a + 360 : a; }
inline float Between(float a, float b) { a = Turn(b - a); return a > 180 ? a - 360 : a; }   // the short way from a to b
struct Pose { V3 at, forward, right, up; float fov, aspect; };   // fov: degrees, side to side
struct Ray { V3 from, dir; };
inline Pose Place(V3 target, float heading, float down, float fov, float width, float aspect)   // down: degrees below the horizon; width: units seen side to side at the target
{
    const float h = heading * kRad, d = down * kRad, sh = std::sin(h), ch = std::cos(h), sd = std::sin(d), cd = std::cos(d); Pose p; p.fov = fov; p.aspect = aspect;
    p.forward = { sh * cd, ch * cd, -sd }; p.right = { ch, -sh, 0 }; p.up = { sh * sd, ch * sd, cd }; p.at = target - p.forward * (width / 2 / std::tan(fov * kRad / 2)); return p;
}
// Screen: 0..1 from the left and from the top.
inline Ray Through(const Pose& p, float sx, float sy) { const float t = std::tan(p.fov * kRad / 2), x = (2 * sx - 1) * t, y = (1 - 2 * sy) * t / p.aspect; V3 d = p.forward + p.right * x + p.up * y; return { p.at, d * (1 / std::sqrt(Dot(d, d))) }; }
inline bool Seen(const Pose& p, V3 w, float& sx, float& sy, float* depth = nullptr) { const V3 d = w - p.at; const float z = Dot(d, p.forward), t = std::tan(p.fov * kRad / 2); if (depth) *depth = z; if (z <= 1) return false; sx = 0.5f + 0.5f * Dot(d, p.right) / (z * t); sy = 0.5f - 0.5f * Dot(d, p.up) * p.aspect / (z * t); return sx >= 0 && sx <= 1 && sy >= 0 && sy <= 1; }
inline bool OnLevel(const Ray& r, float z, V3& hit) { if (std::fabs(r.dir.z) < 1e-5f) return false; const float t = (z - r.from.z) / r.dir.z; if (t < 0) return false; hit = r.from + r.dir * t; return true; }
// The node under the mouse. A flat plane is not enough on slopes and stairs: walk down the ray, highest first, but nothing above `ceiling` (what is cut away cannot be clicked).
inline int Under(const hexes::Grid& g, const Ray& r, float ceiling, float floor)
{
    if (r.dir.z > -0.05f) return -1; const float step = g.layout.size * 0.25f / std::max(0.05f, std::sqrt(1 - r.dir.z * r.dir.z)); V3 a, b; if (!OnLevel(r, ceiling, a) || !OnLevel(r, floor, b)) return -1; const V3 d = b - a; const float l = std::sqrt(Dot(d, d)); const int n = (int)(l / step) + 1; int near_ = -1; float gap = 24;
    for (int i = 0; i <= n; ++i) { const V3 p = a + d * ((float)i / n); for (int k = g.First(g.layout.At(p.x, p.y)); k >= 0; k = g.nodes[k].next) { const auto& o = g.nodes[k]; if (p.z <= o.high + 4 && p.z >= o.low - 4 - step) return k; const float e = p.z > o.high ? p.z - o.high : o.low - p.z; if (e < gap) { gap = e; near_ = k; } } }
    return near_;
}
// Moves towards what is asked for, the same at every frame rate; never past it.
struct Eased { float now = 0, want = 0; void Set(float v) { now = want = v; } void Move(float dt, float seconds) { now += (want - now) * (1 - std::exp(-dt * 3 / seconds)); } void MoveTurn(float dt, float seconds) { now = Turn(now + Between(now, want) * (1 - std::exp(-dt * 3 / seconds))); } };
}   // namespace view
