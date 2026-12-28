// The aimed shot of the classic mode: a target's body parts, how likely each is hit, the choice of one, and its highlight
// (docs\classic\notes_aimed.md). Part of f4rhi.cpp. VATS's own data and picture, without its mode: no camera, no slow motion,
// no action points of its own, no criticals, no playback.
//
//   namespace aimed {                       everything on the main thread; a part is an index 0.. into the target's list
//     bool  Open(void* target);             the target is lit, its parts are named beside it; false: it has none (a machine without parts, no 3D)
//     void  Close();   bool IsOpen();
//     int   Part();                         the chosen part
//     bool  Point(void* target, int part, float out[3]);            where to aim: the middle of the part's body, now
//     float Chance(void* shooter, void* target, int part);          per cent, 95 at most, 0: cannot be hit from there, -1: no such part
//     const char* Name(void* target, int part);   int Limb(void* target, int part);   // the game's limb number (ProjectileLaunchData +0x90)
//     void  Pick(int part);   bool Hover(float x, float y);         // x, y: 0..1 of the picture; true: a part or its words are there, and it is chosen
//     void  Outline(void* const* actors, int n, unsigned seen = ~0u);   // outline.inl: a red line round those people
//   }
// The parts: the race's BGSBodyPartData, chosen and put together as the VATS menu does it (parts of one name are one). The chance: the
// very function VATS calls, for the player; the same formula with the shooter's own values for anybody else. What VATS takes from
// pixels seen by its camera, how much of the part can be seen, comes from rays out of the shooter's place against the bodies of the bones.
// The highlight: the surface of the part itself takes on colour (tint.inl): strong green the chosen one, faint green the others, grey what cannot be hit.
// VATS's own outline works without the VATS mode too; it is not used (docs/classic/notes_aimed.md, section 4).
//   "classic aim <who>|off|part N|at X Y|list|meshes|fire|from <who>|tint CHOSEN OTHERS GAIN" in the F4RHI_CONSOLE list (tests).
extern "C++" {
namespace fight { static bool FireAt(void* shooter, void* target, const float at[3]); static bool Bring(void* actor, const float at[3]); }   // combat.inl: one shot at a point (the test below)
namespace aimed {
using std::min; using std::max; using classic::Exe; using classic::At; using classic::Global; using floattext::Take; using floattext::Give; using floattext::HandleOf; using floattext::Slot; using view::V3; using view::operator+; using view::operator-; using view::operator*;
template <class R, class... A> static R Fn(size_t rva, A... a) { return reinterpret_cast<R (__fastcall*)(A...)>(Exe() + rva)(a...); }
enum { kParts = 16, kNodes = 4, kRays = 3 };
struct Node { void* part = nullptr; V3 a, mid, b; float seen = 1; int best = 1; bool body = false; float r = 5; void* ni = nullptr; };   // a bone: its joint, the middle of its body, the far end
struct Piece { void* part = nullptr; char name[48] = {}; int limb = 0, order = 0, nodes = 0; Node node[kNodes]; float chance = -1; double looked = 0; };
struct List { UINT handle = 0, form = 0; void* root = nullptr; int n = 0; Piece part[kParts]; double at = 0; };
static List open_, other; static bool isOpen = false, failed = false; static int chosen = 0;
static UINT shooterHandle = 0; static double costMs = 0, worstMs = 0; static UINT frames = 0, rays = 0; static int turn = 0;

// ---- what the engine must look like ----
static bool Fits()
{
    static int ok = -1; if (ok >= 0) return ok != 0; static const struct { size_t rva; unsigned char b[6]; } k[] = {
        { 0x660e70, { 0x48, 0x8b, 0xc4, 0x53, 0x55, 0x56 } }, { 0x65f6d0, { 0x48, 0x89, 0x5c, 0x24, 0x10, 0x57 } }, { 0xd6fdc0, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20 } }, { 0x4099d0, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20 } }, { 0x1c93980, { 0x48, 0x89, 0x5c, 0x24, 0x18, 0x55 } }, { 0x1b2e10, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20 } },
        { 0x1d7f370, { 0x48, 0x85, 0xc9, 0x74, 0x16, 0x48 } }, { 0x1d810c0, { 0x48, 0x89, 0x74, 0x24, 0x18, 0x57 } }, { 0x10b0dc0, { 0x4c, 0x89, 0x4c, 0x24, 0x20, 0x55 } }, { 0xdffd00, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20 } } };
    ok = 1; __try { for (const auto& f : k) if (memcmp(Exe() + f.rva, f.b, 6)) { Log("aimed: exe+0x%zx is not the function that was expected: no aimed shots", f.rva); ok = 0; } } __except (EXCEPTION_EXECUTE_HANDLER) { ok = 0; } return ok != 0;
}
static float Setting(size_t rva) { return *reinterpret_cast<float*>(Exe() + rva + 8); }

