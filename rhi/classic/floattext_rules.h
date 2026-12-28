// The rules of the text over people's heads (docs\classic\notes_speech_ui.md), without Windows and without the game: reading a string, breaking it into lines,
// how long it stays, and moving texts apart. Tested by floattext_test.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
namespace floatrules {
using Text = std::vector<unsigned>;   // Unicode characters

// UTF-8 when it is valid, otherwise Windows-1252 (the game's own files hold both).
inline Text Read(const char* s, size_t most = 1000)
{
    static const unsigned short high[32] = { 0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f, 0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178 };
    Text t; const unsigned char* p = reinterpret_cast<const unsigned char*>(s ? s : "");
    for (const unsigned char* q = p; *q && t.size() < most; ) {
        unsigned c = *q, n = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : 9; if (n == 9) { t.clear(); n = 99; } else if (n) c &= 0x3f >> n;
        if (n < 9) { ++q; for (unsigned i = 0; i < n; ++i, ++q) { if ((*q & 0xc0) != 0x80) { n = 99; break; } c = c << 6 | (*q & 0x3f); } }
        if (n >= 9) { t.clear(); for (q = p; *q && t.size() < most; ++q) t.push_back(*q >= 0x80 && *q < 0xa0 ? high[*q - 0x80] : *q); return t; }
        t.push_back(c);
    }
    return t;
}
inline bool Space(unsigned c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x3000; }
inline bool Blank(const Text& t) { for (unsigned c : t) if (!Space(c)) return false; return true; }
inline bool Wide(unsigned c) { return (c >= 0x2e80 && c < 0xa4d0) || (c >= 0xf900 && c < 0xfb00) || (c >= 0xff00 && c < 0xffe7); }   // Chinese and Japanese: a line may end after any character (Korean has spaces)
inline bool Closes(unsigned c) { for (unsigned k : { 0x3001u, 0x3002u, 0xff0cu, 0xff0eu, 0xff01u, 0xff1fu, 0xff1au, 0xff1bu, 0x300du, 0x300fu, 0x3011u, 0xff09u, 0x2026u, 0x30fcu, 0x3083u, 0x3085u, 0x3087u, 0x3063u, 0x30c3u, 0x30e3u, 0x30e5u, 0x30e7u, 0xff5eu }) if (c == k) return true; return false; }   // never first in a line
struct Row { int from, to; float width; };   // characters [from, to)
// Greedy, at spaces; a word longer than a line is cut.
template <class Advance> std::vector<Row> Break(const Text& t, float most, const Advance& advance)
{
    std::vector<Row> rows; const int n = (int)t.size(); int i = 0;
    while (i < n) {
        while (i < n && Space(t[i]) && t[i] != '\n') ++i; if (i >= n) break; int k = i, good = -1; float w = 0, goodW = 0, end = 0;   // end: width without the blanks at the line's end
        for (; k < n && t[k] != '\n'; ++k) {
            if (Space(t[k])) { good = k; goodW = end; w += advance(t[k]); continue; }
            if (k > i && !Closes(t[k]) && (Wide(t[k]) || Wide(t[k - 1])) && !Space(t[k - 1])) { good = k; goodW = end; }
            const float a = advance(t[k]); if (w + a > most && k > i) break; w += a; end = w;
        }
        if (k >= n || t[k] == '\n') { rows.push_back({ i, k, end }); i = k < n ? k + 1 : k; }
        else if (good > i) { rows.push_back({ i, good, goodW }); i = good; } else { rows.push_back({ i, k, end }); i = k; }
    }
    return rows;
}
// `usual` wide; a long text wider, up to `most`, so that it does not become a column; then as narrow as it goes with the same number of lines, so that they are about equally long.
template <class Advance> std::vector<Row> Wrap(const Text& t, float usual, float most, const Advance& advance)
{
    float w = usual; std::vector<Row> best = Break(t, w, advance); while ((int)best.size() > 4 && w < most) { w = std::min(most, w * 1.15f); best = Break(t, w, advance); }
    float lo = w * 0.4f, hi = w; for (int i = 0; i < 7; ++i) { const float mid = (lo + hi) / 2; std::vector<Row> r = Break(t, mid, advance); float widest = 0; for (const Row& q : r) widest = std::max(widest, q.width); if (r.size() <= best.size() && widest <= mid) { best = r; hi = mid; } else lo = mid; }
    return best;
}
inline float Seconds(int rows) { return 3.5f + 1.4f * (rows < 1 ? 1 : rows); }   // as in the old games
struct Box { float x, y, w, h; };
inline bool Meet(const Box& a, const Box& b, float gap) { return a.x < b.x + b.w + gap && b.x < a.x + a.w + gap && a.y < b.y + b.h + gap && b.y < a.y + a.h + gap; }
// The texts in the order given: each goes up until it touches none of those before it; when the screen ends there, down instead.
inline void Apart(std::vector<Box>& b, float gap, float top, float bottom)
{
    for (size_t i = 0; i < b.size(); ++i) {
        const float was = b[i].y; bool up = true;
        for (size_t turn = 0; turn < 4 * b.size() + 4; ++turn) { bool hit = false; for (size_t k = 0; k < i; ++k) if (Meet(b[i], b[k], gap)) { b[i].y = up ? b[k].y - gap - b[i].h - 0.01f : b[k].y + b[k].h + gap + 0.01f; hit = true; } if (up && b[i].y < top) { up = false; b[i].y = std::max(top, was); continue; } if (!hit) break; }
        if (b[i].y + b[i].h > bottom) b[i].y = bottom - b[i].h;
    }
}
}   // namespace floatrules
