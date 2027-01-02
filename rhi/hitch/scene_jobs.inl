// scene_jobs.inl: the ray tracing scene's work taken off the game's main thread, and kept inside a budget where it must
// stay there. Part of f4rhi.cpp (included after sun\casters.inl, before RayViewBuild). docs\port\CHANGES.md 3.12; dev notes hitches.md has the
// measurements and what each switch costs; every one is off in the code (the scene then runs exactly as before); the play configuration (options\options.h) sets F4RHI_SMOOTH=1.
//
//   F4RHI_SMOOTH=1          all of the switches marked [..] below (and the layer's F4RHI_RELEASEMS, F4RHI_PSOASYNC) at the
//                           values in brackets, unless a switch is set itself.
//   F4RHI_SCENEJOBS=N  [3]  the instance table is walked (kept or dropped) and the instance records written by the main
//                           thread and N helper threads together, inside RayViewBuild: the same records, this frame's
//                           transforms, nothing a frame late. The main thread waits for the helpers (they are done in
//                           the time one thread takes for its share).
//   F4RHI_CASTER_THREAD=1 [1] the caster feed's scan (sun\casters.inl) runs on a thread of its own. It is started by the
//                           frame's first registration (F4RHI_Geometry: the game has begun to accumulate, so its scene
//                           graph is no longer being written) and told to stop by RayViewBuild (the lights hook: after
//                           it the game's job threads may write the graph again), so it overlaps the accumulation, the
//                           depth pre-pass, decals and ambient occlusion. It shares the instance table with the frame
//                           thread under SceneFeed::lock and lets go of it between two geometries when the frame thread
//                           asks. What it registers is in this frame's build. A frame in which it did not get to run
//                           (no registration before the build) has the scan on the frame thread, as before.
//   F4RHI_SCENERING=N   [3] N sets (2 to 4) of the buffers the build writes from the CPU (mesh upload, instance
//                           descriptors, instance records), used in turn: the build no longer waits for the GPU to be
//                           through with last frame's lists, which read the last set. Resources the build lets go of
//                           are kept until the GPU has passed the lists that may name them. 64 MB of memory a set.
//   F4RHI_BLASMS=ms   [1.5] the "new meshes" part of a frame's build stops when it has taken this long (never before 4
//                           structures), on top of F4RHI_BLASRATE's count. The rest waits, nearest first if:
//   F4RHI_BLASBATCH=1   [1] no barrier between two bottom-level builds of a frame (each has its own destination and
//                           scratch range), one for all of them before the top-level build: the GPU may work on
//                           several at once. With a barrier after each, 512 small structures took the GPU about 170 ms.
//   F4RHI_BLASNEAR=1    [1] when more meshes wait than a frame builds, the ones nearest the camera are built first.
//   F4RHI_SCENEPREP=1   [1] a worker thread prepares waiting meshes (the per-triangle normals and coordinates of the
//                           rhi\rt passes, nearest first) and flattens merge-instanced shapes (the hook copies the
//                           shape's buffers and returns; the bake and the table entry are the worker's).
//   F4RHI_SWEEPMS=ms  [0.5] structures unused for 600 frames are freed over several frames, this long a frame, instead
//                           of all in the frame that finds them.
//   F4RHI_READASYNC=1   [1] mesh read-backs never wait for the GPU: the copies are recorded and the staging buffers
//                           are mapped with "do not wait" in later frames until the GPU has written them.
// Not part of F4RHI_SMOOTH (they change which instances the scene holds; with F4RHI_SCENEJOBS only):
//   F4RHI_STATICCHECK=N     an instance no view registers is looked at (still there, unmoved, shown?) every Nth frame
//                           instead of every frame (1). A hidden or moved object that nothing registers then keeps its
//                           old shadow for up to N frames.
//   F4RHI_CASTERCULL=1      shadow-direction culling of the top-level structure: an instance is listed only if its bound,
//                           swept away from the sun as far as the picture reaches, meets the view frustum, or the bound
//                           grown by F4RHI_CASTERCULL_REACH (4000 units) meets it, or it is within that reach of the
//                           camera. The instance and its structure stay in the scene: a camera turn lists it again in
//                           the same frame, with nothing to build.
// Late, never missing: a mesh whose structure is not built yet has no instance in the top-level structure (as before);
// it gets one the frame its structure is built. Nothing here drops a mesh; the delay is the queue ahead of it.
#include <deque>
#include <condition_variable>
#include <unordered_set>
static void SpaceNote(UINT64 frame);   // (f4rhi.cpp)
namespace scenejobs {

static bool g_loadPump = false, g_loadNoFeed = false; static double g_loadPumpMs = 0;   // hitch\load_hold.inl: this build runs behind the loading screen
static size_t g_waiting = 0;   // meshes the last build left for later (frame thread)
static int g_testLag = 0;      // hitch-s1b: rhi\hitch\test only (BuildOnly)

// ---- switches ---------------------------------------------------------------------------------------------------------
static double Opt(const char* name, double smooth)
{
    char e[32]; if (GetEnvironmentVariableA(name, e, sizeof e)) return atof(e);
    static const bool all = EnvIs("F4RHI_SMOOTH", "1"); return all ? smooth : 0;
}
// F4RHI_RTWORKERS=auto|N (the older name F4RHI_SCENEJOBS=N is still read): the threads that help the thread doing the work.
// auto: the machine's logical processors less eight (the game's main and render threads and its six job threads), 1 to 12.
static int AutoWorkers() { const int n = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) - 8; return n < 1 ? 1 : n > 12 ? 12 : n; }
static int Helpers()
{
    static const int v = [] {
        char e[32]; double n;
        if (GetEnvironmentVariableA("F4RHI_RTWORKERS", e, sizeof e)) n = !_stricmp(e, "auto") ? AutoWorkers() : atof(e);
        else n = Opt("F4RHI_SCENEJOBS", 3);
        return n < 1 ? 0 : n > 16 ? 16 : (int)n; }();
    return v;
}
static bool FeedThreadOn() { static const bool v = Opt("F4RHI_CASTER_THREAD", 1) >= 1; return v; }
static double BlasMs() { static const double v = [] { double b = Opt("F4RHI_BLASMS", 1.5); return b > 0 && b < 1000 ? b : 0; }(); return v; }
static bool BlasBatch() { static const bool v = Opt("F4RHI_BLASBATCH", 1) >= 1; return v; }
static bool BlasNear() { static const bool v = Opt("F4RHI_BLASNEAR", 1) >= 1; return v; }
static bool PrepOn() { static const bool v = Opt("F4RHI_SCENEPREP", 1) >= 1; return v; }
static double SweepMs() { static const double v = [] { double b = Opt("F4RHI_SWEEPMS", 0.5); return b > 0 && b < 1000 ? b : 0; }(); return v; }
// F4RHI_READMS=<ms> (1): the read-backs of one frame, new copies and finished ones, stop after this long; never before two
// copies and one finished one. 0: twelve new ones a frame with a buffer made for each, as before 2026-12-27.
static double ReadMs() { static const double v = [] { double b = Opt("F4RHI_READMS", 1.0); return b > 0 && b < 1000 ? b : 0; }(); return v; }
static bool OneCopyAFrame() { return ReadMs() > 0 && !g_loadPump; }   // (sun\lodcasters.inl)
static bool ReadAsync() { static const bool v = Opt("F4RHI_READASYNC", 1) >= 1; return v; }
static int StaticCheck() { static const int v = [] { double n = Opt("F4RHI_STATICCHECK", 0); return n < 2 ? 1 : n > 64 ? 64 : (int)n; }(); return v; }
static bool CasterCull() { static const bool v = Opt("F4RHI_CASTERCULL", 0) >= 1; return v; }
static float CullReach() { static const float v = [] { char e[32]; float r = GetEnvironmentVariableA("F4RHI_CASTERCULL_REACH", e, sizeof e) ? (float)atof(e) : 4000.f; return r >= 0 && r < 100000 ? r : 4000.f; }(); return v; }

