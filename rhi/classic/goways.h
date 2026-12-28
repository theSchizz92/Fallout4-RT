// Where somebody in a fight goes on the hexagons, and when he is held up (docs\classic\DESIGN.md 5 and 6). No Windows, no game: tested by goways_test.cpp.
//
// Clock: the time that is played. It stands while a menu is open, and a picture that took long counts as a short one: no limit of a fight runs out while nobody plays.
// Progress: is somebody getting nearer to the end of his way? Going to and fro on the spot, or pushing against something, is no getting nearer.
// Field: how far every hexagon is from one place, over the ground that is free. Choose: the hexagon a walk of so many steps ends on: the one from which the way that is left is shortest, never a worse one than where he stands.
#pragma once
#include "hexpath.h"
namespace goways {
using hexes::Grid; using hexes::V3;
struct Clock { double at, last = -1; double Tick(double wall, bool stopped, double most = 100) { if (last >= 0 && !stopped && wall > last) at += std::min(wall - last, most); last = wall; return at; } };
struct Progress {
    double since = 0, gained = 0; float best = FLT_MAX, faced = 0; bool off = false;   // off: he has set off
    void Start(double t) { since = gained = t; best = FLT_MAX; off = false; }
    void Wait(double until) { since = gained = std::max(since, until); }   // a door is being opened for him
    // left: units still to go along the way; first: how long he may take to set off, most: how long he may be without getting nearer after that. Turning counts too, for a while
    bool Held(double t, float left, float facing, double first, double most)
    {
        if (best == FLT_MAX) { best = left; faced = facing; } if (left < best - 3) { best = left; since = gained = t; off = true; } else if (std::fabs(hexpath::Turned(facing, faced)) > 0.15f) { faced = facing; if (t - gained < (off ? 1.5 * most : first + most) && t > since) since = t; } return t - since > (off ? most : first);
    }
};
// How far along its way a body is, as units still to go. Never more than before on the same way.
inline float Left(const std::vector<hexpath::Point>& way, const hexpath::Walker& w) { if (w.at + 1 >= way.size()) return 0; const V3 &a = way[w.at].at, &b = way[w.at + 1].at; return (1 - w.along) * std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)) + hexpath::Length(way, w.at + 1); }

// Ask somebody of one's own side to step aside, or go round him? Hexagons of the way round him and of the one through his place.
inline bool Rather(int round, int through) { return round > through + 6; }
// A body that hovers, moved along a way by us: evenly, over the ground as high as it was, slower on the last units.
struct Flight {
    V3 at{}; float over = 60, pace = 0;
    bool Step(const std::vector<hexpath::Point>& way, hexpath::Walker& w, float dt, bool run, V3& go)   // true: it is there. go: what it goes in this frame
    {
        w.Locate(way, at); const float left = Left(way, w); pace = std::min(std::min(run ? 460.f : 200.f, pace + 1500 * dt), std::max(90.f, std::sqrt(2 * 1100 * left))); go = w.Go(way, at, pace * dt); at.x += go.x; at.y += go.y;
        const size_t k = std::min(w.at + 1, way.size() - 1); const V3 &q = way[k].at, &o = way[k ? k - 1 : 0].at; const float u = std::min(1.f, std::max(0.f, w.along)), z = std::max(o.z + (q.z - o.z) * u, std::min(o.z, q.z)) + over, dz = z - at.z, most = 300 * dt; at.z += dz > most ? most : dz < -most ? -most : dz;
        const V3 end = way.back().at; const float x = end.x - at.x, y = end.y - at.y; if (x * x + y * y >= 1.5f * 1.5f) return false; at.x = end.x; at.y = end.y; return true;
    }
};

