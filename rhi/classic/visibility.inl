// What the game draws while the classic mode's camera looks in from outside (docs\classic\DESIGN.md; facts: docs\classic\notes_cutaway.md 3). Part of f4rhi.cpp.
//
// The game leaves out what its own camera, down at eye height and inside the rooms, could not see. From above that is wrong:
//   - its precomputed visibility is switched off, as its own console command does it;
//   - every room of an interior counts as seen, and the planes that hide things behind them do not;
//   - people are not sorted out beforehand, things do not fade out by their distance from the camera;
//   - depth of field and radial blur, which are measured from the camera, are off.
// Functions that are asked to do more are entered through a jump written over their first instruction; that instruction must be the
// one of the 1.10.163 executable, or nothing is changed and the log says so. All of it is put back when the mode ends.
extern "C++" {
namespace detour {
static unsigned char* page = nullptr; static size_t used = 0;
static unsigned char* Room(size_t n)   // memory within reach of a 32-bit jump from the game's code
{
    if (!page) { char* const base = classic::Exe(); for (size_t d = 0x7000000; d < 0x7000000ull + 0x60000000ull && !page; d += 0x100000) page = static_cast<unsigned char*>(VirtualAlloc(base + d, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)); if (!page) { Log("classic: no memory near the game's code"); return nullptr; } }
    if (used + n > 0x1000) return nullptr; unsigned char* const p = page + used; used += (n + 15) & ~size_t(15); return p;
}
static void Far(unsigned char* p, const void* to) { p[0] = 0xff; p[1] = 0x25; memset(p + 2, 0, 4); memcpy(p + 6, &to, 8); }   // jmp [rip+0]
static bool Write(unsigned char* at, const unsigned char* bytes, size_t n) { DWORD old; if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false; memcpy(at, bytes, n); VirtualProtect(at, n, old, &old); FlushInstructionCache(GetCurrentProcess(), at, n); return true; }
// The function at `rva` goes to `mine`; *original calls what it was. first: its first instruction(s), `n` >= 5 bytes that do not depend on where they stand.
static bool Entry(const char* what, size_t rva, const unsigned char* first, size_t n, void* mine, void** original)
{
    unsigned char* const at = reinterpret_cast<unsigned char*>(classic::Exe() + rva); if (memcmp(at, first, n)) { Log("classic: %s (exe+0x%zx) is not the function that was expected: left alone", what, rva); return false; }
    unsigned char* const t = Room(n + 14 + 14); if (!t) return false; memcpy(t, at, n); Far(t + n, at + n); unsigned char* const jump = t + n + 14; Far(jump, mine); *original = t; MemoryBarrier();
    unsigned char b[16]; memset(b, 0xcc, sizeof b); b[0] = 0xe9; const int rel = (int)(jump - (at + 5)); memcpy(b + 1, &rel, 4); memset(b + 5, 0x90, n - 5); return Write(at, b, n);
}
// The one call at `rva`, which must go to `to`.
static bool Call(const char* what, size_t rva, size_t to, void* mine, void** original)
{
    unsigned char* const at = reinterpret_cast<unsigned char*>(classic::Exe() + rva); int rel; memcpy(&rel, at + 1, 4); if (at[0] != 0xe8 || at + 5 + rel != reinterpret_cast<unsigned char*>(classic::Exe() + to)) { Log("classic: %s (exe+0x%zx) is not the call that was expected: left alone", what, rva); return false; }
    unsigned char* const jump = Room(14); if (!jump) return false; Far(jump, mine); *original = classic::Exe() + to; MemoryBarrier(); rel = (int)(jump - (at + 5)); return Write(at + 1, reinterpret_cast<unsigned char*>(&rel), 4);
}
}   // namespace detour
namespace visibility {
using classic::Exe; using classic::At; using classic::Global;
static std::atomic<bool> all{ false }; static int rooms = 0, planes = 0;
using RoomFn = void (__fastcall*)(void* scene, void* room, void* process, void* frustum, bool first, bool simple); static RoomFn roomWas = nullptr; using PlaneFn = void (__fastcall*)(void* scene, void* camera); static PlaneFn planeWas = nullptr;
static void AddRooms(void* scene, void* process)
{
    __try {
        char* const graph = At<char*>(scene, 0x238); void* const world = Global(0x5aa4358); void* const camera = At<void*>(process, 0x18); if (!graph || !world || At<void*>(world, 0x140) != camera) return; void* const entry = At<void*>(process, 0x150); void** const list = At<void**>(graph, 0x40); const UINT n = At<UINT>(graph, 0x50); if (!entry || !list || n > 4096) return; rooms = (int)n;
        for (UINT i = 0; i < n; ++i) { void* const room = list[i]; if (!room) continue; void* const f = reinterpret_cast<void* (*)()>(Exe() + 0x1cf0930)(); if (!f) return; reinterpret_cast<void (*)(void*, void*)>(Exe() + 0x1cf12c0)(f, camera); reinterpret_cast<void (*)(void*, void*, void*)>(Exe() + 0x1cbc1f0)(entry, room, f); reinterpret_cast<void (*)(void*, void*)>(Exe() + 0x1cbbf10)(entry, room); reinterpret_cast<void (*)(void*)>(Exe() + 0x1cf28f0)(f); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("classic: the rooms could not all be shown"); }
}
static void __fastcall Rooms(void* scene, void* room, void* process, void* frustum, bool first, bool simple) { if (first && all.load(std::memory_order_relaxed)) AddRooms(scene, process); roomWas(scene, room, process, frustum, first, simple); }
static void Unhide(void* scene) { __try { char* const graph = At<char*>(scene, 0x238); if (!graph) return; int n = 0; for (void** k = At<void**>(graph, 0x10); k; k = static_cast<void**>(k[0])) if (char* s = static_cast<char*>(k[2])) { At<int>(s, 0x50) = 2; ++n; } planes = n; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static void __fastcall Planes(void* scene, void* camera) { planeWas(scene, camera); if (all.load(std::memory_order_relaxed)) Unhide(scene); }
// The angle of view the game draws with (0x124d1e0): aiming and animations take degrees off it (a raised gun, the Pip-Boy: 56). With a lens of 20 degrees that
// is a jump of the camera, or an angle below zero and no picture. While the mode has the camera, the angle is the mode's own.
using LensFn = float (__fastcall*)(void* camera); static LensFn lensWas = nullptr;
// How far before the camera the picture begins. The game says 15 units, for eyes that stand in the scene; the depth of the picture is kept in 24 bits, and seen from 5,000 units away one
// step of it is then 0.1 of a unit, from 10,000 (zoomed out) 0.4: a heap of rubbish and the ground under it change places in every frame. Nothing that is seen from above is that near, so it
// begins at 250 (steps of 0.007 and 0.024). Not more: rain falls in a box of 1,200 units round the camera. The game has a place for such a value of its own (0x140d55e40) and reads it right
// after the angle of view; everything that works with the depth takes it from there. The game's own cameras, near things, keep the 15.   "classic near N" (tests; 0: as the game has it)
static std::atomic<float> nearWish{ 250 };
static void Near()
{
    __try {
        static bool is = false; char* const w = static_cast<char*>(Global(0x5aa4358)); char* const n = w ? At<char*>(w, 0x140) : nullptr; char* const p = static_cast<char*>(Global(classic::kPlayer)); if (!n || !p) return; const float v = nearWish.load(std::memory_order_relaxed);
        const float* a = &At<float>(n, 0xa0); const float* b = &At<float>(p, 0xd0); const float d[3] = { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; const bool to = v > 15 && classic::Hears() && NowMs() >= classic::lentTo.load(std::memory_order_relaxed) && d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 16 * v * v;
        if (to) { At<float>(w, 0x160) = v; At<unsigned char>(w, 0x168) = 1; } else if (is) At<unsigned char>(w, 0x168) = 0; if (to != is) { static int said = 0; if (said++ < 40) Log("classic: the picture begins %.0f units before the camera", to ? v : 15.f); } is = to;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static float __fastcall Lens(void* camera) { Near(); return classic::Hears() ? At<float>(camera, 0x168) : lensWas(camera); }
static struct Byte { const char* what; size_t rva; unsigned char was; } bytes[] = { { "bPreCullActors", 0x378ebd0 }, { "bEnableBoundingVolumeOcclusion", 0x378eaf8 }, { "bDoDepthOfField", 0x38cb7e8 }, { "bDoRadialBlur", 0x38cacc0 } }; static float fadeWas = 1;
static void Lamps(unsigned& things, unsigned& lamps, unsigned& hidden)   // the game's lists of what its precomputed visibility can hide
{
    things = lamps = hidden = 0; for (int k = 0; k < 2; ++k) { char* const t = static_cast<char*>(Global(k ? 0x38c7928 : 0x38c78f8)); const unsigned size = *reinterpret_cast<unsigned*>(Exe() + (k ? 0x38c790c : 0x38c78dc)); for (unsigned i = 0; t && i < size && i < 1000000; ++i) { char* const e = t + 32 * size_t(i); if (!At<void*>(e, 0x18)) continue; ++things; if (At<char*>(e, 8) != Exe() + 0x4185f0) continue; ++lamps; char* const l = At<char*>(e, 0x10); if (l && At<char>(l, 0x17c)) ++hidden; } }
}
// Shows the lamps that the precomputed visibility had hidden. The function that does it for one lamp (0x1404185f0) does nothing while that visibility is off, so it counts as on meanwhile.
static void ShowAll() { unsigned char& use = *reinterpret_cast<unsigned char*>(Exe() + 0x6722288); unsigned char& pause = *reinterpret_cast<unsigned char*>(Exe() + 0x6722289); const unsigned char a = use, b = pause; use = 1; pause = 0; reinterpret_cast<void (*)()>(Exe() + 0x280aab0)(); use = a; pause = b; }
static void Set(bool on)   // main thread, between frames
{
    static bool hooked = false; if (!hooked) { hooked = true; static const unsigned char room[] = { 0x48, 0x89, 0x5c, 0x24, 0x20 }; const bool a = detour::Entry("room visibility", 0x2811e30, room, 5, (void*)Rooms, (void**)&roomWas), b = detour::Call("occluding planes", 0xd39ad6, 0x28128e0, (void*)Planes, (void**)&planeWas); static const unsigned char lens[] = { 0x40, 0x53, 0x48, 0x83, 0xec, 0x30 }; const bool l = detour::Entry("angle of view", 0x124d1e0, lens, 6, (void*)Lens, (void**)&lensWas); Log("classic: every room is shown: %s; hiding planes are ignored: %s; aiming does not change the angle of view: %s", a ? "yes" : "NO", b ? "yes" : "NO", l ? "yes" : "NO"); }
    if (on == all.load()) return; all = on;
    __try { if (on) ShowAll();   // before it is switched off
        reinterpret_cast<void (*)(bool)>(Exe() + 0x2809e70)(!on); float& fade = *reinterpret_cast<float*>(Exe() + 0x38c4e64); if (on) fadeWas = fade; fade = on ? fadeWas * 4 : fadeWas; for (Byte& b : bytes) { unsigned char& v = *reinterpret_cast<unsigned char*>(Exe() + b.rva); if (on) b.was = v; else v = b.was; } } __except (EXCEPTION_EXECUTE_HANDLER) { Log("classic: the game's visibility could not be switched"); }
    Log("classic: the game's precomputed visibility is %s", on ? "off" : "on again");
}
static bool leave = false; static void Frame(bool on)
{
    if (leave) on = false;
    if (on != all.load()) Set(on); if (!on) return; if (cutaway::wish.on) cutaway::Void(); __try { for (const Byte& b : bytes) { unsigned char& v = *reinterpret_cast<unsigned char*>(Exe() + b.rva); if (v) v = 0; } if (*reinterpret_cast<unsigned char*>(Exe() + 0x6722288)) reinterpret_cast<void (*)(bool)>(Exe() + 0x2809e70)(false); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    static UINT n = 0; if (++n % 75 == 0) { __try { unsigned things, lamps, hidden; Lamps(things, lamps, hidden); if (hidden) { ShowAll(); static int said = 0; if (said++ < 10) Log("classic: %u of %u lamps were still hidden: shown", hidden, lamps); } } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    if (n % 1800 == 900) Log("classic: rooms shown: %d, hiding planes ignored: %d", rooms, planes);
}
static void Dump()   // tests: where the game's world camera is and what it covers
{
    __try {
        char* const w = static_cast<char*>(Global(0x5aa4358)); char* const n = At<char*>(w, 0x140); char* const p = static_cast<char*>(Global(0x59d9dd0)); char* const pc = static_cast<char*>(Global(0x58ceb28)); const float* f = &At<float>(n, 0x160); const float* m = &At<float>(n, 0x70);
        Log("classic dump: scene fov %.2f near %.1f (%d) far %.1f (%d); lens %.4f %.4f %.4f %.4f near %.1f far %.1f ortho %d; at %.0f %.0f %.0f, forward %.2f %.2f %.2f, up %.2f %.2f %.2f; world flags %llx, camera flags %llx", At<float>(w, 0x15c), At<float>(w, 0x160), At<unsigned char>(w, 0x168), At<float>(w, 0x164), At<unsigned char>(w, 0x169), f[0], f[1], f[2], f[3], f[4], f[5], At<unsigned char>(n, 0x178), m[12], m[13], m[14], m[0], m[1], m[2], m[4], m[5], m[6], At<unsigned long long>(w, 0x108), At<unsigned long long>(n, 0x108));
        Log("classic dump: Pip-Boy manager %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x closing %d, precomputed visibility %d %d", At<unsigned char>(p, 0x1da), At<unsigned char>(p, 0x1db), At<unsigned char>(p, 0x1dc), At<unsigned char>(p, 0x1dd), At<unsigned char>(p, 0x1de), At<unsigned char>(p, 0x1df), At<unsigned char>(p, 0x1e0), At<unsigned char>(p, 0x1e1), At<unsigned char>(p, 0x1e2), At<unsigned char>(p, 0x1e3), At<unsigned char>(p, 0x1e4), At<unsigned char>(p, 0x1e5), At<unsigned char>(p, 0x1c7), *reinterpret_cast<unsigned char*>(Exe() + 0x6722288), *reinterpret_cast<unsigned char*>(Exe() + 0x6722289)); (void)pc;
        unsigned things, lamps, hidden; Lamps(things, lamps, hidden); Log("classic dump: visibility lists: %u things, %u lamps, %u of them hidden", things, lamps, hidden);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("classic dump: failed"); }
}
static bool Hidden(char* n, int& up) { up = 0; for (; n && up < 40; ++up, n = At<char*>(n, 0x28)) if (At<UINT64>(n, 0x108) & 1) return true; up = -1; return false; }   // itself or a parent (up: how far)
static void Tiles()   // tests: "classic tiles": the 5 x 5 map tiles round the player: are they there, hidden, and where
{
    __try {
        char* const tes = static_cast<char*>(Global(0x5aa4288)); char* const grid = At<char*>(tes, 0x18); const int len = At<int>(grid, 0x10); char** const cells = At<char**>(grid, 0x18); float p[8]; ReadPlayerPlace(p); Log("tiles: the player at %.0f %.0f %.0f; the grid's middle %d %d, %d wide", p[4], p[5], p[6], At<int>(tes, 0x48), At<int>(tes, 0x4c), len);
        for (int i = 0; i < len * len; ++i) { char* const c = cells[i]; if (!c) { Log("tiles: %d: none", i); continue; } char* const d = At<char*>(c, 0xd0); char* const root = d ? At<char*>(d, 0x1c0) : nullptr; char line[900]; int n = sprintf_s(line, "tiles: %d: state %d", i, At<unsigned char>(c, 0x44)); int up = 0;
            if (root) { const bool h = Hidden(root, up); n += sprintf_s(line + n, sizeof line - n, ", root at %.0f %.0f r %.0f%s(%d), parts", At<float>(root, 0xb0), At<float>(root, 0xb4), At<float>(root, 0xbc), h ? " HIDDEN" : "", up); char** const kids = At<char**>(root, 0x128); for (int k = 0; kids && k < At<unsigned short>(root, 0x132) && k < 16; ++k) if (kids[k]) n += sprintf_s(line + n, sizeof line - n, " %d:%u%s", k, At<unsigned short>(kids[k], 0x132), At<UINT64>(kids[k], 0x108) & 1 ? "H" : ""); }
            void* const land = reinterpret_cast<void* (*)(void*)>(Exe() + 0x3b1530)(c); if (land) for (int q = 0; q < 4; ++q) if (char* g_ = reinterpret_cast<char* (*)(void*, int)>(Exe() + 0x3a4710)(land, q)) { const bool h = Hidden(g_, up); n += sprintf_s(line + n, sizeof line - n, "; land %.0f %.0f %.0f r %.0f fl %llx%s(%d)", At<float>(g_, 0xb0), At<float>(g_, 0xb4), At<float>(g_, 0xb8), At<float>(g_, 0xbc), At<UINT64>(g_, 0x108), h ? " HIDDEN" : "", up); } else n += sprintf_s(line + n, sizeof line - n, "; no land %d", q);
            Log("%s", line); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("tiles: failed"); }
}
static bool Console(const char* c) { if (!strcmp(c, "tiles")) { Tiles(); return true; } if (!strcmp(c, "dump")) { Dump(); return true; } int v; float f; if (sscanf_s(c, "near %f", &f) == 1) { nearWish = f; Log("console: classic near %g", f); return true; } if (sscanf_s(c, "vis %d", &v) == 1) { leave = !v; return true; } return false; }   // "vis 0": the game has its own visibility back while the mode stays on (tests)
}   // namespace visibility
}
