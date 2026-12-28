// Paints the classic mode's interface bar into two pictures: bar_paint_test.exe <folder> [pixels a unit]
#define NOMINMAX
#include "bar_paint.h"
#include <stdio.h>
#include <stdlib.h>
static bool Save(const barpaint::Painter& p, const std::string& path)
{
    BITMAPFILEHEADER f = {}; BITMAPINFOHEADER b = {}; b.biSize = sizeof b; b.biWidth = p.w; b.biHeight = -p.h; b.biPlanes = 1; b.biBitCount = 32; f.bfType = 0x4d42; f.bfOffBits = sizeof f + sizeof b; f.bfSize = f.bfOffBits + p.w * p.h * 4;
    std::vector<unsigned> o(p.out.size()); for (size_t i = 0; i < o.size(); ++i) { const unsigned v = p.out[i]; o[i] = (v & 0xff00) | (v & 255) << 16 | (v >> 16 & 255) | 0xff000000u; }
    FILE* h = nullptr; if (fopen_s(&h, path.c_str(), "wb") || !h) return false; fwrite(&f, sizeof f, 1, h); fwrite(&b, sizeof b, 1, h); fwrite(o.data(), 4, o.size(), h); fclose(h); return true;
}
int main(int n, char** v)
{
    if (n < 2) return 2; const std::string to = v[1]; barpaint::Painter p; LARGE_INTEGER f, a, b, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); if (!p.Base(n > 2 ? (float)atof(v[2]) : 3)) { printf("FAIL: no picture\n"); return 1; } QueryPerformanceCounter(&b);
    barpaint::State s; s.hp = 87; s.hpMax = 115; s.ac = 22; s.weapon = L"10mm Pistol"; s.mode = L"SINGLE"; s.cost = 5; s.ammo = 9; s.clip = 12; s.log = { L"You enter the Museum of Freedom.", L"You see: Raider. He is unhurt.", L"You found 12 caps and a stimpak." };
    p.Compose(s); QueryPerformanceCounter(&c); int bad = !Save(p, to + "\\bar_quiet.bmp"); s.fight = s.mine = true; s.ap = 7; s.apMax = 9; s.hp = 31; s.over = barpaint::kEnd; s.log.push_back(L"Raider was hit in the left leg for 14 points and lost his next turn."); s.log.push_back(L"You missed."); p.Compose(s); bad += !Save(p, to + "\\bar_fight.bmp");
    if (barpaint::Hit(230, 50, false) != barpaint::kInv || barpaint::Hit(600, 45, false) != -1 || barpaint::Hit(600, 45, true) != barpaint::kEnd || barpaint::Hit(300, 60, true) != barpaint::kWeapon) { printf("FAIL: buttons\n"); ++bad; }
    printf("bar: %d x %d, painted in %.0f ms, a change %.1f ms: %s\n", p.w, p.h, (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart, (c.QuadPart - b.QuadPart) * 1000.0 / f.QuadPart, bad ? "FAILED" : "passed"); return bad;
}
