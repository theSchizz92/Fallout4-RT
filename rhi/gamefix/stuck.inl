// Walking to a terminal or a power armor frame at more than 60 frames a second (F4RHI_STUCKFIX; docs\port\CHANGES.md 3.13).
// Part of f4rhi.cpp.
//
// The game walks the player to a terminal, a frame or a chair, and gives up or finds a way round once he has been held up for a
// second (fTotalTimeThreshold:Pathfinding). To notice that it keeps the last 60 frames of every walk (MovementErrorTracker::Reset,
// 0x14256a760: 30 for each of 2 seconds). Above 60 frames a second 60 frames are less than a second, so it never notices, and the
// character walks on the spot for good. How many frames are kept comes from a number of its own, fTotalTimePadding:Pathfinding
// (exe+0x38a6ed8, read in one place only: 0x14252ec58): it is kept at what 2 seconds need at the frame rate of the moment. A walk
// keeps the number of frames it began with. In memory only; where the number is changed by something else, it is left alone from then on.
namespace stuck {
static constexpr float kSeconds = 2, kPerSecond = 30, kThreshold = 1, kMostFrames = 1000;   // the game's: 30 frames for each second of padding + threshold
static float* Padding() { return reinterpret_cast<float*>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x38a6ed8)); }
static bool Read(float* v) { __try { *v = *Padding(); return *v >= 0 && *v < 1000; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // (not in the game: a test)
static float For(float fps, float own) { return std::max(own, std::min(kSeconds * fps, kMostFrames) / kPerSecond - kThreshold); }   // own: the game's 0.5, or the player's ini
static void Tick()   // every frame, on the game's main thread
{
    if (!OnMainThread()) return; static bool on = false, dead = false, have = false; static UINT n = 0, frames = 0; static float own = 0, mine = 0, most = 0; static double from = 0; if (dead) return;
    ++frames; const double now = NowMs(); if (now - from < 500) return; const float fps = from && now - from < 2000 ? (float)(frames * 1000 / (now - from)) : 0; from = now; frames = 0;
    const bool was = on; on = EnvIs("F4RHI_STUCKFIX", "1"); if (!on && !was) return; float v; if (!Read(&v)) return;
    if (!have) { own = mine = v; have = true; } else if (v != mine) { dead = true; Log("walks above 60 frames a second: fTotalTimePadding was changed to %.2f by something else; left alone", v); return; }
    if (!on) { *Padding() = mine = own; return; }
    most = std::max(fps, most * 0.97f);   // the highest of late: a walk begun at 60 may go on at 160
    const float want = For(most, own); if (fabsf(want - mine) < 0.5f && want >= own) return; *Padding() = mine = want;
    if (!n++) Log("walks above 60 frames a second: held-up walkers are noticed at any frame rate (F4RHI_STUCKFIX=1; padding %.1f, the game's own %.1f)", want, own);
}
}
