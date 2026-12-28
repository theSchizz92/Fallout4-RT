// cl /EHsc /O2 hexpath_test.cpp : the ways and the walker, without the game.
#include "hexpath.h"
#include <chrono>
#include <cstdio>
using namespace hexes; static int bad = 0;
#define CHECK(c, ...) do { if (!(c)) { ++bad; printf("FAILED line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)
static Surface Field(int w, int h, float cell, bool (*hole)(int, int))   // squares of two triangles, joined
{
    Surface s; std::vector<int> id(w * h, -1); for (int y = 0; y <= h; ++y) for (int x = 0; x <= w; ++x) s.v.push_back({ x * cell, y * cell, 0 }); auto V = [&](int x, int y) { return y * (w + 1) + x; };
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { if (hole && hole(x, y)) continue; id[y * w + x] = (int)s.t.size(); s.t.push_back({ { V(x, y), V(x + 1, y), V(x + 1, y + 1) }, { -1, -1, -1 }, 1 }); s.t.push_back({ { V(x, y), V(x + 1, y + 1), V(x, y + 1) }, { -1, -1, -1 }, 1 }); }
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { const int i = id[y * w + x]; if (i < 0) continue; s.t[i].n[2] = i + 1; s.t[i + 1].n[0] = i; auto at = [&](int a, int b) { return a < 0 || b < 0 || a >= w || b >= h ? -1 : id[b * w + a]; };
        int o = at(x, y - 1); if (o >= 0) s.t[i].n[0] = o + 1; o = at(x + 1, y); if (o >= 0) s.t[i].n[1] = o + 1; o = at(x, y + 1); if (o >= 0) s.t[i + 1].n[1] = o; o = at(x - 1, y); if (o >= 0) s.t[i + 1].n[2] = o; }
    return s;
}
static bool Wall(int x, int y) { return y == 20 && x != 31; }                     // a wall with one door, 64 units wide
static bool Closed(int x, int y) { return y == 20; (void)x; }
struct Body { V3 p; float face; float speed; };
static void Move(Body& b, const hexpath::Step& s, float dt)   // 300 units a second at a run, 90 at a walk; turns at most 360 degrees a second; speeds up and slows down
{
    float d = std::fmod(s.heading - b.face, 6.2831853f); if (d > 3.1415927f) d -= 6.2831853f; if (d < -3.1415927f) d += 6.2831853f; const float m = 6.28f * dt; b.face += std::min(m, std::max(-m, d));
    const float want = s.speed >= 2 ? 300.f : s.speed >= 1 ? 90.f : 0.f, a = 900 * dt; b.speed += std::min(a, std::max(-a, want - b.speed)); b.p.x += std::sin(b.face) * b.speed * dt; b.p.y += std::cos(b.face) * b.speed * dt;
}
int main()
{
    Surface s = Field(64, 64, 64, Wall); Grid g; g.layout.size = 70; g.Build(s); hexpath::Finder f; std::vector<int> way; const auto isle = hexpath::Islands(g); printf("%zu nodes\n", g.nodes.size());
    int same = 0, all = 0; unsigned r = 7; auto rnd = [&](int n) { r = r * 1103515245u + 12345u; return (int)((r >> 16) % n); };
    for (int i = 0; i < 200; ++i) { const int a = rnd((int)g.nodes.size()), b = rnd((int)g.nodes.size()); const auto old = g.Path(a, b); const bool ok = f.Path(g, a, b, nullptr, 400, way); CHECK(ok == !old.empty(), "%d %d", a, b); CHECK(ok == (isle[a] == isle[b]), "%d %d", a, b); ++all; same += way.size() == old.size(); for (size_t k = 1; k < way.size(); ++k) CHECK(g.Between(way[k - 1], way[k]), "%zu", k); }
    CHECK(same == all, "%d of %d as long as Grid::Path's", same, all);
    const int a = g.Find({ 200, 200, 0 }), b = g.Find({ 3800, 3800, 0 }); auto t0 = std::chrono::steady_clock::now(); for (int i = 0; i < 100; ++i) f.Path(g, a, b, nullptr, 400, way); double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 100; printf("corner to corner through the door: %zu hexes, %d nodes looked at, %.0f us\n", way.size(), f.looked, us);
    // Shut nodes are walked round; the last may be shut
    std::vector<unsigned char> shut(g.nodes.size(), 0); const size_t was = way.size(); shut[way[5]] = 1; shut[way.back()] = 1; CHECK(f.Path(g, a, b, shut.data(), 400, way), "round one"); for (size_t i = 0; i + 1 < way.size(); ++i) CHECK(!shut[way[i]], "shut"); CHECK(way.size() <= was + 1, "%zu", way.size()); CHECK(!f.Path(g, a, b, nullptr, 20, way), "too long");
    hexpath::Walls walls; walls.Build(s, g.layout); { V3 q{ 1800, 1270, 0 }; walls.Clear(q, 30); CHECK(q.y <= 1251 && q.y > 1240 && std::fabs(q.x - 1800) < 12, "%.0f %.0f", q.x, q.y); V3 d{ 1990, 1310, 0 }; walls.Clear(d, 40); CHECK(std::fabs(d.x - 2016) < 3, "the middle of the door: %.0f %.0f", d.x, d.y); }
    // The walker: from every start to every end within a few units, never far off the way
    float worstOff = 0, worstEnd = 0; for (int i = 0; i < 60; ++i) { const int c = rnd((int)g.nodes.size()), d = rnd((int)g.nodes.size()); if (!f.Path(g, c, d, nullptr, 400, way) || way.size() < 3) continue; const auto p = hexpath::Points(g, way, &walls); hexpath::Walker w; Body body{ g.nodes[c].at, (float)rnd(6), 0 }; const bool run = i & 1; int k = 0; float off = 0;
        for (; k < 60 * 200; ++k) { const auto st = w.Next(p, body.p, body.face, run, 4); if (st.there) break; if (k > 60) off = std::max(off, st.off); Move(body, st, 1 / 60.f); } for (int q = 0; q < 60; ++q) Move(body, { body.face, 0, 0, 0, true }, 1 / 60.f);
        const V3 e = p.back().at; const float end = std::hypot(e.x - body.p.x, e.y - body.p.y); CHECK(k < 60 * 200, "never there"); worstOff = std::max(worstOff, off); worstEnd = std::max(worstEnd, end); }
    printf("walker: at most %.0f units off the way, stands at most %.0f units from the hex's middle\n", worstOff, worstEnd); CHECK(worstOff < 40 && worstEnd < 6, "%.1f %.1f", worstOff, worstEnd);
    // The clean step: whatever the frame rate, whether his body is moved at every picture or in the game's ticks (what is seen in between is reckoned on with the speed of the moment): on the line, no run-up, a half turn within 0.1 s, no step back, and he stands on the end
    {
        auto open = [&](const std::vector<hexpath::Point>& w, size_t i, size_t j) { const V3 a = w[i].at, b = w[j].at; const float l = std::hypot(b.x - a.x, b.y - a.y); const int n = (int)(l / 18) + 1; for (int k = 1; k < n; ++k) { V3 q{ a.x + (b.x - a.x) * k / n, a.y + (b.y - a.y) * k / n, 0 }; if (g.Find(q, 26, 0) < 0 || walls.Clear(q, 24) > 2) return false; } return true; };
        float swing = 0, rest = 0; for (int round = 0; round < 2; ++round) { const bool swings = round == 0;   // first without reckoning with the ticks: what was measured in the game (6 to 16 units beside the line) has to come out of this
        float most = 0, end = 0, back = 0, turn = 0, slack = 0, longest = 0; int walks = 0; double saved = 0, us2 = 0; for (int i = 0; i < 240; ++i) { const int c = rnd((int)g.nodes.size()), d = rnd((int)g.nodes.size()); if (!f.Path(g, c, d, nullptr, 400, way) || way.size() < 2) continue; const auto p0 = hexpath::Points(g, way, &walls); const auto t1 = std::chrono::steady_clock::now(); const auto p = i & 1 ? hexpath::Straight(p0, [&](size_t a, size_t b) { return open(p0, a, b); }) : p0; us2 = std::max(us2, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t1).count());
            CHECK(hexpath::Length(p) <= hexpath::Length(p0) + 0.5f, "no detour"); CHECK(std::hypot(p.back().at.x - p0.back().at.x, p.back().at.y - p0.back().at.y) < 0.01f, "the same end"); for (size_t k = 1; k < p.size() && (i & 1); ++k) { const float l = std::hypot(p[k].at.x - p[k - 1].at.x, p[k].at.y - p[k - 1].at.y); longest = std::max(longest, l); } if (i & 1) saved += 1 - hexpath::Length(p) / hexpath::Length(p0); ++walks;
            const float rate = i % 4 == 0 ? 30.f : i % 4 == 1 ? 60.f : i % 4 == 2 ? 115.f : 144.f, v = i & 32 ? 466.f : 150.f, tick = 1 / 60.f; const bool ticks = i / 4 & 3; V3 body = p[0].at, me = body, had{}; float since = tick * rnd(100) / 100; double sum = 0; hexpath::Walker w; float face = (float)rnd(6), first = -1, left = 1e9f, went = 0; int k = 0; for (; k < rate * 60; ++k) {
                const float dt = (0.75f + 0.5f * rnd(100) / 100) / rate; const V3 is = me; const auto st = w.Look(p, is, face, true); if (st.there) break; most = std::max(most, st.off); back = std::max(back, st.left - left); left = std::min(left, st.left); const float q = hexpath::Turned(st.heading, face), m = std::min(36 * dt, std::fabs(q)); face += q < 0 ? -m : m; V3 go{}; if (std::fabs(q) - m < 1.2f) { go = w.Go(p, is, v * dt); if (first < 0) first = (float)sum; } sum += dt; went += std::hypot(go.x, go.y); if (!ticks) { me.x += go.x; me.y += go.y; continue; }
                had = swings ? V3{ go.x / dt, go.y / dt, 0 } : hexpath::Speed({ me.x + go.x, me.y + go.y, 0 }, body, since + dt, v * 1.6f); since += dt; while (since >= tick) { since -= tick; body.x += had.x * tick; body.y += had.y * tick; } me = { body.x + had.x * since, body.y + had.y * since, 0 }; }
            if (swings) { swing = std::max(swing, most); continue; } if (ticks) for (int q = 0; q < 40; ++q) { const float dt = 1 / rate; had = hexpath::Speed(p.back().at, body, since + dt, v * 1.6f); if (std::hypot(p.back().at.x - body.x, p.back().at.y - body.y) < 0.15f) had = V3{}; since += dt; while (since >= tick) { since -= tick; body.x += had.x * tick; body.y += had.y * tick; } me = { body.x + had.x * since, body.y + had.y * since, 0 }; rest = std::max(rest, std::hypot(me.x - p.back().at.x, me.y - p.back().at.y)); }
            CHECK(k < rate * 60, "never there"); turn = std::max(turn, first); end = std::max(end, std::hypot(me.x - p.back().at.x, me.y - p.back().at.y)); slack = std::max(slack, (float)sum - hexpath::Length(p) / v); }
        if (swings) { printf("clean step: without reckoning with the ticks at most %.1f units beside the line\n", swing); CHECK(swing > 5, "%.1f", swing); continue; }
        printf("clean step: %d ways: at most %.1f units beside the line, stands at most %.2f from the end (%.2f while it settles), at most %.1f back, sets off after at most %.2f s, takes at most %.2f s longer than the way at full speed; straight ways %.1f %% shorter, longest piece %.0f, laid in at most %.0f us\n", walks, most, end, rest, back, turn, slack, saved * 200 / walks, longest, us2);
        CHECK(most < 3 && end < 0.7f && back < 0.7f && turn < 0.1f && slack < 0.2f && longest < 100, "%.1f %.2f %.1f %.2f %.2f %.0f", most, end, back, turn, slack, longest); }
        std::vector<hexpath::Point> z = { { { 0, 0, 0 }, false }, { { 0, 400, 0 }, false } }; hexpath::Walker w; V3 me{ 30, 100, 0 }; float off = 30; for (int k = 0; k < 30; ++k) { const V3 q = w.Go(z, me, 6); CHECK(std::hypot(q.x, q.y) < 6.01f && q.y > 0, "%.1f %.1f", q.x, q.y); me.x += q.x; me.y += q.y; off = std::fabs(me.x); } CHECK(off < 1, "pushed aside, and back on the line: %.1f", off);
    }
    Surface s2 = Field(64, 64, 64, Closed); Grid g2; g2.layout.size = 70; g2.Build(s2); const auto i2 = hexpath::Islands(g2); CHECK(i2[g2.Find({ 200, 200, 0 })] != i2[g2.Find({ 3800, 3800, 0 })], "a closed wall parts them");
    printf(bad ? "%d FAILED\n" : "all right\n", bad); return bad != 0;
}