// ---- a small pool for work the main thread waits for ------------------------------------------------------------------
// hitch-s1c: the pool is in hitch\scene_pool.h (how a chunk is handed out, and the hang it had, are written there).
}   // namespace scenejobs
#include "scene_pool.h"
namespace scenejobs {
static Pool g_pool(Helpers, Log);
static bool ParallelFor(int chunks, void (*fn)(int, void*), void* arg) { if (Helpers() < 1) return false; g_pool.Run(chunks, fn, arg); return true; }
static int Workers() { return Helpers(); }
static void PoolRest() { g_pool.Rest(); }

// ---- the caster feed on a thread of its own ---------------------------------------------------------------------------
// lock: the instance table (scene.instances) and the feed's own state, between the frame thread and the feed's thread.
// F4RHI_SCENEEARLY=1 (default; 0: as before; read again every 30 frames): once the frame's registrations are in (the first draw
// packets after them, F4RHI_GeoBegin), the feed's thread applies them and walks the instance table with the pool, while the
// main thread records the depth pass. RayViewBuild takes the result instead of doing it, and only goes over the parts again
// that something has changed since (a registration that came later, a mesh whose structure was built in between).
static bool EarlyOn()   // main thread
{
    static bool on = true; static UINT64 readAt = ~0ull; if (readAt == ~0ull || scene.frame - readAt >= 30) { readAt = scene.frame; on = !EnvIs("F4RHI_SCENEEARLY", "0"); } return on;
}
static std::atomic<bool> g_deferOn{ false };   // F4RHI_SCENEDEFER (further down); set at the present
static void RegDrop();
#pragma comment(lib, "Synchronization.lib")   // WaitOnAddress, WakeByAddressAll
static void EarlyWalk(); static void FedRun(); static void FedStop();   // (below, after the walk itself)
struct SceneFeed {
    SRWLOCK lock = SRWLOCK_INIT; HANDLE tick = nullptr, thread = nullptr; std::atomic<DWORD> id{ 0 };
    std::atomic<int> armed{ 0 }, stop{ 0 }, wanted{ 0 }, ran{ 0 }, scan{ 0 }, mayAsk{ 0 }, asked{ 0 }, walking{ 0 };   // scan: the tick is for a scan; mayAsk: F4RHI_GeoBegin may ask for the early walk; asked: it has; walking: it is under way; armed: the next registration starts the scan; stop: the frame thread is building; wanted: it wants the table now; ran: this frame's scan took place on the thread
    std::atomic<double> begun{ 0 }; long lateNone = 0; double lateGap = 0, lateMs = 0, lateSum = 0; std::atomic<long> wakes{ 0 }, wakesLong{ 0 }, wakesBusy{ 0 }; std::atomic<double> wakeSum{ 0 }, wakeWorst{ 0 }; std::atomic<long> naps{ 0 }; std::atomic<double> napSum{ 0 }, napWorst{ 0 };   // F4RHI_FEEDLATE's line: when the frame's first registration came; of the builds that came before the feed's thread: how many had no registration at all, the time from the first one to the build, the scan's cost to the frame thread
    std::atomic<long> runs{ 0 }, cut{ 0 }, onFrameThread{ 0 }, timeouts{ 0 };   // hitch-s1c: timeouts: waits for the table given up
};
static SceneFeed g_feed; static_assert(sizeof g_feed.wanted == sizeof(int), "waited on by its address");
// test ("feedtrace" in F4RHI_CONSOLE): what the feed's thread and the frame thread did, in order, over a few frames
struct FeedMarkEntry { double at; const char* what; DWORD thread; };
static FeedMarkEntry g_feedMarks[600]; static std::atomic<int> g_feedMarkCount{ 1 << 20 };
static inline void FeedMark(const char* what) { if (g_feedMarkCount.load(std::memory_order_relaxed) >= 600) return; const int k = g_feedMarkCount.fetch_add(1); if (k < 600) g_feedMarks[k] = { NowMs(), what, GetCurrentThreadId() }; }
static void FeedTraceTick() { static bool said = true; const int n = g_feedMarkCount.load(); if (n < 600) { said = false; return; } if (said) return; said = true; double t = g_feedMarks[0].at; for (int k = 0; k < 600; ++k) { Log("feedtrace %8.3f +%.3f [%lu] %s", g_feedMarks[k].at - g_feedMarks[0].at, g_feedMarks[k].at - t, g_feedMarks[k].thread, g_feedMarks[k].what); t = g_feedMarks[k].at; } }
static inline void FeedGiven() { g_feed.wanted.store(0); WakeByAddressAll(&g_feed.wanted); }   // the frame thread has the table (or gave up): FeedBreath may ask for it again
// hitch-s1c: the table's lock for a thread that must not wait for good: tried, then yields, then 1 ms sleeps, for at most
// `ms`. False: the feed's thread has not let go (it is held up inside a geometry's read or a pool pass); the caller
// goes on without the table (the frame keeps the last scene) and a line is logged.
static bool FeedLockFor(DWORD ms, const char* who)
{
    if (TryAcquireSRWLockExclusive(&g_feed.lock)) return true;
    for (int n = 0; n < 4000; ++n) { YieldProcessor(); if ((n & 15) == 15 && TryAcquireSRWLockExclusive(&g_feed.lock)) return true; }
    const ULONGLONG t0 = GetTickCount64();
    for (int n = 0;; ++n) {
        if (TryAcquireSRWLockExclusive(&g_feed.lock)) return true;
        const ULONGLONG waited = GetTickCount64() - t0; if (waited >= ms) break;
        if (waited < 20) SwitchToThread(); else Sleep(1);
    }
    const long k = g_feed.timeouts.fetch_add(1);
    if (k < 20 || k % 600 == 0) Log("caster feed: %s waited %lu ms for the instance table and went on without it (%ld times so far): the feed's thread is held up; this frame keeps the last scene", who, (unsigned long)ms, k + 1);
    return false;
}
static DWORD WINAPI FeedThread(void*)
{
    g_feed.id = GetCurrentThreadId();
    for (;;) {
        FeedMark("feed: waits"); WaitForSingleObject(g_feed.tick, INFINITE); FeedMark("feed: wakes"); const double begun = g_feed.begun.load(std::memory_order_relaxed), woke = begun > 0 && g_feed.scan.load(std::memory_order_relaxed) ? NowMs() - begun : -1;
        AcquireSRWLockExclusive(&g_feed.lock);
        if (woke >= 0) { ++g_feed.wakes; g_feed.wakeSum.store(g_feed.wakeSum.load() + woke); if (woke > g_feed.wakeWorst.load()) g_feed.wakeWorst.store(woke); if (woke > 0.3) ++g_feed.wakesLong; if (NowMs() - begun - woke > 0.1) ++g_feed.wakesBusy; }
        if (!g_feed.stop.load() && g_feed.scan.exchange(0)) { g_feed.ran = 1; FeedMark("feed: scan"); CasterFeed(); FeedMark(g_feed.stop.load() ? "feed: scan stopped" : g_feed.asked.load() ? "feed: scan left for the walk" : "feed: scan done"); ++g_feed.runs; if (g_feed.stop.load() || g_feed.asked.load()) ++g_feed.cut; }   // (woken too late, the build already under way: the frame thread does this frame's scan itself)
        if (g_feed.asked.exchange(0) && !g_feed.stop.load() && g_feed.ran.load()) { g_feed.walking.store(1); FeedMark("feed: early walk"); EarlyWalk(); FeedMark("feed: early walk done"); g_feed.walking.store(0); if (!g_feed.stop.load()) CasterFeed(true); }   // F4RHI_SCENEEARLY
        FedRun();   // F4RHI_FEEDLATE
        ReleaseSRWLockExclusive(&g_feed.lock);
    }
}
// F4RHI_Frame (each present): the frame's first registration may start the scan.
static void FeedArm()
{
    if (!FeedThreadOn() || !CasterFeedOn()) return;
    if (!g_feed.thread) { g_feed.tick = CreateEventA(nullptr, FALSE, FALSE, nullptr); g_feed.thread = CreateThread(nullptr, 0, FeedThread, nullptr, 0, nullptr); Log("caster feed: the scan runs on a thread of its own, between the frame's first registration and the scene build (F4RHI_CASTER_THREAD)"); }
    // hitch-s1b: the present ends the feed's window. A frame without a scene build (nothing stopped the scan) would let it
    // read the scene graph while the game's update changes it: the scan is told to stop and waited for (it lets go between
    // two geometries; a read-ahead run in flight is a fraction of a millisecond).
    FedStop();
    if (g_feed.ran.load(std::memory_order_relaxed) || !g_feed.stop.load(std::memory_order_relaxed)) {
        g_feed.armed.store(0); g_feed.mayAsk.store(0); g_feed.stop.store(1); g_feed.wanted.store(1);
        const bool got = FeedLockFor(2000, "the present");   // hitch-s1c: was a wait without end
        FeedGiven(); if (got) { RegDrop(); ReleaseSRWLockExclusive(&g_feed.lock); }
    }
    { static UINT64 readAt = ~0ull; static bool on = false; if (readAt == ~0ull || scene.frame - readAt >= 30) { readAt = scene.frame; on = !EnvIs("F4RHI_SCENEDEFER", "0") && Helpers() > 0 && LifeGuardOn(); } g_deferOn.store(on && EarlyOn() && scene.on.load(std::memory_order_relaxed)); }
    FeedMark("present: armed"); FeedTraceTick(); g_feed.armed.store(1, std::memory_order_release);
}
// F4RHI_Geometry, any thread: one load when not armed.
static inline void FeedFirstRegistration()
{
    if (!g_feed.armed.load(std::memory_order_relaxed) || !g_feed.armed.exchange(0)) return;
    FeedMark("first registration"); g_feed.begun.store(NowMs(), std::memory_order_relaxed); g_feed.asked.store(0); g_feed.scan.store(1); g_feed.stop.store(0); g_feed.mayAsk.store(1, std::memory_order_release); SetEvent(g_feed.tick);
}
// F4RHI_GeoBegin, main thread: one load unless the frame's registrations have just begun. Should some come after this, the build finds them.
static inline void EarlyAsk()
{
    if (!g_feed.mayAsk.load(std::memory_order_relaxed) || !g_feed.mayAsk.exchange(0)) return;
    if (EarlyOn() && Helpers() > 0) { FeedMark("early walk asked"); g_feed.asked.store(1); SetEvent(g_feed.tick); }
}
static bool FeedOnOwnThread() { return GetCurrentThreadId() == g_feed.id.load(std::memory_order_relaxed); }
// Called by the feed's loops (sun\casters.inl) between two geometries: the table is handed to the frame thread when it
// wants it. True: the frame thread is building, the scan is to stop where it is (it goes on from there next frame).
static bool FeedBreath()
{
    if (!FeedOnOwnThread()) return false;
    if (g_feed.wanted.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_feed.lock);
        const ULONGLONG t0 = GetTickCount64();   // hitch-s1c: the frame thread takes the lock and clears `wanted` in microseconds; should it not, the lock itself is waited for (a wait, not a spin)
        bool napped = false; const double nap0 = NowMs();
        for (int n = 0; g_feed.wanted.load(std::memory_order_acquire); ++n) {
            if (n < 256) { SwitchToThread(); continue; }
            napped = true; int one = 1; WaitOnAddress(&g_feed.wanted, &one, sizeof one, 100);   // (FeedGiven wakes it. A Sleep(1) here lasted up to 15 ms, the system's timer step, and the thread missed the next frame or two)
            if (GetTickCount64() - t0 > 2000) break; }
        if (napped) { ++g_feed.naps; const double took = NowMs() - nap0; g_feed.napSum.store(g_feed.napSum.load() + took); if (took > g_feed.napWorst.load()) g_feed.napWorst.store(took); }
        AcquireSRWLockExclusive(&g_feed.lock);
    }
    return g_feed.stop.load(std::memory_order_acquire) != 0 || g_feed.asked.load(std::memory_order_relaxed) != 0;
}
// RayViewBuild: the instance table is the frame thread's from here until Release. ScanHere: the scan did not run on its
// thread this frame, the frame thread has to.
struct TableHold {
    bool on, scanHere = true, got = true;   // hitch-s1c: got false: the feed's thread did not let go within 2 s, the caller builds nothing this frame
    explicit TableHold(bool mayGiveUp = false) : on(FeedThreadOn() && g_feed.thread)
    {
        if (!on) return; FeedMark("build: wants the table");
        g_feed.armed.store(0); g_feed.mayAsk.store(0); g_feed.stop.store(1); g_feed.wanted.store(1);
        if (!TryAcquireSRWLockExclusive(&g_feed.lock)) { hitch::Scope w(hitch::kLockScene);
            // F4RHI_SCENEEARLY: the walk (or a read-ahead of the scan) is not through yet: this thread takes chunks of it too
            bool have = false; for (int n = 0; !have && (n < 2000 || (n < 200000 && g_feed.walking.load(std::memory_order_acquire))); ++n) { g_pool.Work(); have = TryAcquireSRWLockExclusive(&g_feed.lock) != 0; if (!have) YieldProcessor(); }
            if (have) {} else
            if (!mayGiveUp) AcquireSRWLockExclusive(&g_feed.lock);
            else if (!FeedLockFor(2000, "the scene build")) { FeedGiven(); got = false; on = false; return; } }
        FeedGiven(); scanHere = !g_feed.ran.exchange(0); const double begun = g_feed.begun.exchange(0, std::memory_order_relaxed); FeedMark(scanHere ? "build: has it, SCANS ITSELF" : "build: has it"); if (scanHere) { ++g_feed.onFrameThread; if (begun > 0) g_feed.lateGap += NowMs() - begun; else ++g_feed.lateNone; }
    }
    void Release() { if (on) { FeedMark("build: lets the table go"); ReleaseSRWLockExclusive(&g_feed.lock); on = false; } }
    ~TableHold() { Release(); }
};

// ---- the buffers the build writes, in turn (F4RHI_SCENERING) ----------------------------------------------------------
static int RingSize() { static const int v = [] { double n = Opt("F4RHI_SCENERING", 3); return n < 2 ? 0 : n > 4 ? 4 : (int)n; }(); return v; }
struct RingSet { ComPtr<ID3D12Resource> upload, instanceBuffer, infoBuffer, instBuffer; unsigned char* uploadAt = nullptr; D3D12_RAYTRACING_INSTANCE_DESC* instanceAt = nullptr; UINT* infoAt = nullptr; rtp::Instance* instAt = nullptr; UINT instanceCapacity = 0; UINT64 fence = 0; bool made = false; };
static RingSet g_ring[4]; static int g_ringNow = -1; static long g_ringWaits = 0, g_ringTaken = 0;
// RayViewBuild, first thing. True: the scene's buffers are a set no list of ours still reads, nothing to wait for.
// False (the switch is off, or a set could not be made): the caller waits for last frame's lists, as before.
static bool RingTake()
{
    const int n = RingSize(); if (!n || !scene.upload) return false;
    g_sceneRingOn = true;
    const UINT64 done = g.fence12->GetCompletedValue();
    for (size_t k = 0; k < g_sceneRetired.size();) { if (g_sceneRetired[k].first <= done) { /* hitch-s1b: (the one place they are released: after their fence, by this test) */ g_sceneRetired[k] = std::move(g_sceneRetired.back()); g_sceneRetired.pop_back(); } else ++k; }
    if (g_ringNow < 0) g_ringNow = 0;
    RingSet& cur = g_ring[g_ringNow];   // the set the last build wrote: every list that reads it has been submitted by now
    cur.upload = scene.upload; cur.uploadAt = scene.uploadAt; cur.instanceBuffer = scene.instanceBuffer; cur.instanceAt = scene.instanceAt; cur.infoBuffer = scene.infoBuffer; cur.infoAt = scene.infoAt;
    cur.instBuffer = scene.instBuffer; cur.instAt = scene.instAt; cur.instanceCapacity = scene.instanceCapacity; cur.fence = g.fenceValue + 1 /* hitch-s1b: and the list being recorded, should it name the set (was g.fenceValue) */; cur.made = true;
    int pick = -1;
    for (int k = 1; k < n && pick < 0; ++k) { const int i = (g_ringNow + k) % n; if (!g_ring[i].made || g_ring[i].fence <= done) pick = i; }
    if (pick < 0) { pick = (g_ringNow + 1) % n; WaitForD3D12(g_ring[pick].fence); ++g_ringWaits; }   // the GPU is n - 1 frames behind
    RingSet& s = g_ring[pick];
    if (!s.made) {
        if (FAILED(Buffer12(kSceneUploadSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, s.upload)) || FAILED(s.upload->Map(0, nullptr, reinterpret_cast<void**>(&s.uploadAt)))) { s = RingSet(); return false; }
        s.made = true;
    }
    scene.upload = s.upload; scene.uploadAt = s.uploadAt; scene.instanceBuffer = s.instanceBuffer; scene.instanceAt = s.instanceAt; scene.infoBuffer = s.infoBuffer; scene.infoAt = s.infoAt;
    scene.instBuffer = s.instBuffer; scene.instAt = s.instAt; scene.instanceCapacity = s.instanceCapacity;
    g_ringNow = pick; ++g_ringTaken; return true;
}

