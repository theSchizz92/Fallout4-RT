// The T-pose (F4RHI_TPOSEFIX; docs\port\CHANGES.md 3.13). Part of f4rhi.cpp.
//
// The files of the animations are read while the game runs. A clip that is started before its file is there gets a stand-in instead,
// the skeleton's pose of rest with the arms out (hkbClipGenerator::activate 0x1418aa790, hkaReferencePoseAnimation), and keeps it for as long as it
// plays, also when the file has long arrived: nothing looks again. An idle or a walk that goes round plays until the character does
// something else. As the steps come out of the animation, such a character also walks on the spot. Here a playing clip that has
// the stand-in asks again a few times a second, by the game's own lookup, and is started anew once its animation is there. The
// game's update does the same for clips it has held back.
namespace tpose {
using Update = void (*)(char* clip, void* const* context, float dt); static Update was = nullptr; static std::atomic<bool> on{ false }; static std::atomic<unsigned> frame{ 0 }, healed{ 0 };
static void (*heard)(const char* clip) = nullptr;   // (the test's log)
static char* Exe() { static char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); return e; }
static bool StandIn(const char* binding) { const char* const a = binding ? *reinterpret_cast<const char* const*>(binding + 0x18) : nullptr; return a && *reinterpret_cast<const char* const*>(a) == Exe() + RVA(0x2de42f8); }
static void Clip(char* clip, void* const* context, float dt)   // hkbClipGenerator::update, on any of the threads that move the characters
{
    const bool look = on.load(std::memory_order_relaxed);
    if ((look || heard) && StandIn(*reinterpret_cast<const char* const*>(clip + 0xe8))) {
        if (heard) heard(clip); const uintptr_t kind = *reinterpret_cast<const uintptr_t*>(clip + 0x30);   // 4: a clip whose file is read when needed; 8: an idle
        if (look && (kind == 4 || kind == 8) && (frame.load(std::memory_order_relaxed) + (reinterpret_cast<uintptr_t>(clip) >> 5)) % 6 == 0) {
            char* const files = *reinterpret_cast<char**>(Exe() + RVA(0x5b06900)); void** const table = files ? *reinterpret_cast<void***>(files) : nullptr;
            const char* const got = table ? reinterpret_cast<const char* (*)(void*, void* const*, char*)>(table[kind == 4 ? 1 : 2])(files, context, clip) : nullptr; const char* const binding = got ? *reinterpret_cast<const char* const*>(got + 0x10) : nullptr;
            if (binding && *reinterpret_cast<const char* const*>(binding + 0x18) && !StandIn(binding)) { void** const own = *reinterpret_cast<void***>(clip); reinterpret_cast<void (*)(char*, void* const*)>(own[10])(clip, context); reinterpret_cast<void (*)(char*, void* const*)>(own[7])(clip, context); healed.fetch_add(1, std::memory_order_relaxed); }   // deactivate, activate
        }
    }
    was(clip, context, dt);
}
static void Tick()   // every frame, on the game's main thread
{
    ++frame; static UINT n = 0; static bool asked = false; if (n++ % 30 || !OnMainThread()) return; const bool want = EnvIs("F4RHI_TPOSEFIX", "1");
    if (want && !asked) {
        asked = true; char* const e = Exe();
        __try {
            void** const s = reinterpret_cast<void**>(e + RVA(0x2dce288)); DWORD old;   // the clip's table: 7 activate, 8 update, 10 deactivate
            if (s[7] == e + RVA(0x18aa790) && s[8] == e + RVA(0x18aae20) && s[10] == e + RVA(0x18ab260) && VirtualProtect(s + 8, 8, PAGE_READWRITE, &old)) { was = reinterpret_cast<Update>(s[8]); MemoryBarrier(); s[8] = (void*)Clip; VirtualProtect(s + 8, 8, old, &old); }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("T-pose: %s", was ? "clips whose animation arrives late are started again (F4RHI_TPOSEFIX=1)" : "the game's table is not as expected; left alone");
    }
    on = want && was; static unsigned said = 0; const unsigned now = healed.load(); if (now != said) { static int lines = 0; if (lines++ < 20) Log("T-pose: %u clips have got their animation late so far", now); said = now; }
}
}