// ---- the parts ----
static void* Root(void* actor) { return Slot<void* (*)(void*)>(actor, 0x460)(actor); }
static void* PartData(void* actor) { return Fn<void*>(0xd6fdc0, actor); }
static int Order(int limb) { static const signed char o[21] = { 1, 0, 2, 9, 9, 0, 3, 3, 4, 4, 5, 5, 5, 6, 6, 6, 7, 8, 9, 9, 8 }; return limb >= 0 && limb < 21 ? o[limb] : 10; }   // head, torso, eye, arms, legs, the rest
static bool Wanted(int limb) { return (limb >= 0 && limb <= 2) || (limb >= 5 && limb <= 16) || limb == 20; }   // the table at 0x143782bd0 the VATS menu goes by
static bool Gather(void* actor, List& l)
{
    l.n = 0; l.root = Root(actor); l.form = At<UINT>(actor, 0x14); if (!l.root || At<unsigned char>(actor, 0x1a) != 0x41) return false; char* const data = static_cast<char*>(PartData(actor)); if (!data) return false;
    for (int i = 0; i < 26; ++i) {
        char* const p = At<char*>(data, 0x58 + 8 * i); if (!p) continue; const int limb = At<unsigned char>(p, 0x115); char* const value = At<char*>(p, 0x100);
        if (!Wanted(limb) || !At<void*>(p, 8) || !value || At<int>(value, 0x170) != 5 || Fn<bool>(0x4099d0, actor, limb)) continue;   // its actor value is a limb's condition; not cut off
        if (!Fn<void*>(0x1c93980, l.root, static_cast<void*>(p + 8), true, true)) continue; const char* t = Fn<const char*>(0x1b2e10, static_cast<void*>(p + 0x40)); if (!t || !*t) t = "?";
        int k = 0; while (k < l.n && strncmp(l.part[k].name, t, 47)) ++k; if (k == l.n) { if (l.n == kParts) continue; l.part[k] = Piece{}; ++l.n; strncpy_s(l.part[k].name, t, _TRUNCATE); l.part[k].part = p; l.part[k].limb = limb; l.part[k].order = Order(limb); }
        Piece& g = l.part[k]; if (g.nodes < kNodes) { g.node[g.nodes] = Node{}; g.node[g.nodes++].part = p; }
    }
    for (int i = 1; i < l.n; ++i) for (int k = i; k > 0 && l.part[k].order < l.part[k - 1].order; --k) std::swap(l.part[k], l.part[k - 1]);
    return l.n > 0;
}
static void Where(List& l)   // the bones' bodies, now
{
    const float unit = *reinterpret_cast<float*>(Exe() + 0x5ad7110);
    for (int i = 0; i < l.n; ++i) for (int k = 0; k < l.part[i].nodes; ++k) {
        Node& o = l.part[i].node[k]; char* const n = static_cast<char*>(Fn<void*>(0x1c93980, l.root, static_cast<void*>(static_cast<char*>(o.part) + 8), true, true)); if (!n) continue; const float* t = &At<float>(n, 0xa0); o.a = o.mid = { t[0], t[1], t[2] }; o.body = false; o.ni = n;
        void* const c = Fn<void*>(0x1d7f370, static_cast<void*>(n)); if (c) { alignas(16) float box[8] = {}; if (Fn<bool>(0x1d810c0, c, static_cast<void*>(box))) { const V3 m = { (box[0] + box[4]) / 2 * unit, (box[1] + box[5]) / 2 * unit, (box[2] + box[6]) / 2 * unit }, d = m - o.a; if (view::Dot(d, d) < 200 * 200) { o.mid = m; o.body = true; const float x = fabsf(box[4] - box[0]) * unit, y = fabsf(box[5] - box[1]) * unit, z = fabsf(box[6] - box[2]) * unit; o.r = min(14.f, max(3.f, min(x, min(y, z)) / 2)); } } }
        o.b = o.mid + (o.mid - o.a);
    }
}
static V3 On(const Node& o, int k) { return k == 0 ? o.a * 0.7f + o.mid * 0.3f : k == 1 ? o.mid : o.b * 0.7f + o.mid * 0.3f; }   // three places along the bone
static float Gap(const V3& p, const V3& a, const V3& b) { const V3 d = b - a, e = p - a; const float l = view::Dot(d, d); float t = l > 1 ? view::Dot(e, d) / l : 0; t = t < 0 ? 0 : t > 1 ? 1 : t; const V3 q = e - d * t; return sqrtf(view::Dot(q, q)); }
// The rays stop at the capsule the target walks in, whatever limb is behind it. What of its own body is in the way inside that is worked out here: the
// last 60 units of the way against the other parts' bones.
static int Behind(const List& l, int i, const V3& from, const V3& to)
{
    const V3 d = from - to; const float away = sqrtf(view::Dot(d, d)); if (away < 1) return -1; for (float s = 12; s < 60 && s < away; s += 4) { const V3 p = to + d * (s / away); for (int j = 0; j < l.n; ++j) if (j != i) for (int k = 0; k < l.part[j].nodes; ++k) { const Node& o = l.part[j].node[k]; if (Gap(p, o.a, o.b) < o.r * 0.65f) return j; } } return -1;
}

