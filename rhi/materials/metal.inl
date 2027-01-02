// F4RHI_METAL (0 / 1, default 0): bare metal is drawn as metal. The game's materials have no metal value; the material files say enough to tell which of them may be metal
// (metalrules.h), and those are marked when the game reads them: BSShaderData::LoadBinary (exe+0x27bf030) is called at one place, 0x1c9cb18, with the file's bytes in memory.
// The mark is the material's light from behind (+0xb4), which the G-buffer keeps in the albedo target's alpha; decals do not write that alpha, so it lasts to the composite.
// Which pixels of a marked material are bare metal, and what is done with them: rhi/lighting/metal.hlsli.
// With F4RHI_METAL off, on a card that can run AMD's Ray Regeneration, the same materials get the mark that leaves their look alone (kQuiet): that denoiser leaves
// blotches and bright dots on metal, so metal's bounced light must come from our own filter (rt/rt_rayregen_game.inl) whatever this option says.
// Read again all the time (tests): F4RHI_METAL_AMOUNT (100 %), _BODY (35 %: what bare metal keeps of its own colour), _F0 (60 %: what it reflects head-on), _GAIN (5: how much brighter a reflection may get), _VIEW (1: how much metal every pixel is, instead of the picture), _GUNS (0: weapons reflect as all other metal does, as up to version 1.4.3).
#include "metalrules.h"
namespace metal {
static long files = 0, marked[6] = {}, own = 0, refused = 0; static bool on = false, quiet = false;   // (knobs: declared at the top of f4rhi.cpp, the denoiser's guides read them)
using LoadFn = void (__fastcall*)(void* data, void* stream, unsigned kind); static LoadFn loadWas = nullptr;
static size_t Readable(const unsigned char* p, size_t most) { MEMORY_BASIC_INFORMATION m; size_t n = 0; while (n < most && VirtualQuery(p + n, &m, sizeof m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) n = (size_t)(static_cast<unsigned char*>(m.BaseAddress) + m.RegionSize - p); return n < most ? n : most; }
static Class Look(const void* stream, float& scale) { __try { const unsigned char* const b = *reinterpret_cast<unsigned char* const*>(static_cast<const char*>(stream) + 0x10); static thread_local Clues c; if (!b || !Read(b, Readable(b, 8192), c)) { InterlockedIncrement(&refused); return kNone; } scale = c.scale; return Judge(c); } __except (EXCEPTION_EXECUTE_HANDLER) { InterlockedIncrement(&refused); return kNone; } }
static void __fastcall Load(void* data, void* stream, unsigned kind)
{
    float scale = 1; Class k = kNone; if (kind == 8) { InterlockedIncrement(&files); k = Look(stream, scale); }
    loadWas(data, stream, kind); if (kind != 8) return;
    __try { float& back = *reinterpret_cast<float*>(static_cast<char*>(data) + 0xb4); if (quiet) { if (k && back > 0) InterlockedIncrement(&own); k = k && !(back > 0) ? kQuiet : kNone; }   // (one with a light from behind of its own keeps it, and its look)
        if (!quiet && k && back > 0) InterlockedIncrement(&own); InterlockedIncrement(&marked[k]); back = k ? Mark(k, scale) : Clear(back); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void Start()   // before the game reads its first material
{
    char e[32]; if (!f4opt::Env("F4RHI_METAL", e, sizeof e) || atoi(e) != 1) {
        if (!(EnvIs("F4RHI_GGX", "1") || EnvIs("F4RHI_GGX", "2")) || !(cards::rg == f4cards::kYes || (f4opt::Env("F4RHI_RAYREGEN", e, sizeof e) && strcmp(e, "0")))) return;   // (the game's own light shaders would take the mark for light; ours know it)
        quiet = detour::Call("the material files' reader", RVA(0x1c9cb18), RVA(0x27bf030), (void*)Load, (void**)&loadWas); Log("metal (F4RHI_METAL=0): %s", quiet ? "its look stays the game's; marked for Ray Regeneration alone, which leaves metal's bounced light to our own filter" : "not marked for Ray Regeneration: this executable is not the expected one"); return; }
    on = detour::Call("the material files' reader", RVA(0x1c9cb18), RVA(0x27bf030), (void*)Load, (void**)&loadWas); Log("metal (F4RHI_METAL=1): %s", on ? "materials are judged as the game reads them" : "NOT available: this executable is not the expected one");
}
static bool Marks() { return on || quiet; }
static float Knob(const char* name, float usual, float most) { char e[32]; const float v = GetEnvironmentVariableA(name, e, sizeof e) ? (float)atof(e) : usual; return v < 0 ? 0 : v > most ? most : v; }
static void Tick()   // once a frame
{
    if (!on && !quiet) return; static UINT64 at = 0; if (at && g_presentIndex - at < 15) return; at = g_presentIndex;
    if (on) {
    const float k[4] = { Knob("F4RHI_METAL_AMOUNT", 100, 100) / 100, Knob("F4RHI_METAL_BODY", 35, 100) / 100, Knob("F4RHI_METAL_F0", 60, 100) / 100 + (Knob("F4RHI_METAL_GUNS", 1, 1) > 0 ? 0 : 2), Knob("F4RHI_METAL_GAIN", 5, 64) }; static float view = 0; const float v = Knob("F4RHI_METAL_VIEW", 0, 1);
    if (memcmp(k, knobs, sizeof k)) { memcpy(knobs, k, sizeof k); for (int i = 0; i < 4; ++i) N11_SetTuning(4 + i, k[i]); Log("metal: %.0f %% of the change; bare metal keeps %.0f %% of its own colour, reflects %.0f %% head-on, reflections up to %.1f times as bright; weapons %s", 100 * k[0], 100 * k[1], 100 * (k[2] < 2 ? k[2] : k[2] - 2), k[3], k[2] < 2 ? "by their own shine" : "the same"); }
    if (v != view) { view = v; N11_SetTuning(8, v); Log("metal: the picture shows %s", v > 0 ? "how much metal every pixel is (a test view)" : "the game again"); }
    }
    static long said = 0; static double when = 0; if (files != said && NowMs() - when > 15000) { when = NowMs(); said = files; Log("metal: %ld material files read: %ld metal, %ld of weapons, %ld tinted, %ld polished, %ld that keep their look, %ld not (%ld could not be read); %ld of the metal ones had a light from behind of their own", files, marked[1], marked[5], marked[2], marked[3], marked[4], marked[0], refused, own); }
}
}   // namespace metal
