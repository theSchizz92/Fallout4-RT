// The triangles of one model, for exact answers of the cutaway by placed objects (docs\classic\DESIGN.md, section 3): does this line meet it, is there anything of it in this
// box, from where to where does it reach in this column. The 8 x 8 x 8 cells of CutShape are too coarse for what is large: of a monument 3,262 units high a cell is 400 high and
// 70 wide, and lines that pass beside it were said to meet it.
// One form serves every copy of its model, at any size and turn: its places are parts of its own box, -1 to 1 along each side. It is made once, away from the game's thread, never
// changed and never freed (CutForms keeps them by what is in them).
// No Windows, no game: tested by cutform_test.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
struct CutForm
{
    static constexpr float kOne = 32767;                 // the box's side in whole numbers: 0.06 units of something 4,000 long
    struct Tri { short p[3][3]; };
    struct Node { short lo[3], hi[3]; int at, n; };      // n > 0: a leaf, triangles at .. at + n; 0: its two halves are the next node and node at
    std::vector<Tri> tri; std::vector<Node> node; uint64_t name = 0; float half[3] = {};   // name: made of what is in it, in any order; half: of the box it was made for
    unsigned long long bit[8] = {};                      // the same as cells: every cell that a triangle reaches into (CutShape)
    std::vector<uint64_t> soft; bool told = false;       // soft: a bit a triangle, set for one with holes in its picture (leaves, a fence of wire); empty: none has. told: that is known; else nobody has said
    bool Soft(int i) const { return !soft.empty() && (soft[i >> 6] >> (i & 63) & 1); }
    size_t Bytes() const { return sizeof(*this) + tri.capacity() * sizeof(Tri) + node.capacity() * sizeof(Node) + soft.capacity() * 8; }

    static uint64_t Mix(uint64_t h, const void* p, size_t n) { const unsigned char* c = static_cast<const unsigned char*>(p); for (; n >= 8; c += 8, n -= 8) { uint64_t v; memcpy(&v, c, 8); h = (h ^ v) * 0x9e3779b97f4a7c15ull; h ^= h >> 32; } uint64_t v = 0; memcpy(&v, c, n); h = (h ^ v ^ (uint64_t)n << 56) * 0x9e3779b97f4a7c15ull; return h ^ h >> 29; }

    // v: places, three floats each, in the box's own directions; t: three numbers a triangle. Null: nothing in it
    static std::unique_ptr<CutForm> Make(const float* v, size_t nv, const unsigned* t, size_t nt, const float* mid, const float* half_, const std::vector<unsigned char>* leaf_ = nullptr)   // leaf_: see Finish
    {
        auto f = std::make_unique<CutForm>(); f->tri.reserve(nt); std::vector<unsigned char> leaf; float to[3]; for (int k = 0; k < 3; ++k) { f->half[k] = half_[k]; to[k] = half_[k] > 0.01f ? kOne / half_[k] : 0; }
        for (size_t i = 0; i < nt; ++i) { Tri q; bool ok = true; for (int c = 0; c < 3 && ok; ++c) { const unsigned e = t[i * 3 + c]; ok = e < nv; for (int k = 0; k < 3 && ok; ++k) { const float x = (v[e * 3 + k] - mid[k]) * to[k]; ok = std::fabs(x) < 1e9f; q.p[c][k] = ok ? (short)std::lround((std::min)(kOne, (std::max)(-kOne, x))) : 0; } } if (ok) { f->tri.push_back(q); if (leaf_) leaf.push_back((*leaf_)[i]); } }
        return Finish(std::move(f), leaf_ ? &leaf : nullptr);
    }
    static std::unique_ptr<CutForm> Finish(std::unique_ptr<CutForm> f, const std::vector<unsigned char>* leaf = nullptr)   // its tree, its cells and its name, from its triangles. leaf: one for each triangle: has it holes; null: not known
    {
        if (!f || f->tri.empty()) return nullptr; f->tri.shrink_to_fit(); uint64_t sum = f->tri.size(); for (const Tri& q : f->tri) sum += Mix(0x51ab1e, &q, sizeof q); std::vector<Tri> of; const auto less = [](const Tri& a, const Tri& b) { return memcmp(&a, &b, sizeof a) < 0; };
        f->told = leaf && leaf->size() == f->tri.size(); if (f->told) { for (size_t i = 0; i < f->tri.size(); ++i) if ((*leaf)[i]) { of.push_back(f->tri[i]); sum += Mix(0x1eaf, &f->tri[i], sizeof(Tri)); } sum = Mix(sum, "told", 4); std::sort(of.begin(), of.end(), less); }
        f->name = sum | 1; f->node.reserve(f->tri.size() / 2 + 2); f->Split(0, (int)f->tri.size()); f->node.shrink_to_fit(); f->Cells(); f->soft.clear(); if (!of.empty()) { f->soft.assign((f->tri.size() + 63) / 64, 0); for (size_t i = 0; i < f->tri.size(); ++i) if (std::binary_search(of.begin(), of.end(), f->tri[i], less)) f->soft[i >> 6] |= 1ull << (i & 63); } return f;
    }
    std::unique_ptr<CutForm> Told(bool leaves) const   // the same one, of which it is known now whether it has holes all over or none
    {
        auto f = std::make_unique<CutForm>(*this); f->told = true; f->name = Mix(name, leaves ? "leaf" : "bark", 4) | 1; f->soft.clear(); if (leaves) f->soft.assign((tri.size() + 63) / 64, ~0ull); return f;
    }

