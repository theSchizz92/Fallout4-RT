// wallline.h : the walls of a house, and how high each of them stands along its length. No Windows, no game: wallline_test.cpp, rulecheck.cpp (ways 8 and 9).
// A plane through him keeps one far wall of a hall and halves the other. A wall itself says it exactly: when he and the lens are on the same side of it, it can never hide him, however far it comes forward beside him.
//   Walls    once for each model, from its triangles: planes with two ends, a thickness and a height. Jambs, frames, buttresses and mouldings belong to the wall they sit on
//   Make     once for each plan: what becomes of every part of a building near him
//     the house he is in     a wall with him and the lens on one side stands whole. Any other is asked along its length: where a line from the lens to him or to the ground right round him crosses it, it is as low as that line needs (feet + 56 at least);
//                            where one to the rest of the room's floor does, as low as that needs, feet + 128 at least; where none does, it stands. So a near wall of the room is low from end to end while he is in it, and the walls of other rooms stay
//     a house he is not in   (outside: every house; while he is inside: those that are one model) a valley, straight before him as the lens sees it: 128 to both sides of him what hides him or the ground right round him goes, from there it rises with 45 degrees. All the rest stands, the roof with it, and walls that have him and the lens on one side
//                            when that would leave less than a third of the ground within 400 of him, the house goes as the rule before says, and stays so until there is half of it again for three seconds. (A long front right before him leaves 0.4 to 0.5: that has to be a valley still)
//   Door     inside or not: once in, he is in until he is 128 away from the last place that was inside, so on a doorstep nothing goes to and fro
//   Hold     from plan to plan: down at once, up again late and slowly
//   Pack     what the pixel shader reads, and Look what it does with it
#pragma once
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
namespace wallline {
static const int kMost = 24, kNodes = 16;                                        // walls of an object, heights along a wall
static const float kWhole = 1e9f, kStep = 64, kDip = 192, kUnder = 12, kBeside = 24, kLow = 56, kRaised = 128, kRail = 104, kOpen = 168, kRing = 120, kBay = 128, kDoor = 128, kSeen = 0.34f, kSeenAgain = 0.5f, kSeenHold = 3, kNear = 400, kGain = 0.1f;   // kSeen: so much of the ground within kNear of him has to be left by the valleys, and kSeenAgain for kSeenHold seconds before a house gets its valley back; kGain: a house goes only for so much more of it; kDip: a low stretch is at least so long, and so is a high one between two; kUnder, kBeside: so far a wall stays away from a line of sight; kRail: what is no higher over his feet is no wall, it goes only where it hides himself; kOpen: the same for a railing that has air over it (it may stand on a stage)
struct P3 { float x, y, z; };
struct Wall { float n[2] = {}, d = 0, half = 0, from = 0, to = 0, low = 0, high = 0, area = 0, rail[kNodes] = {}, lintel[kNodes] = {}; };   // the place p is in it when |n * p - d| <= half and from <= along * p <= to; n level and one long, along = (-n.y, n.x). rail: at 16 places along it, how high stands what has nothing over it for 64 or more (a railing in an arch; nothing at all: the arch itself), 192 wide or more; 1e9: the wall is closed there. lintel: how high that air reaches
struct Line { Wall w; bool whole = false; int nodes = 0; float step = 0, h[kNodes] = {}; };         // h: heights of the world
inline float Across(const Wall& w, float x, float y) { return w.n[0] * x + w.n[1] * y - w.d; }
inline float Along(const Wall& w, float x, float y) { return w.n[0] * y - w.n[1] * x; }

// v: three floats a corner; t: three corners a triangle. In the model's own space, which has to stand upright (z up)
inline std::vector<Wall> Walls(const float* v, const unsigned* t, size_t triangles)
{
    struct Face { float n[2], mid[2], lo, hi, area; P3 c[3]; int way = -1; bool in = false; }; std::vector<Face> f; float all = 0; const float kPi = 3.14159265f;
    for (size_t k = 0; k < triangles; ++k)
    {
        Face e; for (int j = 0; j < 3; ++j) { const float* q = v + 3 * (size_t)t[3 * k + j]; e.c[j] = { q[0], q[1], q[2] }; } const P3 a = { e.c[1].x - e.c[0].x, e.c[1].y - e.c[0].y, e.c[1].z - e.c[0].z }, b = { e.c[2].x - e.c[0].x, e.c[2].y - e.c[0].y, e.c[2].z - e.c[0].z };
        const float x = a.y * b.z - a.z * b.y, y = a.z * b.x - a.x * b.z, z = a.x * b.y - a.y * b.x, l = std::sqrt(x * x + y * y + z * z), flat = std::hypot(x, y); if (l < 1 || std::fabs(z) > 0.35f * l) continue;
        e.n[0] = x / flat; e.n[1] = y / flat; e.area = l / 2; e.mid[0] = (e.c[0].x + e.c[1].x + e.c[2].x) / 3; e.mid[1] = (e.c[0].y + e.c[1].y + e.c[2].y) / 3; e.lo = std::min({ e.c[0].z, e.c[1].z, e.c[2].z }); e.hi = std::max({ e.c[0].z, e.c[1].z, e.c[2].z }); all += e.area; f.push_back(e);
    }
    std::vector<Wall> w; if (f.empty()) return w;
    // ---- the directions, the two faces of a wall in one ----
    float turn[180] = {}; const auto bin = [&](const Face& e) { return (int)std::floor(std::atan2(e.n[1], e.n[0]) * 180 / kPi + 360.5f) % 180; }; for (const Face& e : f) turn[bin(e)] += e.area; std::vector<float> way;
    for (int k = 0; k < 8; ++k)
    {
        int best = -1; float most = 0.03f * all; for (int q = 0; q < 180; ++q) { float s = 0; for (int j = -4; j <= 4; ++j) s += turn[(q + j + 180) % 180]; if (s > most) { most = s; best = q; } } if (best < 0) break;
        float x = 0, y = 0; for (const Face& e : f) { const int off = (bin(e) - best + 270) % 180 - 90; if (std::abs(off) <= 5) { const float g = 2 * std::atan2(e.n[1], e.n[0]); x += e.area * std::cos(g); y += e.area * std::sin(g); } } way.push_back(std::atan2(y, x) / 2); for (int j = -8; j <= 8; ++j) turn[(best + j + 180) % 180] = 0;
    }
    for (Face& e : f) { float best = std::cos(12 * kPi / 180); for (size_t k = 0; k < way.size(); ++k) { const float c = std::fabs(e.n[0] * std::cos(way[k]) + e.n[1] * std::sin(way[k])); if (c > best) { best = c; e.way = (int)k; } } }
    // ---- the walls of one direction, by how far out they lie ----
    const float kThick = 80, kBin = 4;
    for (size_t k = 0; k < way.size(); ++k)
    {
        Wall g; g.n[0] = std::cos(way[k]); g.n[1] = std::sin(way[k]); float lo = 1e9f, hi = -1e9f; for (const Face& e : f) if (e.way == (int)k) { const float c = Across(g, e.mid[0], e.mid[1]); lo = std::min(lo, c); hi = std::max(hi, c); } if (lo > hi) continue; const int bins = (int)((hi - lo) / kBin) + 1, wide = (int)(kThick / kBin);
        std::vector<float> at(bins, 0.f); std::vector<std::vector<int>> of(bins); for (size_t i = 0; i < f.size(); ++i) if (f[i].way == (int)k) { const int q = (int)((Across(g, f[i].mid[0], f[i].mid[1]) - lo) / kBin); at[q] += f[i].area; of[q].push_back((int)i); }
        for (int turns = 0; turns < 64; ++turns)
        {
            float s = 0, most = 96 * 48; int best = INT_MIN; for (int q = 0; q < bins + wide; ++q) { if (q < bins) s += at[q]; if (q >= wide) s -= at[q - wide]; if (s > most * 1.001f) { most = s; best = q - wide + 1; } } if (best == INT_MIN) break;
            int a = std::max(0, best), b = std::min(bins - 1, best + wide - 1); while (a < b && at[a] < 0.04f * most) ++a; while (b > a && at[b] < 0.04f * most) --b;   // the faces that count: what lies loosely before it does not make it thicker
            std::vector<int> in; for (int q = a; q <= b; ++q) { in.insert(in.end(), of[q].begin(), of[q].end()); at[q] = 0; } if (in.empty()) break; Wall u = g; float c0 = 1e9f, c1 = -1e9f; for (int i : in) { const float c = Across(g, f[i].mid[0], f[i].mid[1]); c0 = std::min(c0, c); c1 = std::max(c1, c); } u.d = (c0 + c1) / 2; u.half = (c1 - c0) / 2 + 2;
            // along it: a gap in all its height is an end
            struct Run { float a, b; int i; }; std::vector<Run> run; for (int i : in) { float x = 1e9f, y = -1e9f; for (const P3& c : f[i].c) { const float z = Along(u, c.x, c.y); x = std::min(x, z); y = std::max(y, z); } run.push_back({ x, y, i }); } std::sort(run.begin(), run.end(), [](const Run& x, const Run& y) { return x.a < y.a; });
            for (size_t i = 0; i < run.size();)
            {
                Wall e = u; e.from = run[i].a; e.to = run[i].b; e.low = 1e9f; e.high = -1e9f; size_t j = i; for (; j < run.size() && run[j].a <= e.to + 96; ++j) { const Face& c = f[run[j].i]; e.to = std::max(e.to, run[j].b); e.low = std::min(e.low, c.lo); e.high = std::max(e.high, c.hi); e.area += c.area; }
                if (e.to - e.from >= 96 && e.high - e.low >= 96 && e.area >= 96 * 48 && e.area >= 0.25f * (e.to - e.from) * (e.high - e.low)) {   /* (the trusses under a roof, the posts of a porch fill a tenth of their plane: no wall) */  for (size_t q = i; q < j; ++q) f[run[q].i].in = true; w.push_back(e); } i = j;
            }
        }
    }
    // two that lie in each other are one: the faces of a thick wall, a moulding before it
    for (bool more = true; more;) { more = false; for (size_t i = 0; i < w.size() && !more; ++i) for (size_t j = i + 1; j < w.size(); ++j) { Wall &a = w[i], &b = w[j]; const float c = a.n[0] * b.n[0] + a.n[1] * b.n[1]; if (std::fabs(c) < 0.999f) continue; if (c < 0) { b.n[0] = -b.n[0]; b.n[1] = -b.n[1]; b.d = -b.d; const float t = -b.from; b.from = -b.to; b.to = t; } const float lo = std::min(a.d - a.half, b.d - b.half), hi = std::max(a.d + a.half, b.d + b.half), both = std::min(a.to, b.to) - std::max(a.from, b.from); if (hi - lo > 128 || std::fabs(a.d - b.d) > a.half + b.half + 24 || both < 0.6f * std::min(a.to - a.from, b.to - b.from)) continue; a.d = (lo + hi) / 2; a.half = (hi - lo) / 2; a.from = std::min(a.from, b.from); a.to = std::max(a.to, b.to); a.low = std::min(a.low, b.low); a.high = std::max(a.high, b.high); a.area += b.area; w.erase(w.begin() + j); more = true; break; } }
    const auto worth = [](const Wall& a) { return (a.to - a.from) * std::min(a.high - a.low, 600.f); }; std::sort(w.begin(), w.end(), [&](const Wall& a, const Wall& b) { return worth(a) > worth(b); }); if ((int)w.size() > kMost) w.resize(kMost);
    // ---- what sits on them: a little thicker for its sake, 40 at most ----
    std::vector<float> in(w.size(), 0.f), out(w.size(), 0.f);
    for (const Face& e : f) if (!e.in)
    {
        int best = -1; float near_ = 40; for (size_t k = 0; k < w.size(); ++k) { const float a = Along(w[k], e.mid[0], e.mid[1]), o = std::fabs(Across(w[k], e.mid[0], e.mid[1])) - w[k].half; if (a < w[k].from - 8 || a > w[k].to + 8 || e.lo > w[k].high + 8 || o >= near_) continue; near_ = o; best = (int)k; } if (best < 0) continue;
        const Wall& q = w[best]; float a = 0, b = 0; for (const P3& c : e.c) { const float o = Across(q, c.x, c.y); a = std::max(a, -o - q.half); b = std::max(b, o - q.half); } if (a <= 40) in[best] = std::max(in[best], a); if (b <= 40) out[best] = std::max(out[best], b);
    }
    for (size_t k = 0; k < w.size(); ++k) { w[k].d += (out[k] - in[k]) / 2; w[k].half += (out[k] + in[k]) / 2; }
    // ---- where it is open: a low thing with air over it ----
    for (Wall& a : w)
    {
        const float wide = (a.to - a.from) / kNodes; const int tall = std::min(128, (int)((a.high - a.low) / 8) + 1); std::vector<char> is(kNodes * tall, 0);
        for (const Face& e : f)   // three upright lines a place
        {
            if (std::fabs(Across(a, e.mid[0], e.mid[1])) > a.half + 2) continue; float u[3], x = 1e9f, y = -1e9f; for (int k = 0; k < 3; ++k) { u[k] = Along(a, e.c[k].x, e.c[k].y); x = std::min(x, u[k]); y = std::max(y, u[k]); }
            const auto at = [&](int k) { return a.from + wide * (k + 0.5f) / 3; };
            for (int k = std::max(0, (int)std::floor((x - a.from) / wide * 3 - 0.5f)); k < 3 * kNodes && at(k) <= y; ++k)
            {
                if (at(k) < x) continue; float lo = 1e9f, hi = -1e9f; for (int c = 0; c < 3; ++c) { const int d = (c + 1) % 3; const float p = u[c], q = u[d]; if ((p - at(k)) * (q - at(k)) > 0) continue; const bool up = std::fabs(q - p) < 1e-3f; const float z = up ? e.c[c].z : e.c[c].z + (e.c[d].z - e.c[c].z) * (at(k) - p) / (q - p); lo = std::min({ lo, z, up ? e.c[d].z : z }); hi = std::max({ hi, z, up ? e.c[d].z : z }); }
                for (int g = std::max(0, (int)((lo - a.low) / 8)); g <= std::min(tall - 1, (int)((hi - a.low) / 8)); ++g) is[k / 3 * tall + g] = 1;
            }
        }
        for (int i = 0; i < kNodes; ++i)
        {
            a.rail[i] = a.lintel[i] = kWhole; int j = 0; while (j < tall && !is[i * tall + j]) ++j; int top = j - 1; if (j < 20) { for (; j < tall && j - top <= 3; ++j) if (is[i * tall + j]) top = j; } else { top = -2; j = 0; }   /* (nothing at all up to 160: open from the floor) */
            int gap = 0, q = top + 1; for (q = std::max(0, q); q < tall && !is[i * tall + q]; ++q) ++gap; if (gap >= 8) { a.rail[i] = a.low + 8.f * (top + 1); a.lintel[i] = q < tall ? a.low + 8.f * q : a.high; }
        }
        for (int i = 0; i < kNodes;) { if (a.rail[i] >= kWhole) { ++i; continue; } int j = i, end = i; for (; j < kNodes && (j - end) * wide <= 160; ++j) if (a.rail[j] < kWhole) end = j; if ((end - i + 1) * wide < 192) for (int q = i; q <= end; ++q) a.rail[q] = a.lintel[q] = kWhole; i = end + 1; }   // a door is no arch; what hangs or stands in one does not make it two
    }
    return w;
}
// The same wall where the object stands. axis: three rows, the model's axes in the world; at: its origin. False when it does not stand upright
inline bool Placed(const Wall& w, const float axis[3][3], const float* at, float scale, Wall& o)
{
    if (axis[2][2] < 0.996f) return false; const float x = w.n[0] * axis[0][0] + w.n[1] * axis[1][0], y = w.n[0] * axis[0][1] + w.n[1] * axis[1][1], l = std::hypot(x, y); if (l < 0.9f) return false; o = w; o.n[0] = x / l; o.n[1] = y / l; o.d = w.d * scale + o.n[0] * at[0] + o.n[1] * at[1]; o.half = w.half * scale;
    const float a = o.n[0] * at[1] - o.n[1] * at[0]; o.from = w.from * scale + a; o.to = w.to * scale + a; o.low = w.low * scale + at[2]; o.high = w.high * scale + at[2]; for (float* r : { o.rail, o.lintel }) for (int k = 0; k < kNodes; ++k) if (r[k] < kWhole) r[k] = r[k] * scale + at[2]; return true;
}
// ---- a plan ----
struct Part { const std::vector<Wall>* walls = nullptr; float axis[3][3] = {}, at[3] = {}, scale = 1, mid[3] = {}, half[3] = {}; int house = 0; bool build = false; unsigned char by = 0; float stump = 0; };   // mid, half: its box, which lies square to the world; by, stump: what the rule before this says: 0 it stays, 1 it goes, 2 what of it is higher than stump goes; build: a part of a building (house: which)
struct Memory { std::unordered_map<int, float> flat; };   // houses that go as the rule before says, because their valley would leave too little ground: and how long they still do
struct Site { P3 feet = {}, lens = {}; bool inside = false; const std::unordered_set<int>* own = nullptr; bool pieces = false; Memory* memory = nullptr; float dt = 0; const std::vector<P3>* ground = nullptr; };   // ground: the places round him where one can stand, as the plan knows them (none: as if it were level); it often falls away before a house, and then the house hides more of it. own: the houses he is in; memory, dt: kept from plan to plan, and the time since the last one; pieces: also houses built of many parts have lines (a house in one piece always has)
struct Valley { float n[2] = {}, d = 0, along = 0, slope = 0, base = 0, low = 0, half = kBay; float At(float x, float y) const { return std::max(low, base + slope * (n[0] * y - n[1] * x - along)) + std::max(0.f, std::fabs(n[0] * x + n[1] * y - d) - half); } };   // n: level, across the view; along it, (-n.y, n.x), it goes to the lens
struct Answer { unsigned char by = 0; float stump = 0; bool valley = false; std::vector<Line> line; };
struct Counts { int parts = 0, valleys = 0, back = 0, flat = 0, lines = 0, whole = 0, rows = 0, most = 0; float seen = 1; };

inline Valley Bay(const Site& s)
{
    Valley v; const float x = s.lens.x - s.feet.x, y = s.lens.y - s.feet.y, l = std::max(1.f, std::hypot(x, y)); v.n[0] = y / l; v.n[1] = -x / l; v.d = v.n[0] * s.feet.x + v.n[1] * s.feet.y; v.along = v.n[0] * s.feet.y - v.n[1] * s.feet.x; v.slope = (s.lens.z - s.feet.z) / l; v.low = s.feet.z + kLow; v.base = s.feet.z - kUnder - kRing * v.slope; return v;
}
struct Lines { std::vector<P3> body, ring, room; };
// While he is inside, another house before his is opened as wide as his room is, and as low as its floor needs
inline void Widen(Valley& v, const Lines& o) { float a = v.d - kBay, b = v.d + kBay, c = v.along + kRing; for (const P3& p : o.room) { const float x = v.n[0] * p.x + v.n[1] * p.y; a = std::min(a, x); b = std::max(b, x); c = std::max(c, v.n[0] * p.y - v.n[1] * p.x); } v.d = (a + b) / 2; v.half = (b - a) / 2; v.base -= (c - v.along - kRing) * v.slope; }
inline Lines Sight(const Site& s, const std::vector<Wall>& round)
{
    Lines o; const Valley v = Bay(s); for (int z = 0; z < 5; ++z) for (int x = -1; x <= 1; ++x) o.body.push_back({ s.feet.x + v.n[0] * x * 20, s.feet.y + v.n[1] * x * 20, s.feet.z + 12 + z * 27 }); for (int k = 0; k < 16; ++k) { const float r = k < 8 ? kRing / 2 : kRing; o.ring.push_back({ s.feet.x + std::cos(k * 0.7853982f) * r, s.feet.y + std::sin(k * 0.7853982f) * r, s.feet.z + 4 }); }
    const int kWays = 64; P3 end[kWays]; const Wall* met[kWays] = {}; for (int k = 0; k < kWays; ++k)   // the floor of his room: from him to the first wall in 64 directions, 2000 at most; where there is none, 500
    {
        const float x = std::cos(k * 6.2831853f / kWays), y = std::sin(k * 6.2831853f / kWays); float far_ = 2000; for (const Wall& w : round) { if (w.low > s.feet.z + 60 || w.high < s.feet.z + kRail) continue; const float a = Across(w, s.feet.x, s.feet.y), g = w.n[0] * x + w.n[1] * y; if (std::fabs(a) <= w.half || a * g >= 0) continue; const float t = (std::fabs(a) - w.half) / std::fabs(g), u = Along(w, s.feet.x + x * t, s.feet.y + y * t); if (t >= far_ || u < w.from - 8 || u > w.to + 8) continue; if (w.rail[std::clamp((int)((u - w.from) / (w.to - w.from) * kNodes), 0, kNodes - 1)] < s.feet.z + kOpen) continue; /* an open arch */ far_ = t; met[k] = &w; }
        if (far_ >= 2000) far_ = 500; for (float r = 128; r < far_ - 16; r += 128) o.room.push_back({ s.feet.x + x * r, s.feet.y + y * r, s.feet.z + 4 }); end[k] = { s.feet.x + x * std::max(0.f, far_ - 8), s.feet.y + y * std::max(0.f, far_ - 8), s.feet.z + 4 };
    }
    const auto along = [&](P3 a, P3 b) { const float l = std::hypot(b.x - a.x, b.y - a.y); const int n = (int)(l / 48) + 1; for (int i = 0; i <= n; ++i) o.room.push_back({ a.x + (b.x - a.x) * i / n, a.y + (b.y - a.y) * i / n, a.z }); };   // its floor along its walls, and into the corners
    for (int k = 0; k < kWays; ++k)
    {
        const int j = (k + 1) % kWays; const P3 a = end[k], b = end[j]; if (!met[k] || !met[j]) continue; const Wall &u = *met[k], &w = *met[j]; const float g = u.n[0] * w.n[1] - u.n[1] * w.n[0]; if (std::fabs(g) < 0.3f) { if (std::fabs(Across(u, b.x, b.y) - Across(u, a.x, a.y)) < 64) along(a, b); continue; }
        const float p = u.n[0] * a.x + u.n[1] * a.y, q = w.n[0] * b.x + w.n[1] * b.y; const P3 c = { (p * w.n[1] - q * u.n[1]) / g, (q * u.n[0] - p * w.n[0]) / g, a.z }; if (std::hypot(c.x - a.x, c.y - a.y) < 600 && std::hypot(c.x - b.x, c.y - b.y) < 600) { along(a, c); along(c, b); }
    }
    return o;
}
inline void Calm(float* h, int n, float step)
{
    if (n < 2) return; std::vector<float> e(n), a(n), b(n); const auto run = [&](const float* from, float* to, int r, bool up) { for (int i = 0; i < n; ++i) { float m = from[i]; for (int j = std::max(0, i - r); j <= std::min(n - 1, i + r); ++j) m = up ? std::max(m, from[j]) : std::min(m, from[j]); to[i] = m; } };
    const int r = std::max(0, (int)std::ceil((kDip - step) / 2 / step - 0.01f)), q = std::max(1, (int)std::floor(kDip / 2 / step)); run(h, e.data(), r, false); run(e.data(), a.data(), q, false); run(a.data(), b.data(), q, true);   // dips made longer; high stretches shorter than that taken away
    for (int i = 0; i < n; ++i) { float m = b[i]; for (int j = 0; j < n; ++j) m = std::min(m, b[j] + std::fabs((float)(i - j)) * step); h[i] = m; }   // slopes
}
inline bool SameSide(const Wall& w, const Site& s, const Lines& o)
{
    const float its = Across(w, s.lens.x, s.lens.y); if (std::fabs(its) <= w.half + 2) return false; for (const P3& b : o.body) { const float his = Across(w, b.x, b.y); if (his * its <= 0 || std::fabs(his) <= w.half + 2) return false; } return true;
}
// A wall, or several in one line (the pieces of a front), asked along its length
struct Row { Wall w; float step = 0; std::vector<float> h, his, rail, from, to; /* from, to: between these heights there is nothing (an arch over its railing); from > to: closed */ float At(const std::vector<float>& v, float along) const { const float u = std::clamp((along - w.from) / step, 0.f, (float)(v.size() - 1)); const int i = std::min((int)u, (int)v.size() - 2); return v[i] + (v[i + 1] - v[i]) * (u - i); } float Near(const std::vector<float>& v, float along) const { return v[std::clamp((int)std::lround((along - w.from) / step), 0, (int)v.size() - 1)]; } };
inline void Grid(Row& r) { const float length = r.w.to - r.w.from; const int n = std::max(2, (int)std::ceil(length / kStep) + 1); r.step = length / (n - 1); r.from.assign(n, -kWhole); r.to.assign(n, kWhole); }
inline void Open(Row& r, const Wall& w, float high)   // one of its walls: where that is open; high: what stands in the opening counts for nothing up to here
{
    const float turn = r.w.n[0] * w.n[0] + r.w.n[1] * w.n[1] > 0 ? 1.f : -1.f; for (size_t i = 0; i < r.from.size(); ++i) { const float u = turn * (r.w.from + i * r.step) - w.from, length = w.to - w.from; if (u < -r.step / 2 || u > length + r.step / 2) continue; const int k = std::clamp((int)(u / length * kNodes), 0, kNodes - 1); if (w.rail[k] < high) { r.from[i] = std::max(r.from[i], w.rail[k]); r.to[i] = std::min(r.to[i], w.lintel[k]); } else { r.from[i] = 1; r.to[i] = 0; } }
}
inline void Ask(Row& r, const Site& s, const Lines& o)
{
    const Wall& w = r.w; const float length = w.to - w.from, full = w.high + 1; const int n = (int)r.from.size(); r.h.assign(n, full); r.his.assign(n, full); r.rail.assign(n, full); const float a = Across(w, s.lens.x, s.lens.y);
    const auto past = [&](const P3& q, float least, std::vector<float>& h, bool him)
    {
        const float b = Across(w, q.x, q.y); for (float face : { -w.half, w.half })
        {
            if ((a - face) * (b - face) >= 0) continue; const float t = (a - face) / (a - b), x = s.lens.x + (q.x - s.lens.x) * t, y = s.lens.y + (q.y - s.lens.y) * t, at = s.lens.z + (q.z - s.lens.z) * t, z = std::max(least, at - kUnder), u = Along(w, x, y) - w.from; if (z >= full || u < -kBeside || u > length + kBeside) continue;
            if (him) for (int i = std::clamp((int)std::floor((u - 8) / r.step), 0, n - 1); i <= std::clamp((int)std::ceil((u + 8) / r.step), 0, n - 1); ++i) r.rail[i] = std::min(r.rail[i], z);
            const int i0 = std::clamp((int)std::floor((u - kBeside) / r.step), 0, n - 1), i1 = std::clamp((int)std::ceil((u + kBeside) / r.step), 0, n - 1); for (int i = i0; i <= i1; ++i) if (!(r.from[i] < r.to[i] && at < r.to[i] && (at > r.from[i] || !him))) h[i] = std::min(h[i], z);   // (through the arch; and its railing goes for his sake only)
        }
    };
    for (const P3& q : o.body) past(q, s.feet.z + kLow, r.his, true); r.h = r.his; if (w.high > s.feet.z + kRail) { for (const P3& q : o.ring) past(q, s.feet.z + kLow, r.h, false); for (const P3& q : o.room) past(q, s.feet.z + kRaised, r.h, false); }
    for (int i = 0; i < n;)   // a stretch that stands has to be long enough for its slopes: otherwise it would be a ramp and no wall
    {
        if (r.h[i] < full) { ++i; continue; } int j = i; while (j < n && r.h[j] >= full) ++j; const bool a_ = i > 0, b_ = j < n; const float rise = (a_ ? full - r.h[i - 1] : 0) + (b_ ? full - r.h[j] : 0); if ((a_ || b_) && (j - i) * r.step < rise + kDip) { const float to = a_ && b_ ? std::max(r.h[i - 1], r.h[j]) : a_ ? r.h[i - 1] : r.h[j]; for (int k = i; k < j; ++k) r.h[k] = std::max(to, std::min(full, s.feet.z + kRaised)); } i = j;
    }
    Calm(r.h.data(), n, r.step);
}
// part: the parts of buildings near him, and the things (build false) that go with them. What it says of a thing or of a part that nothing here touches is what the rule before said
inline std::vector<Answer> Make(const std::vector<Part>& part, const Site& s, Counts* count = nullptr, Valley* valley = nullptr)
{
    std::vector<Answer> out(part.size()); Counts c; Valley bay = Bay(s); std::vector<std::vector<Wall>> walls(part.size()); std::vector<char> mine(part.size(), 0), lone(part.size(), 0); std::vector<Wall> round;
    for (size_t i = 0; i < part.size(); ++i)
    {
        const Part& p = part[i]; out[i].by = p.by; out[i].stump = p.stump; if (!p.build) continue; mine[i] = s.inside && s.own && p.house && s.own->count(p.house); if (p.walls) for (const Wall& e : *p.walls) { Wall w; if (Placed(e, p.axis, p.at, p.scale, w)) walls[i].push_back(w); }
        bool two = false; for (const Wall& e : walls[i]) two = two || std::fabs(e.n[0] * walls[i][0].n[0] + e.n[1] * walls[i][0].n[1]) < 0.7f; lone[i] = walls[i].size() >= 3 && two && p.half[0] >= 150 && p.half[1] >= 150 && p.half[2] >= 150; if (lone[i] && (std::fabs(s.feet.x - p.mid[0]) > p.half[0] || std::fabs(s.feet.y - p.mid[1]) > p.half[1] || p.mid[2] + p.half[2] < s.feet.z + kRail)) mine[i] = 0;   /* (a house that only touches his is another house) */ if (mine[i]) round.insert(round.end(), walls[i].begin(), walls[i].end());
    }
    const Lines sight = Sight(s, round); if (s.inside) Widen(bay, sight); if (valley) *valley = bay; struct Of { int part, row; Wall w; }; std::vector<Of> of; std::vector<Row> row;
    // ---- does the valley leave enough of the ground round him? Otherwise the house that costs the most of it goes as before, and so on ----
    std::unordered_set<int> flat; std::vector<int> house(part.size(), 0); if (!s.inside)
    {
        // what counts to no house (a cornice, a vent on the roof) goes with the one it touches
        std::vector<int> free_; for (size_t i = 0; i < part.size(); ++i) { house[i] = part[i].build ? part[i].house : 0; if (part[i].build && part[i].by && !house[i]) free_.push_back((int)i); } for (bool more = true; more;) { more = false; for (int i : free_) if (!house[i]) for (size_t j = 0; j < part.size(); ++j) { const Part &p = part[i], &q = part[j]; if (house[j] && q.by && std::fabs(p.mid[0] - q.mid[0]) < p.half[0] + q.half[0] + 8 && std::fabs(p.mid[1] - q.mid[1]) < p.half[1] + q.half[1] + 8 && std::fabs(p.mid[2] - q.mid[2]) < p.half[2] + q.half[2] + 8) { house[i] = house[j]; more = true; break; } } }
        std::vector<P3> g; if (s.ground) for (const P3& q : *s.ground) if (std::hypot(q.x - s.feet.x, q.y - s.feet.y) < kNear) g.push_back({ q.x, q.y, q.z + 4 }); if (g.size() > 64) { for (int k = 0; k < 64; ++k) g[k] = g[k * g.size() / 64]; g.resize(64); }
        const int kPlaces = s.ground ? (int)g.size() : 48; for (int k = 0; !s.ground && k < kPlaces; ++k) { const float r = kNear * std::sqrt((k + 0.5f) / kPlaces); g.push_back({ s.feet.x + std::cos(k * 2.3999632f) * r, s.feet.y + std::sin(k * 2.3999632f) * r, s.feet.z + 4 }); }
        struct Hides { uint64_t now = 0, then = 0; }; uint64_t open = 0, stays = 0; std::unordered_map<int, Hides> hides;   // now: behind what the valley leaves of the house; then: behind what the rule before leaves of it
        for (int k = 0; k < kPlaces; ++k) { bool in = false; for (size_t i = 0; i < part.size() && !in; ++i) { const Part& p = part[i]; in = p.build && std::fabs(g[k].x - p.mid[0]) < p.half[0] && std::fabs(g[k].y - p.mid[1]) < p.half[1] && (lone[i] || p.mid[2] - p.half[2] > s.feet.z + 100); } if (!in) open |= 1ull << k; }   // (not what lies in a house)
        for (size_t i = 0; i < part.size(); ++i)
        {
            const Part& p = part[i]; if (!p.build || (p.by && !house[i])) continue; Hides one; for (int k = 0; k < kPlaces; ++k)
            {
                const float d[3] = { s.lens.x - g[k].x, s.lens.y - g[k].y, s.lens.z - g[k].z }, a[3] = { g[k].x, g[k].y, g[k].z }; float t0 = 0, t1 = 1; for (int c = 0; c < 3; ++c) { const float lo = p.mid[c] - p.half[c] - a[c], hi = p.mid[c] + p.half[c] - a[c]; if (std::fabs(d[c]) < 1e-3f) { if (lo > 0 || hi < 0) t1 = -1; continue; } const float x = lo / d[c], y = hi / d[c]; t0 = std::max(t0, std::min(x, y)); t1 = std::min(t1, std::max(x, y)); } if (t0 >= t1) continue;
                bool now = !p.by; for (int q = 0; q <= 4 && !now; ++q) { const float t = t0 + (t1 - t0) * q / 4; now = a[2] + d[2] * t < bay.At(a[0] + d[0] * t, a[1] + d[1] * t); } one.now |= (uint64_t)now << k; one.then |= (uint64_t)(p.by == 2 && a[2] + d[2] * t0 < p.stump) << k;
            }
            if (!p.by) stays |= one.now; else { Hides& h = hides[house[i]]; h.now |= one.now; h.then |= one.then; }
        }
        const auto bits = [](uint64_t m) { int n = 0; for (; m; m &= m - 1) ++n; return n; }; const int all = bits(open); const auto left = [&](int but) { uint64_t m = stays; for (const auto& e : hides) m |= e.first == but || flat.count(e.first) ? e.second.then : e.second.now; return all < 12 ? 1.f : (float)bits(open & ~m) / all; };
        if (s.memory)
        {
            auto& was = s.memory->flat; for (auto e = was.begin(); e != was.end();) { if (!hides.count(e->first)) { e = was.erase(e); continue; } flat.insert(e->first); ++e; }
            for (auto e = was.begin(); e != was.end();) { flat.erase(e->first); if (left(0) >= kSeenAgain) e->second -= s.dt; else e->second = kSeenHold; if (e->second <= 0) { e = was.erase(e); continue; } flat.insert(e->first); ++e; }
        }
        while (left(0) < kSeen) { int worst = 0; float most = left(0) + kGain; for (const auto& e : hides) if (!flat.count(e.first)) { const float n = left(e.first); if (n > most || (n == most && worst && e.first < worst)) { most = n; worst = e.first; } } if (!worst) break; flat.insert(worst); if (s.memory) s.memory->flat[worst] = kSeenHold; }
        c.flat = (int)flat.size(); c.seen = left(0);
    }
    for (size_t i = 0; i < part.size(); ++i)
    {
        const Part& p = part[i]; if (!p.build || !p.by) continue; Answer& a = out[i];
        if (!mine[i])
        {
            if (flat.count(house[i])) continue; if (s.inside && !lone[i]) continue;   // (what stands about him in a ruin of many parts is not always counted to his house)
            // a small part is cut whole or not at all
            const bool small_ = p.half[2] < 60 && std::max(p.half[0], p.half[1]) < 100; if (small_) { bool clear = true; for (int k = 0; k < 9 && clear; ++k) { const float x = p.mid[0] + (k % 3 - 1) * p.half[0], y = p.mid[1] + (k / 3 - 1) * p.half[1]; clear = p.mid[2] + p.half[2] <= bay.At(x, y); } if (clear) { a.by = 0; ++c.back; } else a.by = 1; continue; }
            a.valley = true; a.by = 2; a.stump = -kWhole; ++c.valleys; for (const Wall& w : walls[i]) if (SameSide(w, s, sight)) { Line l; l.w = w; l.whole = true; a.line.push_back(l); }
        }
        else if (lone[i] || (s.pieces && !walls[i].empty() && (p.by == 2 || p.mid[2] - p.half[2] < s.feet.z + 100)))
        {
            for (const Wall& w : walls[i])
            {
                if (SameSide(w, s, sight)) { Line l; l.w = w; l.whole = true; a.line.push_back(l); continue; } int at = -1;
                if (!lone[i]) for (size_t k = 0; k < row.size() && at < 0; ++k) { Wall& r = row[k].w; const float g = r.n[0] * w.n[0] + r.n[1] * w.n[1]; if (std::fabs(g) < 0.999f || std::fabs(g * w.d - r.d) > 24 || w.low > r.high || w.high < r.low) continue; const float f0 = g > 0 ? w.from : -w.to, f1 = g > 0 ? w.to : -w.from; if (f0 > r.to + 96 || f1 < r.from - 96) continue; r.from = std::min(r.from, f0); r.to = std::max(r.to, f1); r.low = std::min(r.low, w.low); r.high = std::max(r.high, w.high); r.half = std::max(r.half, w.half); at = (int)k; }
                if (at < 0) { at = (int)row.size(); row.push_back({}); row.back().w = w; } of.push_back({ (int)i, at, w });
            }
            if (a.by == 1) { a.by = 2; a.stump = -kWhole; }
        }
    }
    for (Row& r : row) Grid(r); for (const Of& e : of) Open(row[e.row], e.w, s.feet.z + kOpen); for (Row& r : row) Ask(r, s, sight);
    for (const Of& e : of)
    {
        const Row& r = row[e.row]; const Wall& w = e.w; Line l; l.w = w; const float length = w.to - w.from, turn = r.w.n[0] * w.n[0] + r.w.n[1] * w.n[1] > 0 ? 1.f : -1.f; l.nodes = std::clamp((int)std::ceil(length / kStep) + 1, 2, (int)kNodes); l.step = length / (l.nodes - 1);
        for (int k = 0; k < l.nodes; ++k) { const float u = w.from + k * l.step; l.h[k] = r.At(r.h, turn * u); const float rail = w.rail[std::clamp((int)((u - w.from) / length * kNodes), 0, kNodes - 1)]; if (rail < s.feet.z + kOpen && r.Near(r.rail, turn * u) > rail) l.h[k] = std::max(l.h[k], rail + 4); l.h[k] = std::min(l.h[k], w.high + 1); } out[e.part].line.push_back(l);   /* (never higher than the wall itself: what stands over it, a chimney, is no part of it) */
    }
    // a wall that stands whole and has an arch in it (a stage): the pillar where it meets a low wall belongs to that one
    for (size_t i = 0; i < part.size(); ++i) if (mine[i] && lone[i]) for (Line& l : out[i].line)
    {
        if (!l.whole) continue; const Wall& a = l.w; const float wide = (a.to - a.from) / kNodes; int c[2] = { 0, 0 }; while (c[0] < kNodes && a.rail[c[0]] >= s.feet.z + kOpen) ++c[0]; if (c[0] == kNodes) continue; while (a.rail[kNodes - 1 - c[1]] >= s.feet.z + kOpen) ++c[1]; bool low[2] = {};
        for (int end = 0; end < 2; ++end)
        {
            if (c[end] * wide > 256) continue; const float u = end ? a.to : a.from, x = a.n[0] * a.d - a.n[1] * u, y = a.n[1] * a.d + a.n[0] * u;
            for (const Of& e : of) { const Wall& b = e.w; if (std::fabs(a.n[0] * b.n[0] + a.n[1] * b.n[1]) > 0.7f || !lone[e.part]) continue; const float t = Along(b, x, y); if (std::fabs(Across(b, x, y)) > b.half + 24 || t < b.from - a.half - 24 || t > b.to + a.half + 24) continue; const Row& r = row[e.row]; const float turn = r.w.n[0] * b.n[0] + r.w.n[1] * b.n[1] > 0 ? 1.f : -1.f; if (r.At(r.h, turn * t) <= s.feet.z + kRaised + 1) low[end] = true; }
        }
        if (!low[0] && !low[1]) continue; l.whole = false; l.nodes = kNodes; l.step = (a.to - a.from) / (kNodes - 1); for (int k = 0; k < kNodes; ++k) { const float u = k * l.step; float h = a.high + 1; for (int end = 0; end < 2; ++end) if (low[end]) h = std::min(h, s.feet.z + kRaised + std::max(0.f, (end ? a.to - a.from - u : u) - c[end] * wide - 24)); l.h[k] = h; }
    }
    // a sheet on a wall (a stain, a poster) goes as the wall does
    if (s.inside) for (size_t i = 0; i < part.size(); ++i)
    {
        const Part& p = part[i]; if (!p.build || p.by == 1 || !out[i].line.empty() || walls[i].size() != 1 || walls[i][0].half > 6) continue; const Wall& w = walls[i][0];
        for (const Of& e : of)
        {
            const Wall& b = e.w; const float g = w.n[0] * b.n[0] + w.n[1] * b.n[1]; if (std::fabs(g) < 0.999f || std::fabs(g * w.d - b.d) > b.half + 16) continue; const float f0 = g > 0 ? w.from : -w.to, f1 = g > 0 ? w.to : -w.from; if (std::min(f1, b.to) - std::max(f0, b.from) < 0.5f * (f1 - f0)) continue;
            const Row& r = row[e.row]; const float turn = r.w.n[0] * w.n[0] + r.w.n[1] * w.n[1] > 0 ? 1.f : -1.f, length = w.to - w.from; Line l; l.w = w; l.nodes = std::clamp((int)std::ceil(length / kStep) + 1, 2, (int)kNodes); l.step = length / (l.nodes - 1); bool all = true; for (int k = 0; k < l.nodes; ++k) { l.h[k] = std::min(w.high + 1, r.At(r.h, turn * (w.from + k * l.step))); all = all && l.h[k] > w.high; } if (all) continue; out[i].by = 2; out[i].stump = -kWhole; out[i].line.push_back(l); break;
        }
    }
    // what hung on a part that stands again
    if (!s.inside) for (size_t i = 0; i < part.size(); ++i) { const Part& p = part[i]; if (p.build || p.by != 1) continue; bool clear = true; for (int k = 0; k < 9 && clear; ++k) clear = p.mid[2] + p.half[2] <= bay.At(p.mid[0] + (k % 3 - 1) * p.half[0], p.mid[1] + (k / 3 - 1) * p.half[1]); if (!clear) continue; for (size_t j = 0; j < part.size(); ++j) if (out[j].valley) { const Part& q = part[j]; if (std::fabs(p.mid[0] - q.mid[0]) < q.half[0] + 24 && std::fabs(p.mid[1] - q.mid[1]) < q.half[1] + 24 && std::fabs(p.mid[2] - q.mid[2]) < q.half[2] + 24) { out[i].by = 0; ++c.back; break; } } }
    for (const Answer& a : out) { c.parts += a.valley || !a.line.empty(); c.lines += (int)a.line.size(); c.most = std::max(c.most, (int)a.line.size()); for (const Line& l : a.line) c.whole += l.whole; } c.rows = (int)row.size(); if (count) *count = c; return out;
}
inline float At(const Line& l, float along) { if (l.whole) return kWhole; const float u = std::clamp((along - l.w.from) / l.step, 0.f, (float)(l.nodes - 1)); const int i = std::min((int)u, l.nodes - 2); return l.h[i] + (l.h[i + 1] - l.h[i]) * (u - i); }
// How high the place may be: the highest of the walls it lies in; otherwise what the rule for the rest of the object says
inline float Top(const Line* l, int n, float x, float y, float rest)
{
    float top = -kWhole; for (int k = 0; k < n; ++k) { const Wall& w = l[k].w; const float a = Along(w, x, y); if (std::fabs(Across(w, x, y)) > w.half + 2 || a < w.from - 2 || a > w.to + 2) continue; top = std::max(top, At(l[k], a)); } return top > -kWhole ? top : rest;
}
struct Door
{
    bool in = false; P3 last = {}; std::unordered_set<int> own;
    bool Step(bool inside, const std::unordered_set<int>& houses, P3 feet) { if (inside) { in = true; last = feet; own = houses; } else if (in && (std::hypot(feet.x - last.x, feet.y - last.y) > kDoor || std::fabs(feet.z - last.z) > kDoor)) { in = false; own.clear(); } return in; }
};
// What is shown of a line while he walks: a quarter of a second down, two seconds of rest before it comes up again, and then slowly. full: as high as the wall is
struct Hold
{
    float shown[kNodes] = {}, wait[kNodes] = {}; bool any = false;
    void Step(const Line& l, float dt) { const float full = l.w.high + 1; for (int i = 0; i < kNodes; ++i) { const float to = l.whole ? full : std::min(full, l.h[std::min(i, l.nodes - 1)]); float& s = shown[i]; if (!any) s = full; if (to < s - 0.5f) { s = std::max(to, s - std::max(288 * dt, (s - to) * std::min(1.f, 12 * dt))); wait[i] = 2; } else if (to > s + 0.5f) { if (wait[i] > 0) wait[i] -= dt; else s = std::min(to, s + std::max(48.f, (to - s) * 1.5f) * dt); } } any = true; }
};
// ---- for the shader: from his feet (x, y) and over the map's zero (z) ----
struct F4 { float x, y, z, w; };
inline int Pack(const Answer& a, const Valley& v, const Hold* hold, P3 zero, float low, std::vector<F4>& out)   // the header and its entries, one after another; hold: one for each line, or none. The number of the header
{
    const int at = (int)out.size(), n = (int)a.line.size() + a.valley; out.push_back({ (float)(at + 1), (float)n, low - zero.z, 0 });
    for (size_t k = 0; k < a.line.size(); ++k)
    {
        const Line& l = a.line[k]; const Wall& w = l.w; const float along = w.n[0] * zero.y - w.n[1] * zero.x; const int nodes = l.whole ? 2 : l.nodes; const float step = l.whole ? w.to - w.from : l.step; out.push_back({ w.n[0], w.n[1], w.d - w.n[0] * zero.x - w.n[1] * zero.y, w.half + 2 }); out.push_back({ w.from - along, 1 / step, (float)(nodes - 1), 1 });
        float h[kNodes]; bool all = true; for (int i = 0; i < kNodes; ++i) { const float g = hold ? hold[k].shown[i] : l.whole ? w.high + 1 : l.h[std::min(i, l.nodes - 1)]; all = all && g >= w.high; h[i] = g - zero.z; } if (all && l.whole) for (float& g : h) g = 1e6f; for (int i = 0; i < kNodes; i += 4) out.push_back({ h[i], h[i + 1], h[i + 2], h[i + 3] });
    }
    if (a.valley) { out.push_back({ v.n[0], v.n[1], v.d - v.n[0] * zero.x - v.n[1] * zero.y, v.half }); out.push_back({ v.along - (v.n[0] * zero.y - v.n[1] * zero.x), v.slope, v.base - zero.z, 2 }); for (int i = 0; i < 4; ++i) out.push_back({ 0, 0, 0, 0 }); } return at;
}
// Word for word what the pixel shader does with it: how high the place (from his feet, over the map's zero) may be. rest: what the rest of the object has without a valley
inline float Look(const F4* t, int header, float x, float y, float rest)
{
    const F4 h = t[header]; float top = -1e6f, other = rest; const int first = (int)h.x, n = (int)h.y;
    for (int k = 0; k < n; ++k)
    {
        const F4 *e = t + first + 6 * k, a = e[0], b = e[1]; const float across = a.x * x + a.y * y - a.z, along = a.x * y - a.y * x; if (b.w == 2) { other = std::max(h.z, b.z + b.y * (along - b.x)) + std::max(0.f, std::fabs(across) - a.w); continue; }
        const float u = (along - b.x) * b.y; if (std::fabs(across) > a.w || u < -2 * b.y || u > b.z + 2 * b.y) continue; const float q = std::clamp(u, 0.f, b.z); const int i = std::min((int)q, (int)b.z - 1); const float* g = &e[2].x; top = std::max(top, g[i] + (g[i + 1] - g[i]) * (q - i));
    }
    return top > -1e6f ? top : other;
}
}
