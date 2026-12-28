// The classic mode's interface bar as a picture (docs\classic\DESIGN.md section 8): worn metal, a green screen with the messages, two number tubes,
// ten action point lights, the weapon in hand. Everything is made here from numbers: no picture of any game is used. Windows only for its letters (GDI).
// No game, no device: bar_paint_test.cpp writes the picture to a file.
//
// The bar is laid out on 640 x 100 units; `s` pixels are one unit. Base() paints what never changes (some 100 ms: on a thread of our own),
// Compose() puts the state on a copy of it.
#pragma once
#include <windows.h>
#include <math.h>
#include <string>
#include <vector>
#include <algorithm>
#pragma comment(lib, "gdi32")
#pragma comment(lib, "user32")
namespace barpaint {
struct State {
    int hp = 0, hpMax = 0, ac = 0, ap = 0, apMax = 10, cost = 0, ammo = -1, clip = 0; bool fight = false, mine = false, aimed = false; int over = -1;   // ammo -1: a weapon without any; over: the button under the pointer
    std::wstring weapon, mode; std::vector<std::wstring> log;
    bool operator==(const State& o) const { return hp == o.hp && hpMax == o.hpMax && ac == o.ac && ap == o.ap && apMax == o.apMax && cost == o.cost && ammo == o.ammo && clip == o.clip && fight == o.fight && mine == o.mine && aimed == o.aimed && over == o.over && weapon == o.weapon && mode == o.mode && log == o.log; }
};
struct Rect { float x0, y0, x1, y1; bool In(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; } };
enum { kUnitsW = 640, kUnitsH = 100, kInv, kMap = kInv + 1, kChar, kPip, kEnd, kLeave, kWeapon };   // what can be pressed
struct Button { int id; Rect at; const wchar_t* word; };
static const Rect kScreen = { 16, 15, 204, 88 }, kPlate = { 264, 27, 454, 90 }, kHp = { 470, 32, 516, 53 }, kAc = { 470, 68, 516, 89 }, kDoor = { 580, 30, 628, 90 };
static const Button kButtons[] = { { kInv, { 214, 42, 254, 62 }, L"INV" }, { kMap, { 526, 30, 570, 46 }, L"MAP" }, { kChar, { 526, 52, 570, 68 }, L"CHA" }, { kPip, { 526, 74, 570, 90 }, L"PIP" }, { kEnd, { 584, 36, 624, 57 }, L"END\nTURN" }, { kLeave, { 584, 63, 624, 84 }, L"END\nFIGHT" }, { kWeapon, kPlate, nullptr } };
static int Hit(float x, float y, bool fight) { for (const Button& b : kButtons) if (b.at.In(x, y) && (fight || (b.id != kEnd && b.id != kLeave))) return b.id; return -1; }   // in units; 0 <= x < 640: -1 the metal

struct C3 { float r, g, b; };
static C3 operator*(C3 a, float k) { return { a.r * k, a.g * k, a.b * k }; }
static C3 operator+(C3 a, C3 b) { return { a.r + b.r, a.g + b.g, a.b + b.b }; }
static C3 Mix(C3 a, C3 b, float t) { return a * (1 - t) + b * t; }
static float Clamp(float v, float a = 0, float b = 1) { return v < a ? a : v > b ? b : v; }
static float Smooth(float a, float b, float v) { const float t = Clamp((v - a) / (b - a)); return t * t * (3 - 2 * t); }
static float Hash(int x, int y) { unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u; h = (h ^ h >> 13) * 1274126177u; return (float)((h ^ h >> 16) & 0xffffff) / 16777216.f; }
static float Noise(float x, float y) { const float fx = floorf(x), fy = floorf(y); const int ix = (int)fx, iy = (int)fy; float u = x - fx, v = y - fy; u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v); return (Hash(ix, iy) * (1 - u) + Hash(ix + 1, iy) * u) * (1 - v) + (Hash(ix, iy + 1) * (1 - u) + Hash(ix + 1, iy + 1) * u) * v; }
static float Fbm(float x, float y, int n) { float s = 0, a = 0.5f, t = 0; for (int i = 0; i < n; ++i) { s += a * Noise(x, y); t += a; a *= 0.5f; x = x * 2.03f + 17.1f; y = y * 2.03f + 9.7f; } return s / t; }
static float Box(const Rect& r, float x, float y, float round) { const float cx = (r.x0 + r.x1) / 2, cy = (r.y0 + r.y1) / 2, dx = fabsf(x - cx) - (r.x1 - r.x0) / 2 + round, dy = fabsf(y - cy) - (r.y1 - r.y0) / 2 + round; return sqrtf(std::max(dx, 0.f) * std::max(dx, 0.f) + std::max(dy, 0.f) * std::max(dy, 0.f)) + std::min(std::max(dx, dy), 0.f) - round; }   // distance to its edge, less than 0 inside