// ---- the shooter ----
struct Gun { void* inst[2] = {}; void* projectile = nullptr; float speed = 0, range = 0, most = 0, cone = -1; int type = -1; };
static void Hold(Gun& g, void* a) { Fn<void*>(0xdffd00, a, static_cast<void*>(g.inst), 0u); if (char* f = static_cast<char*>(g.inst[0])) { char* d = g.inst[1] ? static_cast<char*>(g.inst[1]) : f + 0x198; g.type = At<signed char>(d, 0x137); g.most = At<float>(d, 0xd4); if (char* m = At<char*>(d, 0x88)) g.cone = At<float>(m, 0x24); if (g.type > 6) if (void* p = Fn<void*>(0x34c870, static_cast<void*>(f), At<void*>(d, 0x68), static_cast<void*>(d))) { g.projectile = p; g.speed = At<float>(p, 0xc8); g.range = At<float>(p, 0xcc); } } }
static void Drop(Gun& g) { if (g.inst[1] && !InterlockedDecrement(&At<long>(g.inst[1], 8))) (*reinterpret_cast<void (__fastcall***)(void*, int)>(g.inst[1]))[0](g.inst[1], 1); g.inst[1] = nullptr; }
static V3 Eye(void* a) { float p[3] = {}; Fn<float*>(0x10aed90, static_cast<float*>(p), a, 3); return { p[0], p[1], p[2] + 15 }; }   // CombatUtilities::GetTargetAttackLocation, the chest, and a little more: where a raised gun is
static float Look(List& l, int i, void* shooter, void* target, const Gun& g, bool tell = false)   // how much of a part the shooter can hit, 0..1
{
    Piece& p = l.part[i]; const V3 from = Eye(shooter); float best = 0; if (!g.projectile) return 1; int seen = 0, n = 0;
    for (int k = 0; k < p.nodes; ++k) {
        Node& o = p.node[k]; int s = 0; o.best = -1; for (int r = 0; r < kRays; ++r) {
            const V3 to = On(o, r); float hit[3] = {}, share = 0; void* what = nullptr; ++rays; const bool clear = Fn<bool>(0x10b0dc0, shooter, g.projectile, g.speed, static_cast<const float*>(&from.x), static_cast<const float*>(&to.x), static_cast<float*>(hit), &what, &share);
            const V3 h = { hit[0], hit[1], hit[2] }; const bool there = what == target || (what == nullptr && clear); const int first = there ? Behind(l, i, from, to) : -1; const bool ok = there && first < 0; if (ok) { ++s; if (o.best < 0 || r == 1) o.best = r; }
            if (tell) Log("aimed:   %s, bone %d, place %d (%.0f %.0f %.0f): %s, after %.2f of the way at %.0f %.0f %.0f%s%s", p.name, k, r, to.x, to.y, to.z, ok ? "seen" : "hidden", share, h.x, h.y, h.z, first >= 0 ? " by its own " : ok ? "" : what ? " by something" : " by the world", first >= 0 ? l.part[first].name : "");
        } o.seen = (float)s / kRays; seen += s; n += kRays; best = max(best, o.seen);
    }
    return n ? max(best * 0.75f, (float)seen / n) : 0;
}
static float Clamp(float v, float a, float b) { return v > b ? b : v >= a ? v : a; }
static float Formula(void* shooter, void* target, const Gun& g, void* part, float visible)   // CombatFormulas::GetVATSChanceToHit (0x140660e70) with anybody as the shooter; perks are the player's and left out
{
    const float most = Setting(0x3729b38), vis = most > 0 ? Clamp(visible / most, 0, 1) : 1; Gun mine = g; const float accuracy = g.inst[0] ? Fn<float>(0x65f6d0, static_cast<void*>(mine.inst), shooter) : 1; char* const av = Fn<char*>(0x6b1f0); void* const own = static_cast<char*>(shooter) + 0x58;
    const float perception = Slot<float (*)(void*, void*)>(own, 8)(own, At<void*>(av, 0x170)); int crippled = 0; if (char* d = static_cast<char*>(PartData(shooter))) for (int i = 0; i < 26; ++i) if (char* p = At<char*>(d, 0x58 + 8 * i)) { void* v = At<void*>(p, 0x100); if (v && (v == At<void*>(av, 0x118) || v == At<void*>(av, 0x1f8) || v == At<void*>(av, 0x328) || v == At<void*>(av, 0x330)) && Fn<bool>(0xdf7870, shooter, v)) ++crippled; }
    const float arm = max(0.f, 1 - crippled * 0.5f) * Setting(0x3729c40) + Setting(0x3729c28), *a = &At<float>(shooter, 0xd0), *b = &At<float>(target, 0xd0), away = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])), perWeapon = Setting(0x3729b98);
    float far_ = g.most > 0 && perWeapon > 0 ? Clamp(1 - away / (g.most * perWeapon), Setting(0x3729bb0), 1) : 1; if (g.cone >= 0) { const float reach = (1 - Clamp(g.cone / Setting(0x3729c10), 0, 1)) * Setting(0x3729bf8) + Setting(0x3729be0); if (reach > 0) far_ += Setting(0x3729bc8) * Clamp(1 - away / reach, 0, 1); }
    float c = (Setting(0x3729b08) * perception + Setting(0x3729ad8) * accuracy + Setting(0x3729b50)) * (arm * vis) * (Setting(0x3729af0) * At<unsigned char>(part, 0x117) + Setting(0x3729b68)) * (Setting(0x3729b20) * far_ + Setting(0x3729b80)) + Setting(0x3729c58);
    if (g.type <= 6) c = away > Setting(0x3728b18) ? 0 : accuracy; return c < 0.01f ? 0 : c > 1 ? 1 : c;
}
static float Vats(void* target, const Gun& g, void* part, float visible) { void* w[2] = { g.inst[0], g.inst[1] }; if (w[1]) InterlockedIncrement(&At<long>(w[1], 8)); return Fn<float>(0x660e70, target, static_cast<void*>(w), part, visible); }   // the callee gives the copy back
static void Weigh(List& l, int i, void* shooter, void* target, bool tell = false)
{
    Piece& p = l.part[i]; Gun g; Hold(g, shooter); const float seen = Look(l, i, shooter, target, g, tell); const bool player = shooter == Global(classic::kPlayer); float c = player ? Vats(target, g, p.part, seen) : Formula(shooter, target, g, p.part, seen);
    const V3 d = p.node[0].mid - Eye(shooter); if (g.range > 0 && view::Dot(d, d) > g.range * g.range) c = 0; p.chance = min(c * 100, 95.f); /* as in the old games, and as the turns throw for it */ p.looked = NowMs(); if (tell) Log("aimed: %d %s: limb %d, base chance %d, %.0f %% of it can be hit from there, chance %.1f %% (the same formula of ours: %.1f %%; all of it in sight: %.1f %%)", i + 1, p.name, p.limb, At<unsigned char>(p.part, 0x117), seen * 100, p.chance, Formula(shooter, target, g, p.part, seen) * 100, player ? Vats(target, g, p.part, 1) * 100 : Formula(shooter, target, g, p.part, 1) * 100); Drop(g);
}