// ---- shadow-direction culling (F4RHI_CASTERCULL) ----------------------------------------------------------------------
// The frustum in the camera-relative space the instances are written in: four side planes and the far plane, from the
// pass's clip-to-world matrix (no near plane: nothing is culled for being near). `far_`: the farthest corner's distance.
struct CullView { bool on = false; float plane[5][4] = {}, far_ = 0, toSun[3] = {}, reach = 0; bool sun = false; };
static bool MakeCullView(const RayViewArgs& a, CullView* v)
{
    float p[2][4][3]; static const float ndc[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } }; const float* m = a.clipToWorld;
    for (int k = 0; k < 2; ++k) for (int c = 0; c < 4; ++c) {
        const float clip[4] = { ndc[c][0], ndc[c][1], k ? 1.0f : 0.5f, 1 }; float w = 0, o[3];
        for (int r = 0; r < 4; ++r) { float s = 0; for (int q = 0; q < 4; ++q) s += m[r * 4 + q] * clip[q]; if (r < 3) o[r] = s; else w = s; }
        if (!(fabsf(w) > 1e-20f)) return false; for (int r = 0; r < 3; ++r) { p[k][c][r] = o[r] / w; if (!(fabsf(p[k][c][r]) < 1e9f)) return false; }
    }
    float mid[3] = {}; for (int k = 0; k < 2; ++k) for (int c = 0; c < 4; ++c) for (int r = 0; r < 3; ++r) mid[r] += p[k][c][r] / 8;
    auto make = [&](const float* x, const float* y, const float* z, float* out) {
        const float u[3] = { y[0] - x[0], y[1] - x[1], y[2] - x[2] }, w[3] = { z[0] - x[0], z[1] - x[1], z[2] - x[2] };
        float n[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] }; const float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (!(len > 0)) return false;
        for (float& f : n) f /= len; float d = -(n[0] * x[0] + n[1] * x[1] + n[2] * x[2]);
        if (n[0] * mid[0] + n[1] * mid[1] + n[2] * mid[2] + d < 0) { for (float& f : n) f = -f; d = -d; }   // inside is positive
        out[0] = n[0]; out[1] = n[1]; out[2] = n[2]; out[3] = d; return true; };
    for (int c = 0; c < 4; ++c) if (!make(p[0][c], p[0][(c + 1) & 3], p[1][c], v->plane[c])) return false;
    if (!make(p[1][0], p[1][1], p[1][2], v->plane[4])) return false;
    v->far_ = 0; for (int c = 0; c < 4; ++c) v->far_ = std::max(v->far_, sqrtf(p[1][c][0] * p[1][c][0] + p[1][c][1] * p[1][c][1] + p[1][c][2] * p[1][c][2]));
    const float sl = sqrtf(a.toSun[0] * a.toSun[0] + a.toSun[1] * a.toSun[1] + a.toSun[2] * a.toSun[2]); v->sun = sl > 0.5f; for (int r = 0; r < 3; ++r) v->toSun[r] = v->sun ? a.toSun[r] / sl : 0;
    v->reach = CullReach(); v->on = true; return true;
}
// Is a sphere (centre c, radius r, in the view's space) needed? Conservative: a plane test per plane, so some that are not
// needed are kept; none that is needed is dropped.
//   - near the camera, or within `reach` of the frustum: needed by rays that start at a visible point and are no longer
//     than `reach` (local lights, ambient occlusion, one-bounce indirect light);
//   - the sun: a visible point p (inside the frustum, no farther than far_) is shadowed by it only if p = c' - t toSun
//     for a point c' of the sphere and t >= 0. |p - c'| <= far_ + |c| + r, so the segment from c to c - L toSun with
//     L = far_ + |c| + r, grown by r, holds every such p: if that capsule is wholly outside one plane, no such p exists.
static bool CullNeeded(const CullView& v, const float* c, float r)
{
    const float dist = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    if (dist - r < v.reach) return true;
    bool near_ = true; for (int k = 0; k < 5 && near_; ++k) if (v.plane[k][0] * c[0] + v.plane[k][1] * c[1] + v.plane[k][2] * c[2] + v.plane[k][3] < -(r + v.reach)) near_ = false;
    if (near_) return true;
    if (!v.sun) return false;
    const float L = v.far_ + dist + r, e[3] = { c[0] - v.toSun[0] * L, c[1] - v.toSun[1] * L, c[2] - v.toSun[2] * L };
    for (int k = 0; k < 5; ++k) {
        const float a0 = v.plane[k][0] * c[0] + v.plane[k][1] * c[1] + v.plane[k][2] * c[2] + v.plane[k][3], a1 = v.plane[k][0] * e[0] + v.plane[k][1] * e[1] + v.plane[k][2] * e[2] + v.plane[k][3];
        if (a0 < -r && a1 < -r) return false;
    }
    return true;
}
// A mesh's bound in its own space (centre, radius), from the positions its structure is built from. Radius 0: unknown.
static void MeshBound(const MeshCpu& m, float* out)
{
    out[0] = out[1] = out[2] = out[3] = 0; if (!m.stride || !m.key.vertices) return;
    const bool full = m.format == DXGI_FORMAT_R32G32B32_FLOAT; const size_t take = full ? 12 : 6; if ((size_t)m.stride * (m.key.vertices - 1) + take > m.positions.size()) return;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (UINT i = 0; i < m.key.vertices; ++i) {
        const unsigned char* s = m.positions.data() + (size_t)i * m.stride; float p[3];
        if (full) memcpy(p, s, 12); else { unsigned short h[3]; memcpy(h, s, 6); p[0] = HalfToFloat(h[0]); p[1] = HalfToFloat(h[1]); p[2] = HalfToFloat(h[2]); }
        for (int r = 0; r < 3; ++r) { if (p[r] < lo[r]) lo[r] = p[r]; if (p[r] > hi[r]) hi[r] = p[r]; }
    }
    float d2 = 0; for (int r = 0; r < 3; ++r) { out[r] = (lo[r] + hi[r]) / 2; const float h = (hi[r] - lo[r]) / 2; d2 += h * h; }
    out[3] = sqrtf(d2) + 1e-3f; if (!(out[3] < 1e9f)) out[3] = 0;
}