    // ---- lines ----
    // Every place where the line from a to b meets a triangle (either side of it), until say(part of the way) answers true. a, b: in the box's whole numbers, best cut to the box before. what: 1 only the solid ones, 2 only those with holes, 3 all.
    // side: 0 either; 1 only those whose front is seen from b, for a box with right-handed axes, -1 for one with left-handed ones: those are the ones a picture taken from there shows. What has holes is drawn from both sides
    template <class F> bool Meets(const float* a, const float* b, const F& say, int what = 3, int side = 0) const
    {
        const float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }; int stack[64], top = 0; stack[top++] = 0; if (node.empty()) return false;
        while (top) { const int at = stack[--top]; const Node& n = node[at]; float t0 = -0.001f, t1 = 1.001f; bool in = true; for (int k = 0; k < 3 && in; ++k) { const float lo = n.lo[k] - 2.f, hi = n.hi[k] + 2.f; if (std::fabs(d[k]) < 1e-2f) { in = a[k] >= lo && a[k] <= hi; continue; } float x = (lo - a[k]) / d[k], y = (hi - a[k]) / d[k]; if (x > y) std::swap(x, y); t0 = (std::max)(t0, x); t1 = (std::min)(t1, y); in = t0 <= t1; }
            if (!in) continue; if (!n.n) { stack[top++] = n.at; stack[top++] = at + 1; continue; } for (int i = n.at; i < n.at + n.n; ++i) { if (what != 3 && !(what >> (int)Soft(i) & 1)) continue; float t; double det; if (One(tri[i], a, d, t, &det) && !(side && det * side > 0 && !Soft(i)) && say(t)) return true; } }
        return false;
    }
    static bool One(const Tri& q, const float* a, const float* d, float& at, double* of = nullptr)   // of: less than 0: d comes out of its front
    {
        double e[3], g[3], s[3]; for (int k = 0; k < 3; ++k) { e[k] = q.p[1][k] - q.p[0][k]; g[k] = q.p[2][k] - q.p[0][k]; s[k] = (double)a[k] - q.p[0][k]; }
        const double p[3] = { d[1] * g[2] - d[2] * g[1], d[2] * g[0] - d[0] * g[2], d[0] * g[1] - d[1] * g[0] }, det = e[0] * p[0] + e[1] * p[1] + e[2] * p[2]; if (of) *of = det; if (std::fabs(det) < 1e-3) return false; const double u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) / det; if (u < -1e-4 || u > 1.0001) return false;
        const double r[3] = { s[1] * e[2] - s[2] * e[1], s[2] * e[0] - s[0] * e[2], s[0] * e[1] - s[1] * e[0] }, v = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / det; if (v < -1e-4 || u + v > 1.0001) return false; const double t = (g[0] * r[0] + g[1] * r[1] + g[2] * r[2]) / det; at = (float)t; return t >= -0.001 && t <= 1.001;
    }

    // ---- boxes ----
    bool In(const float* lo, const float* hi) const   // does a triangle reach into this box
    {
        if (node.empty()) return false; int stack[64], top = 0; stack[top++] = 0; while (top) { const int at = stack[--top]; const Node& n = node[at]; if (n.lo[0] > hi[0] || n.hi[0] < lo[0] || n.lo[1] > hi[1] || n.hi[1] < lo[1] || n.lo[2] > hi[2] || n.hi[2] < lo[2]) continue; if (!n.n) { stack[top++] = n.at; stack[top++] = at + 1; continue; } for (int i = n.at; i < n.at + n.n; ++i) if (Cuts(tri[i], lo, hi)) return true; } return false;
    }
    static bool Cuts(const Tri& q, const float* lo, const float* hi)   // a triangle and a box: apart along none of the thirteen directions
    {
        float p[3][3], h[3]; for (int k = 0; k < 3; ++k) { const float m = (lo[k] + hi[k]) / 2; h[k] = (hi[k] - lo[k]) / 2; for (int c = 0; c < 3; ++c) p[c][k] = q.p[c][k] - m; if ((std::min)({ p[0][k], p[1][k], p[2][k] }) > h[k] || (std::max)({ p[0][k], p[1][k], p[2][k] }) < -h[k]) return false; }
        double e[3][3]; for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) e[c][k] = (double)p[(c + 1) % 3][k] - p[c][k];
        const double n[3] = { e[0][1] * e[1][2] - e[0][2] * e[1][1], e[0][2] * e[1][0] - e[0][0] * e[1][2], e[0][0] * e[1][1] - e[0][1] * e[1][0] }; if (std::fabs(n[0] * p[0][0] + n[1] * p[0][1] + n[2] * p[0][2]) > std::fabs(n[0]) * h[0] + std::fabs(n[1]) * h[1] + std::fabs(n[2]) * h[2]) return false;
        for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) { const int a = (k + 1) % 3, b = (k + 2) % 3; const double x = -e[c][b], y = e[c][a], u = x * p[c][a] + y * p[c][b], w = x * p[(c + 2) % 3][a] + y * p[(c + 2) % 3][b], r = std::fabs(x) * h[a] + std::fabs(y) * h[b]; if ((std::min)(u, w) > r || (std::max)(u, w) < -r) return false; }
        return true;
    }

    // ---- columns, and how far it reaches ----
    // From where to where along side u it reaches inside the column lo .. hi of the sides a and b. False: nothing there
    bool Column(int a, int b, int u, const float* lo, const float* hi, float& low, float& high) const
    {
        low = 1e9f; high = -1e9f; if (node.empty()) return false; int stack[64], top = 0; stack[top++] = 0;
        while (top) { const int at = stack[--top]; const Node& n = node[at]; if (n.lo[a] > hi[0] || n.hi[a] < lo[0] || n.lo[b] > hi[1] || n.hi[b] < lo[1] || (n.lo[u] >= low && n.hi[u] <= high)) continue; if (!n.n) { stack[top++] = n.at; stack[top++] = at + 1; continue; }
            for (int i = n.at; i < n.at + n.n; ++i) { float p[2][9][3]; int m = 3, w = 0; for (int c = 0; c < 3; ++c) { p[0][c][0] = tri[i].p[c][a]; p[0][c][1] = tri[i].p[c][b]; p[0][c][2] = tri[i].p[c][u]; }
                for (int side = 0; side < 4 && m; ++side) { const int k = side >> 1; const float s = side & 1 ? -1.f : 1.f, edge = side & 1 ? -hi[k] : lo[k]; int o = 0; for (int c = 0; c < m; ++c) { const float* const x = p[w][c]; const float* const y = p[w][(c + 1) % m]; const float dx = x[k] * s - edge, dy = y[k] * s - edge; if (dx >= 0) { memcpy(p[1 - w][o++], x, 12); } if ((dx >= 0) != (dy >= 0)) { const float t = dx / (dx - dy); for (int e = 0; e < 3; ++e) p[1 - w][o][e] = x[e] + (y[e] - x[e]) * t; ++o; } } m = o; w = 1 - w; }
                for (int c = 0; c < m; ++c) { low = (std::min)(low, p[w][c][2]); high = (std::max)(high, p[w][c][2]); } } }
        return low <= high;
    }
    float Far(const float* d) const   // the largest value of place x d
    {
        float best = -1e30f; if (node.empty()) return best; int stack[64], top = 0; stack[top++] = 0;
        while (top) { const int at = stack[--top]; const Node& n = node[at]; float most = 0; for (int k = 0; k < 3; ++k) most += d[k] * (d[k] > 0 ? n.hi[k] : n.lo[k]); if (most <= best) continue; if (!n.n) { stack[top++] = n.at; stack[top++] = at + 1; continue; } for (int i = n.at; i < n.at + n.n; ++i) for (const auto& p : tri[i].p) best = (std::max)(best, p[0] * d[0] + p[1] * d[1] + p[2] * d[2]); }
        return best;
    }

    // Its triangles inside another box: along the sides of that box (whole numbers again), place = at + turn x own place
    void Into(std::vector<Tri>& out, const float* at, const float turn[3][3]) const { for (const Tri& q : tri) { Tri r; for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) r.p[c][k] = (short)std::lround((std::min)(kOne, (std::max)(-kOne, at[k] + turn[k][0] * q.p[c][0] + turn[k][1] * q.p[c][1] + turn[k][2] * q.p[c][2]))); out.push_back(r); } }

