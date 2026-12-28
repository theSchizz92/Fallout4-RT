// objsrc.h against a list saved in the game ("classic objdump N"):   objsrc_test <list.bin> <cells: form ids, hexadecimal, or 0: all> <file.esm> [<file.esp> ...]
// Says how many copies near the player find a part, how long everything takes, and, if the list has references, how many are the same. Only reads the game's files.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include "cutobj.h"
#include "objsrc.h"
static double Ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int main(int argc, char** argv)
{
    if (argc < 4) { printf("not run: needs a list of objects, cells and the game's plugin files\n"); return 0; } CutObjList l; if (!CutObjRead(argv[1], l)) { printf("no list\n"); return 1; } objsrc::Files f; std::vector<std::vector<unsigned char>> held;
    for (int i = 3; i < argc; ++i) { FILE* h = nullptr; if (fopen_s(&h, argv[i], "rb")) { printf("%s: cannot be read\n", argv[i]); continue; } _fseeki64(h, 0, SEEK_END); held.emplace_back((size_t)_ftelli64(h)); _fseeki64(h, 0, SEEK_SET); fread(held.back().data(), 1, held.back().size(), h); fclose(h); const char* n = strrchr(argv[i], '\\'); const double t = Ms(); const bool ok = f.Add(n ? n + 1 : argv[i], (unsigned)(i - 3) << 24, false, held.back().data(), held.back().size()); printf("%s: %s, %zu bases and %zu cells by now, %d packed, %.1f ms\n", argv[i], ok ? "read" : "NOT read", f.bases.size(), f.cells.size(), f.packed, Ms() - t); }
    std::vector<objsrc::Part> all; std::vector<unsigned> cells; for (char* s = argv[2]; *s;) { cells.push_back((unsigned)strtoul(s, &s, 16)); if (*s) ++s; } if (cells.size() == 1 && !cells[0]) { cells.clear(); for (auto& c : f.cells) cells.push_back(c.first); }
    double t = Ms(), most = 0; for (unsigned c : cells) { objsrc::Cell e; const double a = Ms(); f.Read(c, e); most = (std::max)(most, Ms() - a); for (auto& p : e.part) if (std::hypot(p.mid[0] - l.head.feet[0], p.mid[1] - l.head.feet[1]) < 12000) all.push_back(p); } printf("%zu cells read in %.1f ms (the slowest %.2f); %zu parts round here\n", cells.size(), Ms() - t, most, all.size());
    t = Ms(); objsrc::Finder find(all); const double built = Ms() - t; t = Ms(); long n = 0, got = 0, same = 0, other = 0, model = 0; for (size_t i = 1; i < l.obj.size(); ++i) { const CutObj& o = l.obj[i]; if (!(o.flags & kCutMerged) || !(o.half[0] + o.half[1] + o.half[2] > 0) || std::hypot(o.mid[0] - l.head.feet[0], o.mid[1] - l.head.feet[1]) > 5000) continue; ++n; const int p = find.Find(o.mid, o.axis, o.half); if (p < 0) continue; ++got; if (o.ref) { ++(o.ref == all[p].ref ? same : other); model += o.base == all[p].base; } }
    printf("%ld copies within 5000 units, %ld find a part (%.2f %%); the list's reference: %ld the same, %ld another; %ld the same base; %.1f ms + %.1f ms\n", n, got, 100.0 * got / (n ? n : 1), same, other, model, built, Ms() - t); std::unordered_map<unsigned, objsrc::Wire> wire; for (unsigned c : cells) { objsrc::Cell e; f.Read(c, e); for (auto& w : e.wire) wire[w.ref] = w; } int wires = 0, known = 0, fit = 0;
    for (size_t i = 1; i < l.obj.size(); ++i) { if (l.info[i].baseType != 0x35) continue; ++wires; const auto w = wire.find(l.obj[i].ref); if (w == wire.end()) continue; ++known; const float *u = w->second.end[0], *v = w->second.end[1], *m = l.obj[i].mid; const float half = std::sqrt((u[0] - v[0]) * (u[0] - v[0]) + (u[1] - v[1]) * (u[1] - v[1]) + (u[2] - v[2]) * (u[2] - v[2])) / 2, r = l.obj[i].half[0] * 1.7320508f; fit += std::fabs(half / r - 1) < 0.08f && std::hypot((u[0] + v[0]) / 2 - m[0], (u[1] + v[1]) / 2 - m[1]) < 8; }
    printf("%d hanging wires in the list, the files know the ends of %d, and %d fit the ball the game has round them\n", wires, known, fit); return 0;
}