// ---- instance records by several threads ------------------------------------------------------------------------------
// The walk of the instance table and the records RayViewBuild writes for it, as one pass over the table in chunks.
// THE RULES HERE ARE A COPY of RayViewBuild's two loops ("kept a few frames ..." and "this frame's instances -> the
// top-level structure"): a change to either there has to be made here as well. F4RHI_HitchTest op 3 compares the two
// paths' output record by record (rhi\hitch\test).
// F4RHI_BLINKLOG=1 (a diagnostic, off): every object that leaves the top-level structure and is back in it within 600 frames, i.e. whose
// shadow, reflection and bounced light go out and come on again. An object is known by its place and vertex count, so one that the game
// made anew at the same place counts too. f4rhi_blink.csv: the second of the played walk, frames away, why it left, how far, how large.
static bool BlinkOn() { static const bool v = EnvIs("F4RHI_BLINKLOG", "1"); return v; }
static const char* const kBlinkWhy[12] = { "in", "beyond range", "destroyed", "detached", "hidden", "another mesh", "moved", "never kept", "no depth hint", "bad transform", "no structure", "culled" };
struct BlinkSee { UINT64 key; const void* g; float at[3], radius; UINT vertices; unsigned char why; bool caster; };
static void BlinkAdd(std::vector<BlinkSee>& v, const void* g0, const SceneInstance& i, int why)
{
    BlinkSee b; b.g = g0; memcpy(b.at, &i.xf[12], 12); b.radius = i.radius; b.vertices = i.key.vertices; b.why = (unsigned char)why; b.caster = i.caster;
    UINT64 h = 1469598103934665603ull; for (int k = 0; k < 3; ++k) h = (h ^ (UINT)(int)floorf(b.at[k] + 0.5f)) * 1099511628211ull; b.key = (h ^ b.vertices) * 1099511628211ull; v.push_back(b);
}
static void BlinkMerge(const std::vector<BlinkSee>& v)   // frame thread, the instance table held
{
    struct Rec { UINT64 in = 0; unsigned char why = 0; }; static std::unordered_map<UINT64, Rec> seen; static FILE* f = nullptr; static long back = 0, byWhy[12] = {}, byGap[5] = {};
    if (!f && !fopen_s(&f, "f4rhi_blink.csv", "wb") && f) fprintf(f, "second,frame,away,why,distance,radius,caster,vertices,x,y,z,name\n");
    LifeRead life; const UINT64 now = scene.frame;
    for (const BlinkSee& b : v) { if (!b.why) continue; auto it = seen.find(b.key); if (it != seen.end() && it->second.in != now) it->second.why = b.why; }
    for (const BlinkSee& b : v) { if (b.why) continue; Rec& r = seen[b.key];
        if (r.in && r.in + 1 < now && r.in + 600 >= now) { const UINT64 away = now - r.in - 1; ++back; ++byWhy[r.why]; ++byGap[away <= 2 ? 0 : away <= 8 ? 1 : away <= 30 ? 2 : away <= 120 ? 3 : 4];
            if (f) { char name[48] = ""; if (!LifeDead(b.g)) ReadName(static_cast<const char*>(b.g), name, sizeof name); for (char* c = name; *c; ++c) if (*c == ',') *c = ';'; const float d[3] = { b.at[0] - g_cameraPos[0], b.at[1] - g_cameraPos[1], b.at[2] - g_cameraPos[2] };
                fprintf(f, "%.3f,%llu,%llu,%s,%.0f,%.0f,%d,%u,%.0f,%.0f,%.0f,%s\n", g_pathSecond, now, away, kBlinkWhy[r.why], sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), b.radius, b.caster ? 1 : 0, b.vertices, b.at[0], b.at[1], b.at[2], name); } }
        r.in = now; r.why = 0; }
    if (now % 600 == 0) { if (f) fflush(f); for (auto it = seen.begin(); it != seen.end();) if (it->second.in + 600 < now) it = seen.erase(it); else ++it; char s[400]; int n = 0; for (int k = 0; k < 12; ++k) if (byWhy[k]) n += snprintf(s + n, sizeof s - n, " %s %ld", k ? kBlinkWhy[k] : "gone from the table", byWhy[k]);
        Log("blink log: %ld objects left the ray scene and came back (away 1-2 frames %ld, 3-8 %ld, 9-30 %ld, 31-120 %ld, longer %ld);%s", back, byGap[0], byGap[1], byGap[2], byGap[3], byGap[4], n ? s : ""); back = 0; memset(byWhy, 0, sizeof byWhy); memset(byGap, 0, sizeof byGap); }
}
struct FillOut {
    std::vector<BlinkSee> see;   // F4RHI_BLINKLOG
    std::vector<const void*> drop; std::vector<D3D12_RAYTRACING_INSTANCE_DESC> desc; std::vector<rtp::Instance> rec; std::vector<UINT> info;
    long persisted = 0, cut = 0, glass = 0, emit = 0, table = 0, thin = 0, listed = 0, culled = 0, unchecked = 0; unsigned long long why[2][7] = {}; UINT base = 0;
    std::vector<MeshKey> missed;   // instances whose mesh has no structure yet (F4RHI_SCENEEARLY)
    std::vector<EmissiveShape> glow;   // the kept instances that give off light (the light classes: f4rhi.cpp, lcls.glow)
};
struct FillJob {
    // a chunk is a run of the instance table's buckets (no list of the instances is made first)
    size_t buckets = 0, perChunk = 1; std::vector<FillOut> out; const RayViewArgs* a = nullptr; bool persist = true, records = false, infos = false; float rtAlbedo = 0.5f, rtEmissive = 1; int chunk = 512, every = 1; CullView cull; bool geoCheck = true; int transmit = 0; float thinShare = 0; UINT64 frame = 0; int chunks = 0; const RayViewArgs* late = nullptr; std::vector<int> again;   // transmit, thinShare: F4RHI_RTTRANSMIT and its _STRENGTH, read on the frame thread
};
static long long g_culled = 0, g_cullSeen = 0, g_unchecked = 0;
static bool g_fillGlow = false; static float g_fillEmitMin = 0;   // the light classes are on: which kept instances glow (RayViewBuild's first loop collects the same); set by WalkAndFill before its chunks run
static void FillChunk(int c, void* p)
{
    FillJob& j = *static_cast<FillJob*>(p); FillOut& o = j.out[c]; const UINT64 frame = j.frame;   // the frame the scene is built for (frame; one more in the early walk)
    const size_t from = (size_t)c * j.perChunk, to = std::min(j.buckets, from + j.perChunk);
    o.drop.clear(); o.desc.clear(); o.rec.clear(); o.info.clear(); o.glow.clear(); o.see.clear(); o.missed.clear(); const bool blink = BlinkOn(); o.persisted = o.cut = o.glass = o.emit = o.table = o.thin = o.listed = o.culled = o.unchecked = 0; memset(o.why, 0, sizeof o.why);
    LifeHot life;   // hitch-s1b: no geometry is destroyed while this chunk looks at it (sun\casters.inl, the invariant)
    for (size_t bucket = from; bucket < to; ++bucket) for (auto at = scene.instances.begin(bucket), end = scene.instances.end(bucket); at != end; ++at) {
        const void* const geometry = at->first; const SceneInstance& i = at->second;
        // -- kept or dropped (RayViewBuild, first loop) --
        bool keep = i.lastSeen + 4 >= frame; int left = 7;
        if (!keep && j.persist && i.vtable) {
            float d[3] = { i.xf[12] - g_cameraPos[0], i.xf[13] - g_cameraPos[1], i.xf[14] - g_cameraPos[2] };
            const bool hold = SceneHold(i, frame); float reach = i.caster ? cf.range : 6000.f; if (hold && reach < kHoldReach) reach = kHoldReach;   // F4RHI_SCENEHOLD (f4rhi.cpp)
            const bool near_ = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < reach * reach;
            const bool look = j.every <= 1 || (i.id + frame) % (UINT64)j.every == 0;   // F4RHI_STATICCHECK: its turn?
            int why = !near_ ? 1 : life.Dead(geometry) ? 2 /* hitch-s1b: destroyed, its event not read yet */ : look ? GeometryWhyNot(geometry, i.vtable, i.xf, i.key.shape) : 0; if (why == 0 || why == 6) { const int above = KeepAbove(geometry, i, frame); if (above && !(above == 4 && hold)) why = above; }   // F4RHI_KEEPABOVE (f4rhi.cpp)
            keep = why == 0 || (why == 6 && MovedKeep(geometry, at->second)); if (near_ && !look) ++o.unchecked;   // (MovedKeep: f4rhi.cpp; this chunk alone touches the bucket)
            if (keep) ++o.persisted; else { ++o.why[i.caster ? 1 : 0][why]; left = why; }
        } else if (!keep) ++o.why[i.caster ? 1 : 0][0];
        if (!keep) { if (blink) BlinkAdd(o.see, geometry, i, left); o.drop.push_back(geometry); continue; }
        ++o.listed;
        if (SceneSkip(geometry, i)) continue;   // F4RHI_SCENE_SKIP (a diagnostic; nothing when unset)
        // (every kept instance, as RayViewBuild's first loop: before anything below leaves one out of the records. Only the
        // table's own copy is read, no game memory.)
        if (g_fillGlow && 0.2126f * i.emissive[0] + 0.7152f * i.emissive[1] + 0.0722f * i.emissive[2] > g_fillEmitMin) o.glow.push_back({ { i.xf[12], i.xf[13], i.xf[14] }, i.radius, geometry });
        // -- its records (RayViewBuild, second loop) --
        if (scene.depthWritersOnly && !i.glass && !i.caster && !(i.hints & (3u << 25)) && !(i.depthHintAt && frame + 1 - i.depthHintAt <= 8)) { if (blink) BlinkAdd(o.see, geometry, i, 8); continue; }
        if (j.geoCheck && !XfSane(i.xf)) { ++g_geoRejected[3]; if (blink) BlinkAdd(o.see, geometry, i, 9); continue; }   // hitch-s1b: F4RHI_GEOCHECK, as RayViewBuild
        auto it = scene.blas.find(i.key);
        if (it == scene.blas.end()) { if (blink) BlinkAdd(o.see, geometry, i, 10); if (!j.a) o.missed.push_back(i.key); continue; }
        it->second.lastSeen = frame;   // (several threads may write the same number to the same mesh)
        const float* xf = i.xf; float s = xf[15];
        D3D12_RAYTRACING_INSTANCE_DESC d = {};
        for (int r = 0; r < 3; ++r) {
            for (int cc = 0; cc < 3; ++cc) d.Transform[r][cc] = (scene.transposeRotation ? xf[cc * 4 + r] : xf[r * 4 + cc]) * s;
            d.Transform[r][3] = xf[12 + r] - (j.a && scene.usePosAdjust ? j.a->posAdjust[r] : 0);   // (the early walk does not know this frame's PosAdjust yet: CopyChunk takes it off)
        }
        if (SunLineOn()) {   // F4RHI_SUNLINE_LOG=1 (a diagnostic; nothing when unset)
            static const float none[4] = { 0, 0, 0, 0 }; const bool has = it->second.bound[3] > 0; const float nb[4] = { 0, 0, 0, i.radius > 0 ? i.radius : 1e5f };   // (no bound of the mesh: the object's origin and radius; neither: taken as huge, so that it is listed)
            const float* b = has ? it->second.bound : nb; float wc[3]; float sc = 0; (void)none;
            for (int r = 0; r < 3; ++r) { wc[r] = d.Transform[r][0] * b[0] + d.Transform[r][1] * b[1] + d.Transform[r][2] * b[2] + d.Transform[r][3] - (scene.usePosAdjust ? 0 : g_cameraPos[r]); const float l = sqrtf(d.Transform[0][r] * d.Transform[0][r] + d.Transform[1][r] * d.Transform[1][r] + d.Transform[2][r] * d.Transform[2][r]); if (l > sc) sc = l; }
            SunLineSee(geometry, i, frame, j.a->toSun, wc, b[3] * sc, it->second.address, &d.Transform[0][0]);
        }
        if (j.cull.on && it->second.bound[3] > 0) {   // F4RHI_CASTERCULL: the mesh's bound through the instance's transform; the structure stays in use (lastSeen above) either way
            const float* b = it->second.bound; float wc[3]; float sc = 0;
            for (int r = 0; r < 3; ++r) { wc[r] = d.Transform[r][0] * b[0] + d.Transform[r][1] * b[1] + d.Transform[r][2] * b[2] + d.Transform[r][3]; const float l = sqrtf(d.Transform[0][r] * d.Transform[0][r] + d.Transform[1][r] * d.Transform[1][r] + d.Transform[2][r] * d.Transform[2][r]); if (l > sc) sc = l; }
            if (!CullNeeded(j.cull, wc, b[3] * sc)) { ++o.culled; if (blink) BlinkAdd(o.see, geometry, i, 11); continue; }
        }
        if (blink) BlinkAdd(o.see, geometry, i, 0);
        d.InstanceMask = !g_playerGeoms.empty() && g_playerGeoms.count(geometry) ? rtp::MASK_PLAYERBODY : g_pipTagNow && !life.Dead(geometry) && PipboyOwn(geometry, &i.xf[12]) ? rtp::MASK_PLAYER /* F4RHI_PIPBOYSHADOW, as RayViewBuild */ : !g_lodGeoms.empty() && g_lodGeoms.count(geometry) ? rtp::MASK_LOD : 0xff; d.InstanceID = i.id & 0xffffff; d.AccelerationStructure = it->second.address;   // (as RayViewBuild: the player's own body in first person)
        const bool lodCut = d.InstanceMask == rtp::MASK_LOD && i.alphaRef > 0;   // F4RHI_LODCASTERS_TREES=1 (as RayViewBuild): cut out by the LOD atlas copy, or not in the scene
        if (lodCut) { if (!j.records || !g_lodAlpha.ready.load(std::memory_order_relaxed) || it->second.attrBase == ~0u || !it->second.attrUv) { ++g_lodCutSkipped; continue; } d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE; }
        const UINT tile = i.tile; UINT info[4] = {};
        if (tile && scene.cutouts && it->second.uvBase != ~0u && scene.tileReady[tile - 1] && j.infos && !(SceneDiag() & 1)) {
            const UINT across = kAtlasSize / kTileSize; info[0] = it->second.uvBase; info[1] = ((tile - 1) % across * kTileSize) | ((tile - 1) / across * kTileSize) << 16;
            memcpy(&info[2], &i.alphaRef, 4); info[3] = it->second.uvPre ? 1u : 0u;
            d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE; ++o.cut;
        }
        if (i.glass) { d.InstanceMask = 0x04; d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE; ++o.glass; }
        if (j.records) {
            rtp::Instance rec = {}; rec.attrBase = it->second.attrBase; rec.tex = ~0u; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = j.rtAlbedo;
            if (i.glass) { rec.flags = rtp::INST_GLASS; rec.alphaRef = i.alphaRef; memcpy(rec.albedo, i.tint, sizeof rec.albedo); }
            else if (lodCut) { rec.flags = rtp::INST_CUTOUT | rtp::INST_UV; rec.tex = 2; rec.alphaRef = i.alphaRef; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = 1; rec.uvRect[2] = rec.uvRect[3] = 1; }
            else if (d.Flags & D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE) {
                if (it->second.attrBase != ~0u && it->second.attrUv) {
                    const float across = (float)(kAtlasSize / kTileSize), tx = (float)((tile - 1) % (kAtlasSize / kTileSize)), ty = (float)((tile - 1) / (kAtlasSize / kTileSize));
                    rec.flags = rtp::INST_CUTOUT | rtp::INST_UV | (it->second.attrPre ? rtp::INST_VALPHA : 0); rec.tex = 0; rec.alphaRef = i.alphaRef; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = 1;
                    rec.uvRect[0] = tx / across; rec.uvRect[1] = ty / across; rec.uvRect[2] = rec.uvRect[3] = 1 / across;
                }
            } else if (it->second.attrUv) rec.flags = rtp::INST_UV;
            if (!i.glass) {
                auto ready = [](UINT e) { return e && e <= kTableEntries && !scene.colorReady.empty() && scene.colorReady[e - 1]; };
                if (rec.tex == ~0u && ready(i.color)) { rec.tex = 1; rec.albedo[0] = rec.albedo[1] = rec.albedo[2] = 1; ++o.table;
                    rec.uvRect[0] = ((i.color - 1) % kTableSize + 0.5f) / kTableSize; rec.uvRect[1] = ((i.color - 1) / kTableSize + 0.5f) / kTableSize; rec.uvRect[2] = rec.uvRect[3] = 0; }
                if (i.flags >> 36 & 1) rec.flags |= rtp::INST_TWOSIDED;
                if (j.rtEmissive > 0 && (i.emissive[0] > 0 || i.emissive[1] > 0 || i.emissive[2] > 0) && (!i.glow || ready(i.glow))) {
                    for (int e = 0; e < 3; ++e) rec.emissive[e] = i.emissive[e] * j.rtEmissive;
                    if (i.glow) rec.glow = 1 + ((i.glow - 1) % kTableSize | (i.glow - 1) / kTableSize << 8);
                    if (EmissiveLit(i.id)) rec.flags |= rtp::INST_NOGLOW;   // F4RHI_EMISSIVE_LIGHTS, as RayViewBuild
                    ++o.emit;
                }
                if (j.transmit) {   // light through thin things (F4RHI_RTTRANSMIT): the rules of f4rhi.cpp's own loop (RayViewBuild), which this one stands in for
                    const bool foliage = (rec.flags & rtp::INST_CUTOUT) && ((i.flags >> 61 & 1) || i.backLight > 0);
                    const bool sheet = j.transmit == 2 && !d.Flags && j.infos && i.backLight > 0 && (i.flags >> 36 & 1) && !(i.flags & (1ull << 10 | 1ull << 18 | 1ull << 21));
                    if (sheet) d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE;   // (its cut-out record, info, is all zero: solid everywhere)
                    if (foliage || sheet) { rec.flags |= rtp::INST_THIN | (foliage ? rtp::INST_THIN_TRI : 0); rec.thin = j.thinShare; ++o.thin; }
                }
            }
            o.rec.push_back(rec);
        }
        if (j.infos) o.info.insert(o.info.end(), info, info + 4);
        o.desc.push_back(d);
    }
}
static void CopyChunk(int c, void* p)
{
    FillJob& j = *static_cast<FillJob*>(p); FillOut& o = j.out[c]; if (o.desc.empty()) return;
    if (j.late && scene.usePosAdjust) for (D3D12_RAYTRACING_INSTANCE_DESC& d : o.desc) for (int r = 0; r < 3; ++r) d.Transform[r][3] -= j.late->posAdjust[r];   // F4RHI_SCENEEARLY: into the frame's camera-relative space
    memcpy(&scene.instanceAt[o.base], o.desc.data(), o.desc.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
    if (j.records) memcpy(&scene.instAt[o.base], o.rec.data(), o.rec.size() * sizeof(rtp::Instance));
    if (j.infos) memcpy(scene.infoAt + (size_t)o.base * 4, o.info.data(), o.info.size() * 4);
}
// In place of RayViewBuild's two loops. Returns the number of records written; `listed` gets the instances kept. The
// caller holds the instance table (TableHold) and has made the buffers large enough for every instance of the table.
// The colour of every surface without a texture in the rhi\rt passes' table (rt_next.md 4.2), and the scale of what surfaces give off at hits (0: nothing).
static float RtAlbedo() { static const float v = [] { char e[32]; float f = GetEnvironmentVariableA("F4RHI_GI_ALBEDO", e, sizeof e) ? (float)atof(e) : 0.5f; return f > 0 && f <= 1 ? f : 0.5f; }(); return v; }
static float RtEmissive() { static const float v = [] { char e[32]; float f = GetEnvironmentVariableA("F4RHI_GI_EMISSIVE", e, sizeof e) ? (float)atof(e) : 1.0f; return f >= 0 && f < 1000 ? f : 1.0f; }(); return v; }
static FillJob g_fill;
// a null: the early walk (no camera of this frame yet).
static void WalkSetup(const RayViewArgs* a, UINT64 frame)
{
    FillJob& j = g_fill; static const bool persist = !EnvIs("F4RHI_PERSIST", "0");
    j.buckets = scene.instances.bucket_count(); j.perChunk = std::max<size_t>(1, (size_t)(j.buckets * (double)j.chunk / (double)std::max<size_t>(1, scene.instances.size())));
    j.a = a; j.late = nullptr; j.frame = frame; j.persist = persist; j.records = scene.instAt != nullptr; j.infos = scene.infoAt != nullptr; j.rtAlbedo = RtAlbedo(); j.rtEmissive = RtEmissive(); j.every = StaticCheck(); j.transmit = j.records ? RtTransmit() : 0; j.thinShare = j.transmit ? RtTransmitStrength() : 0; j.geoCheck = GeoCheck() != 0;
    j.cull = CullView(); if (a && CasterCull()) MakeCullView(*a, &j.cull);
    g_fillGlow = GlowWanted(); g_fillEmitMin = lcls.emitMin;
    const int chunks = scene.instances.empty() ? 0 : (int)((j.buckets + j.perChunk - 1) / j.perChunk); if ((int)j.out.size() < chunks) j.out.resize(chunks);
    j.chunks = chunks;
}
// ---- the registrations, noted now and looked at later (F4RHI_SCENEDEFER) ------------------------------------------------
// F4RHI_SCENEDEFER=1 (default; 0: as before; read again every 30 frames; needs F4RHI_SCENEEARLY): the hook in the game's
// RegisterObject_Standard only notes which geometry was registered. SceneGeometry (what it is, its mesh's key, its material, a
// skinned one's pose) runs for the whole frame's list at once, on the pool: at the start of the early walk, or, for what came
// after it or without it, in RayViewBuild. In between nothing of the scene graph moves (the game is drawing), and a geometry
// destroyed meanwhile is left out (LifeDead). A list nobody asked for by the present is thrown away there: no scene was built.
// Noted, destroyed, and the set of the destroyed emptied (LifeTake: the scan runs before the notes are read) used to be read as
// if it were alive: an access violation in ReadGeometry (2026-12-27), or whatever now lies at that address in the scene for a
// frame. So a note carries the construction count (LifeSeq), and LifeTake hands every address that died to RegDied with the
// count at its death: a note not younger than that is struck, one of a new object at the same address stays.
struct RegNote { const void* accumulator; const void* geometry; const void* mainAccumulator; UINT renderMode, hints; int mergeInstanced; unsigned long long seq; };
struct RegBuffer { SRWLOCK lock = SRWLOCK_INIT; std::vector<RegNote> items; };
static SRWLOCK g_regListLock = SRWLOCK_INIT; static std::vector<RegBuffer*> g_regBuffers;   // one per thread that ever registered; never freed
static std::vector<RegNote> g_regNow; static long long g_regCount = 0; static double g_regMs = 0; static long g_regPasses = 0, g_regLost = 0;   // the table's holder
static std::unordered_map<const void*, LifeDeath> g_regDied; static std::atomic<long long> g_regStruck{ 0 };   // written by the table's holder, read by the pool in between; until the notes have been gone through or thrown away
static void RegDied(std::unordered_map<const void*, LifeDeath>& was)
{
    if (!g_deferOn.load(std::memory_order_relaxed)) return;
    if (g_regDied.empty()) { g_regDied.swap(was); return; }
    for (const auto& e : was) { LifeDeath& d = g_regDied[e.first]; if (e.second.at >= d.at) d = e.second; }
}
static bool RegLater(const void* accumulator, const void* geometry, const void* mainAccumulator, UINT renderMode, int mergeInstanced, UINT hints)   // any thread
{
    if (!g_deferOn.load(std::memory_order_relaxed)) return false;
    static thread_local RegBuffer* mine = nullptr;
    if (!mine) { mine = new RegBuffer; mine->items.reserve(8192); AcquireSRWLockExclusive(&g_regListLock); g_regBuffers.push_back(mine); ReleaseSRWLockExclusive(&g_regListLock); }
    AcquireSRWLockExclusive(&mine->lock); mine->items.push_back({ accumulator, geometry, mainAccumulator, renderMode, hints, mergeInstanced, LifeSeq() }); ReleaseSRWLockExclusive(&mine->lock); return true;
}
static void RegChunk(int c, void*)
{
    LifeHot life; const size_t to = (std::min)(g_regNow.size(), (size_t)(c + 1) * 32);
    for (size_t k = (size_t)c * 32; k < to; ++k) { const RegNote& n = g_regNow[k]; bool gone = life.Dead(n.geometry, n.seq); if (!gone && !g_regDied.empty()) { const auto it = g_regDied.find(n.geometry); gone = it != g_regDied.end() && n.seq <= it->second.at; } if (gone) g_regStruck.fetch_add(1, std::memory_order_relaxed); else SceneGeometry(n.accumulator, n.geometry, n.mainAccumulator, n.renderMode, n.mergeInstanced, n.hints); }
}
// F4RHI_FEEDLATE=1 (default; 0: as before; read again every 30 frames). The feed's thread looks after the skinned casters
// first, a third of them a frame, and did it one after the other: the pose of each. Where many people and bodies are about
// (2026-12-28, the Financial District: 1880 skinned meshes, 630 a frame) that took 6 ms: past the scene build, past the
// present - while the game's update was already moving the bones it read - and into the next frame, whose scan it missed; the
// frame thread then did that frame's scan itself, the same poses included: one frame in three was 6 to 8 ms longer.
// Now the loop only says whose turn it is (RegFed), and the pool makes the poses after the build (FedRun). And should a build still come before the feed's
// thread had its turn, the frame thread does what cannot wait - the destroyed and the new geometries, the skinned ones by
// notes - and a short piece of the round over the statics (kLateScan), which goes on in the next frame.
static bool LateOn() { static UINT64 readAt = ~0ull; static bool on = true; if (readAt == ~0ull || scene.frame - readAt >= 30) { readAt = scene.frame; on = !EnvIs("F4RHI_FEEDLATE", "0"); } return on && g_deferOn.load(std::memory_order_relaxed); }   // the holder of the table
static double g_fedMs = 0; static long long g_fedCount = 0; static std::vector<RegNote> g_regFed;   // the table's holder
static void RegFed(const void* geometry) { g_regFed.push_back({ nullptr, geometry, nullptr, 16, 1u << 25, -1, LifeSeq() }); }
static void RegTake()
{
    static std::vector<RegBuffer*> buffers; g_regNow.clear();
    AcquireSRWLockShared(&g_regListLock); buffers = g_regBuffers; ReleaseSRWLockShared(&g_regListLock);
    for (RegBuffer* b : buffers) { AcquireSRWLockExclusive(&b->lock); g_regNow.insert(g_regNow.end(), b->items.begin(), b->items.end()); b->items.clear(); ReleaseSRWLockExclusive(&b->lock); }
}
// Whoever holds the table, before SceneApplyTouches.
static void RegWork()
{
    RegTake(); if (g_regNow.empty()) { g_regDied.clear(); return; }
    const double t0 = NowMs(); g_pool.Run((int)((g_regNow.size() + 31) / 32), RegChunk, nullptr); g_regMs += NowMs() - t0; g_regCount += (long long)g_regNow.size(); ++g_regPasses; g_regDied.clear();
}
// The caster feed's own notes (F4RHI_FEEDLATE), after the build: from there to the present the game only draws, the bones stand
// still, and the feed's thread and the helpers have nothing to do. (Before the build, where the poses were first made, they kept
// the early walk waiting, and in half of the frames the frame thread walked the table itself.) A pose is in the next build. The
// present stops the pass between two poses; what it did not get to is done first in the next frame (RegFedKeep).
static std::atomic<int> g_poseState{ 0 }, g_poseOver{ 0 };   // state: 0 nothing, 1 asked for, 2 under way; over: the present
static std::vector<unsigned char> g_fedDone; static long g_fedCut = 0, g_fedLeft = 0;
static void FedChunk(int c, void*)
{
    LifeHot life; const size_t to = (std::min)(g_regFed.size(), (size_t)(c + 1) * 8);
    for (size_t k = (size_t)c * 8; k < to && !g_poseOver.load(std::memory_order_acquire); ++k) { const RegNote& n = g_regFed[k]; g_fedDone[k] = 1; if (life.Dead(n.geometry, n.seq)) g_regStruck.fetch_add(1, std::memory_order_relaxed); else { SceneGeometry(n.accumulator, n.geometry, n.mainAccumulator, n.renderMode, n.mergeInstanced, n.hints); CasterSkinnedFed(n.geometry); } }
}
static void FedRun()   // the feed's thread, the table held
{
    int asked = 1; if (!g_poseState.compare_exchange_strong(asked, 2)) return;
    if (!g_regFed.empty()) {
        FeedMark("feed: poses"); const double t0 = NowMs(); g_fedDone.assign(g_regFed.size(), 0); g_pool.Run((int)((g_regFed.size() + 7) / 8), FedChunk, nullptr); g_pool.Rest();
        size_t left = 0; for (size_t k = 0; k < g_regFed.size(); ++k) if (!g_fedDone[k]) g_regFed[left++] = g_regFed[k];
        g_fedMs += NowMs() - t0; g_fedCount += (long long)(g_regFed.size() - left); if (left) { ++g_fedCut; g_fedLeft += (long)left; } g_regFed.resize(left); FeedMark("feed: poses done");
    }
    g_poseState.store(0, std::memory_order_release);
}
static void FedAsk() { if (g_regFed.empty()) return; g_poseOver.store(0); g_poseState.store(1, std::memory_order_release); if (g_feed.thread && !g_loadPump) { SetEvent(g_feed.tick); return; } AcquireSRWLockExclusive(&g_feed.lock); FedRun(); ReleaseSRWLockExclusive(&g_feed.lock); /* no feed's thread, or behind the loading screen: here and now */ }   // the frame thread at the end of the build (it has given the table back, and the feed's thread, told to stop, writes no notes)
static void FedStop()   // the present
{
    int s = 1; if (g_poseState.compare_exchange_strong(s, 0) || s == 0) return;
    g_poseOver.store(1, std::memory_order_release); const double t0 = NowMs(); for (int n = 0; g_poseState.load(std::memory_order_acquire); ++n) { YieldProcessor(); if ((n & 255) == 255) { if (n > 20000) SwitchToThread(); if (NowMs() - t0 > 2000) { Log("caster feed: the present waited 2 s for a pose and went on"); break; } } }
}
// Step 3 of the scan, before it notes: last frame's leavings, without the ones destroyed since (LifeTake has just handed those over).
static void RegFedKeep(bool notes)
{
    if (g_regFed.empty()) return; if (!notes) { g_regFed.clear(); return; } size_t kept = 0;
    for (const RegNote& n : g_regFed) { const auto it = g_regDied.find(n.geometry); if (it == g_regDied.end() || n.seq > it->second.at) g_regFed[kept++] = n; } g_regFed.resize(kept);
}
static bool FeedStopped() { return g_feed.stop.load(std::memory_order_acquire) != 0; }
static void RegDrop() { RegTake(); g_regLost += (long)g_regNow.size(); g_regNow.clear(); g_regFed.clear(); g_regDied.clear(); }

// ---- the walk ahead of the build (F4RHI_SCENEEARLY) --------------------------------------------------------------------
// What RayViewBuild has done since: meshes that got a structure (built), one of them in place of an older structure of the
// same mesh (replaced: records may name the old one), registrations that came after the walk (late).
struct EarlyState { bool ready = false; size_t buckets = 0; std::vector<MeshKey> built; std::vector<const void*> late; bool replaced = false;
                    long walks = 0, used = 0, whole = 0, lateSeen = 0; long long againChunks = 0, chunks = 0; double ms = 0; };
static EarlyState g_early;
// The feed's thread, the instance table held, this frame's scan done or cut short.
static void EarlyWalk()
{
    g_early.ready = false;
    if (!scene.ok || !scene.on.load(std::memory_order_relaxed) || scene.frame < 8 || g_loadPump || BlinkOn() || SunLineOn() || CasterCull() || CullStarted()) return;   // (the culling's answer comes with the lights and changes the table)
    static const bool pick = GetEnvironmentVariableA("F4RHI_PICK", nullptr, 0) > 0; if (pick) return;
    const double t0 = NowMs();
    RegWork(); LodCasters(); SceneApplyTouches(); CasterFeedLanded(); SpaceNote(scene.frame + 1);
    g_pipTagNow = PipboyTagging(); g_pipTaggedLast = g_pipTagged.exchange(0, std::memory_order_relaxed);
    WalkSetup(nullptr, scene.frame + 1);
    g_pool.Run(g_fill.chunks, FillChunk, &g_fill); g_pool.Rest();
    g_early.buckets = scene.instances.bucket_count(); g_early.ready = true; ++g_early.walks; g_early.ms += NowMs() - t0;
}
// RayViewBuild, the table held, scene.frame counted up: is there a walk for this very build?
static bool EarlyTake()
{
    const bool r = g_early.ready && g_fill.frame == scene.frame; g_early.ready = false; g_early.built.clear(); g_early.late.clear(); g_early.replaced = false; return r;
}
static void AgainChunk(int k, void* p) { FillJob& j = *static_cast<FillJob*>(p); FillChunk(j.again[k], p); }
// The early walk brought up to date. False: not possible (the table was laid out anew, ...), the walk is to be done now.
static bool EarlyMend(const RayViewArgs& a)
{
    FillJob& j = g_fill; EarlyState& e = g_early;
    if (scene.instances.bucket_count() != e.buckets || j.records != (scene.instAt != nullptr) || j.infos != (scene.infoAt != nullptr) || e.replaced) { ++e.whole; return false; }
    static std::vector<unsigned char> dirty; dirty.assign(j.chunks, 0);
    for (const void* g0 : e.late) dirty[scene.instances.bucket(g0) / j.perChunk] = 1;
    e.lateSeen += (long)e.late.size();
    if (!e.built.empty()) {
        static std::unordered_set<MeshKey, MeshKeyHash> built; built.clear(); built.insert(e.built.begin(), e.built.end());
        for (int c = 0; c < j.chunks; ++c) if (!dirty[c]) for (const MeshKey& k : j.out[c].missed) if (built.count(k)) { dirty[c] = 1; break; }
    }
    j.again.clear(); for (int c = 0; c < j.chunks; ++c) if (dirty[c]) j.again.push_back(c);
    if (!j.again.empty()) g_pool.Run((int)j.again.size(), AgainChunk, &j);
    e.againChunks += (long long)j.again.size(); e.chunks += j.chunks; ++e.used; j.late = &a; return true;
}
static UINT WalkAndFill(const RayViewArgs& a, bool early, UINT* listed)
{
    FillJob& j = g_fill;
    if (!early || !EarlyMend(a)) { WalkSetup(&a, scene.frame); g_pool.Run(j.chunks, FillChunk, &j); }
    const int chunks = j.chunks;
    UINT n = 0, kept = 0; long cut = 0, glass = 0, emit = 0, table = 0, thin = 0;
    for (int c = 0; c < chunks; ++c) {
        FillOut& o = j.out[c]; o.base = n; if (n + o.desc.size() > scene.instanceCapacity) { const size_t room = scene.instanceCapacity - n; o.desc.resize(room); if (j.records) o.rec.resize(room); if (j.infos) o.info.resize(room * 4); }
        n += (UINT)o.desc.size(); kept += (UINT)o.listed; cut += o.cut; glass += o.glass; emit += o.emit; table += o.table; thin += o.thin; scene.persisted += o.persisted; g_culled += o.culled; g_cullSeen += (long long)o.desc.size() + o.culled; g_unchecked += o.unchecked;
        for (int x = 0; x < 2; ++x) for (int y = 0; y < 7; ++y) g_dropWhy[x][y] += o.why[x][y];
    }
    g_pool.Run(chunks, CopyChunk, &j);
    // The glowing shapes of this frame for the light classes. This was missing: RayViewBuild collects them in its own
    // first loop, which does not run when this function does the walk, so with F4RHI_SCENEJOBS (F4RHI_SMOOTH) the
    // classifier knew of no glowing shape at all ("0 glowing shapes in the scene", every bare light "unknown").
    { std::lock_guard<std::mutex> hold(lcls.lock); lcls.glow.clear(); lcls.glowKnown = g_fillGlow;
      if (g_fillGlow) for (int c = 0; c < chunks; ++c) lcls.glow.insert(lcls.glow.end(), j.out[c].glow.begin(), j.out[c].glow.end()); }
    if (BlinkOn()) { static std::vector<BlinkSee> all; all.clear(); for (int c = 0; c < chunks; ++c) all.insert(all.end(), j.out[c].see.begin(), j.out[c].see.end()); BlinkMerge(all); }
    for (int c = 0; c < chunks; ++c) for (const void* g0 : j.out[c].drop) scene.instances.erase(g0);
    g_pool.Rest();
    scene.cutoutInstances = cut; scene.glassInstances = glass; scene.emissiveInstances = emit; scene.tableInstances = table; scene.thinInstances = thin; *listed = kept;
    return n;
}

// ---- the worker that prepares meshes and flattens merge-instanced shapes ----------------------------------------------
struct FlattenJob { void* shape = nullptr; const void* vtable = nullptr; std::vector<unsigned char> vertices, shapeDatas; std::vector<unsigned short> indices, ids; unsigned vertexSize = 0, totalVerts = 0, totalIndices = 0, alignment = 0, shapeCount = 0, lod0Tris = 0; unsigned long long desc = 0, lifeSeq = 0; };   // hitch-s1b: lifeSeq, the construction count when the hook copied it
struct Prep {
    std::mutex m; std::condition_variable cv; HANDLE thread = nullptr; int threads = 0; std::vector<MeshCpu> in, out; std::deque<FlattenJob> flat; size_t busy = 0;
    std::atomic<long long> prepared{ 0 }, flattened{ 0 }, flattenDropped{ 0 }; std::atomic<long long> microseconds{ 0 };
};
static Prep g_prep;
static std::vector<MeshCpu> g_ready;   // frame thread: prepared meshes that did not fit a frame's budget
static std::unordered_map<const void*, unsigned long long> g_flatGone;   // hitch-s1b: shapes destroyed while their flattening waits (g_prep.m; LifeForget)
static std::unordered_multiset<const void*> g_flatWaiting; static std::atomic<long> g_flatWaitingCount{ 0 };   // shapes whose buffers the worker holds (g_prep.m)
// SceneGeometry: a shape with no flattened mesh yet whose flattening is on its way is not to be taken as a plain shape.
static bool FlattenWaiting(const void* shape)
{
    if (!g_flatWaitingCount.load(std::memory_order_relaxed)) return false;
    std::lock_guard<std::mutex> l(g_prep.m); return g_flatWaiting.find(shape) != g_flatWaiting.end();
}
static float Dist2(const MeshCpu& m) { const float d[3] = { m.at[0] - g_cameraPos[0], m.at[1] - g_cameraPos[1], m.at[2] - g_cameraPos[2] }; return d[0] * d[0] + d[1] * d[1] + d[2] * d[2]; }
// The `take` meshes nearest the camera to the front of `v` (in no particular order among themselves).
static void NearestFirst(std::vector<MeshCpu>& v, size_t take)
{
    if (take >= v.size() || !take) return;
    std::vector<std::pair<float, UINT>> order(v.size()); for (size_t i = 0; i < v.size(); ++i) order[i] = { Dist2(v[i]), (UINT)i };
    std::nth_element(order.begin(), order.begin() + take, order.end());
    std::vector<char> front(v.size(), 0); for (size_t i = 0; i < take; ++i) front[order[i].second] = 1;
    size_t lo = 0, hi = v.size();
    for (;;) { while (lo < take && front[lo]) ++lo; if (lo >= take) break; do { --hi; } while (hi > lo && !front[hi]); if (hi <= lo) break; std::swap(v[lo], v[hi]); front[lo] = 1; front[hi] = 0; }
}
static bool SafeCopy(void* to, const void* from, size_t bytes) { __try { memcpy(to, from, bytes); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
struct PrepBatchCtx {
    std::vector<MeshCpu>* items;
    bool attrPool;
    bool cull;
    bool emissive;
};
static void PrepOne(MeshCpu& m, bool attrPool, bool cull, bool emissive)
{
    if (!attrPool || !MeshAttributes(m, !m.triUv.empty(), m.attr)) m.attr.clear();
    m.attrDone = true;
    if (cull) { MeshBound(m, m.bound); m.boundDone = true; }
    if (emissive) { MeshGlowShape(m, m.shape); m.shapeDone = true; }
}
static void PrepChunk(int c, void* p)
{
    PrepBatchCtx& ctx = *static_cast<PrepBatchCtx*>(p);
    std::vector<MeshCpu>& v = *ctx.items;
    const size_t from = (size_t)c * 32, to = (std::min)(v.size(), from + 32);
    for (size_t i = from; i < to; ++i) PrepOne(v[i], ctx.attrPool, ctx.cull, ctx.emissive);
}
static void PrepWork(std::vector<MeshCpu>& batch, FlattenJob* fj)
{
    if (fj) {
        bool still; { LifeRead life; std::lock_guard<std::mutex> l(g_prep.m); auto gone = g_flatGone.find(fj->shape); still = (gone == g_flatGone.end() || fj->lifeSeq > gone->second) && !LifeDead(fj->shape) && ShapeStill(fj->shape, fj->vtable, fj->totalVerts & 0xffff); }   // hitch-s1b: not one the game has destroyed since the hook copied it
        if (still) {   // (the object may have gone since the hook: then there is nothing to flatten for)
            t_mergeInline = true; t_mergeVtable = fj->vtable;
            F4RHI_MergeShape(fj->shape, fj->vertices.data(), fj->vertexSize, fj->desc, fj->totalVerts, fj->indices.data(), fj->totalIndices, fj->ids.data(), fj->alignment, fj->shapeDatas.data(), fj->shapeCount, fj->lod0Tris);
            t_mergeInline = false; t_mergeVtable = nullptr; ++g_prep.flattened;
        } else ++g_prep.flattenDropped;
        { std::lock_guard<std::mutex> l(g_prep.m); auto it = g_flatWaiting.find(fj->shape); if (it != g_flatWaiting.end()) { g_flatWaiting.erase(it); --g_flatWaitingCount; } if (g_flatWaiting.find(fj->shape) == g_flatWaiting.end()) g_flatGone.erase(fj->shape); /* hitch-s1b */ }
        return;
    }
    const bool attrPool = scene.attrPool != nullptr, cull = CasterCull(), emissive = EmissiveLightsOn();
    for (MeshCpu& m : batch) PrepOne(m, attrPool, cull, emissive);
    g_prep.prepared += (long long)batch.size();
}
// A 64 MB chunk of the structure pool made ahead by the worker (a committed resource of that size took the frame thread
// some tens of milliseconds in the offline test): BlasPool::Alloc takes it and the worker makes the next.
static ComPtr<ID3D12Resource> g_spare; static bool g_spareWanted = false; static long g_spareTaken = 0, g_spareMissed = 0;   // g_prep.m
static DWORD WINAPI PrepThread(void*)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        std::vector<MeshCpu> batch; FlattenJob fj; bool haveFlat = false, spare = false;
        {
            std::unique_lock<std::mutex> l(g_prep.m); g_prep.cv.wait(l, [] { return !g_prep.in.empty() || !g_prep.flat.empty() || g_spareWanted; });
            if (g_spareWanted) { g_spareWanted = false; spare = true; }
        }
        if (spare) {
            ComPtr<ID3D12Resource> made;
            if (SUCCEEDED(Buffer12(BlasPool::kChunk, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, made))) { std::lock_guard<std::mutex> l(g_prep.m); if (!g_spare) g_spare = made; }
            continue;
        }
        {
            std::unique_lock<std::mutex> l(g_prep.m); if (g_prep.in.empty() && g_prep.flat.empty()) continue;
            if (!g_prep.flat.empty()) { fj = std::move(g_prep.flat.front()); g_prep.flat.pop_front(); haveFlat = true; g_prep.busy += 1; }   // shapes first: nothing of a shape is in the scene until it is flattened
            else if (g_loadPump || g_prep.in.size() > 512) {
                const size_t take = (std::min)(static_cast<size_t>(64), g_prep.in.size());
                const size_t base = g_prep.in.size() - take;
                batch.assign(std::make_move_iterator(g_prep.in.begin() + base), std::make_move_iterator(g_prep.in.end()));
                g_prep.in.resize(base);
                g_prep.busy += take;
            } else {
                const size_t take = (std::min)(static_cast<size_t>(32), g_prep.in.size());
                NearestFirst(g_prep.in, take);
                batch.assign(std::make_move_iterator(g_prep.in.begin()), std::make_move_iterator(g_prep.in.begin() + take));
                const size_t n = g_prep.in.size();
                for (size_t i = 0; i < take; ++i) {
                    const size_t tail = n - 1 - i;
                    if (tail >= take) g_prep.in[i] = std::move(g_prep.in[tail]);
                }
                g_prep.in.resize(n - take);
                g_prep.busy += take;
            }
        }
        const double t0 = NowMs(); PrepWork(batch, haveFlat ? &fj : nullptr); g_prep.microseconds += (long long)((NowMs() - t0) * 1000);
        std::lock_guard<std::mutex> l(g_prep.m); g_prep.busy -= haveFlat ? 1 : batch.size(); for (MeshCpu& m : batch) g_prep.out.push_back(std::move(m));
    }
}
// One worker, or with F4RHI_RTWORKERS as many as it gives up to 4 (each mesh and each shape is a job of its own; what they
// hand back is taken in by distance, so the order they finish in decides nothing but which frame a mesh's structure is built in).
static void PrepStart()
{
    if (g_prep.thread) return;
    g_prep.threads = std::max(1, std::min(4, Helpers()));
    for (int i = 0; i < g_prep.threads; ++i) { HANDLE h = CreateThread(nullptr, 0, PrepThread, nullptr, 0, nullptr); if (i) CloseHandle(h); else g_prep.thread = h; }
    Log("ray view: %d worker thread(s) prepare waiting meshes and flatten merge-instanced shapes (F4RHI_SCENEPREP)", g_prep.threads);
}
// F4RHI_MergeShape, first thing: true when the shape's buffers were copied for the worker (the hook then returns).
static bool FlattenAsync(void* shape, const void* vertices, unsigned vertexSize, unsigned long long desc, unsigned totalVerts, const void* indices, unsigned totalIndices,
                         const void* shapeIds, unsigned alignment, const void* shapeDatas, unsigned shapeCount, unsigned lod0Tris)
{
    if (t_mergeInline || !PrepOn()) return false;
    if (!shape || !vertices || !indices || !shapeIds || !shapeDatas || !alignment || !lod0Tris || lod0Tris > 4000000 || (UINT64)lod0Tris * 3 > totalIndices || !vertexSize || !totalVerts || !shapeCount) return false;   // (the hook's own tests refuse it, and say so)
    FlattenJob j; j.shape = shape; j.vertexSize = vertexSize; j.desc = desc; j.totalVerts = totalVerts; j.alignment = alignment; j.shapeCount = shapeCount; j.lod0Tris = lod0Tris;
    j.vertices.resize((size_t)vertexSize * totalVerts); j.indices.resize((size_t)lod0Tris * 3); j.ids.resize((size_t)(lod0Tris - 1) / alignment + 1); j.shapeDatas.resize((size_t)shapeCount * 0x50);
    if (!SafeCopy(&j.vtable, shape, sizeof j.vtable) || !SafeCopy(j.vertices.data(), vertices, j.vertices.size()) || !SafeCopy(j.indices.data(), indices, j.indices.size() * 2) ||
        !SafeCopy(j.ids.data(), shapeIds, j.ids.size() * 2) || !SafeCopy(j.shapeDatas.data(), shapeDatas, j.shapeDatas.size())) return false;
    j.totalIndices = lod0Tris * 3;   // (what was copied)
    j.lifeSeq = LifeSeq();   // hitch-s1b
    PrepStart();
    bool wakeAll = false;
    { std::lock_guard<std::mutex> l(g_prep.m); g_prep.flat.push_back(std::move(j)); g_flatWaiting.insert(shape); ++g_flatWaitingCount; wakeAll = (g_prep.flat.size() + (g_prep.in.size() + 31) / 32) > 1; }
    if (wakeAll) g_prep.cv.notify_all(); else g_prep.cv.notify_one();
    return true;
}
// RayViewBuild, after it has taken the meshes registered since the last frame: they go to the worker, and what the worker
// has finished, with what was left over last frame, is what this frame may build.
// Behind the loading screen (g_loadPump), prepare pending meshes synchronously across g_pool so BLAS builds start on present #1.
static void PrepExchange(std::vector<MeshCpu>& pending)
{
    PrepStart();
    if (g_loadPump) {
        std::vector<MeshCpu> work;
        bool hasFlat = false;
        {
            std::lock_guard<std::mutex> l(g_prep.m);
            for (MeshCpu& m : g_prep.out) g_ready.push_back(std::move(m));
            g_prep.out.clear();
            work.swap(g_prep.in);
            hasFlat = !g_prep.flat.empty();
        }
        if (hasFlat) g_prep.cv.notify_all();
        if (!pending.empty()) {
            if (work.empty()) work.swap(pending);
            else {
                work.reserve(work.size() + pending.size());
                for (MeshCpu& m : pending) work.push_back(std::move(m));
                pending.clear();
            }
        }
        if (!work.empty()) {
            const double t0 = NowMs();
            PrepBatchCtx ctx = { &work, scene.attrPool != nullptr, CasterCull(), EmissiveLightsOn() };
            const int chunks = (int)((work.size() + 31) / 32);
            if (ParallelFor(chunks, PrepChunk, &ctx)) PoolRest();
            else for (MeshCpu& m : work) PrepOne(m, ctx.attrPool, ctx.cull, ctx.emissive);
            g_prep.prepared += (long long)work.size();
            g_prep.microseconds += (long long)((NowMs() - t0) * 1000.0);
            if (g_ready.empty()) g_ready.swap(work);
            else {
                g_ready.reserve(g_ready.size() + work.size());
                for (MeshCpu& m : work) g_ready.push_back(std::move(m));
            }
        }
        pending.clear();
        pending.swap(g_ready);
        return;
    }

    const bool hadPending = !pending.empty();
    bool wakeAll = false;
    {
        std::lock_guard<std::mutex> l(g_prep.m);
        for (MeshCpu& m : pending) g_prep.in.push_back(std::move(m));
        for (MeshCpu& m : g_prep.out) g_ready.push_back(std::move(m)); g_prep.out.clear();
        wakeAll = (g_prep.in.size() > 32) || !g_prep.flat.empty();
    }
    if (hadPending) { if (wakeAll) g_prep.cv.notify_all(); else g_prep.cv.notify_one(); }
    pending.clear(); pending.swap(g_ready);
}
static size_t PrepWaiting() { std::lock_guard<std::mutex> l(g_prep.m); return g_prep.in.size() + g_prep.out.size() + g_prep.busy; }

// ---- structures freed over several frames -----------------------------------------------------------------------------
static std::vector<MeshKey> g_sweep; static size_t g_sweepAt = 0; static long long g_sweepFreed = 0, g_sweepFrames = 0;
// The sweep's frame (every 300th): the keys that have gone unused are only listed.
static void SweepList() { for (auto& e : scene.blas) if (e.second.lastSeen + 600 < scene.frame) g_sweep.push_back(e.first); }
// Every frame: some of the listed structures are freed, for SweepMs at most (16 at least). A mesh that was used again
// since it was listed stays.
static void SweepStep()
{
    if (extcache::HoldExteriorBlas()) return;
    if (g_sweepAt >= g_sweep.size()) { if (!g_sweep.empty()) { g_sweep.clear(); g_sweepAt = 0; } return; }
    hitch::Scope hs(hitch::kRtFree, 0); const double t0 = NowMs(), budget = SweepMs(); ++g_sweepFrames;
    std::lock_guard<SceneLock> hold(scene.lock); size_t n = 0;
    while (g_sweepAt < g_sweep.size()) {
        auto it = scene.blas.find(g_sweep[g_sweepAt++]);
        if (it != scene.blas.end() && it->second.lastSeen + 600 < scene.frame) {
            hs.Add(1, it->second.bytes); SceneRetire(it->second.blas); scene.blasBytes -= it->second.bytes; g_blasPool.Free(it->second); UvFree(it->second.uvBase - it->second.uvPre, it->second.uvCount); AttrFree(it->second.attrBase - it->second.attrPre, it->second.attrCount); scene.known.erase(it->first); scene.blas.erase(it); ++g_sweepFreed;
        }
        if (++n >= 16 && (n & 15) == 0 && NowMs() - t0 > budget) break;
    }
}

// ---- read-backs that never wait ---------------------------------------------------------------------------------------
struct ReadJob { ReadbackRequest q; std::shared_ptr<Readback> entry; ComPtr<ID3D11Buffer> sv, si; UINT vBytes = 0, iBytes = 0; UINT64 begun = 0; std::vector<unsigned char> v, i; bool vDone = false, iDone = false; };
static std::vector<ReadJob> g_reads; static long long g_readPolls = 0;
// The staging buffers of finished read-backs, used again (F4RHI_READMS above 0): making one costs 0.2 ms, and after a cell
// crossing 24 a frame were made for several frames on end (4.5 ms each). By size, powers of two from 4 KB; 32 MB kept at most.
static std::vector<ComPtr<ID3D11Buffer>> g_stage[16]; static UINT64 g_stageBytes = 0; static long g_stageMade = 0, g_stageUsedAgain = 0;
static int StageClass(UINT bytes) { int c = 0; while (c < 15 && (4096u << c) < bytes) ++c; return c; }   // (15: 128 MB; ReadBegin11 takes 64 MB at most)
static void StageBack(ComPtr<ID3D11Buffer>& b)
{
    if (!b) return; D3D11_BUFFER_DESC d; b->GetDesc(&d); const int c = StageClass(d.ByteWidth);
    if (ReadMs() > 0 && d.ByteWidth == 4096u << c && g_stageBytes + d.ByteWidth <= 32u << 20) { g_stageBytes += d.ByteWidth; g_stage[c].push_back(std::move(b)); }
    b.Reset();
}
static bool ReadBegin(ID3D11Buffer* source, UINT offset, UINT size, ComPtr<ID3D11Buffer>& staging, UINT& bytes)
{
    if (!(ReadMs() > 0)) return ReadBegin11(source, offset, size, staging, bytes);
    D3D11_BUFFER_DESC d; source->GetDesc(&d); if (offset >= d.ByteWidth) return false;
    if (!size || size > d.ByteWidth - offset) size = d.ByteWidth - offset;
    if (size > (64u << 20)) return false;
    const int c = StageClass(size);
    if (!g_stage[c].empty()) { staging = std::move(g_stage[c].back()); g_stage[c].pop_back(); g_stageBytes -= 4096u << c; ++g_stageUsedAgain; }
    else { D3D11_BUFFER_DESC s = {}; s.ByteWidth = 4096u << c; s.Usage = D3D11_USAGE_STAGING; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(g.device11->CreateBuffer(&s, nullptr, &staging))) return false; ++g_stageMade; }
    D3D11_BOX box = { offset, 0, 0, offset + size, 1, 1 }; g.context11->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &box); bytes = size; return true;
}
static int TryRead(ID3D11Buffer* staging, UINT bytes, std::vector<unsigned char>& out, bool wait)   // 1 read, 0 not yet, -1 failed
{
    D3D11_MAPPED_SUBRESOURCE m; const HRESULT hr = g.context11->Map(staging, 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return 0; if (FAILED(hr)) return -1;
    out.assign((const unsigned char*)m.pData, (const unsigned char*)m.pData + bytes); g.context11->Unmap(staging, 0); return 1;
}
static void ReadbackAsync()   // frame thread, in place of ReadbackService's body
{
    const double budget = g_loadPump ? 0 : ReadMs(), t0 = budget > 0 ? NowMs() : 0; int took = 0;   // (behind the loading screen: no budget)
    const int maxNew = g_loadPump ? 96 : 12;
    const size_t maxInFlight = g_loadPump ? 192 : 64;
    for (int n = 0; n < maxNew && g_reads.size() < maxInFlight; ++n) {   // this frame's new copies
        if (budget > 0 && n >= 2 && NowMs() - t0 > budget * 0.6) break;
        ReadJob j;
        { std::lock_guard<SceneLock> hold(scene.lock); if (g_readbackQueue.empty()) break; j.q = std::move(g_readbackQueue.back()); g_readbackQueue.pop_back();
          auto it = g_readback.find(j.q.key); if (it != g_readback.end()) j.entry = it->second; }
        if (!j.entry) continue;
        hitch::Count(hitch::kRtReadback, 1);
        const bool begun = ReadBegin(j.q.vb.Get(), j.q.vbOffset, j.q.vbSize, j.sv, j.vBytes) && ReadBegin(j.q.ib.Get(), j.q.ibOffset, j.q.ibSize, j.si, j.iBytes);
        if (!begun) { std::lock_guard<SceneLock> hold(scene.lock); j.entry->failed = true; ++g_readbackFailed; continue; }
        j.begun = scene.frame; g_reads.push_back(std::move(j));
    }
    for (size_t k = 0; k < g_reads.size();) {   // the ones the GPU has written by now
        if (budget > 0 && took && NowMs() - t0 > budget) break;
        ReadJob& j = g_reads[k]; const bool wait = scene.frame > j.begun + 600; int bad = 0; ++g_readPolls;   // (600 frames and still not there: one wait, so that no mesh stays out for ever)
        if (!j.vDone) { const int r = TryRead(j.sv.Get(), j.vBytes, j.v, wait); if (r > 0) j.vDone = true; else if (r < 0) bad = 1; }
        if (!bad && j.vDone && !j.iDone) { const int r = TryRead(j.si.Get(), j.iBytes, j.i, wait); if (r > 0) j.iDone = true; else if (r < 0) bad = 1; }
        if (!bad && !(j.vDone && j.iDone)) { ++k; continue; }
        const bool ok = !bad && j.i.size() >= (size_t)j.q.key.indices * 2;
        { std::lock_guard<SceneLock> hold(scene.lock); if (ok) { j.entry->vertices.swap(j.v); j.entry->indices.swap(j.i); j.entry->ready = true; ++g_readbackDone; } else { j.entry->failed = true; ++g_readbackFailed; } }
        if (!bad) { StageBack(j.sv); StageBack(j.si); } ++took;   // (both have been mapped: the GPU is through with them)
        if (k + 1 != g_reads.size()) g_reads[k] = std::move(g_reads.back()); g_reads.pop_back();
    }
}

// Is any mesh still on its way into the scene (sun\casters.inl: no verdict on a fed caster meanwhile)?
static bool TakingIn()
{
    if (!g_reads.empty() || g_flatWaitingCount.load(std::memory_order_relaxed)) return true;
    scene.lock.lock_shared(); const bool queued = !g_readbackQueue.empty(); scene.lock.unlock_shared(); return queued;
}

// The 600-frame line of the switches that are on.
static void LogLine(size_t waitingInScene)
{
    if (!(Helpers() || FeedThreadOn() || BlasMs() > 0 || PrepOn() || SweepMs() > 0 || ReadAsync() || RingSize())) return;
    Log("ray view: off the main thread / budgeted: %d helper threads for the instance records (F4RHI_SCENEJOBS); caster feed on its own thread %d (%ld scans, %ld cut short by the build, %ld done by the frame thread instead); new structures %.1f ms a frame at most (F4RHI_BLASMS), nearest first %d; worker (F4RHI_SCENEPREP) %d: %lld meshes prepared, %lld shapes flattened (%lld gone before their turn), %.0f ms of its time, %zu waiting there and %zu prepared but not built; sweep %.1f ms a frame: %lld freed over %lld frames, %zu listed; read-backs without waiting %d: %zu in flight",
        Helpers(), (int)FeedThreadOn(), g_feed.runs.load(), g_feed.cut.load(), g_feed.onFrameThread.load(), BlasMs(), (int)BlasNear(), (int)PrepOn(), g_prep.prepared.load(), g_prep.flattened.load(), g_prep.flattenDropped.load(), g_prep.microseconds.load() / 1000.0, PrepOn() ? PrepWaiting() : (size_t)0, waitingInScene,
        SweepMs(), g_sweepFreed, g_sweepFrames, g_sweep.size() - g_sweepAt, (int)ReadAsync(), g_reads.size());
    if (FeedThreadOn()) { static long was = 0; const long now = g_feed.onFrameThread.load(), n = now - was, timed = n - g_feed.lateNone; was = now;
        if (n > 0) Log("ray view: builds that came before the feed's thread (F4RHI_FEEDLATE=%d): %ld since the last line, %ld of them without any registration, the others %.3f ms after the frame's first; the scan cost the frame thread %.2f ms each", (int)LateOn(), n, g_feed.lateNone, g_feed.lateGap / (timed > 0 ? timed : 1), g_feed.lateMs / n);
        { const long w = g_feed.wakes.exchange(0); Log("ray view: the feed's thread woke %ld times, %.3f ms after the frame's first registration (the longest %.2f ms), %ld times later than 0.3 ms; the table was taken for more than 0.1 ms %ld times; it dozed off %ld times while handing the table over, %.2f ms each (the longest %.2f)", w, w ? g_feed.wakeSum.exchange(0) / w : 0.0, g_feed.wakeWorst.exchange(0), g_feed.wakesLong.exchange(0), g_feed.wakesBusy.exchange(0), g_feed.naps.load(), g_feed.napSum.exchange(0) / (g_feed.naps.load() ? g_feed.naps.load() : 1), g_feed.napWorst.exchange(0)); g_feed.naps = 0; }
        Log("ray view: the feed's skinned casters: %lld posed by the pool in %.1f ms together since the last line; the present cut %ld passes short, %ld poses left for the next frame; skinned casters that dropped out of the scene and came back within 60 frames (a shadow that blinks): %ld", g_fedCount, g_fedMs, g_fedCut, g_fedLeft, g_skinBlinks); g_skinBlinks = 0; g_fedCount = 0; g_fedMs = 0; g_fedCut = g_fedLeft = 0;
        g_feed.lateNone = 0; g_feed.lateGap = g_feed.lateMs = 0; }
    if (Helpers() > 0) { const long w = g_early.walks > 0 ? g_early.walks : 1; Log("ray view: the instance walk ahead of the build (F4RHI_SCENEEARLY): %ld walks of %.2f ms on the feed's thread, %ld used; gone over again %.2f %% of the chunks, %ld registrations came after it, %ld builds did the whole walk again (all since the last line)",
        g_early.walks, g_early.ms / w, g_early.used, g_early.chunks ? 100.0 * g_early.againChunks / g_early.chunks : 0.0, g_early.lateSeen, g_early.whole); g_early.walks = g_early.used = g_early.whole = g_early.lateSeen = 0; g_early.againChunks = g_early.chunks = 0; g_early.ms = 0;
        Log("ray view: registrations noted by the game's threads and looked at by the pool (F4RHI_SCENEDEFER): %lld in %ld passes of %.2f ms, %ld thrown away at a present without a scene (since the last line); since the start %lld struck because their geometry had been destroyed, guarded reads that faulted %lld", g_regCount, g_regPasses, g_regMs / (g_regPasses > 0 ? g_regPasses : 1), g_regLost, g_regStruck.load(), g_life.faults.load()); g_regCount = 0; g_regPasses = g_regLost = 0; g_regMs = 0; }
    if (ReadMs() > 0) Log("ray view: read-backs within %.1f ms a frame (F4RHI_READMS): staging buffers made %ld, used again %ld, %.1f MB kept", ReadMs(), g_stageMade, g_stageUsedAgain, g_stageBytes / 1048576.0);
    if (PrepOn() && BlasPool::On()) Log("ray view: chunks of the structure pool made ahead by the worker: %ld taken, %ld times none was ready", g_spareTaken, g_spareMissed);
    if (RingSize()) Log("ray view: buffer sets in turn (F4RHI_SCENERING=%d): %ld builds without a wait for last frame's lists, %ld that had to wait for the oldest set; %zu resources kept for the GPU to finish with", RingSize(), g_ringTaken, g_ringWaits, g_sceneRetired.size());
    if (Helpers() && (CasterCull() || StaticCheck() > 1)) { Log("ray view: shadow-direction culling %d (F4RHI_CASTERCULL, reach %.0f): %lld of %lld instance records left out since the last line; instances kept without a look this frame (F4RHI_STATICCHECK=%d): %lld", (int)CasterCull(), CullReach(), g_culled, g_cullSeen, StaticCheck(), g_unchecked); g_culled = g_cullSeen = g_unchecked = 0; }
}

// The build alone on a list of its own (no pass after it): behind the loading screen, and for rhi\hitch\test.
static bool BuildOnly(const RayViewArgs& a)
{
    if (!Bridged() || !RayViewReady()) return false;
    subq::BeforeReset(g.list.Get()); g.list->Reset(List12Allocator(), nullptr);
    RayViewBuild(a);
    if (g_testLag > 0) {   // hitch-s1b: rhi\hitch\test only (F4RHI_HitchTest op 17): work that keeps the GPU behind the processor
        static ComPtr<ID3D12Resource> from, to;
        if (!from) { Buffer12(64ull << 20, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON, from); Buffer12(64ull << 20, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON, to); }
        if (from && to) for (int i = 0; i < g_testLag; ++i) g.list->CopyBufferRegion(to.Get(), 0, from.Get(), 0, 64ull << 20);
    }
    g_gpuTime.Resolve(g.list.Get());
    if (FAILED(g.list->Close())) return false;
    ID3D12CommandList* lists[] = { g.list.Get() }; subq::Execute(g.queue.Get(), 1, lists);
    const UINT64 v = ++g.fenceValue; subq::Signal(g.queue.Get(), g.fence12.Get(), v); dv.lastSubmitted = v; g_gpuTime.Submitted(v);
    return true;
}

}   // namespace scenejobs
static bool SceneSpareChunk(ComPtr<ID3D12Resource>& out)
{
    using namespace scenejobs; if (!PrepOn() || !BlasPool::On()) return false;
    PrepStart(); bool got;
    { std::lock_guard<std::mutex> l(g_prep.m); got = g_spare != nullptr; if (got) { out = g_spare; g_spare.Reset(); ++g_spareTaken; } else ++g_spareMissed; g_spareWanted = true; }
    g_prep.cv.notify_one(); return got;
}
