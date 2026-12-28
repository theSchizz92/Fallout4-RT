// Tests of view.h (test.ps1).
#include "view.h"
#include <cstdio>
#include <random>
using namespace view;
static int bad = 0, good = 0;
static void Check(bool ok, const char* what) { if (ok) ++good; else { ++bad; printf("FAIL  %s\n", what); } }
static bool Near(float a, float b, float e) { return std::fabs(a - b) <= e; }
int main()
{
    std::mt19937 rnd(2); std::uniform_real_distribution<float> u(0, 1); bool ok = true, axes = true, back = true;
    for (int i = 0; i < 5000; ++i) { const V3 t{ u(rnd) * 90000 - 45000, u(rnd) * 90000 - 45000, u(rnd) * 4000 }; const Pose p = Place(t, u(rnd) * 360, 20 + u(rnd) * 65, 8 + u(rnd) * 60, 1200 + u(rnd) * 3000, 16 / 9.f); float x, y, d; if (!Seen(p, t, x, y, &d) || !Near(x, .5f, 2e-3f) || !Near(y, .5f, 2e-3f)) ok = false;
        if (!Near(Dot(p.forward, p.up), 0, 1e-5f) || !Near(Dot(p.forward, p.right), 0, 1e-5f) || !Near(Dot(p.up, p.right), 0, 1e-5f) || p.up.z <= 0) axes = false; const V3 c{ p.right.y * p.forward.z - p.right.z * p.forward.y, p.right.z * p.forward.x - p.right.x * p.forward.z, p.right.x * p.forward.y - p.right.y * p.forward.x }; if (!Near(Dot(c, p.up), 1, 1e-4f)) axes = false;
        const float sx = u(rnd), sy = u(rnd); V3 h; const Ray r = Through(p, sx, sy); if (OnLevel(r, t.z, h) && Seen(p, h, x, y) && !(Near(x, sx, 3e-3f) && Near(y, sy, 3e-3f))) back = false; }
    Check(ok, "the player is in the middle"); Check(axes, "right, forward, up: at right angles, right-handed"); Check(back, "a place on the screen to the ground and back");
    { const Pose p = Place({ 0, 0, 0 }, 0, 30, 12, 1400, 16 / 9.f); float x, y, x2, y2; Seen(p, { 699, 0, 0 }, x, y); Check(Near(x, 1, 2e-3f), "the asked width is what is seen"); Seen(p, { 0, 200, 0 }, x, y); Check(y < 0.5f, "north is up when looking north"); Seen(p, { 0, 0, 100 }, x2, y2); Check(y2 < 0.5f, "tall things stand upwards");
      Seen(p, { 500, -300, 0 }, x, y); Seen(p, { 500, 300, 0 }, x2, y2); Check(std::fabs(x - x2) < 0.05f, "a long lens: lines hardly converge"); }
    { const Pose e = Place({ 0, 0, 0 }, 90, 30, 12, 1400, 16 / 9.f); Check(e.at.x < -1000 && Near(e.at.y, 0, 1), "looking east: the camera stands in the west"); }
    { Eased a, b; a.Set(350); b.Set(350); a.want = b.want = 50; for (int i = 0; i < 60; ++i) a.MoveTurn(1 / 60.f, 0.5f); for (int i = 0; i < 144; ++i) b.MoveTurn(1 / 144.f, 0.5f); Check(Near(Between(a.now, b.now), 0, 0.05f), "turning: the same at 60 and 144 frames a second"); Check(Near(Between(a.now, 50), 0, 0.5f), "turning: arrives, the short way"); }
    { // floor, steps to a second one, and a floor above: the mouse finds what is under it, and nothing above the ceiling
      hexes::Surface s; auto quad = [&](float x0, float y0, float z0, float x1, float y1, float z1) { const int n = (int)s.v.size(); s.v.push_back({ x0, y0, z0 }); s.v.push_back({ x1, y0, z1 }); s.v.push_back({ x1, y1, z1 }); s.v.push_back({ x0, y1, z0 }); const int t = (int)s.t.size(); s.t.push_back({ { n, n + 1, n + 2 }, { -1, -1, t + 1 }, 1 }); s.t.push_back({ { n, n + 2, n + 3 }, { t, -1, -1 }, 1 }); };
      quad(-1000, -1000, 0, 1000, 1000, 0); quad(-300, -300, 200, 300, 300, 200); hexes::Grid g; g.Build(s); int hit = 0, all = 0, up = 0; for (int i = 0; i < 2000; ++i) { const Pose p = Place({ 0, 0, 60 }, u(rnd) * 360, 35, 12, 1400, 16 / 9.f); const float sx = u(rnd), sy = u(rnd); V3 h; const Ray r = Through(p, sx, sy); if (!OnLevel(r, 0, h) || std::fabs(h.x) > 900 || std::fabs(h.y) > 900) continue; const int n = Under(g, r, 120, -100); ++all; if (n >= 0 && hexes::Distance(g.nodes[n].hex, g.layout.At(h.x, h.y)) <= 1 && g.nodes[n].at.z < 1) ++hit; V3 k; if (OnLevel(r, 200, k) && std::fabs(k.x) < 250 && std::fabs(k.y) < 250) { const int m = Under(g, r, 400, -100); if (m >= 0 && g.nodes[m].at.z > 199) ++up; else --up; } }
      Check(all > 500 && hit == all, "the mouse finds the hex on the player's floor"); Check(up > 100, "with the floor above not cut, the mouse finds that one"); }
    printf("%d passed, %d failed\n", good, bad); return bad ? 1 : 0;
}
