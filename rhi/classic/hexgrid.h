// Hexes laid over walkable surfaces, and paths along them (docs\classic\DESIGN.md). No Windows, no game: tested by hexgrid_test.cpp.
//
// The surfaces are triangles with their neighbours (the game's navmesh). The hexes are fixed to the world: the same place is
// always the same hex, whichever cells are loaded. One hex can hold several nodes: one a floor, and one on each side of a wall
// that runs through it. A node is the part of the surface inside the hex that hangs together. Two nodes are linked where the
// surface itself runs over the side the two hexes share, so there is a link exactly where one can walk, up stairs as well.
#pragma once
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <functional>
#include <queue>
#include <unordered_map>
#include <vector>
namespace hexes {
struct V3 { float x, y, z; };
struct Tri { int v[3]; int n[3]; float cost; unsigned char slim = 0; };   // slim: no room for large creatures; n[i]: the triangle beyond the side v[i] - v[i+1], -1 none; cost: 1 plain, more: avoided (water, hazards)
struct Surface { std::vector<V3> v; std::vector<Tri> t; };
struct Hex { int q, r; bool operator==(const Hex& o) const { return q == o.q && r == o.r; } };
// Six directions, counter-clockwise from +x (east).
static const Hex kDir[6] = { { 1, 0 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { 0, -1 }, { 1, -1 } };
inline Hex Step(Hex h, int d) { return { h.q + kDir[d].q, h.r + kDir[d].r }; }
inline int Distance(Hex a, Hex b) { const int q = a.q - b.q, r = a.r - b.r; return (std::abs(q) + std::abs(r) + std::abs(q + r)) / 2; }
struct Layout {
    float size;                                           // from one hex's middle to the next one's
    V3 Middle(Hex h) const { return { size * (h.q + 0.5f * h.r), size * 0.8660254f * h.r, 0 }; }
    Hex At(float x, float y) const {
        const float r = y / (size * 0.8660254f), q = x / size - 0.5f * r, s = -q - r; float a = std::round(q), b = std::round(r), c = std::round(s);
        const float da = std::fabs(a - q), db = std::fabs(b - r), dc = std::fabs(c - s); if (da > db && da > dc) a = -b - c; else if (db > dc) b = -a - c; return { (int)a, (int)b };
    }
    V3 Corner(Hex h, int i) const { const V3 m = Middle(h); const float a = (i * 60 - 30) * 0.01745329252f, l = size * 0.57735027f; return { m.x + l * std::cos(a), m.y + l * std::sin(a), 0 }; }   // the side towards direction d runs from corner d to corner d+1
};
struct Link { int to; short dir; short kind; float width; V3 over; };   // kind 0: walked; others: the caller's (a door, a ladder)
struct Node { Hex hex; V3 at; int tri; int next; float area, low, high, cost; std::vector<Link> links; bool slim = false; };   // next: another node in the same hex

class Grid {
public:
    Layout layout{ 64 };
    float minArea = 0.06f;     // of a hex: less is no place to stand on
    float minWidth = 10;       // units of shared side needed to walk across
    std::vector<Node> nodes;
    void Build(const Surface& s, float x0 = -FLT_MAX, float y0 = -FLT_MAX, float x1 = FLT_MAX, float y1 = FLT_MAX)
    {
        nodes.clear(); first.clear(); triNodes.assign(s.t.size(), {}); surface = &s;
        std::vector<Piece> pieces; std::unordered_map<uint64_t, std::vector<int>> inHex;
        for (int t = 0; t < (int)s.t.size(); ++t) {
            const V3 a = s.v[s.t[t].v[0]], b = s.v[s.t[t].v[1]], c = s.v[s.t[t].v[2]];
            const float lx = std::min({ a.x, b.x, c.x }), hx = std::max({ a.x, b.x, c.x }), ly = std::min({ a.y, b.y, c.y }), hy = std::max({ a.y, b.y, c.y });
            if (hx < x0 || lx > x1 || hy < y0 || ly > y1) continue; const float dr = layout.size * 0.8660254f;
            for (int r = (int)std::floor(ly / dr - 0.7f); r <= (int)std::ceil(hy / dr + 0.7f); ++r) for (int q = (int)std::floor(lx / layout.size - 0.5f * r - 0.6f); q <= (int)std::ceil(hx / layout.size - 0.5f * r + 0.6f); ++q) {
                Piece p; p.tri = t; p.hex = { q, r }; const V3 m = layout.Middle(p.hex); if (m.x < x0 || m.x > x1 || m.y < y0 || m.y > y1) continue;
                p.n = 3; p.p[0] = a; p.p[1] = b; p.p[2] = c; for (int d = 0; d < 6 && p.n; ++d) Clip(p, layout.Corner(p.hex, d), layout.Corner(p.hex, d + 1)); if (p.n < 3) continue;
                Measure(p, m); if (p.area < 1e-3f) continue; p.group = (int)pieces.size(); inHex[Key(p.hex)].push_back((int)pieces.size()); pieces.push_back(p);
            }
        }
        // The pieces of one hex that hang together
        std::function<int(int)> root = [&](int i) { while (pieces[i].group != i) i = pieces[i].group = pieces[pieces[i].group].group; return i; };
        for (auto& h : inHex) { std::unordered_map<int, int> byTri; for (int i : h.second) byTri[pieces[i].tri] = i;
            for (int i : h.second) { const Tri& t = s.t[pieces[i].tri]; for (int e = 0; e < 3; ++e) { if (t.n[e] < 0) continue; auto o = byTri.find(t.n[e]); if (o == byTri.end()) continue; if (SideInside(pieces[i].hex, s.v[t.v[e]], s.v[t.v[(e + 1) % 3]]) < 1) continue; const int a = root(i), b = root(o->second); if (a != b) pieces[a].group = b; } } }
        const float whole = layout.size * layout.size * 0.8660254f; std::unordered_map<int, int> nodeOf;
        for (auto& h : inHex) { std::unordered_map<int, std::vector<int>> groups; for (int i : h.second) groups[root(i)].push_back(i);
            for (auto& g : groups) { float area = 0, cost = 0, slim = 0; for (int i : g.second) { area += pieces[i].area; if (s.t[pieces[i].tri].slim) slim += pieces[i].area; cost += pieces[i].area * s.t[pieces[i].tri].cost; } if (area < whole * minArea) continue;
                Node n; n.hex = pieces[h.second[0]].hex; n.area = area / whole; n.cost = cost / area; n.slim = slim > area * 0.5f; n.low = FLT_MAX; n.high = -FLT_MAX; const Piece* best = nullptr; for (int i : g.second) { const Piece& p = pieces[i]; if (!best || p.dist < best->dist) best = &p; for (int k = 0; k < p.n; ++k) { n.low = std::min(n.low, p.p[k].z); n.high = std::max(n.high, p.p[k].z); } }
                n.tri = best->tri; n.at = best->close; if (best->dist > 0.5f) { const float f = 0.4f; n.at.x += f * (best->mid.x - n.at.x); n.at.y += f * (best->mid.y - n.at.y); n.at.z += f * (best->mid.z - n.at.z); }   // the hex's middle is off the surface: a little inwards from the edge
                const int id = (int)nodes.size(); auto f = first.find(Key(n.hex)); n.next = f == first.end() ? -1 : f->second; first[Key(n.hex)] = id; for (int i : g.second) { nodeOf[i] = id; triNodes[pieces[i].tri].push_back(id); } nodes.push_back(std::move(n)); } }
        // Links: a triangle that lies on both sides of a shared side joins the two nodes over that stretch
        struct Way { float width = 0, longest = 0; V3 over{}; }; std::unordered_map<uint64_t, Way> ways; std::unordered_map<int, std::vector<int>> ofTri; for (int i = 0; i < (int)pieces.size(); ++i) if (nodeOf.count(i)) ofTri[pieces[i].tri].push_back(i);
        for (auto& t : ofTri) for (int i : t.second) for (int j : t.second) for (int d = 0; d < 3; ++d) { if (!(Step(pieces[i].hex, d) == pieces[j].hex)) continue;
            V3 a, b; const float l = OnSide(pieces[i], layout.Corner(pieces[i].hex, d), layout.Corner(pieces[i].hex, d + 1), a, b); if (l <= 0) continue; Way& w = ways[(uint64_t)nodeOf[i] << 32 | (uint32_t)nodeOf[j]]; w.width += l; if (l > w.longest) { w.longest = l; w.over = { (a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2 }; } }
        // ... and where the shared side is itself a side of two triangles (cell borders lie on hex sides), so that no triangle lies on both
        for (auto& t : ofTri) for (int e = 0; e < 3; ++e) { const int u = s.t[t.first].n[e]; if (u < 0) continue; auto f = ofTri.find(u); if (f == ofTri.end()) continue; const V3 c = s.v[s.t[t.first].v[e]], k = s.v[s.t[t.first].v[(e + 1) % 3]];
            for (int i : t.second) for (int d = 0; d < 3; ++d) { const V3 a = layout.Corner(pieces[i].hex, d), b = layout.Corner(pieces[i].hex, d + 1); const float l = layout.size * 0.57735027f; if (std::fabs(Left(a, b, c)) / l > 0.05f || std::fabs(Left(a, b, k)) / l > 0.05f) continue;
                for (int j : f->second) { if (!(Step(pieces[i].hex, d) == pieces[j].hex)) continue; V3 p0, p1, q0, q1; const float w0 = OnSide(pieces[i], a, b, p0, p1), w1 = OnSide(pieces[j], a, b, q0, q1); if (w0 <= 0 || w1 <= 0) continue; const bool mine = w0 <= w1; if (mine) { q0 = p0; q1 = p1; } Way& w = ways[(uint64_t)nodeOf[i] << 32 | (uint32_t)nodeOf[j]]; const float m = mine ? w0 : w1; w.width += m; if (m > w.longest) { w.longest = m; w.over = { (q0.x + q1.x) / 2, (q0.y + q1.y) / 2, (q0.z + q1.z) / 2 }; } } } }
        for (auto& w : ways) { if (w.second.width < minWidth) continue; const int a = (int)(w.first >> 32), b = (int)(uint32_t)w.first; int d = 0; while (d < 6 && !(Step(nodes[a].hex, d) == nodes[b].hex)) ++d; nodes[a].links.push_back({ b, (short)d, 0, w.second.width, w.second.over }); nodes[b].links.push_back({ a, (short)((d + 3) % 6), 0, w.second.width, w.second.over }); }
        for (Node& n : nodes) std::sort(n.links.begin(), n.links.end(), [](const Link& a, const Link& b) { return a.dir != b.dir ? a.dir < b.dir : a.to < b.to; });
    }
    int First(Hex h) const { auto f = first.find(Key(h)); return f == first.end() ? -1 : f->second; }
    // The node somebody stands on: the surface under the feet first, then the nearest one in height, then the hexes round it.
    int Find(V3 p, float up = 80, int rings = 1) const
    {
        const Hex h = layout.At(p.x, p.y); int best = -1; float score = FLT_MAX;
        for (int dq = -rings; dq <= rings; ++dq) for (int dr = -rings; dr <= rings; ++dr) { const Hex k{ h.q + dq, h.r + dr }; const int ring = Distance(h, k); if (ring > rings) continue;
            for (int n = First(k); n >= 0; n = nodes[n].next) { const Node& o = nodes[n]; const float dz = p.z < o.low ? o.low - p.z : p.z > o.high ? p.z - o.high : 0; if (dz > up) continue; const float dx = o.at.x - p.x, dy = o.at.y - p.y, s = std::sqrt(dx * dx + dy * dy) + 1.5f * dz + ring * layout.size * 0.5f; if (s < score && (!ring || best < 0 || !(nodes[best].hex == h))) { score = s; best = n; } } }
        return best;
    }
    void Join(int a, int b, short kind, V3 over) { nodes[a].links.push_back({ b, -1, kind, 0, over }); nodes[b].links.push_back({ a, -1, kind, 0, over }); }   // a door, a ladder
    // The way with the fewest hexes; among equals the straighter one. shut(node): somebody or something is there. Empty: none, or longer than `most`.
    std::vector<int> Path(int from, int to, const std::function<bool(int)>& shut = nullptr, int most = 400) const
    {
        std::vector<int> way; if (from < 0 || to < 0) return way; if (from == to) { way.push_back(from); return way; } const V3 goal = nodes[to].at, start = nodes[from].at;
        struct Open { float f; int n; bool operator<(const Open& o) const { return f > o.f; } }; struct Seen { float g; int from; short dir; bool done; };
        std::unordered_map<int, Seen> seen; std::priority_queue<Open> open; seen[from] = { 0, -1, -1, false }; open.push({ 0, from });
        const float gx = goal.x - start.x, gy = goal.y - start.y, gl = std::sqrt(gx * gx + gy * gy) + 1;
        while (!open.empty()) { const int n = open.top().n; open.pop(); Seen& s = seen[n]; if (s.done) continue; s.done = true; if (n == to) { for (int k = to; k >= 0; k = seen[k].from) way.push_back(k); std::reverse(way.begin(), way.end()); return way; }
            const float g = s.g; const short dir = s.dir;
            for (const Link& l : nodes[n].links) { if (l.to != to && shut && shut(l.to)) continue; const Node& o = nodes[l.to]; const float off = std::fabs((o.at.x - start.x) * gy - (o.at.y - start.y) * gx) / gl / layout.size;
                const float c = g + std::max(1.f, o.cost) + (dir >= 0 && l.dir != dir ? 0.002f : 0) + 0.0005f * off; if (c > most) continue; auto k = seen.find(l.to); if (k != seen.end() && (k->second.done || k->second.g <= c)) continue; seen[l.to] = { c, n, l.dir, false }; open.push({ c + Distance(o.hex, nodes[to].hex), l.to }); } }
        return way;
    }
    // Everything that can be reached with so many steps: node -> steps.
    std::unordered_map<int, int> Reach(int from, int steps, const std::function<bool(int)>& shut = nullptr) const
    {
        std::unordered_map<int, int> got; if (from < 0) return got; std::queue<int> todo; got[from] = 0; todo.push(from);
        while (!todo.empty()) { const int n = todo.front(); todo.pop(); const int s = got[n]; if (s == steps) continue; for (const Link& l : nodes[n].links) if (!got.count(l.to) && !(shut && shut(l.to))) { got[l.to] = s + 1; todo.push(l.to); } }
        return got;
    }
    const Link* Between(int a, int b) const { for (const Link& l : nodes[a].links) if (l.to == b) return &l; return nullptr; }
    const std::vector<int>& NodesOf(int tri) const { return triNodes[tri]; }
private:
    struct Piece { int tri, n, group; Hex hex; V3 p[10], close, mid; float area, dist; };
    static uint64_t Key(Hex h) { return (uint64_t)(uint32_t)h.q << 32 | (uint32_t)h.r; }
    static float Left(V3 a, V3 b, V3 p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); }
    static V3 Mix(V3 a, V3 b, float f) { return { a.x + f * (b.x - a.x), a.y + f * (b.y - a.y), a.z + f * (b.z - a.z) }; }
    static void Clip(Piece& p, V3 a, V3 b) { V3 o[10]; int n = 0; for (int i = 0; i < p.n; ++i) { const V3 c = p.p[i], d = p.p[(i + 1) % p.n]; const float x = Left(a, b, c), y = Left(a, b, d); if (x >= 0) o[n++] = c; if ((x >= 0) != (y >= 0)) o[n++] = Mix(c, d, x / (x - y)); } p.n = n; for (int i = 0; i < n; ++i) p.p[i] = o[i]; }
    static void Measure(Piece& p, V3 m)
    {
        float area = 0, x = 0, y = 0, z = 0; for (int i = 1; i + 1 < p.n; ++i) { const float a = std::fabs(Left(p.p[0], p.p[i], p.p[i + 1])) / 2; area += a; x += a * (p.p[0].x + p.p[i].x + p.p[i + 1].x) / 3; y += a * (p.p[0].y + p.p[i].y + p.p[i + 1].y) / 3; z += a * (p.p[0].z + p.p[i].z + p.p[i + 1].z) / 3; }
        p.area = area; if (area <= 0) return; p.mid = { x / area, y / area, z / area };
        bool in = true; float turn = 0; for (int i = 0; i < p.n; ++i) { const float l = Left(p.p[i], p.p[(i + 1) % p.n], m); if (std::fabs(l) < 1e-4f) continue; if (turn == 0) turn = l; else if ((l > 0) != (turn > 0)) in = false; }
        if (in) { p.dist = 0; p.close = m; const V3 a = p.p[0]; float bestA = 0; V3 b{}, c{}; for (int i = 1; i + 1 < p.n; ++i) { const float k = std::fabs(Left(a, p.p[i], p.p[i + 1])); if (k > bestA) { bestA = k; b = p.p[i]; c = p.p[i + 1]; } } const float d = Left(a, b, c); if (d != 0) { const float u = Left(a, m, c) / d, v = Left(a, b, m) / d; p.close.z = a.z + u * (b.z - a.z) + v * (c.z - a.z); } else p.close.z = p.mid.z; return; }
        p.dist = FLT_MAX; for (int i = 0; i < p.n; ++i) { const V3 a = p.p[i], b = p.p[(i + 1) % p.n]; const float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy; float f = l > 0 ? ((m.x - a.x) * dx + (m.y - a.y) * dy) / l : 0; f = f < 0 ? 0 : f > 1 ? 1 : f; const V3 c = Mix(a, b, f); const float d = std::sqrt((c.x - m.x) * (c.x - m.x) + (c.y - m.y) * (c.y - m.y)); if (d < p.dist) { p.dist = d; p.close = c; } }
    }
    float SideInside(Hex h, V3 a, V3 b) const { float lo = 0, hi = 1; for (int d = 0; d < 6; ++d) { const V3 c = layout.Corner(h, d), e = layout.Corner(h, d + 1); const float x = Left(c, e, a), y = Left(c, e, b); if (x < 0 && y < 0) return 0; if (x < 0) lo = std::max(lo, x / (x - y)); else if (y < 0) hi = std::min(hi, x / (x - y)); } if (hi <= lo) return 0; const float dx = b.x - a.x, dy = b.y - a.y; return (hi - lo) * std::sqrt(dx * dx + dy * dy); }
    static float OnSide(const Piece& p, V3 a, V3 b, V3& from, V3& to) { const float dx = b.x - a.x, dy = b.y - a.y, l = std::sqrt(dx * dx + dy * dy); float lo = FLT_MAX, hi = -FLT_MAX; for (int i = 0; i < p.n; ++i) { if (std::fabs(Left(a, b, p.p[i])) / l > 0.05f) continue; const float t = ((p.p[i].x - a.x) * dx + (p.p[i].y - a.y) * dy) / l; if (t < lo) { lo = t; from = p.p[i]; } if (t > hi) { hi = t; to = p.p[i]; } } return hi > lo ? hi - lo : 0; }
    std::unordered_map<uint64_t, int> first; std::vector<std::vector<int>> triNodes; const Surface* surface = nullptr;
};
}   // namespace hexes
