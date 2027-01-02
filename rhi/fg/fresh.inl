// The newest input in the picture (F4RHI_FRESH; docs\port\CHANGES.md 3.10, "The newest input in the picture"). Part of f4rhi.cpp.
//
// How a mouse movement gets into the picture (1.10.163, from its source and a recording of its jobs):
//   1. Main's loop (0x140d36d50) takes Windows' messages (0x140d38b40); WM_INPUT adds the movement up in the mouse device. Then comes
//      Main::OnIdle (0x140d38e60), which wakes the thread that runs the frame's job lists (0x140cbcf70), draws and presents.
//   2. At the end of the lists, about when the frame is presented, a job (0x140cbe5a0 calls 0x140cbe2c0) asks the mouse and the gamepad, moves
//      the player, sets the camera and launches the visibility query. The main thread waits for the end of the lists (0x140cbcfa0).
//   3. The next round draws that camera.
// The wait that keeps the card from falling behind (Reflex' sleep point, frame generation's own) stood at the top of OnIdle: after the
// camera was set and before it was drawn. And the movement in that camera came from the messages taken before the frame before. So a
// picture showed a mouse movement from one rendered frame and one wait ago: about 14 ms at 115 rendered frames a second, 20 ms at the 79
// that twofold frame generation leaves under a 165 Hz display. A gamepad, asked in 2, was late by the wait alone. No latency figure
// shows this: they all begin after the wait.
// With the switch on, the wait is taken between the present and the end of the lists, WM_INPUT is taken once more right after it, and the
// job of 2 is held until then. The order of the game's work is the same; what is lost is that the job and the query no longer run
// beside the present and the wait.
// (F4RHI_FRESH: 0 off, anything else on; the menu writes 3.)
namespace fresh {
using JobFn = void (*)(void*); static JobFn was = nullptr; static void* endWas = nullptr; static bool off = false;   // off: the main thread did not come three times in a row: not tried again
static std::atomic<bool> on{ false };       // for the frame that runs: written at the top of OnIdle, when no list runs
static HANDLE go = nullptr; static bool slept = false; static std::atomic<int> lateInRow{ 0 };
static std::atomic<double> readAt{ 0 }, usedAt{ 0 }, askedAt{ 0 };   // when the messages were last taken; what of it the camera to be drawn has; when the job asked the devices
static struct Sums { unsigned frames = 0, drawn = 0, messages = 0; double mouse = 0, pad = 0, mouseMost = 0, slept = 0, lists = 0, listsMost = 0; } sums; static std::atomic<unsigned> late{ 0 };
static char* Lists() { char* const p = *reinterpret_cast<char**>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x5a6bd88)); return p && *reinterpret_cast<int*>(p + 0x68) == 1 ? p : nullptr; }   // the thread that runs the lists, while it has a frame's

static void Job(void* a)   // on a job thread: 0x140cbe2c0
{
    if (on.load(std::memory_order_acquire)) { if (WaitForSingleObject(go, 50) == WAIT_TIMEOUT) { late.fetch_add(1); lateInRow.fetch_add(1); } else lateInRow.store(0); }
    usedAt.store(readAt.load()); askedAt.store(NowMs()); was(a);
}
// In place of 0x140cbcfa0, whose only caller is OnIdle, right after Main::Swap: the main thread waits for the end of the lists.
static void End()
{
    char* const lists = Lists(); if (!lists) return;
    if (on.load(std::memory_order_relaxed)) {
        const double t = NowMs(); ReflexFrameStart(); slept = true; sums.slept += NowMs() - t;
        MSG m; int taken = 0; while (taken < 512 && PeekMessageA(&m, nullptr, WM_INPUT, WM_INPUT, PM_REMOVE)) { DispatchMessageA(&m); ++taken; }   // the mouse and the keys, through the game's own window procedure
        sums.messages += taken; readAt.store(NowMs()); if (rx.on) f4reflex::Mark(f4reflex::InputSample); SetEvent(go);
    }
    const double t = NowMs(); *reinterpret_cast<int*>(lists + 0x68) = 0; WaitForSingleObjectEx(*reinterpret_cast<HANDLE*>(lists + 0x60), INFINITE, FALSE);
    const double w = NowMs() - t; sums.lists += w; if (w > sums.listsMost) sums.listsMost = w;
}
static void Report()
{
    if (sums.drawn) Log("fresh input: F4RHI_FRESH=%d, %u frames of play: when a picture's drawing begins, the mouse movement in it was read %.1f ms before (at most %.1f), the gamepad %.1f ms; the wait before the camera is set %.2f ms a frame, then %.2f ms for the game to set it (longest %.1f); %.1f mouse and key messages a frame taken after the wait; the job went on without the main thread %u times",
        on.load() ? 1 : 0, sums.drawn, sums.mouse / sums.drawn, sums.mouseMost, sums.pad / sums.drawn, sums.slept / sums.frames, sums.lists / sums.frames, sums.listsMost, sums.messages / (double)sums.frames, late.exchange(0));
    sums = Sums();
}
// The top of Main::OnIdle, right after the game has taken Windows' messages; no list runs. True: this frame's wait has been taken already.
static bool FrameStart()
{
    static unsigned n = 0; static bool tried = false; const bool had = slept; slept = false;
    if (n++ % 30 == 0) {
        char e[8]; const bool want = f4opt::Env("F4RHI_FRESH", e, sizeof e) && atoi(e) != 0 && !off;
        if (want && !tried) {
            tried = true; static const unsigned char first[] = { 0x48, 0x8b, 0x0d, 0xe1, 0xed, 0xda, 0x04, 0x48, 0x85, 0xc9 }, first2[] = { 0x48, 0x8b, 0x0d, 0x29, 0xc1, 0x6c, 0x02, 0x48, 0x85, 0xc9 }, whole[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 }; go = CreateEventA(nullptr, FALSE, FALSE, nullptr);
            const bool in = go && (GameNew() ? detour::Entry("the job that sets the camera", 0xbd6850, whole, sizeof whole, (void*)Job, (void**)&was) : detour::Call("the job that sets the camera", 0xcbe5b2, 0xcbe2c0, (void*)Job, (void**)&was))   // (1.11.240 has the whole job in one function: it waits at its start)
                && detour::Entry("the main thread's wait for the job lists", RVA(0xcbcfa0), VER(first, first2), sizeof first, (void*)End, &endWas);   // (End does all that function did: what it was is not called)
            Log("fresh input: %s", in ? "the wait is taken before the camera is set, and the mouse is read after it (F4RHI_FRESH)" : "the game's code is not as expected: F4RHI_FRESH does nothing"); if (!in) off = true;
        }
        const bool now = want && !off; if (now != on.load()) { Report(); on.store(now, std::memory_order_release); }
    }
    if (on.load() && lateInRow.load() >= 3) { off = true; on.store(false); Log("fresh input: the job waited 50 ms for the main thread three times in a row: F4RHI_FRESH is off until the next start"); }
    if (go) ResetEvent(go);
    readAt.store(NowMs()); return had;
}
static void DrawStart()   // the simulation is done, drawing begins
{
    ++sums.frames; const double now = NowMs(), u = usedAt.exchange(0); if (u > 0 && now - u < 250) { ++sums.drawn; sums.mouse += now - u; if (now - u > sums.mouseMost) sums.mouseMost = now - u; sums.pad += now - askedAt.load(); }
    if (sums.frames >= 600) Report();
}
}
