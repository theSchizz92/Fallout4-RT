// What the plan knows of the things round the player and of what joins them (objplan.h, Links), as a file: "classic objdump N" writes f4rhi_links_N.bin beside the list of the objects,
// and objparity.cpp compares it with what the tests make of the same things out of the game's files. For tests only, never kept in git.
#pragma once
#include <cstdio>
#include <cstring>
#include <vector>
#include "objplan.h"
struct LinkThing { int number; unsigned ref, base; float mid[3], axis[3][3], half[3]; unsigned short flags; unsigned char is, form; unsigned triangles; float top, soil; unsigned long long bit[8]; };   // form: 1: its triangles are known, else only cells or a box
struct LinkEdge { int kind, a, b; };   // 1 a holds b; 2 two pieces touch; 3 b is let into a; 4 two in one place; 5 parts of a scaffold; 6 parts of one building; 7 a column under b
struct LinkFile { float feet[3] = {}; std::vector<LinkThing> thing; std::vector<LinkEdge> edge; };
inline void LinksList(const objplan::Links& l, LinkFile& f)
{
    f.thing.clear(); f.edge.clear(); for (int i : l.live) { const CutObj& o = l.obj[i]; LinkThing t = {}; t.number = i; t.ref = o.ref; t.base = o.base; memcpy(t.mid, o.mid, sizeof t.mid); memcpy(t.axis, o.axis, sizeof t.axis); memcpy(t.half, o.half, sizeof t.half); t.flags = o.flags; t.is = l.is[i]; t.form = l.shape[i].form != nullptr; t.triangles = t.form ? (unsigned)l.shape[i].form->tri.size() : 0; t.top = l.top[i]; t.soil = l.soil[i]; memcpy(t.bit, l.shape[i].bit, sizeof t.bit); f.thing.push_back(t); }
    const auto put = [&](int kind, const std::vector<int>& at, const std::vector<int>& v, bool turned) { if ((int)at.size() < l.n + 1) return; for (int i : l.live) for (int e = at[i]; e < at[i + 1]; ++e) f.edge.push_back({ kind, turned ? v[e] : i, turned ? i : v[e] }); };
    put(1, l.first, l.holds, false); put(2, l.near1, l.nears, false); put(3, l.first2, l.beside, true); put(5, l.kin1, l.kin, false); put(6, l.of1, l.of, false); put(7, l.load1, l.load, false); for (const auto& t : l.twins) { f.edge.push_back({ 4, t.first, t.second }); f.edge.push_back({ 4, t.second, t.first }); }
}
inline bool LinksWrite(const char* name, const LinkFile& l)
{
    FILE* f = nullptr; if (fopen_s(&f, name, "wb") || !f) return false; const unsigned n[4] = { 1, (unsigned)l.thing.size(), (unsigned)l.edge.size(), (unsigned)sizeof(LinkThing) };
    const bool ok = fwrite("LINK", 4, 1, f) == 1 && fwrite(n, sizeof n, 1, f) == 1 && fwrite(l.feet, 12, 1, f) == 1 && fwrite(l.thing.data(), sizeof(LinkThing), l.thing.size(), f) == l.thing.size() && fwrite(l.edge.data(), sizeof(LinkEdge), l.edge.size(), f) == l.edge.size(); fclose(f); return ok;
}
inline bool LinksRead(const char* name, LinkFile& l)
{
    FILE* f = nullptr; if (fopen_s(&f, name, "rb") || !f) return false; char m[4]; unsigned n[4]; bool ok = fread(m, 4, 1, f) == 1 && !memcmp(m, "LINK", 4) && fread(n, sizeof n, 1, f) == 1 && n[0] == 1 && n[3] == sizeof(LinkThing) && n[1] <= 65536 && n[2] < (1u << 26) && fread(l.feet, 12, 1, f) == 1;
    if (ok) { l.thing.resize(n[1]); l.edge.resize(n[2]); ok = fread(l.thing.data(), sizeof(LinkThing), n[1], f) == n[1] && fread(l.edge.data(), sizeof(LinkEdge), n[2], f) == n[2]; } fclose(f); return ok;
}
