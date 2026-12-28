// Single things in a true interior that go although the heights leave them (docs\classic\DESIGN.md, section 3): what stands on ground of his own level and hides him, and what
// hangs from something that is cut away. The heights themselves are inplan.h's.
// No Windows, no game: tested by inplan_test.cpp over the interiors of an installed game; the game side is roomthings.inl.
//
// What touches what is worked out once for an interior, when its things have arrived: every triangle is laid on a grid of kGrain units, and two things that share a place there, or have places side by side,
// touch. Of each pair only the lowest touch in every cell of 32 is kept, for a cut takes away what is over a height that each cell has for itself: a touch counts as long as it lies under it.
// So for any heights the question "does it still hang together with ground somebody can stand on" is a walk over those touches.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <vector>
#include "cutobj.h"
namespace inthings {
static const float kNone = 1e9f, kGone = -1e30f;
static const float kGrain = 8;                              // two things nearer than this touch, whatever the grid; farther than twice this never
static const float kClose = 24;                             // and what is nearer than this to something that stays is not said to hang in the air: nobody could tell
static const float kFront = 0.2f;                            // of what can be seen of a thing so much shows its front; a closed thing has a half
enum { kLargeCells = 60 };                                  // of 32 x 32 units: 250 x 250
struct Touch { int a, b; short x, y; float z; float low[2] = { 0, 0 }, top[2] = { 0, 0 }; };   // things a and b (0: the ground), in the cell of 32 at x, y (counted from the world's middle), z: the lowest place there where they do; low, top: from where to where a and b run on there without a gap
struct Low { short x, y; float z, top; };                   // of one thing, in a cell of 32: from where to where it reaches there
struct Web {
    int n = 0; std::vector<Touch> touch, close; std::vector<Low> low; std::vector<int> lowAt; size_t places = 0; std::unordered_map<int, float> ground; std::vector<float> least;   // least: of each thing its lowest place; ground: the lowest ground in a cell of 32 (Cell); things 1 .. n; low[lowAt[i]] .. low[lowAt[i + 1]]: those of thing i
    static int Cell(int x, int y) { return (y + 8192) << 14 | (x + 8192); }
    static uint64_t Key(int x, int y, int z) { return (uint64_t)(unsigned short)(y + 32768) << 32 | (uint64_t)(unsigned short)(x + 32768) << 16 | (unsigned short)(z + 32768); }
    struct Faces { float side[27][3] = {}, both = 0; }; std::vector<Faces> faces;   // of each thing: its area by the way it faces, summed up in 27 directions; both: of what is drawn from either side
    // ---- how it is made ----
    static inline void (*calm)() = nullptr;                 // what a helping thread calls first (roomthings.inl: its priority)
    template <class F> static void Crew(int threads, int jobs, const F& f)   // f(job, thread) for all of them
    {
        std::atomic<int> next{ 0 }; const auto go = [&](int t) { if (t && calm) calm(); for (int k; (k = next++) < jobs;) f(k, t); }; std::vector<std::thread> v; for (int t = 1; t < std::min(threads, jobs); ++t) v.emplace_back(go, t); go(0); for (auto& t : v) t.join();
    }
    // The places of one thing after the other, each once. all: place << 16 | thing, on the grid of kGrain; wide: the same on one of kClose
    struct Cloud
    {
        std::vector<uint64_t> all, wide; std::vector<int> p; std::vector<uint64_t> bit; int lo[3], hi[3];
        void Begin() { p.clear(); for (int k = 0; k < 3; ++k) { lo[k] = 1 << 30; hi[k] = -(1 << 30); } }
        void Point(float x, float y, float z)
        {
            const float v[3] = { x, y, z }; int q[3]; for (int k = 0; k < 3; ++k) q[k] = std::min(32000, std::max(-32000, (int)std::floor(v[k] / kGrain))); const size_t n = p.size(); if (n && p[n - 3] == q[0] && p[n - 2] == q[1] && p[n - 1] == q[2]) return;
            for (int k = 0; k < 3; ++k) { p.push_back(q[k]); lo[k] = std::min(lo[k], q[k]); hi[k] = std::max(hi[k], q[k]); }
        }
        // Rows along its longest side, points and rows no farther apart than a little less than one of the grid's cells. Its front is where a, b, c turn to the left; either: it is drawn from both sides
        void Triangle(Faces* f, const float* a, const float* b, const float* c, bool either)
        {
            const float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, w[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] }, m[3] = { (u[1] * w[2] - u[2] * w[1]) / 2, (u[2] * w[0] - u[0] * w[2]) / 2, (u[0] * w[1] - u[1] * w[0]) / 2 }, l = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
            if (f) { if (either) f->both += l; else if (l > 1e-6f) { int at = 0; for (int k = 0; k < 3; ++k) at = at * 3 + 1 + (int)std::lround(m[k] / l * 1.2f); for (int k = 0; k < 3; ++k) f->side[at][k] += m[k]; } }
            const float* v[3] = { a, b, c }; float most = -1; int s = 0; for (int k = 0; k < 3; ++k) { const float *x = v[k], *y = v[(k + 1) % 3], d = (x[0] - y[0]) * (x[0] - y[0]) + (x[1] - y[1]) * (x[1] - y[1]) + (x[2] - y[2]) * (x[2] - y[2]); if (d > most) { most = d; s = k; } }
            const float *A = v[s], *B = v[(s + 1) % 3], *C = v[(s + 2) % 3], step = kGrain * 0.7f, L = std::sqrt(most); const int rows = std::min(4000, std::max(1, (int)std::ceil(L > 0 ? 2 * l / L / step : 0)));
            for (int r = 0; r <= rows; ++r) { const float t = (float)r / rows; float P[3], Q[3]; for (int k = 0; k < 3; ++k) { P[k] = A[k] + (C[k] - A[k]) * t; Q[k] = B[k] + (C[k] - B[k]) * t; } const int n = r == rows ? 0 : std::min(8000, std::max(1, (int)std::ceil(L * (1 - t) / step))); for (int i = 0; i <= n; ++i) { const float e = n ? (float)i / n : 0; Point(P[0] + (Q[0] - P[0]) * e, P[1] + (Q[1] - P[1]) * e, P[2] + (Q[2] - P[2]) * e); } }
        }
        // f(x, y, z) once for each place of p, on a grid `by` times as wide in x and y and `high` times in z, by y, then x, then z
        template <class F> void Each(int by, int high, const F& f)
        {
            const auto down = [](int v, int g) { return g == 1 ? v : (v - ((v % g) + g) % g) / g; }; const int x0 = down(lo[0], by), y0 = down(lo[1], by), z0 = down(lo[2], high), X = down(hi[0], by) - x0 + 1, Y = down(hi[1], by) - y0 + 1, Z = down(hi[2], high) - z0 + 1; const uint64_t B = (uint64_t)X * Y * Z;
            if (B > 1ull << 30) { std::vector<uint64_t> k; for (size_t i = 0; i < p.size(); i += 3) k.push_back(Key(down(p[i], by), down(p[i + 1], by), down(p[i + 2], high))); std::sort(k.begin(), k.end()); k.erase(std::unique(k.begin(), k.end()), k.end()); for (uint64_t v : k) f((int)(v >> 16 & 0xffff) - 32768, (int)(v >> 32 & 0xffff) - 32768, (int)(v & 0xffff) - 32768); return; }
            bit.assign((size_t)(B + 63) / 64, 0); for (size_t i = 0; i < p.size(); i += 3) { const uint64_t at = ((uint64_t)(down(p[i + 1], by) - y0) * X + (down(p[i], by) - x0)) * Z + (down(p[i + 2], high) - z0); bit[(size_t)(at >> 6)] |= 1ull << (at & 63); }
            for (size_t w = 0; w < bit.size(); ++w) for (uint64_t b = bit[w]; b; b &= b - 1) { int k = 0; for (uint64_t v = b & (0 - b); v >>= 1;) ++k; const uint64_t at = (uint64_t)w * 64 + k; const int z = (int)(at % Z); const uint64_t r = at / Z; f((int)(r % X) + x0, (int)(r / X) + y0, z + z0); }
        }
        void End(int i, std::vector<uint64_t>& run)   // thing i is laid. run: where it is in each cell of 32 (Cell << 16 | z), sorted
        {
            run.clear(); if (p.empty()) return; Each(1, 1, [&](int x, int y, int z) { all.push_back(Key(x, y, z) << 16 | (unsigned)i); }); Each(4, 1, [&](int x, int y, int z) { run.push_back((uint64_t)(unsigned)Cell(x, y) << 16 | (unsigned)(z + 32768)); }); const int g = (int)(kClose / kGrain); Each(g, g, [&](int x, int y, int z) { wide.push_back(Key(x, y, z) << 16 | (unsigned)i); }); p.clear();
        }
    };
    std::vector<std::vector<uint64_t>> run; Cloud one; int laying = -1;   // run: of each thing, until Finish; one, laying: for Triangle
    void Start(int things) { faces.assign(things + 1, {}); run.assign(things + 1, {}); }
    void Triangle(int i, const float* a, const float* b, const float* c, bool either = false)   // the simple way, on one thread, a thing at a time
    {
        if (i != laying) { Laid(); laying = i; one.Begin(); if ((int)faces.size() <= i) faces.resize(i + 1); if ((int)run.size() <= i) run.resize(i + 1); } one.Triangle(i ? &faces[i] : nullptr, a, b, c, either);
    }
    void Laid() { if (laying >= 0) one.End(laying, run[laying]); laying = -1; }
    static void Sort(std::vector<uint64_t>& v)   // by place, 11 bits at a time; in what order the things of a place come does not matter
    {
        if (v.size() < 2) return; int lo[3] = { 65536, 65536, 65536 }, hi[3] = { -1, -1, -1 }; for (uint64_t k : v) { const int q[3] = { (int)(k >> 16 & 0xffff), (int)(k >> 32 & 0xffff), (int)(k >> 48) }; for (int c = 0; c < 3; ++c) { lo[c] = std::min(lo[c], q[c]); hi[c] = std::max(hi[c], q[c]); } }
        const uint64_t Z = hi[0] - lo[0] + 1, X = hi[1] - lo[1] + 1, Y = hi[2] - lo[2] + 1; const auto rank = [&](uint64_t k) { return (((k >> 48) - lo[2]) * X + ((k >> 32 & 0xffff) - lo[1])) * Z + ((k >> 16 & 0xffff) - lo[0]); }; std::vector<uint64_t> w(v.size());
        for (int s = 0; s < 64 && (X * Y * Z - 1) >> s; s += 11) { size_t at[2049] = {}; for (uint64_t k : v) ++at[(rank(k) >> s & 2047) + 1]; for (int i = 0; i < 2048; ++i) at[i + 1] += at[i]; for (uint64_t k : v) w[at[rank(k) >> s & 2047]++] = k; v.swap(w); }
    }
    struct Least   // for each key the lowest z it was given
    {
        std::vector<uint64_t> key; std::vector<float> z; size_t n = 0; Least() { key.assign(1 << 16, ~0ull); z.resize(1 << 16); }
        void Put(uint64_t k, float h) { size_t m = key.size() - 1, i = (size_t)(k * 0x9E3779B97F4A7C15ull >> 20) & m; while (key[i] != k) { if (key[i] == ~0ull) { if ((n + 1) * 2 > key.size()) { Least b; b.key.assign(key.size() * 4, ~0ull); b.z.resize(key.size() * 4); for (size_t e = 0; e < key.size(); ++e) if (key[e] != ~0ull) b.Put(key[e], z[e]); std::swap(*this, b); Put(k, h); return; } key[i] = k; z[i] = h; ++n; return; } i = (i + 1) & m; } z[i] = std::min(z[i], h); }
    };
    struct Grid { std::vector<uint64_t> place; std::vector<unsigned> first; std::vector<unsigned short> thing; void Take(const std::vector<uint64_t>& k) { place.clear(); first.clear(); thing.resize(k.size()); for (size_t i = 0; i < k.size(); ++i) { if (place.empty() || place.back() != k[i] >> 16) { place.push_back(k[i] >> 16); first.push_back((unsigned)i); } thing[i] = (unsigned short)(k[i] & 0xffff); } first.push_back((unsigned)k.size()); } };
    // Which things share a place on a grid of `unit` (x, y, z 0) or have places side by side there in the way x, y, z, and for each cell of 32 how low they do
    static void Meet(const Grid& g, float unit, bool corners, int x, int y, int z, Least& to)
    {
        const int64_t d = (int64_t)y * (1ll << 32) + (int64_t)x * 65536 + z; const size_t N = g.place.size(); size_t q = 0; for (size_t i = 0; i < N; ++i) {
            if (!d) { q = i; if (g.first[i + 1] - g.first[i] < 2) continue; } else { const uint64_t at = g.place[i] + d; while (q < N && g.place[q] < at) ++q; if (q == N) break; if (g.place[q] != at) continue; if (g.first[i + 1] - g.first[i] == 1 && g.first[q + 1] - g.first[q] == 1 && g.thing[g.first[i]] == g.thing[g.first[q]]) continue; }
            const uint64_t p = g.place[i]; const int pz = (int)(p & 0xffff) - 32768 + (corners ? std::max(z, 0) : 0), px = (int)(p >> 16 & 0xffff) - 32768, py = (int)(p >> 32 & 0xffff) - 32768; const uint64_t cell = (uint64_t)(unsigned)Cell((int)std::floor((px + 0.5f) * unit / 32), (int)std::floor((py + 0.5f) * unit / 32)); const float h = (pz + (corners ? 1.f : 0.5f)) * unit;
            for (unsigned a = g.first[i]; a < g.first[i + 1]; ++a) for (unsigned b = d ? g.first[q] : a + 1; b < g.first[q + 1]; ++b) { const unsigned s = g.thing[a], t = g.thing[b]; if (s != t) to.Put((uint64_t)std::min(s, t) << 44 | (uint64_t)std::max(s, t) << 28 | cell, h); } }
    }
    static void Meetings(std::vector<uint64_t>& keys, float unit, bool corners, std::vector<Touch>& out, int threads, const std::atomic<bool>* stop)   // keys: place << 16 | thing, each once; they are used up
    {
        out.clear(); Sort(keys); Grid g; g.Take(keys); std::vector<uint64_t>().swap(keys); struct Way { int x, y, z; }; std::vector<Way> way(1, { 0, 0, 0 }); for (int y = 0; y <= 1; ++y) for (int x = -1; x <= 1; ++x) for (int z = -1; z <= 1; ++z) if ((int64_t)y * (1ll << 32) + (int64_t)x * 65536 + z > 0 && (corners || std::abs(x) + y + std::abs(z) == 1)) way.push_back({ x, y, z });
        std::vector<Least> part(std::max(1, threads)); Crew(threads, (int)way.size(), [&](int k, int t) { if (!stop || !*stop) Meet(g, unit, corners, way[k].x, way[k].y, way[k].z, part[t]); }); Least& all_ = part[0]; for (size_t t = 1; t < part.size(); ++t) for (size_t i = 0; i < part[t].key.size(); ++i) if (part[t].key[i] != ~0ull) all_.Put(part[t].key[i], part[t].z[i]);
        std::vector<std::pair<uint64_t, float>> s; s.reserve(all_.n); for (size_t i = 0; i < all_.key.size(); ++i) if (all_.key[i] != ~0ull) s.push_back({ all_.key[i], all_.z[i] }); std::sort(s.begin(), s.end()); out.reserve(s.size()); for (const auto& e : s) { const int c = (int)(e.first & 0xfffffff); out.push_back({ (int)(e.first >> 44), (int)(e.first >> 28 & 0xffff), (short)((c & 16383) - 8192), (short)((c >> 14) - 8192), e.second }); }
    }
    // For each touch, how far both go on up and down from it without a gap, in its cell of 32 (close: and in those round it): a tunnel is a vault, walls and a track in one piece, and what hangs from the vault is not held by the track
    void Runs(std::vector<Touch>& v, bool near_, int threads) const
    {
        const int down = near_ ? (int)(2 * kClose / kGrain) + 1 : 1, r = near_ ? 1 : 0; Crew(threads, (int)(v.size() / 4096) + 1, [&](int job, int) { for (size_t at_ = (size_t)job * 4096; at_ < std::min(v.size(), ((size_t)job + 1) * 4096); ++at_) { Touch& t = v[at_]; for (int k = 0; k < 2; ++k) {
            const int i = k ? t.b : t.a, z = (int)std::floor(t.z / kGrain); float lo = kNone, hi = -kNone; if (i) { const std::vector<uint64_t>& at = run[i]; for (int y = t.y - r; y <= t.y + r; ++y) for (int x = t.x - r; x <= t.x + r; ++x) { const uint64_t base = (uint64_t)(unsigned)Cell(x, y) << 16, from = base + (unsigned)(z - down + 32768); auto e = std::lower_bound(at.begin(), at.end(), from); if (e == at.end() || *e > base + (unsigned)(z + 1 + 32768)) continue;
                auto a = e, b = e; while (a != at.begin() && *(a - 1) >= base && *a - *(a - 1) <= 2) --a; while (b + 1 != at.end() && *(b + 1) < base + 65536 && *(b + 1) - *b <= 2) ++b; lo = std::min(lo, ((int)(*a - base) - 32768) * kGrain); hi = std::max(hi, ((int)(*b - base) - 32768 + 1) * kGrain); } }
            if (hi < lo) { lo = -kNone; hi = kNone; } t.low[k] = lo; t.top[k] = hi; } } });
    }
    bool Finish(int things, std::vector<Cloud>* clouds = nullptr, int threads = 1, const std::atomic<bool>* stop = nullptr)   // all things are laid, the ground (thing 0) too; clouds: by several threads. false: it was stopped half-way
    {
        Laid(); n = things; faces.resize(n + 1); run.resize(n + 1); std::vector<uint64_t> all = std::move(one.all), wide = std::move(one.wide); if (clouds) { size_t a = all.size(), b = wide.size(); for (const Cloud& c : *clouds) { a += c.all.size(); b += c.wide.size(); } all.reserve(a); wide.reserve(b); for (Cloud& c : *clouds) { all.insert(all.end(), c.all.begin(), c.all.end()); wide.insert(wide.end(), c.wide.begin(), c.wide.end()); c = Cloud(); } } one = Cloud(); places = all.size();
        Meetings(all, kGrain, false, touch, threads, stop); if (stop && *stop) return false; Meetings(wide, kClose, true, close, threads, stop); if (stop && *stop) return false;
        low.clear(); lowAt.assign(n + 2, 0); least.assign(n + 1, kNone); ground.clear(); for (int i = 0; i <= n; ++i) { lowAt[i] = (int)low.size(); const auto& v = run[i]; for (size_t k = 0; k < v.size();) { size_t e = k; while (e + 1 < v.size() && v[e + 1] >> 16 == v[k] >> 16) ++e; const int c = (int)(v[k] >> 16); const float z = ((int)(v[k] & 0xffff) - 32768) * kGrain, top = ((int)(v[e] & 0xffff) - 32768 + 1) * kGrain; k = e + 1; if (!i) { ground[c] = z + 3 * kGrain; continue; } /* (the ground was laid down to three of the grid's cells deep) */ low.push_back({ (short)((c & 16383) - 8192), (short)((c >> 14) - 8192), z, top }); least[i] = std::min(least[i], z); } } lowAt[n + 1] = (int)low.size();
        Runs(touch, false, threads); Runs(close, true, threads); std::vector<std::vector<uint64_t>>().swap(run); return true;
    }
    // The same from the beginning, on several threads. lay(i, put): gives the triangles of thing i, 0 .. things, as put(a, b, c, either)
    template <class F> bool Make(int things, int threads, const F& lay, const std::atomic<bool>* stop = nullptr)
    {
        faces.assign(things + 1, {}); run.assign(things + 1, {}); std::vector<Cloud> clouds(std::max(1, threads)); Crew(threads, things + 1, [&](int i, int t) { if (stop && *stop) return; Cloud& c = clouds[t]; c.Begin(); lay(i, [&](const float* a, const float* b, const float* d, bool either) { c.Triangle(i ? &faces[i] : nullptr, a, b, d, either); }); c.End(i, run[i]); });
        return (!stop || !*stop) && Finish(things, &clouds, threads, stop);
    }
    // Whether at this touch a holds b (way 0), or b holds a (way 1), with everything over `level` cut away there. A ceiling that is cut away holds nothing, though a strip of it is left under the cut (a vault, a beam that belongs to it): what
    // hangs down from there would hang in the air. room: how exact z is
    bool Holds(const Touch& t, int way, float level, float room) const
    {
        const int thing = way ? t.a : t.b, holder = way ? t.b : t.a; if (!holder || !thing) return true; return !(t.top[way ? 1 : 0] >= level - 2 && t.low[way ? 1 : 0] > t.z - 2 * room && least[thing] < t.z - room - kGrain);
    }
    // level(x, y): from which height on everything goes in the cell of 32 at x, y. end: from which height on a thing goes by itself (kGone: all of it; null: none does). out: 1 for each thing of which something is
    // left that hangs together with no ground, but for what is as large as a room and stands by itself beside it all. under: he stands here: what is right under his feet is ground, whatever it is
    template <class L, class D> void Hanging(const L& level, const float* end, std::vector<unsigned char>& out, const float* under, const unsigned char* drawn, const D& dark) const
    {
        static thread_local std::vector<int> up; up.resize(n + 1); for (int i = 0; i <= n; ++i) up[i] = i; auto root = [&](int i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; }; auto join = [&](int a, int b) { a = root(a); b = root(b); if (a != b) up[std::max(a, b)] = std::min(a, b); };
        // What is not drawn from here holds nothing, but where its back is (dark: in this cell the backs of low walls are drawn, dark)
        const auto seen = [&](const Touch& t, int i) { return !i || !drawn || drawn[i] || dark(t.x, t.y); };
        static thread_local std::vector<std::pair<int, int>> one; one.clear();   // the first holds the second, not the other way round
        for (const Touch& t : touch) if (float l; seen(t, t.a) && seen(t, t.b) && !(end && (t.z >= end[t.a] || t.z >= end[t.b])) && t.z < (l = level(t.x, t.y))) { const bool ab = !drawn || Holds(t, 0, l, kGrain), ba = !drawn || Holds(t, 1, l, kGrain); if (ab && ba) join(t.a, t.b); else if (ab || ba) one.push_back({ ab ? t.a : t.b, ab ? t.b : t.a }); }
        if (under) { const int x = (int)std::floor(under[0] / 32), y = (int)std::floor(under[1] / 32); for (int i = 1; i <= n; ++i) for (int k = lowAt[i]; k < lowAt[i + 1]; ++k) if (std::abs(low[k].x - x) <= 1 && std::abs(low[k].y - y) <= 1 && low[k].z < under[2] + 16 && low[k].top > under[2] - 40) join(0, i); }
        for (bool more = true; more;) { more = false; const int f = root(0); for (const auto& e : one) if (root(e.first) == f && root(e.second) != f) { join(e.first, e.second); more = true; } }
        { static thread_local std::vector<unsigned char> stays; stays.resize(n + 1); const int f = root(0); for (int i = 0; i <= n; ++i) stays[i] = root(i) == f; for (const Touch& t : close) if (float l; stays[t.a] != stays[t.b] && seen(t, stays[t.a] ? t.a : t.b) && !(end && (t.z >= end[t.a] || t.z >= end[t.b])) && t.z < (l = level(t.x, t.y)) && (!drawn || Holds(t, stays[t.a] ? 0 : 1, l, kClose))) join(t.a, t.b); }
        out.assign(n + 1, 0); struct Heap { int cells = 0, over = 0; bool floor = false; float lo = kNone, hi = -kNone; }; static thread_local std::unordered_map<int, Heap> heap; heap.clear(); const int floor_ = root(0);
        for (int i = 1; i <= n; ++i) if (root(i) != floor_) { Heap* h = nullptr; for (int k = lowAt[i]; k < lowAt[i + 1]; ++k) { const Low& c = low[k]; const float to = std::min(level(c.x, c.y), end ? end[i] : kNone); if (c.z >= to - 2) continue; if (!h) { h = &heap[root(i)]; h->floor = h->floor || (drawn && drawn[i] == 2); } out[i] = 1; const auto g = ground.find(Cell(c.x, c.y)); ++h->cells; h->over += g != ground.end() && g->second < c.z + 8; h->lo = std::min(h->lo, c.z); h->hi = std::max(h->hi, std::min(to, c.top)); } }
        for (int i = 1; i <= n; ++i) if (out[i]) { const Heap& h = heap[root(i)]; if ((h.cells >= kLargeCells && h.over * 5 < h.cells) || h.floor) out[i] = 0; }   // a tower of stairs behind a wall, a tunnel under the house, a storey nobody can get to: it stands by itself, and over no ground
    }
    template <class L> void Hanging(const L& level, const float* end, std::vector<unsigned char>& out, const float* under = nullptr) const { Hanging(level, end, out, under, nullptr, [](int, int) { return true; }); }
    // Which things are drawn, seen from the way d: 1. A wall with one side only, seen from behind, is not (0): at most the reveal of a window in it is. 2: a piece of floor, drawn, and as large as a rug
    void Drawn(const float* d, std::vector<unsigned char>& out) const
    {
        out.assign(n + 1, 1); for (int i = 1; i <= n && i < (int)faces.size(); ++i) { const Faces& f = faces[i]; float front = f.both, all_ = f.both, up = f.both / 2; for (const auto& m : f.side) { const float p = m[0] * d[0] + m[1] * d[1] + m[2] * d[2]; front += std::max(p, 0.f); all_ += std::fabs(p); const float l = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]); if (m[2] > 0.8f * l) up += m[2]; }
            const int cells = lowAt[i + 1] - lowAt[i]; out[i] = front < kFront * all_ ? 0 : cells >= 9 && up > cells * 400 ? 2 : 1; }
    }
    // Things somebody can walk on: ground lies on them in some cells. They never go as a whole
    void Carries(std::vector<unsigned char>& out) const
    {
        out.assign(n + 1, 0); std::vector<int> c(n + 1, 0); for (const Touch& t : touch) if (t.a == 0) for (int k = lowAt[t.b]; k < lowAt[t.b + 1]; ++k) if (low[k].x == t.x && low[k].y == t.y) { c[t.b] += low[k].top < t.z + 40; break; } for (int i = 1; i <= n; ++i) out[i] = c[i] >= 4;
    }
};
// ---- which things go ----
struct Thing { CutObj box; const CutForm* form = nullptr; unsigned long long cells[8] = {}; unsigned char is = 0; };   // form: its triangles in its box, null: only the 8 x 8 x 8 cells of the box are known
enum Is : unsigned char { kWall = 1, kStays = 2 };          // kWall: a part of the building, or one can walk on it: what of it is higher than kRest over his feet goes; everything else goes whole. kStays: not judged
static const float kRest = 56;                              // so high over his feet what is left of a wall stands, as everywhere else in the cutaway
static const float kHides = 0.5f, kHidesBack = 0.38f;       // when more than so much of him is hidden, the thing that hides the most of him goes; it comes back when with it no more than kHidesBack were hidden ...
static const float kHold = 1.0f;                            // ... for so many seconds
static const float kWorth = 0.12f;                          // and nothing goes that hides less of him than this
static const float kSoon = 0.12f;                           // so long it has to be so before anything goes: he runs past a post in less
struct See { float feet[3], toEye[2], rise; double time; bool fresh; };   // rise: of the line of sight, for one unit; fresh: he came here at once: nothing of before counts
struct Judge
{
    std::vector<unsigned char> drawn; float drawnFrom[3] = {};   // Web::Drawn, for the way the camera looks from
    std::vector<float> end; std::vector<unsigned char> why;  // for each thing: from which height on it goes (kNone: it stays, kGone: all of it), and why: 0 stays, 1 it hides him, 2 it hangs in the air
    std::vector<double> need, air; std::vector<unsigned char> way, hung; double since = -1; float hidden = 0, was = 0; int went = 0, came = 0;   // need, air: when it last had to go; way: it is gone because it hides him; hung: it hangs; hidden: how much of him is still hidden, was: before anything went
    bool sides = true;                                      // what hangs on something that is not drawn from here goes as well, and what hangs from a ceiling that is cut away though a strip of it is left
    void Start(int n) { drawn.clear(); end.assign(n + 1, kNone); why.assign(n + 1, 0); need.assign(n + 1, -1e9); air = need; way.assign(n + 1, 0); hung = way; since = -1; }
    // Whether a line from a (in the world), one unit along d for each t, meets the thing below `to` and below the heights: that is what is still drawn of it. A wall that is seen from behind is not drawn: only fronts count
    template <class L> static bool Blocks(const Thing& o, const float* a, const float* d, float reach, const L& level, float to)
    {
        float p[3], q[3]; for (int k = 0; k < 3; ++k) { const float h = std::max(o.box.half[k], 0.5f), *x = o.box.axis[k]; p[k] = ((a[0] - o.box.mid[0]) * x[0] + (a[1] - o.box.mid[1]) * x[1] + (a[2] - o.box.mid[2]) * x[2]) / h; q[k] = p[k] + (d[0] * x[0] + d[1] * x[1] + d[2] * x[2]) * reach / h; }
        float t0 = 0, t1 = 1; for (int k = 0; k < 3; ++k) { const float e = q[k] - p[k]; if (std::fabs(e) < 1e-6f) { if (std::fabs(p[k]) > 1.02f) return false; continue; } float x = (-1.02f - p[k]) / e, y = (1.02f - p[k]) / e; if (x > y) std::swap(x, y); t0 = std::max(t0, x); t1 = std::min(t1, y); } if (t0 > t1) return false;
        auto there = [&](float t) { const float w[3] = { a[0] + d[0] * reach * t, a[1] + d[1] * reach * t, a[2] + d[2] * reach * t }; return w[2] < to && w[2] < level((int)std::floor(w[0] / 32), (int)std::floor(w[1] / 32)); };
        if (o.form) { float A[3], B[3]; for (int k = 0; k < 3; ++k) { A[k] = (p[k] + (q[k] - p[k]) * t0) * CutForm::kOne; B[k] = (p[k] + (q[k] - p[k]) * t1) * CutForm::kOne; } const float (*x)[3] = o.box.axis; const float turn = x[0][0] * (x[1][1] * x[2][2] - x[1][2] * x[2][1]) - x[0][1] * (x[1][0] * x[2][2] - x[1][2] * x[2][0]) + x[0][2] * (x[1][0] * x[2][1] - x[1][1] * x[2][0]); return o.form->Meets(A, B, [&](float t) { return there(t0 + (t1 - t0) * t); }, 3, turn < 0 ? -1 : 1); }
        for (int i = 0; i <= 16; ++i) { const float t = t0 + (t1 - t0) * i / 16; int c[3]; for (int k = 0; k < 3; ++k) c[k] = std::min(7, std::max(0, (int)((p[k] + (q[k] - p[k]) * t + 1) * 4))); if (o.cells[c[2]] >> (c[1] * 8 + c[0]) & 1 && there(t)) return true; } return false;
    }
    // One look, a few times a second. thing(i, form): thing i (1 .. n), with its triangles if there are any and form is asked; level: as for Web::Hanging. Gives whether anything is another than before
    // dark(x, y): whether in the cell of 32 at x, y the backs of walls are drawn, dark, as those of all low rests are
    template <class T, class L, class D> bool Look(const Web& w, const std::vector<unsigned char>& carries, const T& thing, const L& level, const D& dark, const See& s)
    {
        const int n = w.n; if ((int)end.size() != n + 1) Start(n); if (s.fresh) { std::fill(way.begin(), way.end(), (unsigned char)0); std::fill(hung.begin(), hung.end(), (unsigned char)0); since = -1; } const std::vector<float> before = end; const float rest = s.feet[2] + kRest; const double t = s.time;
        auto low = [&](int i) { return (thing(i, false).is & kWall) || carries[i] ? rest : kGone; };
        static thread_local std::vector<unsigned char> h; static thread_local std::vector<float> e; e.assign(n + 1, kNone); for (int i = 1; i <= n; ++i) if (way[i]) e[i] = low(i);
        if (const float q = std::sqrt(1 + s.rise * s.rise), d[3] = { s.toEye[0] / q, s.toEye[1] / q, s.rise / q }; (int)drawn.size() != n + 1 || d[0] * drawnFrom[0] + d[1] * drawnFrom[1] + d[2] * drawnFrom[2] < 0.9997f) { std::memcpy(drawnFrom, d, sizeof d); w.Drawn(d, drawn); for (int i = 1; i <= n; ++i) if (!drawn[i] && (carries[i] || !(thing(i, false).is & kWall))) drawn[i] = 1; }   // only of parts of the building is it known that they have one side
        static thread_local std::vector<unsigned char> h2;
        auto hang = [&] { w.Hanging(level, e.data(), h, s.feet); if (sides) { w.Hanging(level, e.data(), h2, s.feet, drawn.data(), dark); for (int i = 1; i <= n; ++i) h[i] |= h2[i]; } for (int i = 1; i <= n; ++i) { if (h[i]) { air[i] = t; hung[i] = 1; } else if (hung[i] && t - air[i] > kHold) hung[i] = 0; } }; hang();
        // The lines from him to the camera, and which things stand in each
        enum { kUp = 13, kAcross = 5, kLines = kUp * kAcross }; struct Hit { int i; unsigned long long bit[2]; int all; }; static thread_local std::vector<Hit> hit, gone; hit.clear(); gone.clear(); const float len = std::sqrt(1 + s.rise * s.rise), ex = s.toEye[0], ey = s.toEye[1], d[3] = { ex / len, ey / len, s.rise / len }, reach = 2600, far_ = reach / len;
        auto line = [&](int k, float* a) { const float across = (k % kAcross - 2) * 8.f; a[0] = s.feet[0] + ey * across + ex * 10; a[1] = s.feet[1] - ex * across + ey * 10; a[2] = s.feet[2] + 5 + (k / kAcross) * 9.7f; };
        for (int i = 1; i <= n; ++i) {
            if (hung[i]) continue; const Thing& o = thing(i, false); if (o.is & kStays) continue; float r[3]; for (int k = 0; k < 3; ++k) r[k] = std::fabs(o.box.axis[0][k]) * o.box.half[0] + std::fabs(o.box.axis[1][k]) * o.box.half[1] + std::fabs(o.box.axis[2][k]) * o.box.half[2];
            const float x = o.box.mid[0] - s.feet[0], y = o.box.mid[1] - s.feet[1], z = o.box.mid[2] - s.feet[2], along = x * ex + y * ey, off = std::fabs(x * ey - y * ex), ra = std::fabs(ex) * r[0] + std::fabs(ey) * r[1], ro = std::fabs(ey) * r[0] + std::fabs(ex) * r[1]; if (z + r[2] < 8 || along + ra < 8 || along - ra > far_ || off - ro > 20 || z - r[2] > 130 + (along + ra) * s.rise || z + r[2] < (along - ra) * s.rise) continue;
            Hit q = { i, { 0, 0 }, 0 }, g = q; const Thing& f = thing(i, true); const float to = low(i); float a[3]; for (int k = 0; k < kLines; ++k) { line(k, a); if (!Blocks(f, a, d, reach, level, kNone)) continue; q.bit[k >> 6] |= 1ull << (k & 63); ++q.all; if (to > kGone && Blocks(f, a, d, reach, level, to)) { g.bit[k >> 6] |= 1ull << (k & 63); ++g.all; } } if (q.all) { hit.push_back(q); gone.push_back(g); } }   // gone: the same with only what is left of it when it has gone
        auto count = [](unsigned long long a, unsigned long long b) { int c = 0; for (; a; a &= a - 1) ++c; for (; b; b &= b - 1) ++c; return c; }; auto share = [&](int back) { unsigned long long b[2] = { 0, 0 }; for (size_t k = 0; k < hit.size(); ++k) { const Hit& q = way[hit[k].i] && (int)k != back ? gone[k] : hit[k]; b[0] |= q.bit[0]; b[1] |= q.bit[1]; } return count(b[0], b[1]) / (float)kLines; };
        { unsigned long long b[2] = { 0, 0 }; for (const Hit& q : hit) { b[0] |= q.bit[0]; b[1] |= q.bit[1]; } was = count(b[0], b[1]) / (float)kLines; }
        // What is gone comes back when it has not been needed for kHold seconds, one after the other
        for (size_t k = 0; k < hit.size(); ++k) if (way[hit[k].i] && share((int)k) > kHidesBack) need[hit[k].i] = t;
        for (int i = 1; i <= n; ++i) if (way[i] && t - need[i] > kHold) { way[i] = 0; if (share(-1) > kHidesBack) { way[i] = 1; need[i] = t; } }
        // Too much of him hidden: the worst one goes, until it is enough
        float now = share(-1); if (now > kHides) { if (since < 0) since = t; } else since = -1;
        if (now > kHides && (s.fresh || t - since >= kSoon)) for (int turn = 0; turn < 8 && now > kHides; ++turn) {
            int best = -1, most = 0; float left = 2; for (size_t k = 0; k < hit.size(); ++k) if (!way[hit[k].i]) { const int frees = hit[k].all - gone[k].all; if (frees < kWorth * kLines) continue; way[hit[k].i] = 1; const float l = share(-1); way[hit[k].i] = 0; if (best < 0 || l < left - 0.01f || (l < left + 0.01f && frees > most)) { best = (int)k; left = l; most = frees; } } if (best < 0) break;
            way[hit[best].i] = 1; need[hit[best].i] = t; now = share(-1); }
        hidden = now; for (int i = 1; i <= n; ++i) e[i] = way[i] ? low(i) : kNone; hang();   // what hung on it goes with it
        went = came = 0; bool other = false; for (int i = 1; i <= n; ++i) { end[i] = hung[i] ? kGone : e[i]; why[i] = hung[i] ? 2 : way[i] ? 1 : 0; const bool a = before[i] < kNone, b = end[i] < kNone; went += b && !a; came += a && !b; other = other || end[i] != before[i]; } return other;
    }
};
}   // namespace inthings
