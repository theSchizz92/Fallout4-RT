// Paints the classic mode's crosshair into one sheet, over light sand, dark asphalt and dark red, as it is and 6 times enlarged: cross_paint_test.exe <folder>
#define NOMINMAX
#include "cross_paint.h"
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <objidl.h>
#include <gdiplus.h>
#include <string>
#pragma comment(lib, "gdiplus")
struct Sheet {
    int w, h; std::vector<unsigned> px; Sheet(int w_, int h_) : w(w_), h(h_), px((size_t)w_ * h_, 0xff303030u) {}
    void Fill(int x0, int y0, int x1, int y1, const float (&c)[3]) { for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) { const float n = 1 + 0.10f * (((x / 3 * 7919 ^ y / 3 * 104729) % 17) / 8.f - 1); px[(size_t)y * w + x] = 0xff000000u | (unsigned)(c[0] * n) << 16 | (unsigned)(c[1] * n) << 8 | (unsigned)(c[2] * n); } }   // a little uneven, as ground is
    void Put(const std::vector<unsigned>& d, int dw, int dh, int x0, int y0, int big) { for (int y = 0; y < dh * big; ++y) for (int x = 0; x < dw * big; ++x) { const unsigned v = d[(size_t)(y / big) * dw + x / big]; unsigned& o = px[(size_t)(y0 + y) * w + x0 + x]; const float under = 1 - (v >> 24) / 255.f; unsigned n = 0xff000000u; for (int i = 0; i < 3; ++i) n |= (unsigned)std::min(255.f, (v >> 8 * i & 255) + (o >> 8 * (2 - i) & 255) * under) << 8 * (2 - i); o = n; } }   // as the game's blend does it: colour times cover
    bool Save(const std::string& path) { ULONG_PTR id; Gdiplus::GdiplusStartupInput in; if (Gdiplus::GdiplusStartup(&id, &in, nullptr)) return false; bool ok; { Gdiplus::Bitmap b(w, h, w * 4, PixelFormat32bppRGB, (BYTE*)px.data()); const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e } }; ok = b.Save(std::wstring(path.begin(), path.end()).c_str(), &png) == Gdiplus::Ok; } Gdiplus::GdiplusShutdown(id); return ok; }
};
int main(int n, char** v)
{
    if (n < 2) return 2; const float ground[3][3] = { { 206, 180, 136 }, { 46, 46, 50 }, { 96, 14, 12 } }, sizes[3] = { 1, 0.667f, 0.5f }; const struct { int says; bool yellow; } kinds[3] = { { 95, false }, { -1, false }, { -2, true } };
    const int kBig = 6, left = 192, row = 56 * kBig + 8, at[3] = { left, left + 176 * kBig, left + (176 + 118) * kBig }; int bad = 0; double first = 0, most = 0; LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f);   // left: as they are; then the three sizes enlarged
    Sheet all(left + (176 + 118 + 88) * kBig + 8, 9 * row); std::vector<unsigned> d; int w = 0, h = 0, mid = 0; for (int g = 0; g < 3; ++g) all.Fill(0, g * 3 * row, all.w, (g + 1) * 3 * row, ground[g]);
    for (int k = 0; k < 3; ++k) for (int z = 0; z < 3; ++z) {
        QueryPerformanceCounter(&a); if (!crosspaint::Paint(kinds[k].says, sizes[z], kinds[k].yellow, d, w, h, mid)) { printf("FAIL: no picture\n"); return 1; } QueryPerformanceCounter(&b); const double ms = (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart; if (k + z) most = std::max(most, ms); else first = ms;
        if (h != 2 * mid || (int)d.size() != w * h || !(d[(size_t)mid * w + mid] >> 24)) { printf("FAIL: the middle\n"); ++bad; }
        for (int i = 0; i < w * h; ++i) if (std::max({ d[i] & 255, d[i] >> 8 & 255, d[i] >> 16 & 255 }) > (d[i] >> 24) + 1) { printf("FAIL: more colour than cover\n"); ++bad; break; }
        for (int i = 0; i < h; ++i) if ((d[i] >> 24) + (d[(size_t)(h - 1) * w + i] >> 24) + (d[(size_t)i * w] >> 24) > 40) { printf("FAIL: cut off at the edge\n"); ++bad; break; }
        for (int g = 0; g < 3; ++g) { const int y = (g * 3 + k) * row; all.Put(d, w, h, 8, y + 40 + z * 80, 1); all.Put(d, w, h, at[z], y + (row - h * kBig) / 2, kBig); }
    }
    if (!all.Save(std::string(v[1]) + "\\cross_sheet.png")) { printf("FAIL: not saved\n"); ++bad; }
    printf("crosshair: the first painted in %.1f ms, the others in %.1f ms at most: %s\n", first, most, bad ? "FAILED" : "passed"); return bad;
}
