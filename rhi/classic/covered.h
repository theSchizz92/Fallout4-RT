// The covered places round the player outdoors, as a map of bits: in these the indirect light bounces on, from the radiance cache (rt\rt_cache.hlsli, RcHere; f4rhi.cpp, ClassicBounces).
// world.inl fills it from the rays it sends up anyway; everywhere else outdoors the light bounces as in the usual view. Tests: covered_test.cpp.
#pragma once
#include <cstring>
namespace covered {
enum { N = 64 };
struct Places { unsigned long long at = 0; bool any = false; float corner[2] = {}, cell = 64, feet[3] = {}; unsigned bits[N * N / 32] = {}; };   // at: the frame it is of; corner: of the first cell, in the world; feet: the player's; bits: row by row, 32 cells in each
inline Places now;
// roof(x, y): something is over the ground there. One cell more all round belongs to it: its walls
template <class F> inline void Make(F roof, Places& p)
{
    typedef unsigned long long Row; Row row[N], wide[N], all = 0; for (int y = 0; y < N; ++y) { row[y] = 0; for (int x = 0; x < N; ++x) if (roof(x, y)) row[y] |= (Row)1 << x; wide[y] = row[y] | row[y] << 1 | row[y] >> 1; }
    for (int y = 0; y < N; ++y) { const Row r = wide[y] | (y ? wide[y - 1] : 0) | (y < N - 1 ? wide[y + 1] : 0); all |= r; p.bits[2 * y] = (unsigned)r; p.bits[2 * y + 1] = (unsigned)(r >> 32); } p.any = all != 0;
}
inline bool Is(const Places& p, float x, float y)   // as RcHere asks
{
    const float a = (x - p.corner[0]) / p.cell, b = (y - p.corner[1]) / p.cell; if (!(a >= 0 && b >= 0 && a < N && b < N)) return false; const int i = (int)b * N + (int)a; return p.bits[i >> 5] >> (i & 31) & 1;
}
}