using Cuts = std::vector<std::pair<int, int>>;   // steps nobody can take; a node that has some carries 0x80 in shut
struct Field {
    std::vector<float> cost; std::vector<int> from, hexes; std::vector<unsigned> seen, done; std::vector<int> order; unsigned turn = 0; std::vector<hexpath::Finder::Open> heap;   // order: the nodes, nearest first
    bool Has(int n) const { return n >= 0 && n < (int)done.size() && done[n] == turn; }
    // block: which bits of shut keep one out. The first node may be shut
    void Flood(const Grid& g, int start, const unsigned char* shut, const Cuts& cuts, float most, unsigned char block = 0x7f)
    {
        const int count = (int)g.nodes.size(); order.clear(); if ((int)cost.size() < count) { cost.resize(count); from.resize(count); hexes.resize(count); seen.resize(count, 0); done.resize(count, 0); } if (++turn == 0) { std::fill(seen.begin(), seen.end(), 0u); std::fill(done.begin(), done.end(), 0u); turn = 1; } if (start < 0 || start >= count) return;
        heap.assign(1, { 0, start }); cost[start] = 0; from[start] = -1; hexes[start] = 0; seen[start] = turn;
        while (!heap.empty()) { std::pop_heap(heap.begin(), heap.end()); const int n = heap.back().n; heap.pop_back(); if (done[n] == turn) continue; done[n] = turn; order.push_back(n);
            for (const auto& l : g.nodes[n].links) { if (done[l.to] == turn || (shut && shut[l.to] & block)) continue; if (shut && shut[n] & 0x80) { bool cut = false; for (const auto& c : cuts) if (c.first == n && c.second == l.to) { cut = true; break; } if (cut) continue; }
                const float c = cost[n] + std::max(1.f, g.nodes[l.to].cost) + (l.kind == 0 && l.width < 20 ? 0.3f : 0); if (c > most || (seen[l.to] == turn && cost[l.to] <= c)) continue; seen[l.to] = turn; cost[l.to] = c; from[l.to] = n; hexes[l.to] = hexes[n] + 1; heap.push_back({ c, l.to }); std::push_heap(heap.begin(), heap.end()); } }
    }
    std::vector<int> Way(int to) const { std::vector<int> w; if (Has(to)) for (int k = to; k >= 0; k = from[k]) w.push_back(k); std::reverse(w.begin(), w.end()); return w; }
};
// Whoever stands somewhere is in the way of others, by his body and theirs: in the open one hexagon, in a gap everything beside him that is too near, though the hexagons there are others. Two bodies' halves are kClose.
static const float kClose = 42;
template <class F> void Beside(const Grid& g, V3 p, float r, F f)   // the hexagons that somebody at p leaves no room in
{
    const hexes::Hex h = g.layout.At(p.x, p.y); for (int q = -1; q <= 1; ++q) for (int k = -1; k <= 1; ++k) for (int n = g.First({ h.q + q, h.r + k }); n >= 0; n = g.nodes[n].next) { const auto& o = g.nodes[n]; if (p.z < o.low - 60 || p.z > o.high + 60) continue; const float x = o.at.x - p.x, y = o.at.y - p.y; if (o.hex == h || x * x + y * y < r * r) f(n); }
}
inline bool Close(V3 p, const hexes::Link& l, float r) { if (l.width < 39) r += 30 - l.width / 2; const float x = l.over.x - p.x, y = l.over.y - p.y; return l.kind == 0 && x * x + y * y < r * r && std::fabs(l.over.z - p.z) < 80; }   // a step shorter than a hexagon's side ends at a wall: it has to keep off that as well
inline void Stands(const Grid& g, V3 p, unsigned char* shut, Cuts& cuts, unsigned char bit = 1, float r = kClose)
{
    Beside(g, p, r, [&](int n) { shut[n] |= bit; }); const hexes::Hex h = g.layout.At(p.x, p.y); for (int d = -1; d < 6; ++d) for (int n = g.First(d < 0 ? h : hexes::Step(h, d)); n >= 0; n = g.nodes[n].next) if (!(shut[n] & bit)) for (const auto& l : g.nodes[n].links) if (!(shut[l.to] & bit) && Close(p, l, r - 4)) { cuts.push_back({ n, l.to }); shut[n] |= 0x80; }
}
// Does somebody at p shut this way? Asked just as the ways are closed: in a gap he is in the way from the side, though he stands on none of its hexagons.
inline bool InWay(const Grid& g, const std::vector<int>& way, V3 p)
{
    static std::vector<unsigned char> shut; static Cuts cuts; shut.assign(g.nodes.size(), 0); cuts.clear(); Stands(g, p, shut.data(), cuts);
    for (size_t i = 1; i < way.size(); ++i) { if (shut[way[i]] & 1) return true; if (shut[way[i - 1]] & 0x80) for (const auto& c : cuts) if (c.first == way[i - 1] && c.second == way[i]) return true; } return false;
}
// A doorway, a gap: with somebody in this hexagon those round it do not hang together there. Who stands there is in everybody's way.
inline bool Narrow(const Grid& g, int node)
{
    const V3 at = g.nodes[node].at; int gone[16], out = 0; Beside(g, at, kClose, [&](int n) { if (out < 16) gone[out++] = n; }); const auto off = [&](int n) { for (int i = 0; i < out; ++i) if (gone[i] == n) return true; return false; };
    int next[32], n = 0; for (int i = 0; i < out; ++i) for (const auto& l : g.nodes[gone[i]].links) { const auto& o = g.nodes[l.to]; bool known = off(l.to) || o.links.size() < 2 || o.area < 0.3f; for (int k = 0; k < n && !known; ++k) known = next[k] == l.to; if (!known && n < 32) next[n++] = l.to; } if (n < 2) return false;
    int todo[128], have = 1, i = 0; todo[0] = next[0]; while (i < have) { const int k = todo[i++]; for (const auto& l : g.nodes[k].links) { if (have >= 128 || off(l.to) || hexes::Distance(g.nodes[l.to].hex, g.nodes[node].hex) > 3 || Close(at, l, kClose - 4)) continue; bool known = false; for (int j = 0; j < have && !known; ++j) known = todo[j] == l.to; if (!known) todo[have++] = l.to; } }
    for (int k = 1; k < n; ++k) { bool in = false; for (int j = 0; j < have && !in; ++j) in = todo[j] == next[k]; if (!in) return true; } return false;
}
enum How { kNone, kOpen, kThroughPeople, kNoWay };   // the way to the target: free; shut by people who may be gone next time; there is none, and he goes where he is nearest to it
struct Wish { int at = -1, target = -1, steps = 0; bool away = false; float unclear = 0; };   // unclear: what a place without a clear line to the target counts for, in hexagons (0: he strikes, and needs none)
struct Goal { int node = -1, hexes = 0; float left = 0; How how = kNone; };
// may(node): may a walk end there; clear(node): is the target in plain view from there (asked for a few only)
template <class May, class Clear> Goal Choose(const Grid& g, Field& there, Field& back, const Wish& w, const unsigned char* shut, const Cuts& cuts, const Cuts& doors, May may, Clear clear, float far_ = 250)   // cuts: all of them; doors: those that stay when people go
{
    Goal best; if (w.at < 0 || w.target < 0 || w.steps <= 0) return best; there.Flood(g, w.at, shut, cuts, w.steps * 1.4f + 0.5f); back.Flood(g, w.target, shut, cuts, far_); best.how = back.Has(w.at) ? kOpen : kThroughPeople;
    // whoever stands there marks his own hexagon too: the way back ends beside it
    if (!back.Has(w.at)) { float near_ = FLT_MAX; for (const auto& l : g.nodes[w.at].links) if (back.Has(l.to)) { bool cut = false; if (shut && shut[l.to] & 0x80) for (const auto& c : cuts) cut = cut || (c.first == l.to && c.second == w.at); if (!cut) near_ = std::min(near_, back.cost[l.to]); }
        if (near_ < FLT_MAX) { best.how = kOpen; back.cost[w.at] = near_ + 1; back.done[w.at] = back.turn; } else { back.Flood(g, w.target, shut, doors, far_, 0x7a); if (!back.Has(w.at)) best.how = kNoWay; } }   // 0x7a: people (1) and what held him up before (4) are left out
    const V3 to = g.nodes[w.target].at; const auto straight = [&](int n) { const V3& o = g.nodes[n].at; const float x = o.x - to.x, y = o.y - to.y, z = 3 * (o.z - to.z); return std::sqrt(x * x + y * y + z * z) / g.layout.size; };
    const auto left = [&](int n) { if (w.away) return -(back.Has(n) ? back.cost[n] : far_) - straight(n); return best.how == kNoWay ? straight(n) : back.Has(n) ? back.cost[n] : 1e6f; };
    const float here = left(w.at), stay = here + (w.unclear > 0 && !clear(w.at) ? w.unclear : 0), gain = best.how == kOpen || w.away ? 0.9f : 1.9f; struct Try { float score; int node; }; std::vector<Try> all;
    for (int n : there.order) { if (n == w.at || there.hexes[n] > w.steps) continue; const float l = left(n); if (l > 1e5f || (!w.unclear && l > here - gain) || (w.unclear > 0 && l > stay - gain)) continue; all.push_back({ l + 0.02f * there.hexes[n], n }); }
    std::sort(all.begin(), all.end(), [](const Try& a, const Try& b) { return a.score < b.score; }); float score = stay - gain; int asked = 0;
    const auto take = [&](int i) { const Try& t = all[i]; float s = t.score; if (w.unclear > 0) { ++asked; if (!clear(t.node)) s += w.unclear; } if (s >= score) return false; if (Narrow(g, t.node)) s += 1.5f; if (s >= score || !may(t.node)) return false; score = s; best.node = t.node; best.hexes = there.hexes[t.node]; best.left = left(t.node); return s < t.score + 1; };   // true: in view, and not in a gap: none after it is better
    const int m = (int)all.size(), step = w.unclear > 0 ? 1 + m / 30 : 1; int hit = -1; for (int i = 0; i < m && all[i].score < score; i += step) if (take(i)) { hit = i; break; } if (step > 1 && hit > 0) for (int i = hit - step + 1; i < hit; ++i) if (take(i)) break;   // few lines of fire: every so many of them first, then those just before the first good one
    return best;
}
}   // namespace goways