private:
    void Split(int from, int to)
    {
        const int me = (int)node.size(); node.push_back({}); Node n; for (int k = 0; k < 3; ++k) { n.lo[k] = 32767; n.hi[k] = -32767; } int lo[3] = { 1 << 30, 1 << 30, 1 << 30 }, hi[3] = { -(1 << 30), -(1 << 30), -(1 << 30) };
        for (int i = from; i < to; ++i) for (int k = 0; k < 3; ++k) { const short a = tri[i].p[0][k], b = tri[i].p[1][k], c = tri[i].p[2][k]; n.lo[k] = (std::min)({ n.lo[k], a, b, c }); n.hi[k] = (std::max)({ n.hi[k], a, b, c }); const int s = (int)a + b + c; lo[k] = (std::min)(lo[k], s); hi[k] = (std::max)(hi[k], s); }
        n.at = from; n.n = to - from; if (n.n > 4) {
            int k = 0; for (int q = 1; q < 3; ++q) if ((hi[q] - lo[q]) * half[q] > (hi[k] - lo[k]) * half[k]) k = q; const int mid = (from + to) / 2; std::nth_element(tri.begin() + from, tri.begin() + mid, tri.begin() + to, [&](const Tri& x, const Tri& y) { return (int)x.p[0][k] + x.p[1][k] + x.p[2][k] < (int)y.p[0][k] + y.p[1][k] + y.p[2][k]; });
            Split(from, mid); n.at = (int)node.size(); n.n = 0; Split(mid, to); }
        node[me] = n;
    }
    void Cells()
    {
        const float s = kOne / 4; for (const Tri& q : tri) { int a[3], b[3]; for (int k = 0; k < 3; ++k) { const float lo = ((std::min)({ q.p[0][k], q.p[1][k], q.p[2][k] }) + kOne) / s, hi = ((std::max)({ q.p[0][k], q.p[1][k], q.p[2][k] }) + kOne) / s; a[k] = (std::min)(7, (std::max)(0, (int)std::floor(lo + 1e-3f))); b[k] = (std::min)(7, (std::max)(a[k], (int)std::ceil(hi - 1e-3f) - 1)); }
            const bool one = (a[0] != b[0]) + (a[1] != b[1]) + (a[2] != b[2]) <= 1; for (int z = a[2]; z <= b[2]; ++z) for (int y = a[1]; y <= b[1]; ++y) for (int x = a[0]; x <= b[0]; ++x) { if (bit[z] >> (y * 8 + x) & 1) continue; const float lo[3] = { x * s - kOne, y * s - kOne, z * s - kOne }, hi[3] = { lo[0] + s, lo[1] + s, lo[2] + s }; if (one || Cuts(q, lo, hi)) bit[z] |= 1ull << (y * 8 + x); } }
    }
};
// All forms there are, for as long as the program runs: by the name of what is in them, and those of placed objects that are drawn by several meshes by the names and places of their parts
struct CutForms
{
    std::mutex lock; std::unordered_map<uint64_t, std::unique_ptr<CutForm>> by; size_t bytes = 0, triangles = 0;
    static CutForms& All() { static CutForms a; return a; }
    const CutForm* Find(uint64_t key) { std::lock_guard<std::mutex> l(lock); const auto e = by.find(key); return e == by.end() ? nullptr : e->second.get(); }
    const CutForm* Keep(uint64_t key, std::unique_ptr<CutForm> f) { if (!f) return nullptr; std::lock_guard<std::mutex> l(lock); auto& e = by[key]; if (!e) { bytes += f->Bytes(); triangles += f->tri.size(); e = std::move(f); } return e.get(); }   // (somebody else may have been first: then his)
};
