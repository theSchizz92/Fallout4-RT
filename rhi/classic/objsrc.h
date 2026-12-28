// Which placed thing a copy in a merged mesh is (docs\classic\DESIGN.md, section 3). The game never loads the references that a merged mesh replaces, so its memory does not say; its files
// do: a cell's references, with the parts of static collections, each with its place, its turn and its base form's bounds. A copy belongs to the part whose bounds hold it, turned the same way.
// No Windows, no game: tested by objsrc_test.cpp. A file is handed in as one block of memory (mapped: what is not looked at is never read) that stays; names point into it.
// The files come in the game's load order, and what a later one says of a form or of a reference holds. What cannot be read is left out: a copy without a part simply has no reference.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
namespace objsrc {
struct Part { unsigned ref, base, part; float mid[3], axis[3][3], half[3]; unsigned char type; const char* model; };   // a placed model: whose it is (part: which of a collection's, counted through; else 0), and the box of its base form's bounds
struct Wire { unsigned ref; float end[2][3]; };   // a hanging wire (BNDS): where its two ends are fastened
struct Cell { unsigned form = 0; uint64_t hash = 0; std::vector<Part> part; std::vector<Wire> wire; };                                   // hash: of all the files say about it, so that what is worked out from it can be kept in a file
inline unsigned U(const unsigned char* p) { unsigned v; memcpy(&v, p, 4); return v; }
inline float F(const unsigned char* p) { float v; memcpy(&v, p, 4); return v; }
inline bool Is(const unsigned char* p, const char* tag) { return !memcmp(p, tag, 4); }
inline int Alike(const char* a, const char* b, size_t n) { for (size_t i = 0; i < n; ++i) { const char x = a[i] >= 'A' && a[i] <= 'Z' ? (char)(a[i] + 32) : a[i], y = b[i] >= 'A' && b[i] <= 'Z' ? (char)(b[i] + 32) : b[i]; if (x != y) return 0; if (!x) return 1; } return 1; }
template <class Fn> void Fields(const unsigned char* p, size_t n, const Fn& f) { size_t i = 0, big = 0; while (i + 6 <= n) { const unsigned char* const t = p + i; size_t s = t[4] | t[5] << 8; i += 6; if (Is(t, "XXXX") && s >= 4 && i + 4 <= n) { big = U(p + i); i += s; continue; } if (big) { s = big; big = 0; } if (i + s > n) return; f(t, p + i, s); i += s; } }
template <class Fn> void Records(const unsigned char* p, const unsigned char* e, const Fn& f) { while (p + 24 <= e) { const size_t n = U(p + 4), whole = Is(p, "GRUP") ? n : n + 24; if (whole < 24 || whole > (size_t)(e - p)) return; f(p, whole); p += whole; } }

struct Files
{
    struct File { std::string name; unsigned prefix = 0; bool light = false; std::vector<const File*> master; };   // prefix: the top byte of its forms, or of a light one 0xfe and twelve bits more
    struct Span { const File* file = nullptr; const unsigned char* p = nullptr; size_t n = 0; }; struct Of { unsigned base; Span at; }; struct Base { unsigned char type = 0; short box[6] = {}; const char* model = nullptr; std::vector<Of> parts; };
    std::vector<std::unique_ptr<File>> file; std::unordered_map<unsigned, Base> bases; std::unordered_map<unsigned, std::vector<Span>> cells; int packed = 0;   // cells: by form, what a cell holds, file by file; packed: records that would have to be unpacked, left out

