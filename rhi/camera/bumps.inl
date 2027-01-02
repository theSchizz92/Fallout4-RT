// The first-person camera at a sprint (F4RHI_SPRINTCAM; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// In first person the game smooths the camera over the bumps of the ground (FirstPersonState::Update, 0x141243220), but only
// while the camera is no faster than 500 units a second (fMaxMovementVelocityToDampen, exe+0x38046cc: a plain number, no ini
// setting). A faster camera loses the smoothing within 0.7 seconds, the way one on a vertibird does. Just below 500 it goes off and on
// again and again, and the camera slides forwards and back by up to 29 units: the known stutter of a fast sprint.
// Here the limit is lifted while the player is on the ground or in a jump, and is the game's own 500 while falling fast, so
// that the camera does not trail behind on a long way down. Written in memory only. Where the number is not the one expected
// (another build of the game, a mod that has changed it), it is left alone.
namespace bumps {
static constexpr float kGame = 500, kLifted = 100000, kFast = 600;   // units a second; kFast: downwards
static float* Limit() { return reinterpret_cast<float*>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x38046cc)); }
static bool Feet(float* z) { __try { char* const p = *reinterpret_cast<char**>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x5aa4388)); if (!p) return false; *z = *reinterpret_cast<float*>(p + 0xd8); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool Set(float v) { __try { float* const p = Limit(); if (*p != kGame && *p != kLifted) return false; if (*p != v) *p = v; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // (not in the game: a test)
// How fast the player goes down, over about a tenth of a second: physics steps and frames do not come one for one.
struct Fall
{
    float z = 0, speed = 0; double at = 0;
    bool Next(float now, double ms)
    {
        const double dt = (ms - at) / 1000; const float dz = now - z; const bool first = !at || dt > 0.5 || fabsf(dz) > 2000; z = now; at = ms;   // (a door, a place far away)
        if (first) speed = 0; else if (dt > 0) { const float k = (float)(1 - exp(-dt / 0.1)); speed += (dz / (float)dt - speed) * k; }
        return speed < -kFast;
    }
};
static void Tick()   // every frame, on the game's main thread
{
    if (!OnMainThread()) return; static bool on = false, dead = false; static UINT n = 0; if (dead) return;
    if (n++ % 30 == 0) { const bool was = on; on = EnvIs("F4RHI_SPRINTCAM", "1"); if (was && !on) Set(kGame); }
    if (!on) return; float z; if (!Feet(&z)) return; static Fall fall; const bool falling = fall.Next(z, NowMs());
    if (!Set(falling ? kGame : kLifted)) { dead = true; Log("sprint camera: the game's limit is not the 500 expected; left alone"); return; }
    static bool said = false; if (!said) { said = true; Log("sprint camera: smoothed at any speed on the ground (F4RHI_SPRINTCAM=1)"); }
}
}
