// Field of view (F4RHI_FOV_FIRST, F4RHI_FOV_HANDS, F4RHI_FOV_THIRD; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// The game keeps three numbers. fDefault1stPersonFOV is the view of the world in first person (the first-person camera state
// writes it to the camera every frame); fDefaultWorldFOV the view in third person, written the same way; and the player
// camera's own +0x16c is the angle the hands and the weapon are drawn with. That one starts as the first-person number,
// is changed by the console's "fov", and is kept in the save, so it is looked at again all the time.
// Each is written in memory only, where the game's "setini" writes it; the game's ini files are not touched. Not set: the
// game's number is left alone.
namespace fovopt {
static char* Exe() { static char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); return e; }
static const char* const kName[3] = { "F4RHI_FOV_FIRST", "F4RHI_FOV_HANDS", "F4RHI_FOV_THIRD" };
static float* Place(int i) { if (i == 0) return reinterpret_cast<float*>(Exe() + RVA(0x384e990)); if (i == 2) return reinterpret_cast<float*>(Exe() + RVA(0x384e978)); char* camera = *reinterpret_cast<char**>(Exe() + RVA(0x58ceb28)); return camera ? reinterpret_cast<float*>(camera + 0x16c) : nullptr; }
static float Read(int i) { __try { const float* p = Place(i); return p ? *p : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }   // (0: no camera yet, or not in the game: a test)
static bool Write(int i, float v) { __try { float* p = Place(i); if (!p) return false; *p = v; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static std::atomic<bool> again{ true };   // the menu changed one of them
static void Tick()   // every frame; looks every 30th, or at once after a change in the menu
{
    if (!OnMainThread()) return; static UINT n = 0; if (!again.exchange(false, std::memory_order_relaxed) && ++n % 30) return;
    for (int i = 0; i < 3; ++i) {
        char e[32]; if (!f4opt::Env(kName[i], e, sizeof e)) continue; float v = (float)atof(e); if (!(v > 0)) continue; v = v < 60 ? 60 : v > 150 ? 150 : v;
        const float was = Read(i); if (!(was > 0) || fabsf(was - v) < 0.01f || !Write(i, v)) continue;
        static int said = 0; if (said++ < 40) Log("field of view: %s %.6g -> %.6g", i == 0 ? "first person" : i == 1 ? "hands and weapon" : "third person", was, v);
    }
}
// What a menu shows for a slider nobody has moved: the game's own number.
static void Shown(const char* name, char* v, size_t size) { if (v[0]) return; for (int i = 0; i < 3; ++i) if (!strcmp(name, kName[i])) { const float now = Read(i); if (now > 0) sprintf_s(v, size, "%.6g", now); } }
}