    static unsigned Form(const File* f, unsigned id) { const size_t top = id >> 24; const File* const o = top < f->master.size() ? f->master[top] : f; return !o ? 0 : o->light ? o->prefix | (id & 0xfff) : o->prefix | (id & 0xffffff); }   // as the game numbers it
    static unsigned char TypeOf(const unsigned char* t) { static const struct { char tag[5]; unsigned char type; } k[] = { { "STAT", 0x24 }, { "SCOL", 0x25 }, { "MSTT", 0x26 }, { "ACTI", 0x1b }, { "FURN", 0x2a }, { "TREE", 0x28 }, { "FLOR", 0x29 } }; for (const auto& i : k) if (Is(t, i.tag)) return i.type; return 0; }
    void Groups(const File* f, const unsigned char* p, const unsigned char* e) { Records(p, e, [&](const unsigned char* r, size_t n) { if (!Is(r, "GRUP")) return; if (U(r + 12) == 6) cells[Form(f, U(r + 8))].push_back({ f, r + 24, n - 24 }); else Groups(f, r + 24, r + n); }); }   // worlds, blocks, sub-blocks; 6: what a cell holds
    bool Add(const char* name, unsigned prefix, bool light, const unsigned char* p, size_t size)   // the next file of the load order: reads the base forms and finds the cells
    {
        if (size < 24 || !Is(p, "TES4")) return false; const size_t head = (size_t)U(p + 4) + 24; if (head > size) return false; file.push_back(std::make_unique<File>()); File* const f = file.back().get(); f->name = name; f->prefix = prefix; f->light = light;
        Fields(p + 24, head - 24, [&](const unsigned char* t, const unsigned char* v, size_t s) { if (!Is(t, "MAST") || !s) return; const File* of = nullptr; for (const auto& o : file) if (o.get() != f && Alike(o->name.c_str(), reinterpret_cast<const char*>(v), s)) of = o.get(); f->master.push_back(of); });
        Records(p + head, p + size, [&](const unsigned char* g, size_t n) {
            if (!Is(g, "GRUP")) return; if (Is(g + 8, "CELL") || Is(g + 8, "WRLD")) { Groups(f, g + 24, g + n); return; } const unsigned char type = TypeOf(g + 8); if (!type) return;
            Records(g + 24, g + n, [&](const unsigned char* r, size_t m) { if (Is(r, "GRUP")) return; if (U(r + 8) & 0x40000) { ++packed; return; } Base b; b.type = type; unsigned of = 0; Fields(r + 24, m - 24, [&](const unsigned char* t, const unsigned char* v, size_t s) {
                if (Is(t, "OBND") && s >= 12) memcpy(b.box, v, 12); else if (Is(t, "MODL") && !b.model && s && !v[s - 1]) b.model = reinterpret_cast<const char*>(v); else if (type == 0x25 && Is(t, "ONAM") && s >= 4) of = Form(f, U(v)); else if (type == 0x25 && Is(t, "DATA") && of && s >= 28) b.parts.push_back({ of, { f, v, s / 28 } }); }); bases[Form(f, U(r + 12))] = std::move(b); }); });
        return true;
    }
    static void Mul(const float a[3][3], const float b[3][3], float r[3][3]) { for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j]; }
    static void Turn(const float* a, float r[3][3])   // columns: where its own x, y and z point
    {
        const float a0 = std::cos(a[0]), d = -std::sin(a[0]), b = std::cos(a[1]), e = -std::sin(a[1]), c = std::cos(a[2]), f = -std::sin(a[2]); const float X[3][3] = { { 1, 0, 0 }, { 0, a0, -d }, { 0, d, a0 } }, Y[3][3] = { { b, 0, e }, { 0, 1, 0 }, { -e, 0, b } }, Z[3][3] = { { c, -f, 0 }, { f, c, 0 }, { 0, 0, 1 } }; float t[3][3]; Mul(Y, Z, t); Mul(X, t, r);
    }
    static void Put(unsigned ref, unsigned form, unsigned count, const Base& b, const float* at, const float r[3][3], float scale, std::vector<Part>& out)
    {
        if (!b.model || Alike(b.model, "LOD\\", 4)) return; Part p; p.ref = ref; p.base = form; p.part = count; p.type = b.type; p.model = b.model; float m[3], sum = 0; for (int k = 0; k < 3; ++k) { m[k] = (b.box[k] + b.box[3 + k]) / 2.f * scale; p.half[k] = (b.box[3 + k] - b.box[k]) / 2.f * scale; if (!(p.half[k] >= 0)) return; sum += p.half[k]; } if (!(sum > 0)) return;
        for (int k = 0; k < 3; ++k) { p.mid[k] = at[k] + r[k][0] * m[0] + r[k][1] * m[1] + r[k][2] * m[2]; for (int j = 0; j < 3; ++j) p.axis[j][k] = r[k][j]; } out.push_back(p);
    }
    bool Read(unsigned form, Cell& out) const   // all placed parts of a cell
    {
        out = Cell(); out.form = form; const auto c = cells.find(form); if (c == cells.end()) return false; struct Rec { const File* f; const unsigned char* p; size_t n; }; std::unordered_map<unsigned, Rec> refs; uint64_t h = 14695981039346656037ull;
        for (const Span& s : c->second) { for (size_t i = 0; i + 8 <= s.n; i += 8) { uint64_t v; memcpy(&v, s.p + i, 8); h = (h ^ v) * 1099511628211ull; h ^= h >> 29; } Records(s.p, s.p + s.n, [&](const unsigned char* g, size_t n) { if (Is(g, "GRUP")) Records(g + 24, g + n, [&](const unsigned char* r, size_t m) { if (Is(r, "REFR")) refs[Form(s.file, U(r + 12))] = { s.file, r, m }; }); }); }
        out.hash = h; for (const auto& e : refs) {
            const File* const f = e.second.f; const unsigned char* const r = e.second.p; if (U(r + 8) & 0x40820) continue; unsigned name = 0; const unsigned char *data = nullptr, *line = nullptr; float scale = 1;   // (deleted, switched off, packed: no)
            Fields(r + 24, e.second.n - 24, [&](const unsigned char* t, const unsigned char* v, size_t s) { if (Is(t, "NAME") && s >= 4) name = Form(f, U(v)); else if (Is(t, "DATA") && s >= 24) data = v; else if (Is(t, "XSCL") && s >= 4) scale = F(v); else if (Is(t, "XBSD") && s >= 20) line = v; });
            if (line && data) { Wire w; w.ref = e.first; float a[3], m[3][3], half[3]; memcpy(a, data + 12, 12); Turn(a, m); memcpy(a, data, 12); memcpy(half, line + 8, 12); for (int k = 0; k < 3; ++k) { const float d = m[k][0] * half[0] + m[k][1] * half[1] + m[k][2] * half[2]; w.end[0][k] = a[k] - d; w.end[1][k] = a[k] + d; } out.wire.push_back(w); continue; }   // (slack, thickness, half of the way from end to end)
            const auto b = name && data ? bases.find(name) : bases.end(); if (b == bases.end()) continue;
            float at[3], turn[3], m[3][3]; memcpy(at, data, 12); memcpy(turn, data + 12, 12); Turn(turn, m); if (b->second.parts.empty()) { Put(e.first, name, 0, b->second, at, m, scale, out.part); continue; }
            unsigned count = 0; for (const Of& o : b->second.parts) { const auto q = bases.find(o.base); if (q == bases.end()) { count += (unsigned)o.at.n; continue; } for (size_t i = 0; i < o.at.n; ++i) { float v[7], t[3][3], w[3][3], a[3]; memcpy(v, o.at.p + i * 28, 28); Turn(v + 3, t); Mul(m, t, w); for (int k = 0; k < 3; ++k) a[k] = at[k] + (m[k][0] * v[0] + m[k][1] * v[1] + m[k][2] * v[2]) * scale; Put(e.first, o.base, count++, q->second, a, w, scale * v[6], out.part); } } }
        std::sort(out.part.begin(), out.part.end(), [](const Part& a, const Part& b) { return a.ref != b.ref ? a.ref < b.ref : a.part < b.part; }); std::sort(out.wire.begin(), out.wire.end(), [](const Wire& a, const Wire& b) { return a.ref < b.ref; }); return true;   // (always the same order: it can be kept in a file)
    }
};
struct Finder   // of the parts whose bounds hold a copy, the smallest that is turned the same way; a copy that reaches to the sides of the bounds counts for much, for that is where a model's own shapes reach
{
    const std::vector<Part>& part; std::unordered_map<uint64_t, std::vector<int>> grid; static uint64_t Key(int x, int y) { return (uint64_t)(unsigned)x << 32 | (unsigned)y; } static int At(float v) { return (int)std::floor(v / 256); }
    explicit Finder(const std::vector<Part>& p) : part(p) { for (size_t i = 0; i < p.size(); ++i) { float r[2]; for (int k = 0; k < 2; ++k) r[k] = p[i].half[0] * std::fabs(p[i].axis[0][k]) + p[i].half[1] * std::fabs(p[i].axis[1][k]) + p[i].half[2] * std::fabs(p[i].axis[2][k]) + 8; if (!(r[0] + r[1] < 20000)) continue; for (int y = At(p[i].mid[1] - r[1]); y <= At(p[i].mid[1] + r[1]); ++y) for (int x = At(p[i].mid[0] - r[0]); x <= At(p[i].mid[0] + r[0]); ++x) grid[Key(x, y)].push_back((int)i); } }
    int Find(const float* mid, const float (*axis)[3], const float* half) const   // -1: none
    {
        const auto g = grid.find(Key(At(mid[0]), At(mid[1]))); if (g == grid.end()) return -1; int best = -1; float least = 1e30f; const auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
        for (int i : g->second) { const Part& p = part[i]; const float d[3] = { mid[0] - p.mid[0], mid[1] - p.mid[1], mid[2] - p.mid[2] }; bool in = true; int sides = 0; for (int k = 0; k < 3 && in; ++k) { const float m = dot(d, p.axis[k]), r = half[0] * std::fabs(dot(axis[0], p.axis[k])) + half[1] * std::fabs(dot(axis[1], p.axis[k])) + half[2] * std::fabs(dot(axis[2], p.axis[k])), a = m - r + p.half[k], b = p.half[k] - m - r; in = a > -4 && b > -4; sides += (std::fabs(a) < 3) + (std::fabs(b) < 3); } if (!in) continue;
            const bool same = dot(axis[0], p.axis[0]) > 0.9995f && dot(axis[2], p.axis[2]) > 0.9995f; const float v = (p.half[0] + 1) * (p.half[1] + 1) * (p.half[2] + 1) * (same ? 1.f : 30.f) / (float)(1 << 2 * sides); if (v < least) { least = v; best = i; } } return best;
    }
};
}   // namespace objsrc