struct Painter {
    float s = 0; int w = 0, h = 0; std::vector<C3> base; std::vector<float> cover; std::vector<unsigned> out;   // out: R8G8B8A8, premultiplied
    HDC dc = nullptr; HBITMAP bmp = nullptr; unsigned char* bits = nullptr; HFONT log = nullptr, word = nullptr, name = nullptr, small_ = nullptr; std::vector<unsigned char> engraved;
    ~Painter() { Free(); }
    void Free() { for (HFONT* f : { &log, &word, &name, &small_ }) if (*f) { DeleteObject(*f); *f = nullptr; } if (dc) DeleteDC(dc); if (bmp) DeleteObject(bmp); dc = nullptr; bmp = nullptr; bits = nullptr; }
    // The metal's height over the back plate, in units
    static float Height(float x, float y)
    {
        float edge = Box({ 1, 2, 639, 103 }, x, y, 5); float z = 3 * Smooth(0, -3.2f, edge);                                                     // the plate, its rim rounded
        z -= 0.5f * (1 - Smooth(0.25f, 0.7f, fabsf(edge + 7)));                                                                                  // a groove along the rim
        for (float gx : { 209.f, 259.f, 461.f, 521.f, 575.f }) if (y > 9) z -= 0.7f * (1 - Smooth(0.2f, 0.8f, fabsf(x - gx)));                      // seams between the panels
        auto sunk = [&](const Rect& r, float depth, float lip) { const float d = Box(r, x, y, 2.5f); z += 0.9f * (1 - Smooth(0.6f, lip, fabsf(d - 1.6f))); z -= depth * Smooth(0.2f, -1.2f, d); };   // a window with a raised frame
        sunk(kScreen, 3, 2.2f); sunk(kPlate, 1.6f, 1.8f); sunk(kHp, 2.2f, 1.6f); sunk(kAc, 2.2f, 1.6f); sunk(kDoor, 1.2f, 1.6f); sunk({ 306, 9, 452, 21 }, 1.4f, 1.3f);
        for (const Button& b : kButtons) if (b.word) z += 1.5f * Smooth(0.2f, -1.6f, Box(b.at, x, y, 2.2f)) - 0.6f * (1 - Smooth(0.2f, 0.8f, fabsf(Box(b.at, x, y, 2.2f) - 0.8f)));
        static const float rivets[][2] = { { 9, 9 }, { 211, 13 }, { 256, 13 }, { 9, 94 }, { 211, 94 }, { 256, 94 }, { 464, 13 }, { 518, 13 }, { 464, 95 }, { 518, 95 }, { 578, 13 }, { 631, 9 }, { 631, 94 } };
        for (const auto& r : rivets) { const float d = sqrtf((x - r[0]) * (x - r[0]) + (y - r[1]) * (y - r[1])); if (d < 3.4f) { z += d < 2.1f ? 1.1f * sqrtf(1 - d * d / 4.5f) : -0.35f * (1 - Smooth(2.4f, 3.4f, d)); } }
        for (int i = 0; i < 9; ++i) { const float gy = 70 + i * 2.4f; if (x > 217 && x < 251 && gy < 90) z -= 1.3f * (1 - Smooth(0.35f, 0.8f, fabsf(y - gy))); }        // a grille under the first button
        return z;
    }
    HFONT Font(const wchar_t* face, float px, int weight) { return CreateFontW(-(int)(px * s + 0.5f), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, FIXED_PITCH, face); }
    void Clear() { memset(bits, 0, (size_t)w * h * 4); }
    int Write(const wchar_t* t, const Rect& r, HFONT f, UINT how) { RECT q = { (LONG)(r.x0 * s), (LONG)(r.y0 * s), (LONG)(r.x1 * s), (LONG)(r.y1 * s) }; SelectObject(dc, f); return DrawTextW(dc, t, -1, &q, how | DT_NOPREFIX); }
    float Ink(int x, int y) const { return bits[((size_t)y * w + x) * 4 + 1] / 255.f; }
    bool Base(float scale)
    {
        Free(); s = scale; w = (int)(kUnitsW * s + 0.5f); h = (int)(kUnitsH * s + 0.5f); BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        dc = CreateCompatibleDC(nullptr); bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); if (!dc || !bmp || !bits) return false; SelectObject(dc, bmp); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, 0xffffff);
        log = Font(L"Lucida Console", 7.6f, FW_NORMAL); word = Font(L"Arial Narrow", 9.4f, FW_BOLD); name = Font(L"Arial Narrow", 11, FW_BOLD); small_ = Font(L"Arial Narrow", 6.6f, FW_BOLD);
        Clear(); for (const Button& b : kButtons) if (b.word) { const bool two = wcschr(b.word, L'\n') != nullptr; Rect r = b.at; if (two) { r.y0 += 3.2f; Write(b.word, r, small_, DT_CENTER); } else Write(b.word, r, word, DT_CENTER | DT_VCENTER | DT_SINGLELINE); }
        Write(L"HIT POINTS", { 464, 22, 522, 30 }, small_, DT_CENTER | DT_SINGLELINE); Write(L"ARMOR", { 464, 58, 522, 66 }, small_, DT_CENTER | DT_SINGLELINE); Write(L"ACTION", { 264, 11, 304, 20 }, small_, DT_RIGHT | DT_SINGLELINE);
        std::vector<float> z((size_t)w * h), cut((size_t)w * h); base.assign((size_t)w * h, C3{}); cover.assign((size_t)w * h, 0);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { const float u = (x + 0.5f) / s, v = (y + 0.5f) / s; cut[(size_t)y * w + x] = Ink(x, y); z[(size_t)y * w + x] = Height(u, v) + 0.16f * Fbm(u * 0.9f, v * 0.9f, 4) + 0.05f * Fbm(u * 5, v * 5, 2) - 0.35f * Ink(x, y); }
        // Hollows are darker and dirtier, edges are rubbed bright: the height against its surroundings
        auto blur = [&](float radius) { std::vector<float> a((size_t)w * h), b((size_t)w * h); const int r = std::max(1, (int)(radius * s)); for (int y = 0; y < h; ++y) { float sum = 0; for (int x = -r; x <= r; ++x) sum += z[(size_t)y * w + std::min(std::max(x, 0), w - 1)]; for (int x = 0; x < w; ++x) { a[(size_t)y * w + x] = sum / (2 * r + 1); sum += z[(size_t)y * w + std::min(x + r + 1, w - 1)] - z[(size_t)y * w + std::max(x - r, 0)]; } }
            for (int x = 0; x < w; ++x) { float sum = 0; for (int y = -r; y <= r; ++y) sum += a[(size_t)std::min(std::max(y, 0), h - 1) * w + x]; for (int y = 0; y < h; ++y) { b[(size_t)y * w + x] = sum / (2 * r + 1); sum += a[(size_t)std::min(y + r + 1, h - 1) * w + x] - a[(size_t)std::max(y - r, 0) * w + x]; } } return b; };
        const std::vector<float> near_ = blur(0.7f), wide = blur(3);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x; const float u = (x + 0.5f) / s, v = (y + 0.5f) / s; auto at = [&](int a, int b) { return z[(size_t)std::min(std::max(b, 0), h - 1) * w + std::min(std::max(a, 0), w - 1)]; };
            float nx = -(at(x + 1, y) - at(x - 1, y)) * s / 2, ny = -(at(x, y + 1) - at(x, y - 1)) * s / 2, nz = 1.4f; const float l = 1 / sqrtf(nx * nx + ny * ny + nz * nz); nx *= l; ny *= l; nz *= l;
            const float lit = std::max(0.f, nx * -0.42f + ny * -0.62f + nz * 0.66f), half = std::max(0.f, nx * -0.24f + ny * -0.36f + nz * 0.90f), shine = powf(half, 38);
            const float dirt = Clamp((wide[i] - z[i]) * 0.55f), rub = Clamp((z[i] - near_[i]) * 2.6f); const float blotch = Fbm(u * 0.055f + 3, v * 0.09f + 5, 5), grain = Fbm(u * 0.35f, v * 6, 3);
            C3 metal = Mix({ 0.062f, 0.060f, 0.046f }, { 0.150f, 0.136f, 0.098f }, Smooth(0.25f, 0.75f, blotch)); metal = metal * (0.86f + 0.28f * grain);                                      // painted steel, brushed along its length
            const float rust = Smooth(0.60f, 0.80f, Fbm(u * 0.12f + 40, v * 0.16f + 11, 5) + dirt * 0.30f); metal = Mix(metal, Mix({ 0.075f, 0.032f, 0.014f }, { 0.165f, 0.074f, 0.028f }, Fbm(u * 1.6f, v * 1.6f, 3)), rust * 0.75f);
            metal = Mix(metal, { 0.34f, 0.32f, 0.26f }, rub * (1 - rust * 0.6f)); const float scratch = Smooth(0.985f, 1.0f, Noise(u * 0.06f + v * 0.9f, v * 9 - u * 2.1f)); metal = Mix(metal, { 0.27f, 0.25f, 0.20f }, scratch * 0.5f);
            C3 c = metal * ((0.30f + 1.05f * lit) * (1 - 0.85f * dirt)) + C3{ 1, 0.95f, 0.82f } * (shine * 0.20f * (1 - rust) * (1 - dirt));
            c = Mix(c, { 0.62f, 0.47f, 0.14f }, cut[i] * 0.88f);                                                                                                          // the words, filled with yellow paint
            const float screen = Smooth(0.3f, -0.6f, Box(kScreen, u, v, 2.5f)), tube = std::max(Smooth(0.3f, -0.6f, Box(kHp, u, v, 2.5f)), Smooth(0.3f, -0.6f, Box(kAc, u, v, 2.5f)));
            const float bow = Clamp(1 - powf(fabsf((u - 110) / 94), 3) * 0.5f - powf(fabsf((v - 51.5f) / 37), 3) * 0.5f), glass = Smooth(4, 0, fabsf((u - 40) + (v - 20) * 0.8f)) * 0.012f;
            c = Mix(c, C3{ 0.003f, 0.013f, 0.005f } * (0.6f + bow) + C3{ glass, glass, glass }, screen); c = Mix(c, { 0.018f, 0.012f, 0.010f }, tube); base[i] = c;
            cover[i] = Smooth(0.6f, -0.4f, Box({ 1, 2, 639, 103 }, u, v, 5));
        }
        return true;
    }
    static float Curve(float v) { v = Clamp(v); return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f; }
    void Light(std::vector<C3>& c, float cx, float cy, float r, C3 on, float bright) const   // a round lamp behind glass, in units
    {
        const float reach = r * (bright > 0.2f ? 3.2f : 1.5f); for (int y = std::max(0, (int)((cy - reach) * s)); y < std::min(h, (int)((cy + reach) * s) + 1); ++y) for (int x = std::max(0, (int)((cx - reach) * s)); x < std::min(w, (int)((cx + reach) * s) + 1); ++x) {
            const float u = (x + 0.5f) / s - cx, v = (y + 0.5f) / s - cy, d = sqrtf(u * u + v * v) / r; C3& o = c[(size_t)y * w + x]; const float in = Smooth(1.05f, 0.92f, d), ring = 1 - Smooth(0.0f, 0.2f, fabsf(d - 1.12f)); o = Mix(o, { 0.05f, 0.045f, 0.04f }, ring * 0.8f);
            const float dome = Clamp(1 - d * d * 0.75f), spot = Smooth(0.42f, 0.1f, sqrtf((u / r + 0.32f) * (u / r + 0.32f) + (v / r + 0.38f) * (v / r + 0.38f))); o = Mix(o, on * (0.07f + bright * (0.35f + 0.75f * dome)) + C3{ 1, 1, 1 } * (spot * (0.10f + 0.35f * bright) + bright * 0.18f * dome * dome), in);
            if (bright > 0.2f) o = o + on * (bright * 0.22f * (1 - in) * powf(Clamp(1 - (d - 1) / 2.2f), 2.4f)); } }
    void Digit(std::vector<C3>& c, int n, float x0, float y0, float dw, float dh, C3 on) const   // seven bars, lit from behind; -1: none lit
    {
        static const unsigned char lit[] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f }; const unsigned m = n >= 0 && n < 10 ? lit[n] : 0; const float t = 1.05f, g = 0.5f; struct { float ax, ay, bx, by; } seg[7] = { { g, 0, dw - g, 0 }, { dw, g, dw, dh / 2 - g }, { dw, dh / 2 + g, dw, dh - g }, { g, dh, dw - g, dh }, { 0, dh / 2 + g, 0, dh - g }, { 0, g, 0, dh / 2 - g }, { g, dh / 2, dw - g, dh / 2 } };
        for (int y = std::max(0, (int)((y0 - 4) * s)); y < std::min(h, (int)((y0 + dh + 4) * s)); ++y) for (int x = std::max(0, (int)((x0 - 4) * s)); x < std::min(w, (int)((x0 + dw + 4) * s)); ++x) {
            const float v = (y + 0.5f) / s - y0, u = (x + 0.5f) / s - x0 + (v - dh / 2) * 0.10f; float best = 9, dark = 9; for (int k = 0; k < 7; ++k) { const float ex = seg[k].bx - seg[k].ax, ey = seg[k].by - seg[k].ay, p = Clamp(((u - seg[k].ax) * ex + (v - seg[k].ay) * ey) / (ex * ex + ey * ey)), a = u - seg[k].ax - ex * p, b = v - seg[k].ay - ey * p, d = sqrtf(a * a + b * b); if (m >> k & 1) best = std::min(best, d); else dark = std::min(dark, d); }
            C3& o = c[(size_t)y * w + x]; o = o + on * (0.035f * Smooth(t, t * 0.6f, dark)); const float core = Smooth(t, t * 0.55f, best); o = Mix(o, on + C3{ 0.10f, 0.10f, 0.05f }, core); o = o + on * (0.20f * (1 - core) * powf(Clamp(1 - best / 4), 3)); } }
    void Number(std::vector<C3>& c, int n, const Rect& r, C3 on) const { n = std::min(std::max(n, 0), 9999); const int many = n > 999 ? 4 : 3; const float dw = many == 4 ? 6.2f : 7.6f, step = (r.x1 - r.x0 - 4) / many; int d[4]; for (int i = many - 1; i >= 0; --i) { d[i] = n % 10; n /= 10; } bool any = false; for (int i = 0; i < many; ++i) { any |= d[i] != 0 || i == many - 1; Digit(c, any ? d[i] : -1, r.x0 + 2 + step * i + (step - dw) / 2, r.y0 + 4.2f, dw, r.y1 - r.y0 - 8.4f, on); } }
    const std::vector<unsigned>& Compose(const State& t)
    {
        std::vector<C3> c = base; const C3 green = { 0.10f, 1.0f, 0.16f }, red = { 1.0f, 0.055f, 0.03f }, amber = { 1.0f, 0.52f, 0.06f };
        Clear(); {   // the messages, newest at the bottom, a mark before each
            const float line = 8.9f; float y = kScreen.y1 - 3; for (size_t i = t.log.size(); i-- > 0 && y > kScreen.y0 + line; ) { RECT q = { 0, 0, (LONG)((kScreen.x1 - kScreen.x0 - 15) * s), 0 }; SelectObject(dc, log); const int tall = DrawTextW(dc, t.log[i].c_str(), -1, &q, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT); y -= tall / s; if (y < kScreen.y0 + 2) break; Write(t.log[i].c_str(), { kScreen.x0 + 10, y, kScreen.x1 - 4, y + tall / s + 1 }, log, DT_WORDBREAK); Write(L"\x2022", { kScreen.x0 + 4, y, kScreen.x0 + 10, y + line }, log, DT_SINGLELINE); y -= 0.8f; }
        }
        Write(t.weapon.c_str(), { kPlate.x0 + 14, kPlate.y0 + 4, kPlate.x1 - 6, kPlate.y0 + 44 }, name, DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS); const std::wstring how = t.mode + (t.cost > 0 ? L"   " + std::to_wstring(t.cost) + L" AP" : L""); Write(how.c_str(), { kPlate.x0 + 14, kPlate.y1 - 13, kPlate.x1 - 6, kPlate.y1 - 3 }, word, DT_LEFT | DT_SINGLELINE); if (t.ammo >= 0) Write((std::to_wstring(t.ammo) + L" / " + std::to_wstring(t.clip)).c_str(), { kPlate.x0 + 14, kPlate.y1 - 13, kPlate.x1 - 6, kPlate.y1 - 3 }, word, DT_RIGHT | DT_SINGLELINE);
        for (int y = 0; y < h; ++y) { const float v = (y + 0.5f) / s, scan = 0.80f + 0.20f * cosf(v * 6.2832f / 1.15f); for (int x = 0; x < w; ++x) { const float k = Ink(x, y); const float u = (x + 0.5f) / s; C3& o = c[(size_t)y * w + x]; if (kScreen.In(u, v)) { float round = 0; for (int d = 1; d <= 3; ++d) { const int r = std::max(1, (int)(d * s * 0.4f)); round += (x >= r ? Ink(x - r, y) : 0) + (x + r < w ? Ink(x + r, y) : 0) + (y >= r ? Ink(x, y - r) : 0) + (y + r < h ? Ink(x, y + r) : 0); } o = (o + green * (0.02f * round)) * scan; o = Mix(o, green * (0.72f * scan), k); } else if (k > 0) o = Mix(o, { 0.72f, 0.55f, 0.18f }, k * 0.92f); } }
        if (t.ammo >= 0 && t.clip > 0) { const float full = Clamp((float)t.ammo / t.clip), y1 = kPlate.y1 - 5, y0 = kPlate.y0 + 5; for (int y = (int)(y0 * s); y < (int)(y1 * s); ++y) for (int x = (int)((kPlate.x0 + 5) * s); x < (int)((kPlate.x0 + 8.4f) * s); ++x) { const float v = (y + 0.5f) / s, up = (y1 - v) / (y1 - y0), gap = Smooth(0.10f, 0.25f, fabsf(fmodf(up * 20, 1) - 0.5f) < 0.38f ? 1.f : 0.f); C3& o = c[(size_t)y * w + x]; o = up < full ? Mix(o * 0.3f, amber * 0.8f, gap) : o * 0.35f; } }   // what is left in the magazine
        Number(c, t.hp, kHp, t.hpMax > 0 && t.hp * 4 < t.hpMax ? red : t.hpMax > 0 && t.hp * 2 < t.hpMax ? amber : C3{ 1.0f, 0.62f, 0.16f }); Number(c, t.ac, kAc, { 1.0f, 0.62f, 0.16f });
        const int lamps = std::max(10, std::min(t.apMax, 16)); const float step = 142.f / lamps, r = std::min(4.1f, step * 0.34f); for (int i = 0; i < lamps; ++i) { const bool on = t.fight && (i < t.ap || !t.mine); Light(c, 308 + step * (i + 0.5f), 15, r, t.fight && !t.mine ? red : t.mine && t.cost > 0 && i < t.ap && i >= t.ap - t.cost ? amber : green, i >= t.apMax ? 0 : on ? 1.f : 0); }   // yellow: what the attack would cost
        for (int k = 0; k < 2; ++k) Light(c, 591 + k * 26.f, 22, 3.2f, t.mine ? green : red, t.fight ? 1.f : 0);   // over the door
        if (!t.fight) for (int y = (int)((kDoor.y0 + 0.5f) * s); y < (int)((kDoor.y1 - 0.5f) * s); ++y) for (int x = (int)((kDoor.x0 + 0.5f) * s); x < (int)((kDoor.x1 - 0.5f) * s); ++x) {   // shut while there is no fight: ribbed shutter
            const float v = (y + 0.5f) / s - kDoor.y0, p = fmodf(v, 6.f) / 6, k = 0.55f + 0.75f * sinf(p * 3.1416f) * (p < 0.5f ? 1.15f : 0.8f), grime = 0.8f + 0.4f * Fbm(x / s * 0.3f, y / s * 0.3f, 4), side = Smooth(0, 4, std::min((x + 0.5f) / s - kDoor.x0, kDoor.x1 - (x + 0.5f) / s)); c[(size_t)y * w + x] = C3{ 0.075f, 0.070f, 0.052f } * (k * grime * (0.45f + 0.55f * side) * (0.6f + 0.4f * Smooth(0, 7, v))); }
        for (const Button& b : kButtons) if (b.id == t.over && b.word && (t.fight || (b.id != kEnd && b.id != kLeave))) for (int y = (int)(b.at.y0 * s); y < (int)(b.at.y1 * s); ++y) for (int x = (int)(b.at.x0 * s); x < (int)(b.at.x1 * s); ++x) { C3& o = c[(size_t)y * w + x]; o = o * 1.35f + C3{ 0.02f, 0.018f, 0.01f }; }
        out.resize(c.size()); for (size_t i = 0; i < c.size(); ++i) { const float a = cover[i]; auto q = [&](float v) { return (unsigned)(Curve(v) * a * 255 + 0.5f); }; out[i] = q(c[i].r) | q(c[i].g) << 8 | q(c[i].b) << 16 | (unsigned)(a * 255 + 0.5f) << 24; } return out;
    }
};
}   // namespace barpaint
