// The placed objects round the player, as the cutaway by objects ("classic cut 5") sees them (docs\classic\DESIGN.md, section 3).
// No Windows, no game: filled in by cutobj.inl (from the merged meshes while they are laid out, and from the references of everything else that is drawn),
// read by the plan (which objects go) and by the pixel test. Object numbers are places in one array, 1 to 65535; 0 means "no object known". A number stays the same
// while its object is loaded and is not used again for 2 seconds after.
#pragma once
#include <cstdio>
#include <cstring>
#include <vector>
#include "cutform.h"
struct CutObj {            // one placed object, world space, game units (z up)
    float mid[3];          // middle of its oriented box
    float axis[3][3];      // three unit vectors
    float half[3];         // half sizes along them
    unsigned ref;          // the reference's form id, 0: not known
    unsigned base;         // the base object's form id, 0: not known
    unsigned mesh;         // which merged mesh or scene node it is drawn by (any stable number)
    unsigned short flags;  // CutObjFlags
};
enum CutObjFlags { kCutMerged = 1, kCutNoCollision = 2 /* it holds nothing: a string of lamps or flags */, kCutMoves = 4 /* door, person's thing */, kCutLandscape = 8, kCutNever = 16 /* people, items, effects */, kCutLight = 32, kCutFrame = 64 /* part of a scaffold, of a fire escape */, kCutBuilding = 128 /* part of a building: a model under Architecture\: only those leave a low rest and a dark ground */, kCutLeaf = 256 /* a tree, a hedge, a bush: half of what is behind it is seen */, kCutRock = 512 /* a rock, a cliff, a mound: as good as the ground */, kCutHangs = 1024 /* a vine on a wall: it never stands, though its end may touch the ground */, kCutRides = 2048 /* a loose thing: clutter, a weapon, food. With kCutNever: it is never judged by itself, but goes with what carries it */ };
// Whether a model is a part of a building: what lies under Architecture\, and of the kits under Interiors\, which stand in torn open houses outdoors too, the walls, floors, ceilings and roofs
inline bool CutIsBuilding(const char* model)
{
    char m[200]; int n = 0; for (; model[n] && n < 199; ++n) m[n] = (char)(model[n] >= 'A' && model[n] <= 'Z' ? model[n] + 32 : model[n] == '/' ? '\\' : model[n]); m[n] = 0;
    if (!strncmp(m, "architecture\\", 13)) return true; if (strncmp(m, "interiors\\", 10)) return false; for (const char* w : { "debris", "pipe", "setdressing", "animated", "door", "rail", "light", "decal" }) if (strstr(m, w)) return false;
    for (const char* w : { "wall", "floor", "ceil", "roof", "rooms\\", "halls\\", "plywood" }) if (strstr(m, w)) return true; return false;
}
// Loose things, by the type of the base form: armour, book, ingredient, clutter, weapon, ammunition, key, food and drugs, note
inline bool CutRides(unsigned type) { return type == 0x1d || type == 0x1e || type == 0x21 || type == 0x23 || type == 0x2b || type == 0x2c || type == 0x2f || type == 0x30 || type == 0x32; }
inline unsigned short CutNature(const char* model)   // kCutLeaf, kCutHangs, kCutRock; kCutNever: what floats on the water goes where the water goes; or 0
{
    char m[200]; int n = 0; for (; model[n] && n < 199; ++n) m[n] = (char)(model[n] >= 'A' && model[n] <= 'Z' ? model[n] + 32 : model[n] == '/' ? '\\' : model[n]); m[n] = 0;
    for (const char* w : { "landscape\\rocks", "landscape\\craters", "landscape\\tidalcoast", "landscape\\embankments", "landscape\\grassmounds", "landscape\\caveentrance", "quarry\\mounds", "quarry\\rocks", "interiors\\cave\\" }) if (strstr(m, w)) return kCutRock; if (strncmp(m, "landscape\\", 10)) return 0; if (strstr(m, "cliff") || strstr(m, "mound") || strstr(m, "slope")) return kCutRock;
    if (!strncmp(m + 10, "water\\", 6)) return kCutNever; if (strncmp(m + 10, "trees\\", 6) && strncmp(m + 10, "plants\\", 7)) return 0; for (const char* w : { "log", "stump", "fallen", "driftwood", "branch", "root" }) if (strstr(m, w)) return 0; return kCutLeaf | (strstr(m, "vinehanging") || strstr(m, "vinecreeper") || strstr(m, "vinedecal") ? kCutHangs : 0);
}
// A string of lamps or of flags, hung up at both ends. However long it is: it holds nothing, and goes when one of its ends has nothing to hang from any more
inline bool CutHangs(const char* model)
{
    char m[200]; int n = 0; for (; model[n] && n < 199; ++n) m[n] = (char)(model[n] >= 'A' && model[n] <= 'Z' ? model[n] + 32 : model[n]); m[n] = 0; for (const char* w : { "cagebulbwire", "bannertriangles", "bannerflagswag" }) if (strstr(m, w)) return true; return false;
}
static_assert(sizeof(CutObj) == 76, "CutObj");
struct CutShape {   // finer than a box: which of 8 x 8 x 8 equal cells of an object's box hold any of its triangles: bit[z], bit y * 8 + x; x along axis[0]
    unsigned long long bit[8]; const CutForm* form = nullptr;   // form: the triangles themselves; null: not known (yet), then only the cells count
    static CutShape Full() { CutShape s; memset(s.bit, 0xff, sizeof s.bit); return s; } static CutShape Of(const CutForm* f) { if (!f) return Full(); CutShape s; memcpy(s.bit, f->bit, sizeof s.bit); s.form = f; return s; }
};
struct CutObjRun { unsigned end, object; };   // a run of triangles of a merged mesh: the first triangle after it, counted from the start of the mesh's index buffer over all levels, and whose it is (0: not known)
// A list as a file ("classic objdump N" writes f4rhi_obj_N.bin; for tests offline, never kept in git). Places without an object have half = 0 0 0.
struct CutObjHead { char magic[4]; unsigned version, count, infoBytes; float feet[3], toEye[3]; };   // count: places in the array, [0] is empty; feet: the player's; toEye: from him to the camera, one long
struct CutObjInfo { unsigned triangles; unsigned char baseType, pad[3]; char model[88]; };           // drawn triangles with this number; the base form's type (0x24 static, 0x20 door ...); its model's file
static_assert(sizeof(CutObjInfo) == 96, "CutObjInfo");
struct CutObjList { CutObjHead head = {}; std::vector<CutObj> obj; std::vector<CutObjInfo> info; std::vector<CutShape> shape; };   // shape: after the rest of the file, their cells first, then "FORM", the number of forms, which form each has (0: none) and the forms, then "LEAF" and which of their triangles have holes: older files have no leaves, no forms, or no shapes at all
inline bool CutFormsWrite(FILE* f, const std::vector<CutShape>& shape)
{
    std::vector<const CutForm*> form; std::unordered_map<const CutForm*, unsigned> at; std::vector<unsigned> of; for (const CutShape& s : shape) { if (!s.form) { of.push_back(0); continue; } const auto e = at.emplace(s.form, (unsigned)form.size() + 1); if (e.second) form.push_back(s.form); of.push_back(e.first->second); }
    const unsigned n = (unsigned)form.size(); if (fwrite("FORM", 4, 1, f) != 1 || fwrite(&n, 4, 1, f) != 1 || fwrite(of.data(), 4, of.size(), f) != of.size()) return false; for (const CutForm* e : form) { const unsigned t = (unsigned)e->tri.size(); if (fwrite(&t, 4, 1, f) != 1 || fwrite(e->half, 12, 1, f) != 1 || fwrite(e->tri.data(), sizeof(CutForm::Tri), t, f) != t) return false; }
    if (fwrite("LEAF", 4, 1, f) != 1) return false; for (const CutForm* e : form) { const unsigned w = e->told ? (unsigned)e->soft.size() : ~0u; if (fwrite(&w, 4, 1, f) != 1 || (e->told && w && fwrite(e->soft.data(), 8, w, f) != w)) return false; } return true;   // so many words of a bit a triangle, 0: none has holes, ~0: not known
}
inline bool CutFormsRead(FILE* f, std::vector<CutShape>& shape)
{
    char m[4]; unsigned n = 0; if (fread(m, 4, 1, f) != 1 || memcmp(m, "FORM", 4) || fread(&n, 4, 1, f) != 1 || n > shape.size()) return false; std::vector<unsigned> of(shape.size()); if (fread(of.data(), 4, of.size(), f) != of.size()) return false; std::vector<const CutForm*> form(n + 1, nullptr);
    std::vector<std::unique_ptr<CutForm>> got(n + 1); for (unsigned i = 1; i <= n; ++i) { unsigned t = 0; auto e = std::make_unique<CutForm>(); if (fread(&t, 4, 1, f) != 1 || t > (1u << 24) || fread(e->half, 12, 1, f) != 1) return false; e->tri.resize(t); if (fread(e->tri.data(), sizeof(CutForm::Tri), t, f) != t) return false; got[i] = std::move(e); }
    std::vector<std::vector<unsigned char>> leaf(n + 1); if (fread(m, 4, 1, f) == 1 && !memcmp(m, "LEAF", 4)) for (unsigned i = 1; i <= n; ++i) { unsigned w = ~0u; if (fread(&w, 4, 1, f) != 1) break; if (w == ~0u) continue; const size_t t = got[i]->tri.size(); std::vector<uint64_t> bit(w); if (w && (w != (t + 63) / 64 || fread(bit.data(), 8, w, f) != w)) break; leaf[i].assign(t, 0); if (w) for (size_t k = 0; k < t; ++k) leaf[i][k] = bit[k >> 6] >> (k & 63) & 1; }
    for (unsigned i = 1; i <= n; ++i) { auto e = CutForm::Finish(std::move(got[i]), leaf[i].empty() ? nullptr : &leaf[i]); const uint64_t key = e ? e->name : 0; form[i] = CutForms::All().Keep(key, std::move(e)); }
    for (size_t i = 0; i < shape.size(); ++i) if (of[i] && of[i] <= n) shape[i].form = form[of[i]]; return true;
}
inline bool CutObjWrite(const char* file, const CutObjList& l)
{
    FILE* f = nullptr;
#ifdef _MSC_VER
    if (fopen_s(&f, file, "wb")) f = nullptr;
#else
    f = fopen(file, "wb");
#endif
    if (!f) return false; CutObjHead h = l.head; memcpy(h.magic, "COBJ", 4); h.version = 1; h.count = (unsigned)l.obj.size(); h.infoBytes = l.info.size() == l.obj.size() ? (unsigned)sizeof(CutObjInfo) : 0;
    bool ok = fwrite(&h, sizeof h, 1, f) == 1 && (l.obj.empty() || fwrite(l.obj.data(), sizeof(CutObj), l.obj.size(), f) == l.obj.size()); if (ok && h.infoBytes) ok = fwrite(l.info.data(), sizeof(CutObjInfo), l.info.size(), f) == l.info.size();
    if (ok && l.shape.size() == l.obj.size()) { for (const CutShape& s : l.shape) ok = ok && fwrite(s.bit, sizeof s.bit, 1, f) == 1; ok = ok && CutFormsWrite(f, l.shape); } fclose(f); return ok;
}
inline bool CutObjRead(const char* file, CutObjList& l)
{
    FILE* f = nullptr;
#ifdef _MSC_VER
    if (fopen_s(&f, file, "rb")) f = nullptr;
#else
    f = fopen(file, "rb");
#endif
    if (!f) return false; bool ok = fread(&l.head, sizeof l.head, 1, f) == 1 && !memcmp(l.head.magic, "COBJ", 4) && l.head.version == 1 && l.head.count <= 65536 && (l.head.infoBytes == 0 || l.head.infoBytes == sizeof(CutObjInfo));
    if (ok) { l.obj.resize(l.head.count); ok = fread(l.obj.data(), sizeof(CutObj), l.obj.size(), f) == l.obj.size(); l.info.assign(l.head.infoBytes ? l.head.count : 0, CutObjInfo()); if (ok && l.head.infoBytes) ok = fread(l.info.data(), sizeof(CutObjInfo), l.info.size(), f) == l.info.size(); }
    if (ok) { l.shape.assign(l.head.count, CutShape::Full()); bool all = true; for (CutShape& s : l.shape) all = all && fread(s.bit, sizeof s.bit, 1, f) == 1; if (!all) l.shape.clear(); else CutFormsRead(f, l.shape); }
    fclose(f); return ok;
}
