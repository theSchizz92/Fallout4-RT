// load_hold.inl: the loading screen kept up until the ray tracing scene is ready (F4RHI_LOADHOLD=<seconds>; code default off, play configuration 5).
// Part of f4rhi.cpp (included before F4RHI_Frame). docs\port\CHANGES.md 3.12; dev notes hitches.md, "Behind the loading screen".
//
// What the game does (read in its source): a load ends in TES::HideLoadingMenu 0x1400fb360, on the job thread that did
// the load; it calls JobListManager::SetLoading(false) 0x140cbcea0, which stops the thread that draws and presents the
// loading screen (ServingThread state 2 -> 0). No world frame is drawn while that screen is up: the main thread is in a
// message pump until the job is done.
//
// With the switch:
//   - the game asks F4RHI_LoadReady() in SetLoading(false), before it stops the loading-screen thread, every 8 ms until
//     the answer is 1 (its own limit: 2000 times). The loading screen goes on being drawn meanwhile;
//   - every present of the loading-screen thread while the game asks runs the scene build here (Pump): the caster feed
//     looks at every geometry it has heard of (the new cells are attached by then, so what is in range of the player is
//     registered without any view having drawn it), read-backs are served, flattened shapes and prepared meshes come
//     back from the worker, and bottom-level structures are built without the per-frame caps (F4RHI_BLASRATE,
//     F4RHI_BLASMS), 12 ms of recording a present;
//   - the answer is 1 when nothing is left (three presents in a row with no mesh waiting anywhere, the feed once round
//     its list, no pipeline on the layer's workers), or after the limit, or when no present has pumped for half a second
//     (so it cannot hang); a log line says which and what it waited for.
// During the load itself (the game not asking yet) nothing extra is done on the loading-screen thread: it holds the
// renderer lock while it presents, and work here would be taken from the loaders (docs\port\CHANGES.md 3.12; dev notes load_time.md 3.2).
//
// What this cannot reach, because it only happens when the world is drawn: pipelines of materials first seen in a
// draw, registrations that only the main view makes (objects that are not shadow casters by their flags), the game's
// own first-frame work. The game draws the world behind a black fader for fMinSecondsForLoadFadeIn (1.5 s) after the
// loading screen: F4RHI_LOADHOLD_BLACK=<seconds> writes that setting (the float at exe+0x36d4ab0) at start-up, so that
// more world frames run before the picture shows.
extern "C" void N11_HitchPending(unsigned long long* out); extern "C" void N11_PsoStats(unsigned long long* out); extern "C" void N11_PsoPlanStats(unsigned long long* out);   // rhi\native\n11.cpp
namespace loadhold {

static double Limit() { static const double v = [] { char e[32]; double s = f4opt::Env("F4RHI_LOADHOLD", e, sizeof e) ? atof(e) : 0; return s > 0 ? (s > 30 ? 30.0 : s) : 0.0; }(); return v; }
struct State {
    std::atomic<double> pollMs{ 0 }, startMs{ 0 }, pumpMs{ 0 };   // last question, first question of this hold, last pump
    std::atomic<long> pumps{ 0 }, quiet{ 0 }; std::atomic<long long> waiting{ 0 }, built0{ 0 }, pso{ 0 };
    long holds = 0; double heldMs = 0; size_t alive0 = 0; bool round = false;
};
static State s;
static long long BuiltSoFar() { return (long long)g_cost[8]; }
// The loading-screen thread, at its present, while the game is asking.
static void Pump(double budgetMs)
{
    if (!scene.on.load(std::memory_order_relaxed) || !scene.tried || !scene.ok) return;   // hitch-s1b: only once a world frame has set the ray view up (this thread must not be the one that does)
    static std::atomic_flag busy = ATOMIC_FLAG_INIT; if (busy.test_and_set()) return;
    float p[8]; if (ReadPlayerPlace(p)) memcpy(g_cameraPos, p + 4, sizeof g_cameraPos);   // the camera has not drawn the new place yet: the player's position stands in for it (as far as the feed's range goes it is the same)
    RayViewArgs a = {}; a.clipToWorld[0] = a.clipToWorld[5] = a.clipToWorld[10] = a.clipToWorld[15] = 1; memcpy(a.posAdjust, g_cameraPos, sizeof a.posAdjust);
    const UINT scanWas = cf.scan; cf.scan = 1u << 20;   // every live geometry a present
    scenejobs::g_loadPump = true; scenejobs::g_loadPumpMs = budgetMs;
    const bool ok = scenejobs::BuildOnly(a);
    scenejobs::g_loadPump = false; cf.scan = scanWas;
    if (ok) {
        unsigned long long layer[2] = {}; if (g.mode == 3) N11_HitchPending(layer);
        size_t reads; { std::lock_guard<SceneLock> hold(scene.lock); reads = g_readbackQueue.size() + scene.pending.size(); }
        const long long waiting = (long long)(scenejobs::g_waiting + (scenejobs::PrepOn() ? scenejobs::PrepWaiting() : 0) + scenejobs::g_reads.size() + reads + cf.fresh.size());
        if (!s.round && (s.pumps.load() >= 3 || !CasterFeedOn())) s.round = true;   // (every pump looks at every live geometry; a new one is looked at once it is two builds old)
        s.waiting = waiting; s.pso = (long long)layer[0];
        if (waiting == 0 && layer[0] == 0 && s.round) ++s.quiet; else s.quiet = 0;
        ++s.pumps; s.pumpMs = NowMs();
    }
    busy.clear();
}
// F4RHI_LOADHOLD_BLACK=<seconds>: the game's own setting for how long the world is drawn behind black after a loading
// screen ([Interface] fMinSecondsForLoadFadeIn, 1.5 s; TES::HideLoadingMenu reads it at each load). Written once.
static void Black()
{
    static bool done = false; if (done) return; done = true;
    char e[32]; if (!GetEnvironmentVariableA("F4RHI_LOADHOLD_BLACK", e, sizeof e)) return; const float seconds = (float)atof(e); if (!(seconds > 0) || seconds > 20) return;
    const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
    if (!GameKnown()) return;   // (not the game)
    __try { float* f = reinterpret_cast<float*>(const_cast<char*>(exe) + RVA(0x36d4ab0)); const float was = *f;
            if (was > 0.05f && was < 60) { *f = seconds; Log("load hold: the world is drawn behind black for %.1f s after a loading screen instead of %.1f (F4RHI_LOADHOLD_BLACK; the game's fMinSecondsForLoadFadeIn)", seconds, was); }
            else Log("load hold: fMinSecondsForLoadFadeIn reads %.3f, not a value to replace: F4RHI_LOADHOLD_BLACK left alone", was); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("load hold: fMinSecondsForLoadFadeIn could not be written"); }
}
static bool FastOn() { static const bool v = [] { char e[16]; return GetEnvironmentVariableA("F4RHI_FASTLOAD", e, sizeof e) && e[0] != '0'; }(); return v; }
// F4RHI_Frame: every present, on the presenting thread.
static void Frame()
{
    if (OnMainThread()) { Black(); return; }
    if (!Limit()) return;
    const double now = NowMs(); if (now - s.pollMs.load() > 100) return;   // (the game is not asking: the load is still on, or this is not a load)
    Pump(FastOn() ? 40 : 12);
}

static bool IsInteriorNow()
{
    if (!GameKnown()) return false;
    __try {
        const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const char* tes = *reinterpret_cast<const char* const*>(exe + RVA(0x5aa4288));
        return tes && *reinterpret_cast<void* const*>(tes + 0x58) != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

}   // namespace loadhold

// Asked by the game before it takes the loading screen down (JobListManager::SetLoading(false), any thread). 1: go on.
extern "C" __declspec(dllexport) int __cdecl F4RHI_LoadReady(void)
{
    using namespace loadhold;
    const double limit = Limit(); if (!limit) return 1;
    if (!scene.on.load(std::memory_order_relaxed)) return 1;
    // hitch-s1b: no world frame has set the ray view up yet (the first load of a run, from the main menu): nothing could
    // be built behind this loading screen, so it is not held. (It was held for the half second it takes to notice that
    // no present builds anything; one run in three then crashed in the game's own first-load work right after, the
    // Pipboy reset of TES::HideLoadingMenu: PipboyPlayerInfoData::DoClearSink at exe+0xc3bbf6 reading the player's
    // inventory reference. The game takes no such pause there; it does not get one from us any more.)
    if (!scene.tried || !scene.ok) return 1;
    const double now = NowMs();
    if (!s.startMs.load() || now - s.pollMs.load() > 2000) {   // a new hold
        s.startMs = now; s.pumps = 0; s.quiet = 0; s.waiting = 0; s.built0 = BuiltSoFar(); s.alive0 = cf.live.size(); s.round = false; s.pumpMs = now;
    }
    s.pollMs = now;
    const double waited = now - s.startMs.load(); const char* why = nullptr;
    const bool fast = FastOn();
    const bool isInterior = fast && IsInteriorNow();
    const bool fastExt = fast && !isInterior && extcache::FastRestoreHold();
    const double effLimit = (fast && isInterior && limit > 1.0) ? 1.0 : limit;
    const double idleCap = fast ? 100.0 : 500.0;
    const long wantQuiet = (fast && (isInterior || fastExt)) ? 1 : 3;
    if (s.quiet.load() >= wantQuiet || (fast && (isInterior || fastExt) && s.pumps.load() >= 1 && s.waiting.load() == 0 && s.pso.load() == 0)) why = "nothing left to do";
    else if (waited > effLimit * 1000) why = "the limit (F4RHI_LOADHOLD) was reached";
    else if (now - s.pumpMs.load() > idleCap) why = "no present of the loading screen has built anything";
    if (!why) return 0;
    ++s.holds; s.heldMs += waited;
    Log("load hold: the loading screen stayed %.2f s longer (%s): %ld presents built the scene, %lld structures built behind it, %zu geometries known to the caster feed (%zu before), still waiting %lld meshes and %lld pipelines; %ld holds so far, %.1f s in all",
        waited / 1000, why, s.pumps.load(), BuiltSoFar() - s.built0.load(), cf.live.size(), s.alive0, s.waiting.load(), s.pso.load(), s.holds, s.heldMs / 1000);
    if (g_frameList) { fprintf(g_frameList, "# hold %.0f ms (inside the load: the next frame time has the load and this in it, not a world frame)\n", waited); fflush(g_frameList); }   // hitch-s1b
    s.startMs = 0; s.pollMs = 0;
    extcache::ClearRestoreHold();
    return 1;
}

extern "C" __declspec(dllexport) int __cdecl F4RHI_LoadHolding(void)
{
    using namespace loadhold;
    if (!FastOn() || !Limit()) return 0;
    const double p = s.pollMs.load(std::memory_order_relaxed);
    return (p > 0.0 && NowMs() - p < 100.0) ? 1 : 0;
}
