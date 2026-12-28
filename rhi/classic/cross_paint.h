// The classic mode's crosshair as a picture: one shaded ring, thick for its size, four short points that hardly stand out of it and taper, four dark ticks inside, a dot in the middle.
// The proportions are those of the old game's targeting cursor; the drawing is our own, made from distances alone. Windows only for the letters beside it (GDI).
// No game, no device: cross_paint_test.cpp writes it to a sheet. Used by combat_cross.inl.
#pragma once
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <vector>
#pragma comment(lib, "gdi32")
#pragma comment(lib, "user32")
namespace crosspaint {
struct C3 { float r, g, b; };
struct Tones { C3 deep, dark, full, light; };   // the outer edge, the side away from the light, the side towards it, the small lights where the points sit
static const Tones kRedTones = { { 0.20f, 0.00f, 0.00f }, { 0.60f, 0.01f, 0.03f }, { 0.95f, 0.05f, 0.06f }, { 1.00f, 0.50f, 0.50f } }, kYellowTones = { { 0.27f, 0.14f, 0.00f }, { 0.72f, 0.44f, 0.04f }, { 1.00f, 0.82f, 0.24f }, { 1.00f, 0.97f, 0.76f } };
static float Unit(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static float Smooth(float a, float b, float v) { const float t = Unit((v - a) / (b - a)); return t * t * (3 - 2 * t); }
static C3 Mix(C3 a, C3 b, float t) { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }
struct Spot { C3 c = { 0, 0, 0 }; float a = 0; void Over(C3 with, float cover) { c = Mix(c, { with.r, with.g, with.b }, cover); a += (1 - a) * cover; } };   // colour times cover: Over() first scales what is below

// One pixel of the mark. x, y: from the middle, right and down, in 1/20 of the mark's width; k: pixels to one of those
static Spot MarkAt(float x, float y, float k, const Tones& tone)
{
    const float kRing = 7.0f, kTip = 9.9f, kEnd = 0.55f, kPi4 = 0.70710678f; Spot out;
    const float r = sqrtf(x * x + y * y), lit = r > 0.01f ? (x - y) * kPi4 / r : 0, ax = fabsf(x), ay = fabsf(y), a = ax > ay ? ax : ay, b = ax > ay ? ay : ax;   // lit: 1 to the upper right, -1 to the lower left
    const float half = 1.40f + 0.30f * lit, mid = kRing + 0.15f * lit, ring = fabsf(r - mid) - half;
    const float along = Unit((a - kRing) / (kTip - kEnd - kRing)), wide = 1.95f - (1.95f - kEnd) * along; float point = a > kTip - kEnd ? sqrtf((a - kTip + kEnd) * (a - kTip + kEnd) + b * b) - kEnd : (b - wide) * 0.86f; if (kRing - a > point) point = kRing - a;
    const float soft = 0.7f, h = Unit(0.5f + 0.5f * (point - ring) / soft), shape = point + (ring - point) * h - soft * h * (1 - h);   // both in one, the corners between them filled a little
    const auto cover = [k](float d) { return Unit(0.5f - d * k); };
    // the hint of a dark edge, outside and inside
    if (shape > 0) out.Over({ 0, 0, 0 }, 0.55f * (1 - Smooth(0, 1.1f, shape)));
    // the ticks and the dot's edge
    const float thin = 0.36f * k < 0.6f ? 0.6f / k : 0.36f; float tick = b - thin; if (3.5f - a > tick) tick = 3.5f - a; if (a - kRing > tick) tick = a - kRing; out.Over(Mix({ 0, 0, 0 }, tone.deep, 0.5f), 0.9f * cover(tick));
    out.Over(Mix({ 0, 0, 0 }, tone.deep, 0.5f), 0.9f * cover(r - 1.55f)); out.Over(Mix(tone.full, tone.light, 0.35f * Unit(0.5f + (x - y) * -0.2f)), cover(r - 0.85f));
    // the ring and its points
    const float t = (r - mid) / half; C3 c = Mix(tone.dark, tone.full, Smooth(-1.1f, 0.9f, lit)); const float onPoint = Unit(1 - b / 1.6f) * Unit((a - 5.5f) * 0.8f); c = Mix(c, tone.full, 0.7f * onPoint);
    c = Mix(c, tone.deep, 0.95f * Smooth(0.0f, 0.95f, t) * (1 - 0.8f * onPoint)); c = Mix(c, tone.dark, 0.6f * Smooth(0.3f, 1.0f, -t)); c = Mix(c, tone.deep, 0.6f * Smooth(0.45f, 1.0f, along) * Unit(1 - b));
    const float q = (a - kRing) * (a - kRing) + b * b; c = Mix(c, tone.light, 0.9f * expf(-q * 1.1f)); out.Over(c, cover(shape)); return out;
}

// says: per cent, -1: an X, anything below: nothing beside it. s: 1 at 2160 lines. dots: w * h, R8G8B8A8, colour times cover; the hot spot is the corner between the four pixels round (mid, mid)
static bool Paint(int says, float s, bool yellow, std::vector<unsigned>& dots, int& w, int& h, int& mid)
{
    mid = (int)ceilf(28 * s); h = 2 * mid; w = mid * 2 + (int)ceilf(120 * s); std::vector<float> ink(w * h, 0.f); BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; unsigned* px = nullptr;
    HDC dc = CreateCompatibleDC(nullptr); HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0) : nullptr; HFONT font = CreateFontW(-(int)(38 * s + 0.5f), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Arial"); const bool ok = bmp && font && px;
    if (ok) { memset(px, 0, (size_t)w * h * 4); HGDIOBJ b = SelectObject(dc, bmp), f = SelectObject(dc, font); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, 0xffffff); wchar_t t[8]; if (says < 0) wcscpy_s(t, says == -1 ? L"X" : L""); else swprintf_s(t, L"%d%%", says); RECT r = { mid * 2 + (int)(4 * s), 0, w, h }; DrawTextW(dc, t, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX); GdiFlush(); for (int i = 0; i < w * h; ++i) ink[i] = (px[i] >> 8 & 255) / 255.f; SelectObject(dc, f); SelectObject(dc, b); }
    if (font) DeleteObject(font); if (bmp) DeleteObject(bmp); if (dc) DeleteDC(dc); if (!ok) return false;
    const Tones& tone = yellow ? kYellowTones : kRedTones; const float k = 2.45f * s; const int e = (int)(2.5f * s + 0.5f) > 1 ? (int)(2.5f * s + 0.5f) : 1; dots.assign(w * h, 0);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        Spot at; if (x < h) at = MarkAt((x + 0.5f - mid) / k, (y + 0.5f - mid) / k, k, tone);
        else { float dark = 0; for (int j = -e; j <= e; ++j) for (int i = -e; i <= e; ++i) if (i * i + j * j <= e * e + 1 && x + i >= 0 && x + i < w && y + j >= 0 && y + j < h && ink[(y + j) * w + x + i] > dark) dark = ink[(y + j) * w + x + i]; at.Over({ 0, 0, 0 }, dark * 0.8f); at.Over({ 1, 1, 1 }, ink[y * w + x]); }   // the number: white, with a dark edge
        dots[y * w + x] = (unsigned)(255 * Unit(at.c.r) + 0.5f) | (unsigned)(255 * Unit(at.c.g) + 0.5f) << 8 | (unsigned)(255 * Unit(at.c.b) + 0.5f) << 16 | (unsigned)(255 * Unit(at.a) + 0.5f) << 24;
    }
    return true;
}
}   // namespace crosspaint
