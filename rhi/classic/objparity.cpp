// The things and the links the game made ("classic objdump N": f4rhi_links_N.bin) against those the tests make of the same place out of the game's files (objplan_test links ...):
//   objparity <game.bin> <offline.bin> [radius] [names, how many a list]
// Both are lists of whole things, so they are matched by reference and model, and where one reference has many parts by the nearest middle. A radius round his feet, because the game has only what is loaded.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include "objlinks.h"
static float Far(const LinkThing& a, const LinkThing& b) { float d = 0; for (int k = 0; k < 3; ++k) d += (a.mid[k] - b.mid[k]) * (a.mid[k] - b.mid[k]); return std::sqrt(d); }
static int Bits(const LinkThing& t) { int n = 0; for (auto b : t.bit) for (; b; b &= b - 1) ++n; return n; }
static float Size(const LinkThing& t) { return std::max({ t.half[0], t.half[1], t.half[2] }); }
static bool Box(const LinkThing& a, const LinkThing& b)   // the same box: its reach along the world's axes, so that turned axes of the same box count as the same
{
    for (int w = 0; w < 3; ++w) { float r[2] = {}; for (int k = 0; k < 3; ++k) { r[0] += std::fabs(a.axis[k][w]) * a.half[k]; r[1] += std::fabs(b.axis[k][w]) * b.half[k]; } const float e = 8 + 0.03f * std::max(r[0], r[1]); if (std::fabs(r[0] - r[1]) > e || std::fabs(a.mid[w] - b.mid[w]) > e) return false; } return true;
}
int main(int c, char** v)
{
    if (c < 3) { puts("objparity <game.bin> <offline.bin> [radius] [names]"); return 2; }
    LinkFile f[2]; for (int s = 0; s < 2; ++s) if (!LinksRead(v[1 + s], f[s])) { printf("cannot read %s\n", v[1 + s]); return 2; }
    const float radius = c > 3 ? (float)atof(v[3]) : 3000; const int most = c > 4 ? atoi(v[4]) : 12;
    const auto close = [&](const LinkThing& t) { return std::hypot(t.mid[0] - f[0].feet[0], t.mid[1] - f[0].feet[1]) < radius; };
    // who is who
    std::map<std::pair<unsigned, unsigned>, std::vector<int>> by[2]; std::map<int, int> at[2]; for (int s = 0; s < 2; ++s) for (int i = 0; i < (int)f[s].thing.size(); ++i) { by[s][{ f[s].thing[i].ref, f[s].thing[i].base }].push_back(i); at[s][f[s].thing[i].number] = i; }
    std::vector<int> twin[2]; for (int s = 0; s < 2; ++s) twin[s].assign(f[s].thing.size(), -1);
    for (const auto& e : by[0]) { const auto o = by[1].find(e.first); if (o == by[1].end()) continue; std::vector<std::tuple<float, int, int>> d; for (int a : e.second) for (int b : o->second) d.push_back({ Far(f[0].thing[a], f[1].thing[b]), a, b }); std::sort(d.begin(), d.end()); for (const auto& t : d) { const int a = std::get<1>(t), b = std::get<2>(t); if (twin[0][a] < 0 && twin[1][b] < 0 && (e.second.size() == 1 || std::get<0>(t) < 64 + Size(f[0].thing[a]))) { twin[0][a] = b; twin[1][b] = a; } } }
    printf("he stands at %.0f %.0f %.0f; within %.0f of him\n", f[0].feet[0], f[0].feet[1], f[0].feet[2], radius);
    const char* who[2] = { "the game", "offline" };
    for (int s = 0; s < 2; ++s) { int n = 0, lone = 0, big = 0; std::vector<int> l; for (int i = 0; i < (int)f[s].thing.size(); ++i) if (close(f[s].thing[i])) { ++n; if (twin[s][i] < 0) { ++lone; big += Size(f[s].thing[i]) > 128; l.push_back(i); } } std::sort(l.begin(), l.end(), [&](int a, int b) { return Size(f[s].thing[a]) > Size(f[s].thing[b]); }); printf("%s: %d things, %d of them only here (%d longer than 256):", who[s], n, lone, big); for (int i = 0; i < (int)l.size() && i < most; ++i) printf(" %x/%x (%.0f)", f[s].thing[l[i]].ref, f[s].thing[l[i]].base, 2 * Size(f[s].thing[l[i]])); puts(""); }
    // their shapes
    enum { kSame, kFull, kCells, kBox, kForm, kTris, kKinds }; const char* what[kKinds] = { "the same", "a full box in the game, a shape offline", "other cells (more than a tenth)", "another box", "triangles on one side only", "another number of triangles" };
    int n[kKinds] = {}, single[kKinds] = {}; std::vector<int> l[kKinds]; std::vector<unsigned char> odd(f[0].thing.size(), 0);
    for (int i = 0; i < (int)f[0].thing.size(); ++i) { if (twin[0][i] < 0 || !close(f[0].thing[i])) continue; const LinkThing& a = f[0].thing[i], & b = f[1].thing[twin[0][i]]; int x = 0; for (int k = 0; k < 8; ++k) for (auto q = a.bit[k] ^ b.bit[k]; q; q &= q - 1) ++x;
        const int k = Bits(a) == 512 && Bits(b) < 500 ? kFull : !Box(a, b) ? kBox : a.form != b.form ? kForm : a.triangles != b.triangles ? kTris : x > 2 + std::max(Bits(a), Bits(b)) / 10 ? kCells : kSame; ++n[k]; single[k] += !(a.flags & kCutMerged); odd[i] = (unsigned char)k; l[k].push_back(i); }
    for (int k = 0; k < kKinds; ++k) { std::sort(l[k].begin(), l[k].end(), [&](int a, int b) { return Size(f[0].thing[a]) > Size(f[0].thing[b]); }); printf("  %5d (%d of them single) %s", n[k], single[k], what[k]); if (k) for (int i = 0; i < (int)l[k].size() && i < most; ++i) { const LinkThing& a = f[0].thing[l[k][i]], & b = f[1].thing[twin[0][l[k][i]]]; printf("%s %x/%x %s(%.0f %.0f %.0f, %d cells, %u tri | %.0f %.0f %.0f, %d cells, %u tri)", i ? "," : ":", a.ref, a.base, a.flags & kCutMerged ? "" : "single ", 2 * a.half[0], 2 * a.half[1], 2 * a.half[2], Bits(a), a.triangles, 2 * b.half[0], 2 * b.half[1], 2 * b.half[2], Bits(b), b.triangles); } puts(""); }
    { int h = 0, g = 0, w = 0; for (int i = 0; i < (int)f[0].thing.size(); ++i) if (twin[0][i] >= 0 && close(f[0].thing[i])) { const LinkThing& a = f[0].thing[i], & b = f[1].thing[twin[0][i]]; h += std::fabs(a.top - b.top) > 24; g += std::fabs(a.soil - b.soil) > 24; w += a.is != b.is; } printf("their tops differ by more than 24: %d; the ground under them: %d; held otherwise (on the ground, a piece, flat, rooted): %d\n", h, g, w); }
    // their links: only between things that both have
    const char* kind[8] = { "", "one holds the other", "two pieces touch", "let into", "two in one place", "parts of a scaffold", "parts of one building", "a column under" };
    for (int k = 1; k < 8; ++k)
    {
        std::set<std::pair<int, int>> e[2]; for (int s = 0; s < 2; ++s) for (const LinkEdge& q : f[s].edge) if (q.kind == k) { const auto a = at[s].find(q.a), b = at[s].find(q.b); if (a == at[s].end() || b == at[s].end()) continue; int x = a->second, y = b->second; if (twin[s][x] < 0 || twin[s][y] < 0) continue; if (s) { x = twin[1][x]; y = twin[1][y]; } if (close(f[0].thing[x]) && close(f[0].thing[y])) e[s].insert({ x, y }); }
        int both = 0, by_[2] = {}, odd_[2] = {}; std::vector<std::pair<int, int>> list[2]; for (int s = 0; s < 2; ++s) for (const auto& q : e[s]) { if (e[1 - s].count(q)) { both += !s; continue; } ++by_[s]; if (odd[q.first] || odd[q.second]) ++odd_[s]; else list[s].push_back(q); }
        printf("%-22s both %6d; only the game %4d (%d of them with another shape); only offline %4d (%d of them with another shape)\n", kind[k], both, by_[0], odd_[0], by_[1], odd_[1]);
        for (int s = 0; s < 2; ++s) if (!list[s].empty()) { std::sort(list[s].begin(), list[s].end(), [&](const std::pair<int, int>& a, const std::pair<int, int>& b) { return Size(f[0].thing[a.second]) > Size(f[0].thing[b.second]); }); printf("     same shapes, only %s:", who[s]); for (int i = 0; i < (int)list[s].size() && i < most; ++i) printf(" %x-%x", f[0].thing[list[s][i].first].ref, f[0].thing[list[s][i].second].ref); puts(""); }
    }
    // who is held by nothing: such a thing goes when it hangs in the air
    { std::vector<char> held[2]; for (int s = 0; s < 2; ++s) { held[s].assign(f[s].thing.size(), 0); for (const LinkEdge& q : f[s].edge) if (q.kind == 1 || q.kind == 3 || q.kind == 7) { const auto b = at[s].find(q.b); if (b != at[s].end()) held[s][b->second] = 1; } } std::vector<int> l_[2]; for (int i = 0; i < (int)f[0].thing.size(); ++i) if (twin[0][i] >= 0 && close(f[0].thing[i])) { const bool a = held[0][i] || f[0].thing[i].is & 4, b = held[1][twin[0][i]] || f[1].thing[twin[0][i]].is & 4; if (a != b) l_[b].push_back(i); } for (int s = 0; s < 2; ++s) { printf("carried by something or on the ground only in %s: %zu:", who[s], l_[s].size()); std::sort(l_[s].begin(), l_[s].end(), [&](int a, int b) { return Size(f[0].thing[a]) > Size(f[0].thing[b]); }); for (int i = 0; i < (int)l_[s].size() && i < most; ++i) printf(" %x/%x%s", f[0].thing[l_[s][i]].ref, f[0].thing[l_[s][i]].base, odd[l_[s][i]] ? "*" : ""); puts(""); } puts("(*: with another shape)"); }
    return 0;
}
