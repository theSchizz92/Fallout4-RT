// Outside, a house that hides him is drawn up to the ground line of the wall nearest to him. No Windows, no game: objplan_test.cpp.
// The cut is the plane through that line and the eye. Seen from the eye it has no face: under the line the picture is the one of the whole house, above it that of the house gone. He stands beyond the line, so it can never cover him
//   Side   an outer wall at the ground (houseline.h makes them)
//   Rows   for the feet and the eye of a frame: at most kRows planes through the eye. What is under all of them stays
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
namespace housecut {
struct Side { float n[2] = {}, d = 0, from = 0, to = 0, foot = 0; };   // n: level, one long, out of the house: p is outside when n * p > d. from, to: its ends along (-n.y, n.x). foot: how high the ground is there
static const int kRows = 4; static const float kIn = 600;   // so far inside of a wall he may be, on its doorstep, in a niche, under an arch, and it gives the line all the same, right at his feet: it is over nothing of him either
static const float kYield = 2;   // the line of a wall farther from him than the nearest lies so many times the difference farther out: at a corner it comes in without a step
struct Row { float x = 0, y = 0; };   // the plane: eye.z + x * (p.x - eye.x) + y * (p.y - eye.y)

inline float Out(const Side& s, const float p[3]) { return s.n[0] * p[0] + s.n[1] * p[1] - s.d; }
inline bool Away(const Side& s, const float eye[3]) { return Out(s, eye) < -64; }   // its outside is not seen from the eye
inline bool Before(const Side& s, const float feet[3], const float eye[3]) { return Away(s, eye) && Out(s, feet) - Out(s, eye) > 0.15f * std::hypot(eye[0] - feet[0], eye[1] - feet[1]); }   // ... nor is the wall seen on edge: its line would run away from him into the picture
inline float Far(const Side& s, const float p[3]) { const float a = s.n[0] * p[1] - s.n[1] * p[0], b = std::max(std::max(0.f, s.from - a), a - s.to); return std::hypot(Out(s, p), b); }
inline float Near(const Side& s, const float p[3]) { return Far(s, p) + 2 * std::max(0.f, -Out(s, p)); }   // for the choice: rather one that he is outside of
// The nearest wall that he is outside of, by `least` at the least; -1: none
inline int Nearest(const std::vector<Side>& s, const float feet[3], const float eye[3], float least) { int best = -1; float d = 1e9f; for (size_t k = 0; k < s.size(); ++k) if (Before(s[k], feet, eye) && Out(s[k], feet) >= least) if (const float f = Near(s[k], feet); f < d) { d = f; best = (int)k; } return best; }
inline int Rows(const std::vector<Side>& s, const float feet[3], const float eye[3], Row row[kRows])
{
    int best = Nearest(s, feet, eye, -kIn); if (best < 0) for (size_t k = 0; k < s.size(); ++k) if (Before(s[k], feet, eye) && (best < 0 || Out(s[k], feet) > Out(s[best], feet))) best = (int)k;   // (between two plans he has gone a step into it)
    if (best < 0) return 0; struct One { float by; int k; }; std::vector<One> v; const float near_ = Far(s[best], feet); for (size_t k = 0; k < s.size(); ++k) if (Before(s[k], feet, eye)) v.push_back({ (int)k == best ? -1.f : std::max(0.f, Far(s[k], feet) - near_), (int)k });
    std::sort(v.begin(), v.end(), [](const One& a, const One& b) { return a.by < b.by || (a.by == b.by && a.k < b.k); }); int n = 0;
    for (const One& o : v) { if (n == kRows) break; const Side& w = s[o.k]; const float d = o.k == best ? std::min(w.d, w.n[0] * feet[0] + w.n[1] * feet[1]) : w.d + kYield * std::max(0.f, o.by), deep = std::max(64.f, d - (w.n[0] * eye[0] + w.n[1] * eye[1])), k = std::max(0.f, w.n[0] * feet[0] + w.n[1] * feet[1] - d) / deep, foot = o.k == best ? std::min(w.foot, (feet[2] + eye[2] * k) / (1 + k)) : w.foot, g = -(eye[2] - foot) / deep; /* (where the ground rises to the house the line is as low as it has to be for his feet) */ row[n++] = { w.n[0] * g, w.n[1] * g }; }
    return n;
}
inline float Ends(const Row* row, int n, const float eye[3], float x, float y) { float h = n ? 1e9f : -1e30f; for (int k = 0; k < n; ++k) h = std::min(h, eye[2] + row[k].x * (x - eye[0]) + row[k].y * (y - eye[1])); return h; }   // so high it stands at that place; no rows: nothing of it
}
