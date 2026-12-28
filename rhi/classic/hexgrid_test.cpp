// Tests of hexgrid.h: rhi\classic\test.ps1 builds and runs them (no game needed).
#include "hexgrid.h"
#include <chrono>
#include <cstdio>
#include <map>
#include <random>
#include <set>
using namespace hexes;
static int bad = 0, good = 0;
static void Check(bool ok, const char* what) { if (ok) ++good; else { ++bad; printf("FAIL  %s\n", what); } }
// A surface from quads; corners at the same place are the same corner, sides shared by two triangles join them.
struct Maker {
    Surface s; std::map<std::tuple<int, int, int>, int> at;
    int V(float x, float y, float z) { auto k = std::make_tuple((int)std::lround(x * 8), (int)std::lround(y * 8), (int)std::lround(z * 8)); auto f = at.find(k); if (f != at.end()) return f->second; s.v.push_back({ x, y, z }); return at[k] = (int)s.v.size() - 1; }
    void T(int a, int b, int c, float cost) { s.t.push_back({ { a, b, c }, { -1, -1, -1 }, cost }); }
    void Quad(float x0, float y0, float z0, float x1, float y1, float z1, float cost = 1) { const int a = V(x0, y0, z0), b = V(x1, y0, z1), c = V(x1, y1, z1), d = V(x0, y1, z0); T(a, b, c, cost); T(a, c, d, cost); }   // z rises with x
    void Tiles(float x0, float y0, float x1, float y1, float z, float step, float cost = 1) { for (float x = x0; x < x1 - 0.01f; x += step) for (float y = y0; y < y1 - 0.01f; y += step) Quad(x, y, z, std::min(x + step, x1), std::min(y + step, y1), z, cost); }
    Surface& Done() { std::map<std::pair<int, int>, std::pair<int, int>> side; for (int t = 0; t < (int)s.t.size(); ++t) for (int e = 0; e < 3; ++e) { int a = s.t[t].v[e], b = s.t[t].v[(e + 1) % 3]; if (a > b) std::swap(a, b); auto f = side.find({ a, b }); if (f == side.end()) side[{ a, b }] = { t, e }; else { s.t[t].n[e] = f->second.first; s.t[f->second.first].n[f->second.second] = t; } } return s; }
};
static bool Walks(const Grid& g, const std::vector<int>& p) { for (size_t i = 1; i < p.size(); ++i) if (!g.Between(p[i - 1], p[i])) return false; return !p.empty(); }
int main()
{
    Layout l{ 64 }; bool ok = true; std::mt19937 rnd(1); std::uniform_real_distribution<float> any(-5000, 5000);
    for (int i = 0; i < 20000; ++i) { const float x = any(rnd), y = any(rnd); const Hex h = l.At(x, y); const V3 m = l.Middle(h); const float d = std::hypot(m.x - x, m.y - y); for (int k = 0; k < 6; ++k) { const V3 o = l.Middle(Step(h, k)); if (std::hypot(o.x - x, o.y - y) < d - 0.01f) ok = false; } } Check(ok, "a place belongs to the nearest middle");
    ok = true; for (int k = 0; k < 6; ++k) { const V3 o = l.Middle(kDir[k]); if (std::fabs(std::hypot(o.x, o.y) - 64) > 0.01f) ok = false; const float a = std::atan2(o.y, o.x) * 57.29578f; if (std::fabs(std::remainder(a - 60 * k, 360.f)) > 0.01f) ok = false; const V3 c = l.Corner({ 0, 0 }, k), d = l.Corner({ 0, 0 }, k + 1); if (std::hypot((c.x + d.x) / 2 - o.x / 2, (c.y + d.y) / 2 - o.y / 2) > 0.01f) ok = false; } Check(ok, "six neighbours one step away, and their shared sides");
    { Maker m; m.Tiles(-1000, -1000, 1000, 1000, 5, 250); Grid g; g.Build(m.Done()); const int a = g.Find({ -640, 0, 5 }), b = g.Find({ 640, 0, 5 }); const auto p = g.Path(a, b); Check(a >= 0 && b >= 0 && (int)p.size() == Distance(g.nodes[a].hex, g.nodes[b].hex) + 1 && Walks(g, p), "open ground: as many steps as the distance");
      bool straight = true; for (int n : p) if (std::fabs(g.nodes[n].at.y) > 60) straight = false; Check(straight, "open ground: a straight way"); bool six = true, high = true; for (const Node& n : g.nodes) { if (std::hypot(n.at.x, n.at.y) < 800 && (n.links.size() != 6 || n.next >= 0)) six = false; if (std::fabs(n.at.z - 5) > 0.01f) high = false; } Check(six, "open ground: six links each, one node a hex"); Check(high, "open ground: at its height");
      Check((int)g.Reach(a, 3).size() == 37, "reach: 37 hexes within three steps");
      std::set<int> wall; for (const Node& n : g.nodes) if (std::fabs(n.at.x) < 40 && n.at.y < 500) wall.insert((int)(&n - g.nodes.data())); const auto q = g.Path(a, b, [&](int n) { return wall.count(n) > 0; }); bool through = false; for (int n : q) if (wall.count(n)) through = true; Check(!q.empty() && !through && q.size() > p.size(), "taken hexes are gone round"); }
    { Maker m; m.Tiles(-1024, -1024, 1024, 1024, 0, 64); Grid g; g.Build(m.Done()); bool six = true, once = true; for (const Node& n : g.nodes) if (std::hypot(n.at.x, n.at.y) < 900) { if (n.links.size() != 6) six = false; for (size_t i = 1; i < n.links.size(); ++i) if (n.links[i].to == n.links[i - 1].to) once = false; } Check(six && once, "triangle sides on hex sides: six links each"); }
    { Maker m; m.Tiles(-600, -600, -4, 600, 0, 149); m.Tiles(4, -600, 600, 600, 0, 149); Grid g; g.Build(m.Done()); Check(g.Path(g.Find({ -200, 0, 0 }), g.Find({ 200, 0, 0 })).empty(), "a thin wall without a door: no way");
      int both = 0; for (const Node& n : g.nodes) if (n.next >= 0) ++both; Check(both > 5, "a thin wall through a hex: a node on each side"); }
    { Maker m; m.Tiles(-600, -600, -4, 600, 0, 50); m.Tiles(4, -600, 600, 600, 0, 50); m.Quad(-4, 100, 0, 4, 150, 0); Grid g; g.Build(m.Done()); const auto p = g.Path(g.Find({ -300, -300, 0 }), g.Find({ 300, -300, 0 }));
      bool door = false; for (size_t i = 1; i < p.size(); ++i) { const V3 a = g.nodes[p[i - 1]].at, b = g.nodes[p[i]].at; if ((a.x < 0) != (b.x < 0) && a.y > 40 && a.y < 210) door = true; } Check(Walks(g, p) && door, "a door 50 wide is found, and used"); }
    { Maker m; m.Tiles(0, 0, 800, 200, 0, 100); m.Quad(800, 0, 0, 1000, 100, 160); m.Tiles(1000, 0, 1100, 200, 160, 100); m.Tiles(0, 0, 1000, 100, 160, 100); /* a floor above the first, reached by the stairs at the end */ Grid g; g.Build(m.Done());
      const int below = g.Find({ 200, 50, 0 }), above = g.Find({ 200, 50, 160 }); Check(below >= 0 && above >= 0 && below != above && g.nodes[below].hex == g.nodes[above].hex, "two floors: two nodes in the same hex"); const auto p = g.Path(below, above); Check(Walks(g, p) && p.size() > 20, "two floors: only by the stairs"); float worst = 0; for (size_t i = 1; i < p.size(); ++i) worst = std::max(worst, std::fabs(g.nodes[p[i]].at.z - g.nodes[p[i - 1]].at.z)); Check(worst < 60, "stairs are climbed step by step"); }
    { Maker m; float x = 0; for (int i = 0; i < 20; ++i, x += 40) m.Quad(x, 0, 0, x + 40, 28, 0); Grid g; g.Build(m.Done()); Check(Walks(g, g.Path(g.Find({ 10, 14, 0 }), g.Find({ 780, 14, 0 }))), "a passage 28 wide can be walked"); }
    { Maker m; m.Tiles(0, 0, 600, 600, 0, 100); m.Tiles(600, 0, 700, 400, 0, 100, 8); m.Quad(600, 400, 0, 700, 500, 0); m.Quad(600, 500, 0, 700, 600, 0); m.Tiles(700, 0, 1300, 600, 0, 100); Grid g; g.Build(m.Done()); const auto p = g.Path(g.Find({ 400, 300, 0 }), g.Find({ 900, 300, 0 })); bool wet = false; for (int n : p) if (g.nodes[n].cost > 6) wet = true; Check(Walks(g, p) && !wet, "ground that costs more is gone round"); }
    { Maker m; std::uniform_real_distribution<float> h(0, 40); std::map<std::pair<int, int>, float> z; for (int i = 0; i <= 80; ++i) for (int j = 0; j <= 80; ++j) z[{ i, j }] = h(rnd); for (int i = 0; i < 80; ++i) for (int j = 0; j < 80; ++j) { if ((i * 7 + j * 13) % 11 == 0) continue; const float s = 100; const int a = m.V(i * s, j * s, z[{ i, j }]), b = m.V((i + 1) * s, j * s, z[{ i + 1, j }]), c = m.V((i + 1) * s, (j + 1) * s, z[{ i + 1, j + 1 }]), d = m.V(i * s, (j + 1) * s, z[{ i, j + 1 }]); m.T(a, b, c, 1); m.T(a, c, d, 1); }
      Surface& s = m.Done(); Grid g; auto t0 = std::chrono::steady_clock::now(); g.Build(s); auto t1 = std::chrono::steady_clock::now(); const auto p = g.Path(g.Find({ 150, 250, 20 }), g.Find({ 7850, 7850, 20 }), nullptr, 1000); auto t2 = std::chrono::steady_clock::now(); Check(Walks(g, p), "rough ground with holes: a way across");
      printf("rough ground: %zu triangles, %zu nodes: built in %.1f ms; a way of %zu steps in %.1f ms\n", s.t.size(), g.nodes.size(), std::chrono::duration<double, std::milli>(t1 - t0).count(), p.size(), std::chrono::duration<double, std::milli>(t2 - t1).count());
      bool mutual = true; for (int i = 0; i < (int)g.nodes.size(); ++i) for (const Link& k : g.nodes[i].links) if (!g.Between(k.to, i)) mutual = false; Check(mutual, "every link goes both ways");
      Grid part; part.Build(s, 2000, 2000, 5000, 5000); bool same = true; int n = 0; for (const Node& o : part.nodes) { if (o.at.x < 2200 || o.at.x > 4800 || o.at.y < 2200 || o.at.y > 4800) continue; const int w = g.Find(o.at); if (w < 0 || !(g.nodes[w].hex == o.hex) || g.nodes[w].links.size() != o.links.size()) same = false; ++n; } Check(same && n > 500, "a part of the world gives the same hexes as the whole"); }
    printf("%d passed, %d failed\n", good, bad); return bad ? 1 : 0;
}
