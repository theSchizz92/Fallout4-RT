// The triangles of a single reference (one the game has not merged into a big mesh): its shapes, as they stand in the reference's own space, put together to one form (cutform.h) with a box of its own.
// No Windows, no game: tested by singles_test.cpp. What reads the game's memory: singles.inl.
#pragma once
#include "cutform.h"
namespace singles {
struct Raw { std::vector<unsigned char> v; unsigned n = 0; bool full = false, leaf = false; float at[12] = {}; std::vector<unsigned short> t; };   // one shape: n vertices of 12 bytes (full: floats) or 8 (halves); leaf: its picture has holes; at: where it stands in the reference's own space, three rows of four

inline float Half(unsigned short h) { const unsigned e = h >> 10 & 31, m = h & 1023; const float s = h & 0x8000 ? -1.f : 1.f; return e == 31 ? s * 1e30f : e ? s * std::ldexp((float)(1024 + m), (int)e - 25) : s * std::ldexp((float)m, -24); }
// The game's transforms: a place p of the shape is at (r0 p.x + r1 p.y + r2 p.z) * scale + place, with the rows at 0, 4 and 8, the place at 12 and the scale at 15. at: the shape's in the root's
inline bool Relative(const float* shape, const float* root, float* at)
{
    if (!(std::fabs(root[15]) > 1e-4f)) return false; for (int k = 0; k < 3; ++k) { const float* const a = root + k * 4; for (int j = 0; j < 3; ++j) at[k * 4 + j] = (shape[j * 4] * a[0] + shape[j * 4 + 1] * a[1] + shape[j * 4 + 2] * a[2]) * shape[15] / root[15]; const float d[3] = { shape[12] - root[12], shape[13] - root[13], shape[14] - root[14] }; at[k * 4 + 3] = (d[0] * a[0] + d[1] * a[1] + d[2] * a[2]) / root[15]; }
    for (int k = 0; k < 12; ++k) if (!(std::fabs(at[k]) < 1e6f)) return false; return true;
}
inline bool Moved(const float* a, const float* b) { for (int k = 0; k < 12; ++k) if (std::fabs(a[k] - b[k]) > (k % 4 == 3 ? 1.f : 0.02f)) return true; return false; }   // more than the numbers of far places shake
// The name of what is read: the same for every copy of a model that stands with its parts alike, whatever its place, turn and size
inline uint64_t Name(const std::vector<Raw>& s)
{
    uint64_t h = s.size(); for (const Raw& r : s) { int w[14]; for (int k = 0; k < 12; ++k) w[k] = (int)std::lround(r.at[k] * (k % 4 == 3 ? 8 : 256)); w[12] = (int)r.n; w[13] = r.leaf * 2 + r.full; h = CutForm::Mix(h, w, sizeof w); h = CutForm::Mix(h, r.v.data(), r.v.size()); h = CutForm::Mix(h, r.t.data(), r.t.size() * 2); } return h;
}
// The form and its box (mid, half) in the reference's own space. Null: no triangle in it, or places that are none
inline std::unique_ptr<CutForm> Make(const std::vector<Raw>& s, float* mid, float* half)
{
    std::vector<float> v; std::vector<unsigned> t; std::vector<unsigned char> leaf; float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (const Raw& r : s) { const unsigned first = (unsigned)(v.size() / 3), take = r.full ? 12 : 8; if (r.v.size() < (size_t)r.n * take) return nullptr;
        for (unsigned i = 0; i < r.n; ++i) { float p[3]; if (r.full) memcpy(p, r.v.data() + (size_t)i * 12, 12); else { unsigned short h[3]; memcpy(h, r.v.data() + (size_t)i * 8, 6); for (int k = 0; k < 3; ++k) p[k] = Half(h[k]); } for (int k = 0; k < 3; ++k) { const float x = r.at[k * 4] * p[0] + r.at[k * 4 + 1] * p[1] + r.at[k * 4 + 2] * p[2] + r.at[k * 4 + 3]; if (!(std::fabs(x) < 1e6f)) return nullptr; v.push_back(x); } }
        for (size_t i = 0; i + 2 < r.t.size(); i += 3) { if (r.t[i] >= r.n || r.t[i + 1] >= r.n || r.t[i + 2] >= r.n) return nullptr; for (int c = 0; c < 3; ++c) { const unsigned e = first + r.t[i + c]; t.push_back(e); for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], v[e * 3 + k]); hi[k] = (std::max)(hi[k], v[e * 3 + k]); } } leaf.push_back(r.leaf); } }   // (the box of what is drawn: some vertices belong to no triangle)
    if (t.empty()) return nullptr; for (int k = 0; k < 3; ++k) { mid[k] = (lo[k] + hi[k]) / 2; half[k] = (hi[k] - lo[k]) / 2; } return CutForm::Make(v.data(), v.size() / 3, t.data(), t.size() / 3, mid, half, &leaf);
}
}