// ---- the light ----
// The meshes under the target's root, and which part each of their triangles is. Bodies, armour and clothes are sorted by segments: the segment's number
// is the part's (BGSBodyPart +0x120). Meshes without segments (faces, hair, machines) belong to the part whose bone they hang on, or else are nearest to.
// BSGeometry: skin +0x140, its shape +0x148, triangles +0x160; BSGeometrySegmentData (virtual 0x1d8): shared data +0x10 (first of each segment +0x18), segments +0x18 of
// 0x14 bytes { first index, triangles, .. }, how many +0x2c, with their divisions +0x30.
struct Found { const char* geo; UINT drawn; int twins, twin[4]; const void* ib; UINT64 from; UINT triangles; int n, whole; struct { UINT a, z; int part; } run[tint::kRuns]; }; static Found found[tint::kMeshes]; static int foundN = 0; static double foundAt = 0; static void* foundRoot = nullptr;
static float strength[2] = { 0.45f, 0.12f };
static int PartOfSegment(const List& l, int s) { for (int i = 0; i < l.n; ++i) for (int k = 0; k < l.part[i].nodes; ++k) if (At<unsigned char>(l.part[i].node[k].part, 0x120) == s) return i; return -1; }
static int PartOfPlace(const List& l, char* geo)
{
    int up = 0; if (!At<void*>(geo, 0x140)) for (char* n = At<char*>(geo, 0x28); n && n != l.root && up < 24; n = At<char*>(n, 0x28), ++up) for (int i = 0; i < l.n; ++i) for (int k = 0; k < l.part[i].nodes; ++k) if (l.part[i].node[k].ni == n) return i;
    const float* w = &At<float>(geo, 0xb0); const V3 m = { w[0], w[1], w[2] }; float g = 40; int best = -1; for (int i = 0; i < l.n; ++i) for (int k = 0; k < l.part[i].nodes; ++k) { const float e = Gap(m, l.part[i].node[k].a, l.part[i].node[k].b); if (e < g) { g = e; best = i; } } return best;
}
static const char* NodeName(char* n) { const char* s = Fn<const char*>(0x1b41fe0, static_cast<void*>(n + 0x10)); return s ? s : ""; }
static void Walk(const List& l, char* n, int depth)
{
    if (!n || depth > 40 || foundN >= tint::kMeshes) return; if (!_strnicmp(NodeName(n), "weapon", 6)) return;   // what is held is not the body
    if (Slot<void* (*)(void*)>(n, 0x18)(n)) { char** kids = At<char**>(n, 0x128); const int c = At<unsigned short>(n, 0x132); for (int i = 0; kids && i < c; ++i) Walk(l, kids[i], depth + 1); return; }
    if (!Slot<void* (*)(void*)>(n, 0x40)(n)) return; char* const shape = At<char*>(n, 0x148); char* const ib = shape ? At<char*>(shape, 0x10) : nullptr; const UINT tris = At<UINT>(n, 0x160); if (!ib || !At<void*>(ib, 0) || !tris || tris > 1000000) return;
    Found& f = found[foundN]; f.geo = n; f.ib = At<void*>(ib, 0); f.from = At<UINT>(ib, 0x48); f.triangles = tris; f.n = 0; f.whole = -1;
    if (char* s = Slot<char* (*)(void*)>(n, 0x1d8)(n)) { char* const shared = At<char*>(s, 0x10); char* const seg = At<char*>(s, 0x18); const UINT count = At<UINT>(s, 0x2c), all = At<UINT>(s, 0x30); const UINT* first = shared ? At<UINT*>(shared, 0x18) : nullptr;
        if (seg && count > 1) for (UINT i = 0; i < count && f.n < tint::kRuns; ++i) { const UINT j = first ? first[i] : i; if (j >= all) continue; const UINT a = At<UINT>(seg, j * 0x14) / 3, t = At<UINT>(seg, j * 0x14 + 4); const int p = t ? PartOfSegment(l, (int)i) : -1; if (p >= 0) { f.run[f.n].a = a; f.run[f.n].z = a + t; f.run[f.n++].part = p; } } }
    if (!f.n) { f.whole = PartOfPlace(l, n); if (f.whole < 0) return; f.run[0].a = 0; f.run[0].z = tris; f.run[0].part = f.whole; f.n = 1; }
    f.drawn = 0; f.twins = 0; for (int i = 0; i < foundN; ++i) { Found& o = found[i]; if (o.ib != f.ib || o.from != f.from) continue; if (o.whole >= 0 && f.whole >= 0 && o.whole != f.whole) { if (!o.twins) o.twin[o.twins++] = o.whole; if (o.twins < 4) o.twin[o.twins++] = f.whole; } return; }   // one mesh in several places
    ++foundN;
}
static void Dark() { tint::Off(); foundRoot = nullptr; }
static void Light()   // each frame: where the target is and how its parts look
{
    if (!tint::Ready()) return; const double now = NowMs(); if (foundRoot != open_.root || now - foundAt > 250) { foundN = 0; Walk(open_, static_cast<char*>(open_.root), 0); foundRoot = open_.root; foundAt = now; }
    tint::Table& t = tint::Next(); V3 lo = { 1e9f, 1e9f, 1e9f }, hi = { -1e9f, -1e9f, -1e9f }; const auto in = [&](const V3& p, float r) { lo = { min(lo.x, p.x - r), min(lo.y, p.y - r), min(lo.z, p.z - r) }; hi = { max(hi.x, p.x + r), max(hi.y, p.y + r), max(hi.z, p.z + r) }; };
    for (int i = 0; i < open_.n; ++i) for (int k = 0; k < open_.part[i].nodes; ++k) { const Node& o = open_.part[i].node[k]; in(o.a, 28); in(o.b, 28); } const float l[3] = { lo.x, lo.y, lo.z - 40 }, h[3] = { hi.x, hi.y, hi.z }; memcpy(t.low, l, 12); memcpy(t.high, h, 12);
    static const float green[3] = { 0.045f, 1, 0.07f }, grey[3] = { 0.3f, 0.3f, 0.3f };   // 60,255,75, the green of the old screens; 150,150,150
    for (int i = 0; i < open_.n; ++i) { const float* c = open_.part[i].chance <= 0 ? grey : green; memcpy(t.colour[i], c, 12); t.colour[i][3] = i == chosen ? strength[0] * (1 + 0.07f * sinf((float)fmod(now / 1000 * 5, 6.2831853))) : strength[1]; }
    t.n = foundN; for (int i = 0; i < foundN; ++i) { Found& f = found[i]; tint::Mesh& m = t.mesh[i]; f.drawn += m.drawn.exchange(0); m.twins = f.twins; for (int k = 0; k < f.twins; ++k) { const Piece& q = open_.part[f.twin[k]]; const V3 v = q.node[0].mid; m.twin[k][0] = v.x; m.twin[k][1] = v.y; m.twin[k][2] = v.z; m.twin[k][3] = (float)f.twin[k]; } m.ib = f.ib; m.from = f.from; m.to = f.from + (UINT64)f.triangles * 6; m.n = f.n; for (int k = 0; k < f.n; ++k) { m.run[k][0] = f.run[k].a; m.run[k][1] = f.run[k].z; m.run[k][2] = (UINT)f.run[k].part; m.run[k][3] = 0; } } tint::Show();
}

