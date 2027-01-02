// game_load.inl: three switches for the game's own loading code, each asked for by a changed function of the executable
// and each off by default. Part of f4rhi.cpp (included before F4RHI_Frame). docs\port\CHANGES.md 3.12; dev notes hitches.md, "The game's share".
//
// F4RHI_GAME_TEXPACE=<count>[,<MB>]   streamed-texture upgrades a frame. The game's texture streamer upgrades one
//     texture at a time, as fast as it can read them (BSGraphics::LoadTextureData 0x141d37190 -> the creator thread's
//     CreateDeferredTextureCopyRequested 0x141d4aaa0), so a slow frame gets hundreds of creates. With the switch the
//     thread that asks for an upgrade waits for the next present once <count> upgrades (or <MB> megabytes, when given)
//     have been asked for since the last one. It never waits longer than 25 ms, never on the presenting thread, and when
//     a wait runs out (nothing is presenting: a load, a menu that waits for textures) it stops pacing until the next
//     present. First creates of a texture are not paced, only upgrades of one that is already shown, and lowered
//     textures (BSGraphics::Renderer::TextureDegrade 0x141d36590, which queues its copy without waiting for it: a
//     wave of them reaches the creator thread at once). Those are counted with size 0.
// F4RHI_GAME_TEXSWAPS=<count>         upgraded textures swapped in a frame on the render thread (the game's own figure
//     is 32, the unsigned at exe+0x3851a50; FUN_141d4b580). 1 to 1024.
// F4RHI_GAME_LOADPOLL=<ms>            IOManager::LoadQueuedPriority 0x141ca3a10 sleeps 50 ms between looks at its queues
//     while files are still being read. With the switch the 50 ms are slept in slices of <ms> (1 to 25) and the sleep
//     ends as soon as a finished file waits for post-processing or nothing is queued any more.
// F4RHI_GAME_SHIFTLOG=<ms>            a probe, changes nothing: TES::HandleQueuedLoadedAreaShift 0x1400f5d60 (the last
//     job of a frame; the main thread waits for it at the end of the frame) reports its parts, and one log line is
//     written for every loaded-area shift, and for every one-cell attach or detach step, that took <ms> or more.
// F4RHI_GAME_CELLSTEPS=<bits>         1: a cell that comes into range is attached in the game's own three steps, one a frame; 2: one that
//     goes out of range is removed in its four. The game has both ways and ships with them off (bProgressiveCellAttach:General and
//     bProgressiveCellDetach:General), so a whole cell is done in one frame, 1.5 to 7 ms at the end of the job list the main
//     thread waits for. Written to the game's settings in memory, never to a file.
// F4RHI_GAME_POSTLOAD=<ms>            files that have been read are handed to the world on the job "IO" (IOManager::UpdateQueue 0x141ca37d0), which goes
//     on until 5 ms have passed (iPostProcessMilliseconds:BackgroundLoad), and the main thread waits for it at the end of the frame. The 5 ms
//     are the same at 60 and at 130 pictures a second. With the switch (1 to 4) they become that many, but about the work a second of the
//     game's own at 60 pictures a second at least; one while cells wait to be attached or removed; and more again when the queue has not run empty for a
//     tenth of a second, all 5 after two tenths. The order of the queue, by priority, is the game's. During a load, and in frames of 25 ms or
//     more, the game's 5. Written to the game's setting in memory, never to a file. hitches.md 11.6.
namespace texahead { static void Queued(); }   // tex_ahead.inl
namespace gameload {

struct Config { unsigned paceCount = 0; unsigned long long paceBytes = 0; unsigned swaps = 0, pollMs = 0, cellSteps = 0, postLoad = 0; double shiftMs = 0; };
static const Config& Cfg()
{
    static const Config c = [] {
        Config v; char e[64];
        if (GetEnvironmentVariableA("F4RHI_GAME_TEXPACE", e, sizeof e)) {
            char* end = nullptr; const unsigned long n = strtoul(e, &end, 10); v.paceCount = n > 100000 ? 100000u : (unsigned)n;
            if (v.paceCount && end && *end == ',') { const double mb = atof(end + 1); if (mb > 0 && mb < 65536) v.paceBytes = (unsigned long long)(mb * 1048576.0); }
        }
        if (GetEnvironmentVariableA("F4RHI_GAME_TEXSWAPS", e, sizeof e)) { const unsigned long n = strtoul(e, nullptr, 10); v.swaps = n > 1024 ? 1024u : (unsigned)n; }
        if (GetEnvironmentVariableA("F4RHI_GAME_LOADPOLL", e, sizeof e)) { const unsigned long n = strtoul(e, nullptr, 10); v.pollMs = n > 25 ? 25u : (unsigned)n; }
        if (GetEnvironmentVariableA("F4RHI_GAME_SHIFTLOG", e, sizeof e)) { const double ms = atof(e); v.shiftMs = ms > 0 && ms < 100000 ? ms : 0; }
        if (GetEnvironmentVariableA("F4RHI_GAME_CELLSTEPS", e, sizeof e)) v.cellSteps = (unsigned)strtoul(e, nullptr, 10) & 3;
        if (GetEnvironmentVariableA("F4RHI_GAME_POSTLOAD", e, sizeof e)) { const unsigned long n = strtoul(e, nullptr, 10); v.postLoad = n > 4 ? 0u : (unsigned)n; }
        return v;
    }();
    return c;
}

struct Pace {
    SRWLOCK lock = SRWLOCK_INIT; CONDITION_VARIABLE next = CONDITION_VARIABLE_INIT;
    unsigned long long frame = 0, bytes = 0; unsigned count = 0; bool stalled = false;   // under lock
    std::atomic<DWORD> presenter{ 0 };
    // since the last log line (under lock)
    unsigned long long asked = 0, waits = 0, timeouts = 0; double waitedMs = 0, longestMs = 0; unsigned mostInFrame = 0;
};
static Pace p;

// The game's queues of cells to attach and to remove (TES 0x145aa4288 -> +0x18 GridCellArray; HandleQueuedLoadedAreaShift's job alone changes them while a step runs)
struct CellQueue { struct Item { void* cell; unsigned state; } *item; unsigned capacity, pad; unsigned size, pad2; };
static_assert(sizeof(CellQueue) == 24, "BSTArray");
static bool g_cellSteps = false, g_known = false;   // the settings were found and written; this is the game's executable
static const CellQueue* Queues()   // [0] attach, [1] remove
{
    static char* const exe = (char*)GetModuleHandleA(nullptr); char* tes = *(char**)(exe + RVA(0x5aa4288)); char* grid = tes ? *(char**)(tes + 0x18) : nullptr;
    return grid ? (const CellQueue*)(grid + 0x28) : nullptr;
}
static void CellSteps(unsigned bits)
{
    static bool done = false; if (done) return; done = true;
    char* const exe = (char*)GetModuleHandleA(nullptr); bool good = false;
    unsigned char* const attach = (unsigned char*)exe + RVA(0x36d9b90); unsigned char* const remove = (unsigned char*)exe + RVA(0x36d9ba8);
    __try { good = !strcmp(*(const char**)(attach + 8), "bProgressiveCellAttach:General") && !strcmp(*(const char**)(remove + 8), "bProgressiveCellDetach:General") && *attach <= 1 && *remove <= 1; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (good) { if (bits & 1) *attach = 1; if (bits & 2) *remove = 1; g_known = true; g_cellSteps = (bits & 1) != 0; }
    Log("gameload: cells attached %s, removed %s (F4RHI_GAME_CELLSTEPS=%u)%s", bits & 1 ? "in three steps" : "whole", bits & 2 ? "in four steps" : "whole", bits, good ? "" : ": the game's settings were not found, nothing changed");
}

static bool CellsWaiting() { __try { const CellQueue* q = Queues(); return q && (q[0].size || q[1].size); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // cells to attach or to remove
// F4RHI_GAME_POSTLOAD: what the next frames' "IO" job may take, written into the game's setting. The job reads it once when it begins.
static void PostLoad(unsigned least)
{
    static unsigned* setting = nullptr; static unsigned own = 0; static bool looked = false; char* const exe = (char*)GetModuleHandleA(nullptr);
    if (!looked) {
        looked = true; bool good = false; unsigned* const v = (unsigned*)(exe + RVA(0x384dce0));
        __try { good = !strcmp(*(const char**)(exe + RVA(0x384dce8)), "iPostProcessMilliseconds:BackgroundLoad") && !strcmp(*(const char**)(exe + RVA(0x36d9b98)), "bProgressiveCellAttach:General"); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (good && *v > least && *v <= 100) { setting = v; own = *v; }
        Log("gameload: files read are handed to the world for at least %u ms a frame instead of %u (F4RHI_GAME_POSTLOAD)%s", least, good ? *v : 0, setting ? "" : ": not changed (the game's setting was not found, or is not more than that)");
    }
    if (!setting) return;
    static double last = 0, mean = 0, emptyAt = 0; static unsigned long long frames = 0, at[8] = {}; static double longest = 0;
    const double now = NowMs(), frame = now - last; last = now; unsigned ms = own;
    const char* const io = *(char* const*)(exe + RVA(0x5fff088)); const unsigned waiting = io ? *(const volatile unsigned*)(io + VER(0x135c, 0x13dc)) : 0;   // IOManager (made once at start-up), PostProcessQueue.uiCount: read and waiting to be handed over
    if (!waiting) emptyAt = now;
    if (!OnMainThread() || frame >= 25) { mean = 0; emptyAt = now; }   // the loading screen's thread presents, or the game is slow: the game's own figure
    else {
        mean = mean > 0 ? mean + (frame - mean) / 8 : frame;
        ms = (unsigned)(own * mean * 60 / 1000 + 0.5); if (ms < least) ms = least;   // the work a second of the game at 60 pictures a second
        if (CellsWaiting()) ms = 1;   // the same frame attaches or removes a cell
        const double behind = now - emptyAt; if (behind > longest) longest = behind;
        if (behind > 200) ms = own; else if (behind > 100 && ms < least + 1) ms = least + 1;
        if (ms > own) ms = own;
    }
    if (*setting != ms) *setting = ms;
    ++at[ms < 7 ? ms : 7];
    if (++frames % 3600 == 0 && (SceneReports() || joblog::out)) { Log("gameload: ms a frame for files read, in 3600 presents: 1: %llu, 2: %llu, 3: %llu, 4: %llu, 5: %llu, more: %llu; the queue was not empty for at most %.0f ms", at[1], at[2], at[3], at[4], at[5], at[6] + at[7], longest); for (auto& v : at) v = 0; longest = 0; }
}

// Every present of the game (F4RHI_Frame, the presenting thread).
static void Frame()
{
    const Config& c = Cfg();
    if (c.cellSteps || c.shiftMs) CellSteps(c.cellSteps);
    if (c.postLoad) PostLoad(c.postLoad);
    static bool said = false;
    if (!said) { said = true; if (c.paceCount || c.swaps || c.pollMs || c.shiftMs) Log("gameload: texture upgrades a frame %u (%.0f MB; 0 = no limit), texture swaps a frame %u (0 = the game's 32), load poll slice %u ms (0 = the game's 50 ms sleep), shift log from %.1f ms (0 = off)", c.paceCount, c.paceBytes / 1048576.0, c.swaps, c.pollMs, c.shiftMs); }
    if (!c.paceCount) return;
    p.presenter.store(GetCurrentThreadId(), std::memory_order_relaxed);
    AcquireSRWLockExclusive(&p.lock);
    if (p.count > p.mostInFrame) p.mostInFrame = p.count;
    ++p.frame; p.count = 0; p.bytes = 0; p.stalled = false;
    const bool report = (p.frame % 3600) == 0 && p.asked != 0;
    const unsigned long long asked = p.asked, waits = p.waits, timeouts = p.timeouts; const double waited = p.waitedMs, longest = p.longestMs; const unsigned most = p.mostInFrame;
    if (report) { p.asked = p.waits = p.timeouts = 0; p.waitedMs = p.longestMs = 0; p.mostInFrame = 0; }
    ReleaseSRWLockExclusive(&p.lock);
    WakeAllConditionVariable(&p.next);
    if (report) Log("gameload: texture upgrades and lowerings in 3600 presents: %llu asked for, %llu waited for the next present (%.0f ms in all, longest %.1f ms, %llu ran out), most in one frame %u", asked, waits, waited, longest, timeouts, most);
}

// The thread that is about to ask the creator thread for an upgraded texture of `bytes` bytes.
static void TexturePace(unsigned bytes)
{
    const Config& c = Cfg();
    if (!c.paceCount || GetCurrentThreadId() == p.presenter.load(std::memory_order_relaxed)) return;
    const double t0 = NowMs(); bool waited = false, ranOut = false;
    AcquireSRWLockExclusive(&p.lock);
    for (;;) {
        const bool room = p.count < c.paceCount && (!c.paceBytes || p.count == 0 || p.bytes + bytes <= c.paceBytes);   // the first of a frame always goes, whatever its size
        if (room || p.stalled) break;
        const double left = 25.0 - (NowMs() - t0);
        if (left < 1.0) { p.stalled = true; ranOut = true; break; }
        waited = true;
        SleepConditionVariableSRW(&p.next, &p.lock, (DWORD)left, 0);
    }
    ++p.count; p.bytes += bytes; ++p.asked;
    if (waited) { const double ms = NowMs() - t0; ++p.waits; p.waitedMs += ms; if (ms > p.longestMs) p.longestMs = ms; if (ranOut) ++p.timeouts; }
    ReleaseSRWLockExclusive(&p.lock);
}

// The shift probe. One thread at a time is in the game's function (it is one job), so plain statics.
// Stages: 0 a shift begins; 1 queued attaches and detaches flushed; 2 loader tasks post-processed, cancelled or waited
// for; 3 grid moved and loaded (GridArrayLoad); 4 grass of the row that left, edge visibility; 5 unused textures
// purged; 6 distant terrain updated; 7 the shift is over (visibility data); 8 / 9 around the one-cell step of a frame.
static void Shift(int stage)
{
    if (stage == 0 && g_cellSteps) {   // the game is about to finish all queued cells whole, from the beginning: one that is part of the way in would be attached twice
        const CellQueue* q = Queues(); int more = 3; auto step = reinterpret_cast<void (*)(void*, bool)>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x1d38e0));
        while (q && more-- && q[0].size && q[0].item[0].state) { step((char*)q - 0x28, false); static bool said = false; if (!said) { said = true; Log("gameload: a cell part of the way in was finished before the next shift"); } }
    }
    const double least = Cfg().shiftMs; if (!least) return;
    static int kind = 0; static unsigned state = 0;
    if (stage == 8) { const CellQueue* q = g_known ? Queues() : nullptr; kind = q && q[0].size ? 1 : q && q[1].size ? 2 : 0; state = kind ? q[kind - 1].item[0].state : 0; }
    static double start = 0, prev = 0, part[8] = {}, stepStart = 0; static unsigned long long shifts = 0; static bool open = false;
    const double now = NowMs();
    if (stage == 0) { start = prev = now; for (double& v : part) v = 0; open = true; return; }
    if (stage >= 1 && stage <= 7) {
        if (!open) return;
        part[stage] += now - prev; prev = now;
        if (stage == 7) {
            open = false; ++shifts; const double total = now - start;
            if (total >= least) Log("gameload: shift %llu at present %llu took %.1f ms on thread %lu: flush of queued cells %.1f, loader tasks %.1f, grid load %.1f, grass and edges %.1f, texture purge %.1f, distant terrain %.1f, visibility and the rest %.1f",
                shifts, (unsigned long long)g_presentIndex, total, GetCurrentThreadId(), part[1], part[2], part[3], part[4], part[5], part[6], part[7]);
        }
        return;
    }
    if (stage == 8) { stepStart = now; return; }
    if (stage == 9 && stepStart) { const double ms = now - stepStart; stepStart = 0; if (ms >= least) Log("gameload: one-cell attach or detach step at present %llu took %.1f ms on thread %lu: %s, step %u", (unsigned long long)g_presentIndex, ms, GetCurrentThreadId(), kind == 1 ? "attach" : kind == 2 ? "remove" : "?", state); }
}

}   // namespace gameload

// Told by TES::HandleQueuedLoadedAreaShift 0x1400f5d60 where it is (stages above). Nothing unless F4RHI_GAME_SHIFTLOG.
extern "C" __declspec(dllexport) void __cdecl F4RHI_GameShift(int stage) { gameload::Shift(stage); }

// Asked by BSGraphics::LoadTextureData 0x141d37190 before it queues the upgrade of a texture that is already shown, and
// by BSGraphics::Renderer::TextureDegrade 0x141d36590 before it queues a lowered one (bytes 0).
extern "C" __declspec(dllexport) void __cdecl F4RHI_GameTexPace(unsigned int bytes) { if (bytes) texahead::Queued(); gameload::TexturePace(bytes); }
// Asked by FUN_141d4b580 (the render thread's swap of upgraded textures) once a call. 0: the game's own count.
extern "C" __declspec(dllexport) unsigned int __cdecl F4RHI_GameTexSwaps(void) { return gameload::Cfg().swaps; }
// Asked by IOManager::LoadQueuedPriority 0x141ca3a10 once a call. 0: the game's own 50 ms sleep.
extern "C" __declspec(dllexport) unsigned int __cdecl F4RHI_GameLoadPoll(void) { return gameload::Cfg().pollMs; }
