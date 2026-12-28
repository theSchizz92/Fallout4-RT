// cl /EHsc /O2 /std:c++17 meter_test.cpp : the light meter of the classic view, without the game
#include "meter.h"
#include <cstdio>
#include <vector>
using namespace meter; static int bad = 0;
#define CHECK(c, ...) do { if (!(c)) { ++bad; printf("FAILED line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)
static std::vector<Cell> Room(int x0, int x1, int y0, int y1, float dark, float bright, int brightRows)   // a room somewhere in the picture, nothing round it; its first rows are bright
{
    std::vector<Cell> c(W * H, Cell{ 0, 0, 0, 0 }); for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) { const float v = y < y0 + brightRows ? bright : dark; c[y * W + x] = { v, 1, v, v }; } return c;
}
int main()
{
    const Rule r;
    { const Look a = See(Room(10, 50, 10, 50, 0.02f, 0.5f, 4).data()), b = See(Room(60, 140, 5, 85, 0.02f, 0.5f, 8).data()); CHECK(std::fabs(a.empty - 0.889f) < 0.001f && std::fabs(b.empty - 0.556f) < 0.001f, "%f %f", a.empty, b.empty);
      CHECK(std::fabs(a.mean / b.mean - 1) < 1e-4f && std::fabs(a.p97 / b.p97 - 1) < 1e-3f && std::fabs(Wanted(a, r) / Wanted(b, r) - 1) < 1e-3f, "the same room, more nothing round it: %f %f", Wanted(a, r), Wanted(b, r)); CHECK(b.all > 3.9f * a.all, "the game's average is another: %f %f", a.all, b.all);
      CHECK(a.p50 > 0.018f && a.p50 < 0.022f && a.p97 > 0.45f && a.p97 < 0.56f && std::fabs(a.low / 0.02f - 1) < 0.02f, "%f %f %f", a.p50, a.p97, a.low); }
    { const Look dark = See(Room(10, 90, 10, 80, 0.02f, 0.02f, 0).data()), cone = See(Room(10, 90, 10, 80, 0.02f, 1, 5).data()); CHECK(cone.mean > 3 * dark.mean && std::fabs(cone.low / dark.low - 1) < 0.05f, "a lamp that swings into the picture: the average %f to %f, the lower nine tenths %f to %f", dark.mean, cone.mean, dark.low, cone.low); }
    { const Bright b; float was = 0; bool up = true, slope = true; for (float x = 0.001f; x < 200; x *= 1.01f) { const float y = b.At(x); up = up && y > was && y <= x * 1.0001f; if (was > 0) { const float k = std::log(y / was) / std::log(1.01f); slope = slope && k > b.slope - 0.01f && k < 1.01f; } was = y; }
      CHECK(up && slope, "the bright end goes up evenly, never over what it was"); CHECK(std::fabs(b.At(0.4f) / 0.4f - 1) < 0.01f && b.At(54) < 3.5f && b.At(22) > 2 * b.At(1), "%f %f %f %f", b.At(0.4f), b.At(1), b.At(22), b.At(54)); }
    { const Look n = See(Room(0, 0, 0, 0, 0, 0, 0).data()); CHECK(n.empty == 1 && n.mean == 0 && Wanted(n, r) == 0, "nothing at all"); }
    { const float to = 0.01f; for (float from : { 0.0005f, 0.3f }) for (float dt : { 1 / 240.f, 1 / 30.f }) { Eye e; e.Step(from, dt, r.seconds, false); float was = e.light; bool over = false, back = false; for (float t = 0; t < 8; t += dt) { const float v = e.Step(to, dt, r.seconds, false); over = over || (from < to ? v > to * 1.0001f : v < to * 0.9999f); back = back || (from < to ? v < was * 0.9999f : v > was * 1.0001f); was = v; } CHECK(!over && !back && std::fabs(was / to - 1) < 0.01f, "from %f: %f", from, was); } }
    { Eye a, b; a.Step(1, 0.01f, 0.8f, true); b.Step(1, 0.01f, 0.8f, true); for (int i = 0; i < 100; ++i) a.Step(0.01f, 0.01f, 0.8f, false); for (int i = 0; i < 10; ++i) b.Step(0.01f, 0.1f, 0.8f, false); CHECK(std::fabs(a.light / b.light - 1) < 0.01f, "the same at 100 and 10 pictures a second: %f %f", a.light, b.light); CHECK(b.Step(0.5f, 0.1f, 0.8f, true) == 0.5f, "a cut: at once"); }
    {   // the bright end pressed while a lamp swings: the exposure goes where the game's would go without that, a few pictures later, in steps nobody sees; measured against the same worked out exactly. The game's own chain (R11G11B10, about 0.4 s: so it was at Andrew Station) measures the pressed picture; what it finds is read four pictures late. That texture holds 6 bits: near a power of two it stands still for a moment, more so the more pictures a second
        const auto stored = [](float v) { const unsigned u = Packed(v) & 0x7ff; const int e = (int)(u >> 6); return e ? std::ldexp(64.f + (u & 63), e - 21) : std::ldexp((float)(u & 63), -20); }; const Bright k; const auto exposure = [](float l) { return std::clamp(0.18f / (l + 0.001f), 0.5f, 15.f); };
        for (float fps : { 60.f, 100.f, 150.f }) for (float ownTime : { 0.25f, 0.4f, 0.5f }) {
            const float dt = 1 / fps, gain = 1 - std::exp(-dt / ownTime); float plain = 0.02f, exact = 0.02f, its = 0.02f, used = 0.02f; Unpressed un; float all4[5] = {}, pressed4[5] = {}, its4[5] = {}; double off = 0, own = 0, most = 0, stepPlain = 0, step = 0; float wasPlain = 0, was = 0; int n = 0;
            for (float t = 0; t < 20; t += dt, ++n) {
                const float lamp = 0.3f + 0.7f * (0.5f + 0.5f * std::sin(t * 1.3f)); float all = 0, pressed = 0; const float e = exposure(used); for (int i = 0; i < 100; ++i) { const float l = i < 2 ? lamp : i < 6 ? lamp * 0.15f : 0.002f; all += l / 100; pressed += k.At(l * e) / e / 100; }
                plain = stored(plain + (0.85f * all - plain) * gain); exact += (0.85f * all - exact) * gain; its = stored(its + (0.85f * pressed - its) * gain); for (int i = 4; i > 0; --i) { all4[i] = all4[i - 1]; pressed4[i] = pressed4[i - 1]; its4[i] = its4[i - 1]; } all4[0] = all; pressed4[0] = pressed; its4[0] = its; if (n < 5) continue;
                used = stored(un.Step(all4[4], pressed4[4], its4[4], dt, n == 5)); const float a = exposure(exact), b = exposure(used); own += std::fabs(exposure(plain) / a - 1); if (t > 2) { off += std::fabs(b / a - 1); most = std::max<double>(most, std::fabs(b / a - 1)); stepPlain = std::max<double>(stepPlain, std::fabs(a / wasPlain - 1)); step = std::max<double>(step, std::fabs(b / was - 1)); } wasPlain = a; was = b;
            }
            off /= n - 2 * fps; own /= n - 2 * fps; printf("a swinging lamp, %.0f pictures a second, the game's time %.2f s: off by %.1f %% on average (the game's own, without the pressing: %.1f %%), %.1f %% at most; largest step %.1f %%, worked out exactly %.1f %%\n", fps, ownTime, off * 100, own * 100, most * 100, step * 100, stepPlain * 100);
            CHECK(off < (std::max)(0.06, own) && most < 0.35 && step < 0.025, "%f %f %f", off, most, step);
        }
        const Look l = See(Room(10, 90, 10, 80, 0.02f, 1, 5).data()); CHECK(std::fabs(l.pressed / l.all - 1) < 1e-4f, "%f %f", l.pressed, l.all); Unpressed u; CHECK(u.Step(0, 0, 0, 0.01f, true) == 0 && std::fabs(u.Step(0.02f, 0.01f, 0.5f, 0.01f, true) - 0.017f) < 1e-5f, "nothing there; a cut: at once");
    }
    printf(bad ? "%d FAILED\n" : "all right\n", bad); return bad != 0;
}