// ---- for everybody ----
static List* Known(void* target)   // the list of a target: the open one, or one kept for whoever else asks
{
    const UINT h = HandleOf(target); if (!h) return nullptr; List& l = isOpen && open_.handle == h ? open_ : other; const double now = NowMs(); if (l.handle != h || l.root != Root(target) || (&l == &other && now - l.at > 1000)) { const bool same = l.handle == h; static List was; was = l; l.handle = h; l.at = now; if (!Gather(target, l)) { l.handle = 0; return nullptr; } if (same && was.n == l.n) for (int i = 0; i < l.n; ++i) if (was.part[i].part == l.part[i].part) for (int k = 0; k < l.part[i].nodes; ++k) { l.part[i].node[k].seen = was.part[i].node[k].seen; l.part[i].node[k].best = was.part[i].node[k].best; } } return &l;   // (what was seen of a part is kept: the shot may come after the choice is closed)
}
static bool IsOpen() { return isOpen; }
static int Part() { return chosen; }
static void Unmark() { for (int i = 0; i < 24; ++i) floattext::Mark(i, nullptr, 0, 1, 0, 0, 0, 0, false); }
static void Close() { if (!isOpen) return; isOpen = false; __try { Dark(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("aimed: the light could not be put out"); } Unmark(); other = open_; other.at = NowMs(); open_.handle = 0; Log("aimed: closed"); }
static bool placed = false;
static bool Try(void* target)
{
    __try { if (!Gather(target, open_)) return false; open_.handle = HandleOf(target); Where(open_); isOpen = true; chosen = 0; for (int i = 0; i < open_.n; ++i) if (open_.part[i].limb == 0) chosen = i; void* const s = Global(classic::kPlayer); shooterHandle = HandleOf(s); for (int i = 0; i < open_.n; ++i) Weigh(open_, i, s, target); Light(); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("aimed: the target could not be read"); return false; }
}
static bool Open(void* target)
{
    if (!target || !Fits()) return false; Close(); const double t = NowMs(); if (!Try(target)) { isOpen = false; Log("aimed: %08x has no parts to choose from", At<UINT>(target, 0x14)); return false; } placed = false; Log("aimed: %08x: %d parts, %.2f ms", open_.form, open_.n, NowMs() - t); for (int i = 0; i < open_.n; ++i) Log("aimed:   %d %s %.0f %%", i + 1, open_.part[i].name, open_.part[i].chance); return true;
}
static void Pick(int i) { if (!isOpen || i < 0 || i >= open_.n || i == chosen) return; chosen = i; Log("aimed: %s chosen, %.0f %%", open_.part[i].name, open_.part[i].chance); }
static bool Point(void* target, int i, float out[3]) { __try { List* l = Known(target); if (!l || i < 0 || i >= l->n) return false; Where(*l); const Piece& p = l->part[i]; int k = 0; for (int j = 1; j < p.nodes; ++j) if (p.node[j].seen > p.node[k].seen) k = j; const Node& o = p.node[k]; const V3 v = On(o, o.best >= 0 ? o.best : 1); out[0] = v.x; out[1] = v.y; out[2] = v.z; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static float Chance(void* shooter, void* target, int i) { __try { List* l = Known(target); if (!l || i < 0 || i >= l->n) return -1; Where(*l); Weigh(*l, i, shooter, target); return l->part[i].chance; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
static const char* Name(void* target, int i) { __try { List* l = Known(target); return l && i >= 0 && i < l->n ? l->part[i].name : ""; } __except (EXCEPTION_EXECUTE_HANDLER) { return ""; } }
static int Limb(void* target, int i) { __try { List* l = Known(target); return l && i >= 0 && i < l->n ? l->part[i].limb : -1; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
static bool Key(int k) { if (!isOpen || k < '1' || k > '9' || k - '1' >= open_.n) return false; Pick(k - '1'); return true; }

// ---- each frame ----
static struct { float x, y, row, ly; bool left; } spot[kParts]; static float sideHeading = 0;
static void Each()
{
    char* r = Take(open_.handle); if (!r) { Close(); return; } if (Slot<bool (*)(void*, bool)>(r, 0x600)(r, false) || !Root(r)) { Give(r); Close(); return; }
    if (Root(r) != open_.root) { Dark(); if (!Gather(r, open_)) { Give(r); Close(); return; } chosen = min(chosen, open_.n - 1); }
    Where(open_); char* s = Take(shooterHandle); if (s) { turn = (turn + 1) % 12; if (turn < open_.n) Weigh(open_, turn, s, r); if (turn >= 12 - max(0, open_.n - 12)) Weigh(open_, turn, s, r); Give(s); } Light(); Give(r);   // one part a frame: each about ten times a second
}
static void Frame()
{
    if (!classic::On()) return; tint::Ready(); if (!isOpen) return; const double t = NowMs(); __try { Each(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("aimed: the target was lost"); isOpen = false; tint::Off(); Unmark(); }
    const double ms = NowMs() - t; costMs += ms; worstMs = max(worstMs, ms); if (++frames >= 600) { Log("aimed: main thread %.3f ms a frame while the choice is open, worst %.3f, %.1f rays a frame; %d meshes, %.1f lit draws a frame of %.0f asked; exposure %.3f (light %.4f, key %.3f, %.3f to %.3f)", costMs / frames, worstMs, (double)rays / frames, foundN, (double)tint::next.exchange(0) / frames, (double)tint::asked.exchange(0) / frames, tint::exposure.load(), tint::eye.adapted, tint::eye.key, tint::eye.least, tint::eye.most); costMs = worstMs = 0; frames = rays = 0; }
}
static void Place(float W, float H)   // the simulation done, drawing not begun: where the parts are in the picture
{
    if (!isOpen) return; view::Pose p; if (W <= 0 || !classic::ReadPose(p)) { Unmark(); return; } float x0 = 1e9f, x1 = -1e9f; const float k = H / 2160, row = 46 * k; const float heading = atan2f(p.forward.x, p.forward.y) / view::kRad;
    for (int i = 0; i < open_.n; ++i) { const Piece& g = open_.part[i]; V3 m = { 0, 0, 0 }; for (int j = 0; j < g.nodes; ++j) { m = m + g.node[j].mid * (1.f / g.nodes); for (int e = 0; e < 2; ++e) { float x, y; view::Seen(p, e ? g.node[j].b : g.node[j].a, x, y); x0 = min(x0, x * W); x1 = max(x1, x * W); } } float x, y; view::Seen(p, m, x, y); spot[i].x = x * W; spot[i].y = y * H; }
    if (!placed || fabsf(view::Between(heading, sideHeading)) > 12) {   // which side of the target each name stands on: by where the part is, about as many left as right
        sideHeading = heading; int order[kParts]; for (int i = 0; i < open_.n; ++i) { order[i] = i; for (int j = i; j > 0 && spot[order[j]].x < spot[order[j - 1]].x; --j) std::swap(order[j], order[j - 1]); } for (int i = 0; i < open_.n; ++i) spot[order[i]].left = i < open_.n / 2;
    }
    const auto key = [&](int i) { return placed ? (spot[i].y + spot[i].ly) / 2 : spot[i].y; };   // two parts at one height: who stands above stays above
    for (int side = 0; side < 2; ++side) {
        int o[kParts], n = 0; for (int i = 0; i < open_.n; ++i) if (spot[i].left == (side == 0)) { int j = n++; for (; j > 0 && key(o[j - 1]) > key(i); --j) o[j] = o[j - 1]; o[j] = i; }
        float y[kParts]; for (int i = 0; i < n; ++i) y[i] = spot[o[i]].y; for (int it = 0; it < 12; ++it) for (int i = 1; i < n; ++i) { const float g = row - (y[i] - y[i - 1]); if (g > 0) { y[i] += g / 2; y[i - 1] -= g / 2; } }
        for (int i = 0; i < n; ++i) { auto& q = spot[o[i]]; q.ly = placed ? q.ly + (y[i] - q.ly) * 0.2f : y[i]; q.row = side == 0 ? x0 - 60 * k : x1 + 60 * k; }
    }
    placed = true; for (int i = 0; i < kParts; ++i) { if (i >= open_.n) { floattext::Mark(i, nullptr, 0, 1, 0, 0, 0, 0, false); continue; } const Piece& g = open_.part[i]; char t[80]; const int c = (int)(g.chance + 0.5f); sprintf_s(t, "%d  %s  %d%%", i + 1, g.name, c); floattext::Mark(i, t, c <= 0 ? 0x9a9a9a : i == chosen ? 0x3cff4b : 0x34c040, i == chosen ? 0 : 1, spot[i].row, spot[i].ly, spot[i].x, spot[i].y, spot[i].left); }
}
static bool Hover(float x, float y)
{
    if (!isOpen || !placed || floattext::outH <= 0) return false; const float W = floattext::outW, H = floattext::outH, k = H / 2160; if (bar::Point(x, y, false)) return false; x *= W; y *= H; /* the pointer is on the interface bar */ int best = -1; float g = 1e9f; view::Pose p; if (!classic::ReadPose(p)) return false;
    for (int i = 0; i < open_.n; ++i) { const float w = floattext::marks[i].laid ? floattext::marks[i].laid->w + 12 : 200 * k, a = spot[i].left ? spot[i].row - w : spot[i].row; if (x >= a && x <= a + w && fabsf(y - spot[i].ly) < 22 * k) { Pick(i); return true; } }
    for (int i = 0; i < open_.n; ++i) for (int j = 0; j < open_.part[i].nodes; ++j) { float ax, ay, bx, by; view::Seen(p, open_.part[i].node[j].a, ax, ay); view::Seen(p, open_.part[i].node[j].b, bx, by); const float e = Gap({ x, y, 0 }, { ax * W, ay * H, 0 }, { bx * W, by * H, 0 }); if (e < g) { g = e; best = i; } }
    if (best < 0 || g > 40 * k) return false; Pick(best); return true;
}

// ---- tests ----
static bool Console(const char* c)
{
    if (strncmp(c, "aim ", 4)) return false; c += 4; UINT id = 0; int n = 0; float x = 0, y = 0; static floattext::Near near_[16]; Log("console: classic aim %s", c);
    const auto who = [&](UINT i) -> UINT { if (i == 0x14) return HandleOf(Global(classic::kPlayer)); const int m = floattext::People(near_, 16); if (i == 0xff) { int b = 0; for (int j = 1; j < m; ++j) if (near_[j].form > near_[b].form) b = j; return m ? near_[b].handle : 0; } /* ff: who came last */ if (i >= 1 && (int)i <= m && i < 0x14) return near_[i - 1].handle; for (int j = 0; j < m; ++j) if (near_[j].form == i) return near_[j].handle; return 0; };
    if (!strcmp(c, "fire")) { char* t = isOpen ? Take(open_.handle) : nullptr; char* s = Take(shooterHandle); float at[3]; if (t && s && Point(t, chosen, at)) Log("aimed: one shot at the %s (limb %d) at %.0f %.0f %.0f: %s", open_.part[chosen].name, open_.part[chosen].limb, at[0], at[1], at[2], fight::FireAt(s, t, at) ? "under way" : "refused"); Give(t); Give(s); return true; }
    if (!strcmp(c, "off")) { Close(); return true; } if (sscanf_s(c, "part %d", &n) == 1) { Pick(n - 1); return true; } if (sscanf_s(c, "at %f %f", &x, &y) == 2) { const bool on = Hover(x, y); Log("console: aim at %.3f %.3f: %s", x, y, on ? open_.part[chosen].name : "nothing there"); return true; }
    if (sscanf_s(c, "from %x", &id) == 1) { shooterHandle = who(id); return true; }
    if (sscanf_s(c, "tint %f %f %f", &x, &y, &tint::gain) >= 2) { strength[0] = x; strength[1] = y; return true; }
    if (!strcmp(c, "hover")) { const int was = chosen; for (int i = 0; isOpen && i < open_.n; ++i) for (int k = 0; k < 2; ++k) { const float X = k ? spot[i].row + (spot[i].left ? -40.f : 40.f) : spot[i].x, Y = k ? spot[i].ly : spot[i].y; const bool on = Hover(X / floattext::outW, Y / floattext::outH); Log("console: aim: the pointer on the %s of %s, at %.0f %.0f: %s", k ? "words" : "body", open_.part[i].name, X, Y, on ? open_.part[chosen].name : bar::Point(X / floattext::outW, Y / floattext::outH, false) ? "the interface bar" : "nothing"); } Pick(was); return true; }   // the pointer put on every part and on its words
    if (sscanf_s(c, "put %x %f %f %n", &id, &x, &y, &n) == 3) { const UINT h = who(id); char* t = h ? Take(h) : nullptr; if (t) { const float* p = &At<float>(Global(classic::kPlayer), 0xd0); const float to[3] = { p[0] + x, p[1] + y, p[2] + 10 }; Log("console: aim: %08x is put %.0f %.0f from the player: %s", At<UINT>(t, 0x14), x, y, fight::Bring(t, to) ? "yes" : "no"); Give(t); } else Log("console: aim: nobody to put"); return true; }
    if (!strcmp(c, "meshes")) { for (int i = 0; i < foundN; ++i) { const Found& f = found[i]; char s[400] = {}; for (int k = 0; k < f.n; ++k) sprintf_s(s + strlen(s), sizeof s - strlen(s), " %s %u-%u", open_.part[f.run[k].part].name, f.run[k].a, f.run[k].z); Log("aimed:   mesh %s, type %d, %s, %u triangles at byte %llu, drawn %u times, %d twins:%s%s", NodeName(const_cast<char*>(f.geo)), f.geo[0x158], At<void*>(const_cast<char*>(f.geo), 0x140) ? "skinned" : "rigid", f.triangles, f.from, f.drawn, f.twins, f.whole >= 0 ? " whole" : "", s); } return true; }
    if (!strcmp(c, "list")) { char* t = isOpen ? Take(open_.handle) : nullptr; char* s = Take(shooterHandle); if (t && s) { Where(open_); for (int i = 0; i < open_.n; ++i) { Weigh(open_, i, s, t, true); for (int k = 0; k < open_.part[i].nodes; ++k) { const Node& o = open_.part[i].node[k]; const char* bone = Fn<const char*>(0x1b41fe0, static_cast<void*>(static_cast<char*>(o.part) + 8)); Log("aimed:   bone %s%s at %.0f %.0f %.0f, middle %.0f %.0f %.0f, segment %d, limb %d; in the picture at %.0f %.0f", bone ? bone : "?", o.body ? "" : " (no body)", o.a.x, o.a.y, o.a.z, o.mid.x, o.mid.y, o.mid.z, At<unsigned char>(o.part, 0x120), At<unsigned char>(o.part, 0x115), spot[i].x, spot[i].y); } } } Give(t); Give(s); return true; }
    if (sscanf_s(c, "%x", &id) == 1) { const UINT h = who(id); char* t = h ? Take(h) : nullptr; if (!t) Log("console: aim: nobody there"); else { Open(t); Give(t); } return true; }
    return true;
}
}   // namespace aimed
}
