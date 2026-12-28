// The classic view's own light meter. The game's averages the whole picture; in this view most of that is the nothing round an opened house, so the same room is
// metered by how much nothing lies round it. Here the picture is looked at in cells, points where nothing is drawn are left out, and what comes of it is the light
// the eye is used to, put where the game keeps its own (tint.inl, at the tone map's draw). meter.inl: the pass that makes the cells. Tests: meter_test.cpp.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
namespace meter {
enum { W = 160, H = 90 };
struct Cell { float mean, drawn, pressed, all; };   // of 16 points of the cell: luminance of those where something is drawn, their share; all of them with the bright end pressed, and as they are
struct Look { float empty = 1, all = 0, pressed = 0, mean = 0, low = 0, logMean = 0, p50 = 0, p90 = 0, p97 = 0, p99 = 0, spot = 0; int spotX = 0, spotY = 0; };   // empty: share of the picture with nothing in it; mean .. p99: of what is drawn (low: the mean of its lower nine tenths); spot: the brightest 3 x 3 cells
inline float Log2(float v) { unsigned u; memcpy(&u, &v, 4); const int e = (int)(u >> 23) - 127; u = (u & 0x7fffff) | 0x3f800000; float m; memcpy(&m, &u, 4); return e + m * (2.0246657f - 0.34484843f * m) - 1.6748776f; }   // good to a hundredth of a doubling, v > 0
inline Look See(const Cell* c, bool spot = true)   // spot: look for the brightest place too
{
    enum { B = 208 }; static thread_local float bin[B], sums[B]; for (float& b : bin) b = 0; for (float& b : sums) b = 0; Look l; double w = 0, m = 0, a = 0, h = 0, g = 0;   // bins: an eighth of a doubling each, from 2^-18
    for (int i = 0; i < W * H; ++i) { const Cell& q = c[i]; a += q.all; h += q.pressed; if (!(q.drawn > 0)) continue; w += q.drawn; m += (double)q.mean * q.drawn; const float x = Log2(std::max(q.mean, 1e-6f)); g += (double)x * q.drawn; const int k = std::clamp((int)((x + 18) * 8), 0, B - 1); bin[k] += q.drawn; sums[k] += q.mean * q.drawn; }
    l.all = (float)(a / (W * H)); l.pressed = (float)(h / (W * H)); l.empty = 1 - (float)(w / (W * H)); if (w <= 0) return l; l.mean = (float)(m / w); l.logMean = (float)std::exp2(g / w);
    { double n = 0, v = 0; const double to = 0.9 * w; for (int i = 0; i < B && n < to; ++i) if (bin[i] > 0) { const double part = std::min(1.0, (to - n) / bin[i]); n += bin[i] * part; v += sums[i] * part; } l.low = (float)(v / to); }
    const float at[4] = { 0.5f, 0.9f, 0.97f, 0.99f }; float* const to[4] = { &l.p50, &l.p90, &l.p97, &l.p99 }; double sum = 0; int k = 0;
    for (int i = 0; i < B && k < 4; ++i) { const double before = sum; sum += bin[i]; while (k < 4 && sum >= at[k] * w) { const double f = bin[i] > 0 ? (at[k] * w - before) / bin[i] : 0; *to[k++] = (float)std::exp2((i + f) / 8 - 18); } } while (k < 4) *to[k++] = l.mean;
    if (spot) for (int y = 1; y < H - 1; ++y) for (int x = 1; x < W - 1; ++x) { float s = 0; for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) s += c[(y + j) * W + x + i].all; if (s / 9 > l.spot) { l.spot = s / 9; l.spotX = x; l.spotY = y; } }
    return l;
}
// The light the eye is used to: the average of the lower nine tenths of what is drawn. What shines, and a lamp whose cone swings to and fro over the floor, is in the last tenth: it does not make the room darker and lighter again. The game's own
// average swings threefold with that lamp (Andrew Station: exposure 10.4 to 15 and back every five seconds). In the rooms that were measured the exposure comes out at the game's upper limit, where it was before for most of the time.
struct Rule { float share = 1, seconds = 0.8f; };   // exposure = key / (light + 0.001), between the game's limits
inline float Wanted(const Look& l, const Rule& r) { return l.low * r.share; }
struct Eye {   // goes there evenly, on the scale of doublings, never past it; at once after a cut
    float light = -1;
    float Step(float want, float dt, float seconds, bool cut) { want = std::max(want, 1e-5f); if (light < 0 || cut) return light = want; const float k = 1 - std::exp(-std::max(dt, 0.f) / std::max(seconds, 1e-3f)); return light = light * std::pow(want / light, k); }
};
// The game measures the picture with its bright end pressed already, which would leave the exposure high while a lamp swings by. So the light its eye would come to without that is worked out here: the average of the picture as it was, followed as slowly as the game follows (0.4 s), times what
// the game makes of an average (0.85 at Andrew Station; learnt slowly from what it does make of the pressed one). The room goes darker and lighter with the lamp, which is meant. The game's own light sits in 6 bits and stands still while less than a
// quarter to a half is missing, the longer the more pictures a second there are; this does not.
struct Unpressed {
    float all = -1, pressed = -1, makes = 0.85f;
    float Step(float a, float p, float game, float dt, bool cut, float seconds = 0.4f)   // game: its own light in the same picture; the answer: the light to put in its place
    {
        if (all < 0 || cut) { all = a; pressed = p; makes = 0.85f; } else { const float k = 1 - std::exp(-std::max(dt, 0.f) / seconds); all += (a - all) * k; pressed += (p - pressed) * k; }
        if (pressed > 1e-7f && game > 0) { const float m = game / pressed; if (m > 0.5f && m < 1.7f) makes += (m - makes) * (1 - std::exp(-std::max(dt, 0.f) / 5)); } return all * makes;   // (further off: it still comes from the street)
    }
};
// The bright end: x: scene light times exposure. The game's curve shows 0.6 at 180 of 255, 1.2 at 217, 2.4 at 236 and everything above 4 as white (measured at Andrew Station). There a floor right under a lamp lies at 2 to 22, and a window at 54: neither had any drawing left. So what
// is about as bright round a point (X; cells near it, each counts by how close to it in brightness) is brought down: above the knee only `slope` of every doubling is left; and the point keeps `detail` of its distance from that. So gravel and boards in the light keep their drawing, the light
// stays the brightest thing in the picture, and what is dark beside it does not change (it is not about as bright). Round the knee the one goes over into the other within `wide` doublings. At: a point with nothing but its like round it.
struct Bright { float knee = 0.8f, slope = 0.3f, detail = 0.8f, channel = 0.5f, wide = 1.5f; float Soft(float u) const { const float h = wide / 2; return u <= -h ? u : u < h ? u - (1 - slope) * (u + h) * (u + h) / (2 * wide) : u * slope; } float At(float x) const { return x > 0 ? knee * std::exp2(Soft(std::log2(x / knee))) : x; } };   // channel: how much the strongest of the three colours counts beside the luminance
inline unsigned Packed(float v)   // grey, R11G11B10_FLOAT, to the nearest
{
    v = std::clamp(v, 0.f, 60000.f); const auto part = [v](int bits) { if (v < 6.2e-5f) return 0u; int e; const float f = std::frexp(v, &e); unsigned x = (unsigned)((e + 14) << bits) + (unsigned)std::lround((f * 2 - 1) * (1 << bits)); return x; }; return part(6) | part(6) << 11 | part(5) << 22;
}
// What the parts of f4rhi.cpp tell each other: put: the light to be used instead of the game's own (below 0: the game's); logging: a line for every picture is being written (meter.inl); lights, lightSum: how many lamps the picture had and the sum of their luminance
inline std::atomic<float> put{ -1 }; inline std::atomic<bool> logging{ false }; inline std::atomic<int> lights{ 0 }; inline std::atomic<float> lightSum{ 0 }, lightMost{ 0 };
}
