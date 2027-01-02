// The walk that stays diagonal (F4RHI_WALKFIX; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// With a weapon drawn, the direction of a walk or run is blended by a node of its own in the animation graph
// (BSCyclicBlendTransitionGenerator, 28 of them in WeaponBehavior.hkx). Two events hold the direction and let it go again: CyclicFreeze
// and CyclicCrossBlend. Letting go of the aim while walking sends the first and never the second (it is the exit event of
// SightedLocomotion). In most cases another pair of events, for the change from one node to the next (modes 4 and 2), lets the direction go
// within the same frame. Whoever stops and sets off again while the aim is still blending out (a quarter of a second) gets only the first,
// and goes on in the direction of that moment, whatever is pressed, until he stands still. The movement comes out of the animation, so
// he really goes there. The node has no time limit. Here it has:
// a quarter of a second for a held direction, one second for a change of nodes. Then it is let go, as the second event would do it.
namespace walk {
using Fn = void (*)(char* node, const void* context, float dt); static Fn was = nullptr; static std::atomic<bool> on{ false }; static std::atomic<unsigned> freed{ 0 };
static constexpr size_t kMode = 0x110, kHeldFor = 0x114, kAsked = 0xd8; static constexpr float kLongest = 0.25f, kChange = 1;   // +0x111 .. +0x117 are the padding behind the last member
static void (*heard)(const char* node, int mode, float held) = nullptr;   // (the test's log)
static void Update(char* node, const void* context, float dt)
{
    float& held = *reinterpret_cast<float*>(node + kHeldFor);
    const char mode = node[kMode]; if (mode != 1 && mode != 4) held = 0;
    else { if (!(held >= 0 && held < 1e6f)) held = 0; held += dt; if (heard) heard(node, mode, held);
        if (held > (mode == 1 ? kLongest : kChange) && on.load(std::memory_order_relaxed)) { node[kMode] = 2; held = 0; freed.fetch_add(1, std::memory_order_relaxed); } }
    was(node, context, dt);
}
static void Tick()   // every frame, on the game's main thread; the animations run on others
{
    static UINT n = 0; static bool asked = false; if (n++ % 30 || !OnMainThread()) return; const bool want = EnvIs("F4RHI_WALKFIX", "1");
    if (want && !asked) { asked = true; char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); __try { void** const s = reinterpret_cast<void**>(e + RVA(0x2ea4378)); DWORD old; if (*s == e + RVA(0x1f63e60) && VirtualProtect(s, 8, PAGE_READWRITE, &old)) { was = reinterpret_cast<Fn>(*s); MemoryBarrier(); *s = (void*)Update; VirtualProtect(s, 8, old, &old); } } __except (EXCEPTION_EXECUTE_HANDLER) {} Log("walk direction: %s", was ? "a direction that stays held is let go (F4RHI_WALKFIX=1)" : "the game's table is not as expected; left alone"); }
    on = want && was; static unsigned said = 0; const unsigned now = freed.load(); if (now != said && said < 20) { Log("walk direction: let go %u times so far", now); said = now; }
}
}
