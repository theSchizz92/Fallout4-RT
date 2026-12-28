// houseline.h : where a house stands on the ground: one straight line for each of its outer sides, however many pieces the side is built of. No Windows, no game: houseline_test.cpp.
// A house that hides him is drawn up to the ground line of the wall nearest him: what lies over the plane through that line and the eye goes, the rest stays. The line has to belong to the house and not to him, or it would jump from piece to piece while he walks.
//   Rows     the walls of all its pieces (wallline.h), those in one line as one, whatever door, window or gap is between them, and however many storeys stand on one another
//   Sides    of these the outer ones: nothing of the house stands beyond them. Out of the house alone: made once and kept until the house changes
//   Between  the row nearest him that lies between him and the eye: for inner corners, courts and ruins, where he is outside no side
//   Foot     how high the ground is at the side, before him
#pragma once
#include "wallline.h"
#include <functional>
namespace houseline {
using wallline::P3; using wallline::Part; using wallline::Wall;
static const float kBare = 1e9f, kTurn = 0.9945f, kStack = 72, kGap = 400, kShortest = 192, kStep = 64, kApart = 160, kBeyond = 1200, kInner = 0.45f;   // kTurn: walls within 6 degrees go in one direction; kStack: so far apart they may lie and still be one side (a bay, a buttress, a step in the front); kGap: so wide a gap a side runs on over; kApart: walls nearer to each other belong to one building (an alley is 256 wide); kBeyond, kInner: a row is no outer side when so near beyond it something else of the building stands along so much of it
inline bool Known(float h) { return std::fabs(h) < 1e8f; }
typedef std::function<float(float, float)> Ground;                       // how high the ground is there; anything beyond 1e8 either way: not known (objplan.h says -1e30, others 1e9)
struct Side { float n[2] = {}, d = 0, from = 0, to = 0, low = 0, high = 0, built = 0; };   // n: level, one long, out of the house; outside: n * p > d. from, to: along (-n.y, n.x). low, high: of its walls; built: how much of its length is wall
inline float Out(const Side& s, float x, float y) { return s.n[0] * x + s.n[1] * y - s.d; }
inline float Along(const Side& s, float x, float y) { return s.n[0] * y - s.n[1] * x; }
inline void At(const Side& s, float along, float& x, float& y) { x = s.n[0] * s.d - s.n[1] * along; y = s.n[1] * s.d + s.n[0] * along; }
inline float Far(const Side& s, float x, float y) { const float u = Along(s, x, y); return std::hypot(Out(s, x, y), std::max({ 0.f, s.from - u, u - s.to })); }   // how far he is from it

// The walls of the house where they stand. base: only what comes down to so much over the land (0: all)
inline std::vector<Wall> Walls(const std::vector<const Part*>& house, const Ground& land, float base = 130, std::vector<int>* whole = nullptr)   // whole: for each wall the piece it is of when that is a house by itself, or -1
{
    std::vector<Wall> w; if (whole) whole->clear(); for (size_t i = 0; i < house.size(); ++i) if (const Part* p = house[i]; p->walls)
    {
        const auto& of = *p->walls; int big = 0; bool two = false; for (const Wall& e : of) { big += e.to - e.from >= 300; two = two || std::fabs(e.n[0] * of[0].n[0] + e.n[1] * of[0].n[1]) < 0.7f; } const int by = of.size() >= 4 && two && big >= 3 ? (int)i : -1; for (const Wall& e : of)
    {
        Wall o; if (!wallline::Placed(e, p->axis, p->at, p->scale, o)) continue;
        if (base > 0 && land) { const float u = (o.from + o.to) / 2, h = land(o.n[0] * o.d - o.n[1] * u, o.n[1] * o.d + o.n[0] * u); if (Known(h) && (o.low > h + base || o.high < h + 60)) continue; }
        w.push_back(o); if (whole) whole->push_back(by);
    } }
    return w;
}
// What counts as one house can be a whole block with streets through it: everything that touches. The buildings in it, by their walls on the ground: what is near each other; a house in one piece is one by itself
inline float Apart(const Wall& a, const Wall& b)   // between two walls seen from above
{
    float p[2][2][2]; const Wall* w[2] = { &a, &b }; for (int k = 0; k < 2; ++k) for (int e = 0; e < 2; ++e) { const float u = e ? w[k]->to : w[k]->from; p[k][e][0] = w[k]->n[0] * w[k]->d - w[k]->n[1] * u; p[k][e][1] = w[k]->n[1] * w[k]->d + w[k]->n[0] * u; }
    const float a0 = wallline::Across(a, p[1][0][0], p[1][0][1]), a1 = wallline::Across(a, p[1][1][0], p[1][1][1]), b0 = wallline::Across(b, p[0][0][0], p[0][0][1]), b1 = wallline::Across(b, p[0][1][0], p[0][1][1]);
    if (a0 * a1 < 0 && b0 * b1 < 0) return 0; float best = kBare; for (int k = 0; k < 2; ++k) for (int e = 0; e < 2; ++e) { const Wall& o = *w[!k]; const float u = wallline::Along(o, p[k][e][0], p[k][e][1]); best = std::min(best, std::hypot(wallline::Across(o, p[k][e][0], p[k][e][1]), std::max({ 0.f, o.from - u, u - o.to }))); } return best;
}
inline std::vector<std::vector<Wall>> Buildings(const std::vector<Wall>& w, const std::vector<int>& whole)
{
    std::vector<int> of(w.size()); for (size_t i = 0; i < w.size(); ++i) of[i] = (int)i; const std::function<int(int)> root = [&](int i) { while (of[i] != i) i = of[i] = of[of[i]]; return i; };
    for (size_t i = 0; i < w.size(); ++i) for (size_t j = i + 1; j < w.size(); ++j)
    {
        const int a = root((int)i), b = root((int)j); if (a == b) continue; const Wall &u = w[i], &v = w[j]; if (whole[i] >= 0 || whole[j] >= 0 ? whole[i] == whole[j] : Apart(u, v) <= kApart) of[a] = b;
    }
    std::vector<std::vector<Wall>> out; std::vector<int> at(w.size(), -1); for (size_t i = 0; i < w.size(); ++i) { const int k = root((int)i); if (at[k] < 0) { at[k] = (int)out.size(); out.push_back({}); } out[at[k]].push_back(w[i]); } return out;
}
struct Row { float n[2] = {}, from = 0, to = 0, face[2] = {}, low = 0, high = 0, built = 0, beyond[2] = {}; std::vector<int> of; };   // face: how far out it reaches along n, and against it: bays and buttresses left aside. beyond: along how much of it something else of the building stands on that side
inline std::vector<Row> Rows(const std::vector<Wall>& w)
{
    struct End { float d, a, b; }; const auto seen = [&](const Row& r, const Wall& e) { float d[2], u[2]; for (int k = 0; k < 2; ++k) { const float v = k ? e.to : e.from, x = e.n[0] * e.d - e.n[1] * v, y = e.n[1] * e.d + e.n[0] * v; d[k] = r.n[0] * x + r.n[1] * y; u[k] = r.n[0] * y - r.n[1] * x; } return End{ (d[0] + d[1]) / 2, std::min(u[0], u[1]), std::max(u[0], u[1]) }; };
    std::vector<Row> rows; std::vector<int> order(w.size()); for (size_t i = 0; i < w.size(); ++i) order[i] = (int)i; std::sort(order.begin(), order.end(), [&](int a, int b) { const float x = w[a].to - w[a].from, y = w[b].to - w[b].from; return x != y ? x > y : a < b; });   // the longest begin
    std::vector<char> in(w.size(), 0); for (int first : order)
    {
        if (in[first]) continue; Row r; r.n[0] = w[first].n[0]; r.n[1] = w[first].n[1]; r.from = w[first].from; r.to = w[first].to; r.of = { first }; in[first] = 1; float all = r.to - r.from, sum = all * w[first].d;
        for (bool more = true; more;)
        {
            more = false; for (int i : order)
            {
                if (in[i] || std::fabs(w[i].n[0] * r.n[0] + w[i].n[1] * r.n[1]) < kTurn) continue; const End e = seen(r, w[i]); if (std::fabs(e.d - sum / all) > kStack || e.a > r.to + kGap || e.b < r.from - kGap) continue;
                r.of.push_back(i); in[i] = 1; more = true; r.from = std::min(r.from, e.a); r.to = std::max(r.to, e.b); sum += (e.b - e.a) * e.d; all += e.b - e.a;
            }
        }
        if (r.to - r.from < kShortest) continue;
        for (int k = 0; k < 2; ++k)   // so far out that a third of what is built lies there or farther out
        {
            std::vector<std::pair<float, float>> f; float s = 0; for (int i : r.of) f.push_back({ (k ? -1 : 1) * seen(r, w[i]).d + w[i].half, w[i].to - w[i].from }); std::sort(f.begin(), f.end(), [](const auto& a, const auto& b) { return a.first > b.first; }); for (const auto& e : f) { s += e.second; r.face[k] = e.first; if (s >= all / 3) break; }
        }
        r.low = kBare; r.high = -kBare; std::vector<char> is((size_t)((r.to - r.from) / 32) + 1, 0); for (int i : r.of) { const End e = seen(r, w[i]); r.low = std::min(r.low, w[i].low); r.high = std::max(r.high, w[i].high); for (int k = std::max(0, (int)((e.a - r.from) / 32)); k <= std::min((int)is.size() - 1, (int)((e.b - r.from) / 32)); ++k) is[k] = 1; }
        int n = 0; for (char c : is) n += c; r.built = (float)n / is.size(); rows.push_back(std::move(r));
    }
    return rows;
}
inline Side Of(const Row& r, bool turned) { Side s; const float c = turned ? -1.f : 1.f; s.n[0] = c * r.n[0]; s.n[1] = c * r.n[1]; s.d = r.face[turned]; s.from = turned ? -r.to : r.from; s.to = turned ? -r.from : r.to; s.low = r.low; s.high = r.high; s.built = r.built; return s; }
// The outer sides of each of its buildings, the longest first. A row is one when beyond it, along less than kInner of its length, stands anything else of that building. Only what stands on the ground counts, unless nothing does. rows: all of them, for Between
inline std::vector<Side> Sides(const std::vector<const Part*>& house, const Ground& land, std::vector<Row>* rows = nullptr)
{
    std::vector<int> whole; std::vector<Wall> w = Walls(house, land, 130, &whole); if (w.empty()) w = Walls(house, nullptr, 0, &whole); if (rows) rows->clear(); std::vector<Side> out;
    for (const std::vector<Wall>& one : Buildings(w, whole))
    {
        std::vector<Row> all = Rows(one); struct P { float x, y; }; std::vector<P> at; for (const Wall& e : one) { const int n = std::max(1, (int)std::ceil((e.to - e.from) / kStep)); for (int k = 0; k <= n; ++k) { const float u = e.from + (e.to - e.from) * k / n; at.push_back({ e.n[0] * e.d - e.n[1] * u, e.n[1] * e.d + e.n[0] * u }); } }
        for (Row& r : all) for (int k = 0; k < 2; ++k)
        {
            const Side s = Of(r, k != 0); const int n = std::max(1, (int)((s.to - s.from) / kStep)); std::vector<char> hit(n, 0); int c = 0; for (const P& p : at) { const float o = Out(s, p.x, p.y), u = Along(s, p.x, p.y); if (o < 80 || o > kBeyond || u < s.from + 16 || u > s.to - 16) continue; char& h = hit[std::min(n - 1, (int)((u - s.from) / (s.to - s.from) * n))]; c += !h; h = 1; }
            r.beyond[k] = (float)c / n; if (r.beyond[k] < kInner) out.push_back(s);
        }
        if (rows) rows->insert(rows->end(), all.begin(), all.end());
    }
    // those in one line are one line: a ruin whose front has fallen in places, houses of one street
    for (bool more = true; more;) { more = false; for (size_t i = 0; i < out.size() && !more; ++i) for (size_t j = 0; j < out.size(); ++j) { Side &a = out[i], &b = out[j]; if (i == j || a.to - a.from < b.to - b.from || a.n[0] * b.n[0] + a.n[1] * b.n[1] < kTurn) continue; float x0, y0, x1, y1; At(b, b.from, x0, y0); At(b, b.to, x1, y1); const float u0 = Along(a, x0, y0), u1 = Along(a, x1, y1); if (std::fabs(Out(a, x0, y0)) > 32 || std::fabs(Out(a, x1, y1)) > 32 || std::min(u0, u1) > a.to + kGap || std::max(u0, u1) < a.from - kGap) continue; const float la = a.to - a.from, lb = b.to - b.from; a.from = std::min({ a.from, u0, u1 }); a.to = std::max({ a.to, u0, u1 }); a.built = std::min(1.f, (a.built * la + b.built * lb) / (a.to - a.from)); a.low = std::min(a.low, b.low); a.high = std::max(a.high, b.high); out.erase(out.begin() + j); more = true; break; } }
    std::sort(out.begin(), out.end(), [](const Side& a, const Side& b) { return a.to - a.from > b.to - b.from; }); return out;
}
// The row that the way from him to the eye crosses first, as a side of which he is outside
inline bool Between(const std::vector<Row>& rows, P3 feet, P3 eye, Side& to)
{
    float best = 1; for (const Row& r : rows) for (int k = 0; k < 2; ++k) { const Side s = Of(r, k != 0); const float a = Out(s, feet.x, feet.y), b = Out(s, eye.x, eye.y); if (a <= 0 || b >= 0) continue; const float t = a / (a - b), u = Along(s, feet.x + (eye.x - feet.x) * t, feet.y + (eye.y - feet.y) * t); if (t >= best || u < s.from - 32 || u > s.to + 32) continue; best = t; to = s; } return best < 1;
}
// How high the ground is at the side, over 256 of its length before him, just outside of it: a mean, so that it does not jump where the land steps. other: when nothing is known there
inline float Foot(const Side& s, float x, float y, const Ground& ground, float other)
{
    const float u = std::clamp(Along(s, x, y), s.from, s.to); float sum = 0, all = 0; for (int k = -4; k <= 4; ++k) for (float o : { 24.f, 56.f }) { float px, py; At(s, u + k * 32, px, py); const float h = ground ? ground(px + s.n[0] * o, py + s.n[1] * o) : kBare; if (!Known(h)) continue; const float g = 5.f - std::abs(k); sum += g * h; all += g; } return all > 0 ? sum / all : other;
}
}
