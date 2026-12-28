// Ways over the hexes of hexgrid.h, and how a body walks along one (docs\classic\DESIGN.md). No Windows, no game: tested by hexpath_test.cpp.
//
// Finder gives the same ways as Grid::Path, quickly enough for the game's own thread: its notes stand in arrays that are kept.
// Points turns a way into places to walk through: the middles of the hexes, and the opening itself where two hexes meet in a gap.
// (A body that only turns and does not walk does not turn in the game: it always walks, in a small bow when the way lies behind it.)
// Walker says every frame which way to face and how fast to go; it aims a little ahead on the way, so that the corners are round.
// With the clean step (hexmove.inl, F4RHI_CLASSIC_CLEANSTEP) it gives the step itself instead, along the way and onto its last place.
#pragma once
#include "hexgrid.h"
namespace hexpath {
using hexes::V3; using hexes::Grid;
struct Finder {
    unsigned char block = 0x7f;   // which bits of shut keep one out
    std::vector<float> g; std::vector<int> from; std::vector<short> dir; std::vector<unsigned> seen, done; unsigned turn = 0; int looked = 0;   // looked: nodes taken up by the last search
    std::vector<std::pair<int, int>> cuts;   // steps nobody can take (through a locked door); a node that has some carries 0x80 in shut
    struct Open { float f; int n; bool operator<(const Open& o) const { return f > o.f; } }; std::vector<Open> heap;
    bool Cut(int a, int b) const { for (const auto& c : cuts) if (c.first == a && c.second == b) return true; return false; }
    // The way with the fewest hexes; among equals the straighter one. shut: one byte a node, may be null; the last node may be shut. False: none, or longer than `most`.
    bool Path(const Grid& grid, int a, int b, const unsigned char* shut, float most, std::vector<int>& way)
    {
        way.clear(); looked = 0; const auto& nodes = grid.nodes; const int count = (int)nodes.size(); if (a < 0 || b < 0 || a >= count || b >= count) return false; if (a == b) { way.push_back(a); return true; }
        if ((int)g.size() < count) { g.resize(count); from.resize(count); dir.resize(count); seen.resize(count, 0); done.resize(count, 0); } if (++turn == 0) { std::fill(seen.begin(), seen.end(), 0u); std::fill(done.begin(), done.end(), 0u); turn = 1; }
        const V3 goal = nodes[b].at, start = nodes[a].at; const float gx = goal.x - start.x, gy = goal.y - start.y, gl = std::sqrt(gx * gx + gy * gy) + 1; heap.clear(); g[a] = 0; from[a] = -1; dir[a] = -1; seen[a] = turn; heap.push_back({ 0, a });
        while (!heap.empty()) { std::pop_heap(heap.begin(), heap.end()); const int n = heap.back().n; heap.pop_back(); if (done[n] == turn) continue; done[n] = turn; ++looked;
            if (n == b) { for (int k = b; k >= 0; k = from[k]) way.push_back(k); std::reverse(way.begin(), way.end()); return true; }
            for (const hexes::Link& l : nodes[n].links) { if (done[l.to] == turn || (l.to != b && shut && (shut[l.to] & block)) || (shut && (shut[n] & 0x80) && Cut(n, l.to))) continue; const hexes::Node& o = nodes[l.to]; const float off = std::fabs((o.at.x - start.x) * gy - (o.at.y - start.y) * gx) / gl / grid.layout.size;
                const float c = g[n] + std::max(1.f, o.cost) + (l.kind == 0 && l.width < 20 ? 0.3f : 0) + (dir[n] >= 0 && l.dir != dir[n] ? 0.002f : 0) + 0.0005f * off; if (c > most || (seen[l.to] == turn && g[l.to] <= c)) continue; seen[l.to] = turn; g[l.to] = c; from[l.to] = n; dir[l.to] = l.dir;
                heap.push_back({ c + hexes::Distance(o.hex, nodes[b].hex), l.to }); std::push_heap(heap.begin(), heap.end()); } }
        return false;
    }
};
// What hangs together has one number. Two nodes with different numbers: no way from one to the other, without looking for it.
inline std::vector<int> Islands(const Grid& g)
{
    std::vector<int> c(g.nodes.size(), -1), todo; int next = 0;
    for (int s = 0; s < (int)c.size(); ++s) { if (c[s] >= 0) continue; todo.assign(1, s); c[s] = next; while (!todo.empty()) { const int n = todo.back(); todo.pop_back(); for (const auto& l : g.nodes[n].links) if (c[l.to] < 0) { c[l.to] = next; todo.push_back(l.to); } } ++next; }
    return c;
}
// The outer edges of the surface, to keep a body's width away from them (the game's meshes run right up to the walls).
struct Walls {
    std::unordered_map<uint64_t, std::vector<std::pair<V3, V3>>> bins; hexes::Layout layout{ 70 };
    static uint64_t Key(hexes::Hex h) { return (uint64_t)(uint32_t)h.q << 32 | (uint32_t)h.r; }
    void Build(const hexes::Surface& s, hexes::Layout l)
    {
        layout = l; bins.clear(); for (const auto& t : s.t) for (int e = 0; e < 3; ++e) { if (t.n[e] >= 0) continue; const V3 a = s.v[t.v[e]], b = s.v[t.v[(e + 1) % 3]]; const float dx = b.x - a.x, dy = b.y - a.y; const int n = (int)(std::sqrt(dx * dx + dy * dy) / (l.size * 0.4f)) + 1; uint64_t last = ~0ull;
            for (int i = 0; i <= n; ++i) { const uint64_t k = Key(l.At(a.x + dx * i / n, a.y + dy * i / n)); if (k != last) bins[k].push_back({ a, b }); last = k; } }
    }
    // Moves a place away from the edges within r of it; between two of them, to the middle. Returns how far it was moved.
    float Clear(V3& p, float r) const
    {
        const V3 was = p; std::vector<const std::pair<V3, V3>*> near_; const hexes::Hex h = layout.At(p.x, p.y); for (int d = -1; d < 6; ++d) { auto f = bins.find(Key(d < 0 ? h : hexes::Step(h, d))); if (f != bins.end()) for (const auto& e : f->second) near_.push_back(&e); }
        for (int turn = 0; turn < 12; ++turn) { float mx = 0, my = 0, deepest = 0; for (const auto* e : near_) { const V3 a = e->first, b = e->second; const float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy; float t = l > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l : 0; t = t < 0 ? 0 : t > 1 ? 1 : t; if (std::fabs(a.z + t * (b.z - a.z) - p.z) > 70) continue;
                float ex = p.x - a.x - t * dx, ey = p.y - a.y - t * dy, m = std::sqrt(ex * ex + ey * ey); if (m >= r) continue; if (m < 0.5f) { const float q = std::sqrt(l) + 1e-3f; ex = -dy / q; ey = dx / q; m = 0; } else { ex /= m; ey /= m; } mx += ex * (r - m); my += ey * (r - m); deepest = std::max(deepest, r - m); }   // on the edge itself: inwards, to its left
            if (deepest < 0.5f) break; p.x += mx * 0.45f; p.y += my * 0.45f; const float sx = p.x - was.x, sy = p.y - was.y, s = std::sqrt(sx * sx + sy * sy); if (s > r) { p.x = was.x + sx * r / s; p.y = was.y + sy * r / s; } }
        const float x = p.x - was.x, y = p.y - was.y; return std::sqrt(x * x + y * y);
    }
};
struct Point { V3 at; bool narrow; };
inline std::vector<Point> Points(const Grid& g, const std::vector<int>& way, const Walls* walls = nullptr, float body = 30, float gap = 32)   // body: kept from walls where there is room; gap: a shared side shorter than this counts as narrow (a whole one is 0.577 of a hex)
{
    std::vector<Point> p; for (size_t i = 0; i < way.size(); ++i) { if (i) if (const hexes::Link* l = g.Between(way[i - 1], way[i])) if (l->kind == 0) p.push_back({ l->over, l->width < gap }); p.push_back({ g.nodes[way[i]].at, false }); }
    if (walls) for (size_t i = 1; i < p.size(); ++i) if (walls->Clear(p[i].at, body) > 3) p[i].narrow = true; return p;
}
// Between two places of a way: straight, where `open` says so (given their numbers), at most `most` places at a time; then filled up again, so that no stretch is longer than `piece` (who is held up looks at the next place).
template <class Open> std::vector<Point> Straight(const std::vector<Point>& w, Open open, size_t most = 48, float piece = 70)
{
    if (w.size() < 3) return w; std::vector<Point> o(1, w[0]); size_t i = 0; while (i + 1 < w.size()) {
        size_t n = std::min(most, w.size() - 1 - i), bad = n + 1; while (n > 1 && !open(i, i + n)) { bad = n; n = n * 2 / 3; } while (n > 1 && n + 1 < bad && open(i, i + n + 1)) ++n;
        const V3 a = w[i].at, b = w[i + n].at; const float dx = b.x - a.x, dy = b.y - a.y; const int k = n > 1 ? (int)std::ceil(std::sqrt(dx * dx + dy * dy) / piece) : 1; for (int j = 1; j < k; ++j) { const float u = (float)j / k; o.push_back({ { a.x + dx * u, a.y + dy * u, a.z + (b.z - a.z) * u }, false }); } o.push_back(w[i + n]); i += n; }
    return o;
}
inline float Length(const std::vector<Point>& p, size_t from = 0) { float l = 0; for (size_t i = from; i + 1 < p.size(); ++i) { const float x = p[i + 1].at.x - p[i].at.x, y = p[i + 1].at.y - p[i].at.y; l += std::sqrt(x * x + y * y); } return l; }
struct Step { float heading, speed, left, off; bool there; };   // heading: radians clockwise from north; speed: 0 stand, 1 walk, 2 run; left: units still to go; off: units beside the way
inline float Turned(float to, float from) { float d = std::fmod(to - from, 6.2831853f); return d > 3.14159265f ? d - 6.2831853f : d < -3.14159265f ? d + 6.2831853f : d; }
// The game moves a body in ticks (1/60 s), and in between shows it where its speed of the moment would have brought it since the last tick: a new speed counts backwards too. So the speed that shows it at `to` in the next picture
// is asked from where it was at the last tick, `span` seconds before that picture (without this he swings from side to side: every correction counts twice).
inline V3 Speed(V3 to, V3 tick, float span, float most) { const float x = (to.x - tick.x) / span, y = (to.y - tick.y) / span, v = std::sqrt(x * x + y * y), k = v > most ? most / v : 1; return { x * k, y * k, 0 }; }
struct Walker {
    size_t at = 0; float along = 0;   // the stretch the body is on, and how far along it (0..1): never backwards
    float Locate(const std::vector<Point>& p, V3 body)   // the nearest place on this stretch and the next three, not behind the last one. Returns how far the body is beside it
    {
        size_t best = at; float bestT = along, bestD = FLT_MAX, d2 = 0; for (size_t i = at; i + 1 < p.size() && i < at + 4; ++i) { const float dx = p[i + 1].at.x - p[i].at.x, dy = p[i + 1].at.y - p[i].at.y, l = dx * dx + dy * dy; float t = l > 1e-6f ? ((body.x - p[i].at.x) * dx + (body.y - p[i].at.y) * dy) / l : 1; t = std::min(1.f, std::max(i == at ? along : 0.f, t));
            const float ex = p[i].at.x + t * dx - body.x, ey = p[i].at.y + t * dy - body.y, d = std::sqrt(ex * ex + ey * ey); if (d + 0.05f * (float)(i - at) < bestD) { bestD = d + 0.05f * (float)(i - at); d2 = d; best = i; bestT = t; } }
        at = best; along = bestT; return d2;
    }
    V3 Ahead(const std::vector<Point>& p, float left) const   // the place so many units further on the way; its end when there are fewer
    {
        size_t i = at; float t = along; while (i + 1 < p.size()) { const float dx = p[i + 1].at.x - p[i].at.x, dy = p[i + 1].at.y - p[i].at.y, l = std::sqrt(dx * dx + dy * dy), rest = (1 - t) * l; if (rest >= left && l > 0) { const float k = t + left / l; return { p[i].at.x + k * dx, p[i].at.y + k * dy, 0 }; } left -= rest; ++i; t = 0; } return p.back().at;
    }
    // -- the clean step: no run-up, no bow, no gliding on. Look: where the body is and where it has to face; Go: this frame's step, `len` units long, on the way itself --
    Step Look(const std::vector<Point>& p, V3 body, float facing, bool run)
    {
        Step s{ facing, 0, 0, 0, true }; if (p.empty()) return s; const V3 end = p.back().at; const float ex = end.x - body.x, ey = end.y - body.y, direct = std::sqrt(ex * ex + ey * ey); if (p.size() == 1) s.left = direct; else { s.off = Locate(p, body); const float sx = p[at + 1].at.x - p[at].at.x, sy = p[at + 1].at.y - p[at].at.y; s.left = std::max((1 - along) * std::sqrt(sx * sx + sy * sy) + Length(p, at + 1), at + 2 >= p.size() ? direct : 0.f); }
        s.there = direct < 0.6f && (p.size() == 1 || at + 2 >= p.size() || s.left < 0.6f); if (s.there) return s; s.speed = run ? 2.f : 1.f;
        const V3 from = s.off > 12 || p.size() == 1 ? body : Ahead(p, 0), to = Ahead(p, 30); const float x = to.x - from.x, y = to.y - from.y; if (x * x + y * y > 64) s.heading = std::atan2(x, y); return s;   // he looks 30 units on: a corner is looked at just before it is reached. The last steps change nothing
    }
    V3 Go(const std::vector<Point>& p, V3 body, float len)   // beside the way: back onto it at a slant of one to two
    {
        if (p.empty()) return { 0, 0, 0 }; const float off = p.size() > 1 ? Locate(p, body) : 0; const V3 aim = Ahead(p, std::max(len, 2 * off)); const float x = aim.x - body.x, y = aim.y - body.y, d = std::sqrt(x * x + y * y), k = d > len ? len / d : 1; return { x * k, y * k, 0 };
    }
    // stop: the way a body still glides after it is told to stand, for walking and running.
    Step Next(const std::vector<Point>& p, V3 body, float facing, bool run, float stop = 4, float slow = 170)
    {
        Step s{ facing, 0, 0, 0, true }; if (p.empty()) return s; const V3 end = p.back().at; if (p.size() == 1) { const float x = end.x - body.x, y = end.y - body.y; s.left = std::sqrt(x * x + y * y); s.there = s.left < stop + 4; if (!s.there) { s.heading = std::atan2(x, y); s.speed = 1; } return s; }
        // Where on the way: the nearest place on this stretch and the next three, not behind the last one
        size_t best = at; float bestT = along, bestD = FLT_MAX; for (size_t i = at; i + 1 < p.size() && i < at + 4; ++i) { const float dx = p[i + 1].at.x - p[i].at.x, dy = p[i + 1].at.y - p[i].at.y, l = dx * dx + dy * dy; float t = l > 1e-6f ? ((body.x - p[i].at.x) * dx + (body.y - p[i].at.y) * dy) / l : 1; t = std::min(1.f, std::max(i == at ? along : 0.f, t));
            const float ex = p[i].at.x + t * dx - body.x, ey = p[i].at.y + t * dy - body.y, d = std::sqrt(ex * ex + ey * ey) + 0.05f * (float)(i - at); if (d < bestD) { bestD = d; best = i; bestT = t; } }
        at = best; along = bestT; s.off = bestD;
        const float sx = p[at + 1].at.x - p[at].at.x, sy = p[at + 1].at.y - p[at].at.y; s.left = (1 - along) * std::sqrt(sx * sx + sy * sy) + Length(p, at + 1); const float ex = end.x - body.x, ey = end.y - body.y, direct = std::sqrt(ex * ex + ey * ey);
        s.there = s.left < stop && direct < stop + 9; if (s.there) return s; if (at + 2 >= p.size()) s.left = std::max(s.left, direct);   // past the end or beside it: straight to it
        // The place to aim at: ahead on the way, nearer when a gap comes or the body is beside the way
        float ahead = run && s.left > slow ? 70.f : 45.f; for (size_t i = at + 1; i < p.size() && i < at + 3; ++i) if (p[i].narrow) ahead = 26; if (bestD > 30) ahead = std::min(ahead, 30.f);
        size_t i = at; float t = along, left = ahead; V3 aim = end; while (i + 1 < p.size()) { const float dx = p[i + 1].at.x - p[i].at.x, dy = p[i + 1].at.y - p[i].at.y, l = std::sqrt(dx * dx + dy * dy), rest = (1 - t) * l; if (rest >= left && l > 0) { const float k = t + left / l; aim = { p[i].at.x + k * dx, p[i].at.y + k * dy, 0 }; break; } left -= rest; ++i; t = 0; }
        const float ax = aim.x - body.x, ay = aim.y - body.y; if (ax * ax + ay * ay > 1) s.heading = std::atan2(ax, ay);
        float turn = std::fmod(s.heading - facing, 6.2831853f); if (turn > 3.14159265f) turn -= 6.2831853f; if (turn < -3.14159265f) turn += 6.2831853f; turn = std::fabs(turn);
        s.speed = run && s.left > slow && turn < 0.9f ? 2.f : 1.f; return s;
    }
};
}   // namespace hexpath
