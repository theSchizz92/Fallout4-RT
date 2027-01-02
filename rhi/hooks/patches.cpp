// What we do at the places of sites.txt, but for the lighting function (patches_light.inl) and the draw packets (patches_draw.inl).
// From Afterglow (https://github.com/local-ai-demon/afterglow, plugin/, 30 December 2026; MIT, LICENSE-f4rhi.md), which made these hooks from this
// project's changes to the game's source, and for 1.11.240 (1 January 2027). Here: without Afterglow's own features, with what 1.4 changed since.
// The comment of each group says why; the F4RHI_* functions are in rhi/.
#include "patches.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

// --- the device and the frame ------------------------------------------------------------------------------------------------------------
CALL(CreateDevice, long, (void* adapter, int type, void* software, unsigned flags, const void* levels, unsigned levelCount, unsigned sdk, const void* desc, void** chain, void** device, void* level, void** context))
{
    return F4RHI_CreateDeviceAndSwapChain(adapter, type, software, flags, levels, levelCount, sdk, desc, chain, device, level, context);
}
MID(PresentFrame) { F4RHI_Frame(Renderer(), Targets(), G<void*>(AT(0x1461ddc68))); }
MID(PresentBarrier) { if (F4RHI_LoadFlags() & 1) c.Goto(AT(0x141d0b6aa)); }          // the loading thread is not stopped for each picture

// Jitter: ours in place of the game's for temporal upscaling
WRAP(TemporalData, void, (char* state))
{
    const bool on = *(int*)(state + VER(0xa8, 0xac)) != 0;   // (a menu may have the anti-aliasing left out, the offsets are 0 then: F4RHI_Jitter decides)
    o_TemporalData(state);
    if (on) F4RHI_Jitter((float*)(state + 4), (float*)(state + 8), *(unsigned*)(state + 0x78), *(unsigned*)(state + 0x7c));   // the size of the picture
}

// Latency markers, and the visibility jobs started before the game's own work of the frame
static void* s_main;
WRAP(OnIdle, void, (void* self)) { s_main = self; F4RHI_ReflexMark(0); o_OnIdle(self); }
CALL(IdleLoadedCells, void*, (void* a, void* b, void* c, void* d))
{
    if (G<bool>(AT(0x145aa425c)) && F4RHI_Umbra(0, 0) && !Fn<bool(void*)>(AT(0x1427ae2d0))(G<void*>(AT(0x1458d0aa8)))) Fn<void(void*)>(AT(0x140d3c120))(s_main);
    return o_IdleLoadedCells(a, b, c, d);
}
MID(IdleAfterCells) { F4RHI_ReflexMark(1); }
CALL(IdleDraw, void*, (void* a, float b, void* c, void* d)) { F4RHI_ReflexMark(2); return o_IdleDraw(a, b, c, d); }
MID(IdleDrawMid) { F4RHI_ReflexMark(2); }      // (names of their own: 1.11.240 has that function within another, sites_240.txt)

// Frame generation: the picture without the HUD
static bool s_background;
WRAP(DrawWorldAndUi, void, (void* self, bool background)) { s_background = background; o_DrawWorldAndUi(self, background); }
CALL(DrawUi, void*, (void* a, void* b, void* c, void* d)) { F4RHI_FgHudless(s_background ? 1 : 0); return o_DrawUi(a, b, c, d); }

// Menus at full size over a world at the render scale
static void MenuScale(int stage) { if (F4RHI_LoadScale(stage, Targets())) RatiosChanged(); }
CALL(SwapMenusBegin, void*, (void* a, void* b, void* c, void* d)) { void* r = o_SwapMenusBegin(a, b, c, d); MenuScale(3); return r; }
CALL(SwapMenusEnd, void*, (void* a, void* b, void* c, void* d)) { void* r = o_SwapMenusEnd(a, b, c, d); MenuScale(2); return r; }
static int PipboyScale(int stage) { const int r = F4RHI_PipboyScale(stage, Targets()); if (r && stage) RatiosChanged(); return r; }
WRAP(MenuPrepasses, void, (char* self))
{
    const bool own = *(int*)(self + 0x68) == 0;
    if (own) PipboyScale(1);
    o_MenuPrepasses(self);
    if (own) PipboyScale(2);
}
WRAP(TargetRatios, void, (char* self, void* b, void* c, void* d, void* e))
{
    unsigned& force = *(unsigned*)(self + VER(0xfb4, 0xfe8)); const unsigned was = force;        // "full resolution": not while the Pip-Boy keeps the render scale
    if (was && PipboyScale(0)) { force = 0; o_TargetRatios(self, b, c, d, e); force = was; }
    else o_TargetRatios(self, b, c, d, e);
}

// --- game speed and frame rate apart -----------------------------------------------------------------------------------------------------
// The game has steps "per frame" made for 60 frames a second. Each is scaled by the length of the frame here.
enum { kPrecise = 1, kCloth = 2, kTimeRamp = 4, kFactors = 8, kInput = 0x10, kStreaming = 0x20, kLoadScreen = 0x40 };   // bits of F4RHI_FrameTimeFlags
static bool Time(unsigned bit) { return (F4RHI_FrameTimeFlags() & bit) != 0; }
static float Frames(float seconds) { const float n = seconds * 60.0f; return !(n > 0.0f) ? 0.0f : n > 4.0f ? 4.0f : n; }
static float Keep(float perFrame, float frames) { return powf(perFrame, frames); }   // what is left of a part kept once a frame

MID(ActorDeadZone) { if (Time(kFactors)) { const float n = Frames(RealDelta()); if (n > 0.0f && n < 1.0f) c.f(0) *= n * n; } }
MID(LockpickCursor) { if (Time(kInput)) c.f(VER(1, 0)) *= Frames(RealDelta()); }
MID(RunToWalk) { if (Time(kFactors)) c.f(1) *= 2.0f * Keep(0.5f, Frames(*(float*)(*(char**)c.r15 + 0xc4))); }   // (the game halves it next)
MID(SlopeBlend) { if (Time(kFactors)) c.f(4) = 1.0f - Keep(0.7f, Frames(AppDelta())); }
MID(SitLookYaw) { if (Time(kFactors)) c.f(0) *= Frames(RealDelta()); }
MID(SitLookPitch) { if (Time(kFactors)) c.f(1) *= Frames(RealDelta()); }
MID(CameraZoom) { if (Time(kFactors)) c.f(0) *= Frames(RealDelta()); }
MID(RadsMeter)
{
    if (Time(kFactors) && GameNew()) { const float old = *(float*)(c.rbx + 0x160), k = Keep(0.9f, Frames(AppDelta())); c.f(6) = old * k + (c.f(6) - 0.9f * old) * 10.0f * (1.0f - k); return; }   // (the sum is made already)
    if (Time(kFactors)) { const float k = Keep(0.9f, Frames(AppDelta())); c.f(0) = *(float*)(c.rdi + 0x160) * k + c.f(1) * (1.0f - k); }
}
MID(RadsMeterFade) { if (Time(kFactors)) c.f(1) = *(float*)(VER(c.rdi, c.rbx) + 0x160) * Keep(0.9f, Frames(AppDelta())); }
MID(LockpickMouse) { if (Time(kInput)) { c.f(1) *= 1.0f / 60.0f; c.Goto(AT(0x14129ca3a)); } }   // mouse counts are no speed: not times the frame's length
MID(ScriptClock)   // whole milliseconds a frame: the rest is carried over
{
    static float carry; if (!Time(kPrecise)) return;
    float& ms = c.f(VER(0, 1)); const float exact = ms + carry; carry = exact - (float)(int64_t)exact; ms = exact;
}

// The game's timers count in whole milliseconds; ours keeps the exact time of each beside it
struct TimerCount { volatile LONG64 timer; LONG64 last; float seconds; bool good; };
static TimerCount s_timers[32];
static TimerCount* TimerOf(const void* timer, bool add)
{
    for (TimerCount& t : s_timers) {
        LONG64 owner = t.timer; if (!owner && add) owner = InterlockedCompareExchange64(&t.timer, (LONG64)timer, 0);
        if (owner == (LONG64)timer || (!owner && add)) return &t;
    }
    return nullptr;
}
WRAP(TimerUpdate, void, (void* timer, unsigned time))
{
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    if (TimerCount* t = TimerOf(timer, true)) {
        const LONG64 ticks = now.QuadPart - t->last, second = G<LONG64>(AT(0x145b5b6b0));
        t->good = t->last && ticks > 0 && second > 0; if (t->good) t->seconds = (float)((double)ticks / (double)second);
        t->last = now.QuadPart;
    }
    o_TimerUpdate(timer, time);
}
MID(TimerDelta) { if (Time(kPrecise)) if (TimerCount* t = TimerOf((void*)c.r8, false)) if (t->good) c.f(VER(0, 2)) = t->seconds > 0.166f ? 0.166f : t->seconds < 0.001f ? 0.001f : t->seconds; }
MID(TimeRamp) { if (Time(kTimeRamp) && RealDelta() > 0.0f) { const float n = RealDelta() * 60.0f; c.f(VER(2, 3)) *= n > 10.0f ? 10.0f : n; } }
MID(ClothSteps) { if (Time(kCloth)) c.Goto(AT(0x141d6f8b2)); }                        // no forced step each frame: cloth runs on the time that has passed
MID(ClothTiming) { if (!(uint32_t)c.rcx && Time(kCloth)) c.rcx = 1; }
MID(QueueBudget) { if (*(int*)(c.r15 + VER(0x1424, 0x14a4)) == 6 && Time(kStreaming)) { const float n = Frames(RealDelta()); if (n > 0.0f && n < 1.0f) c.rax = (uint64_t)(int64_t)((float)(int64_t)c.rax * (n < 0.25f ? 0.25f : n)); } }

// --- loading -----------------------------------------------------------------------------------------------------------------------------
// The loading screen: drawn at a fixed rate and at full size, not as often as the processor can beside the loading
static LONG64 s_loadFrame;
CALL(LoadingFrame, void*, (void* a, void* b, void* c, void* d)) { LARGE_INTEGER now; QueryPerformanceCounter(&now); s_loadFrame = now.QuadPart; return o_LoadingFrame(a, b, c, d); }
CALL(LoadingDraw, void*, (void* a, void* b, void* c, void* d)) { MenuScale(1); void* r = o_LoadingDraw(a, b, c, d); MenuScale(2); return r; }
CALL(LoadingFrameEnd, void*, (void* a, void* b, void* c, void* d))
{
    void* r = o_LoadingFrameEnd(a, b, c, d); const unsigned flags = F4RHI_FrameTimeFlags(); unsigned ms = flags >> 8 & 0xff;
    if (flags & kLoadScreen) {
        if (!ms) ms = 16;
        LARGE_INTEGER now; QueryPerformanceCounter(&now); const LONG64 second = G<LONG64>(AT(0x145b5b6b0)); LONG64 spent = second > 0 ? (now.QuadPart - s_loadFrame) * 1000 / second : 0; if (spent < 0) spent = 0;
        const unsigned least = (ms + 1) / 2; ms = spent >= (LONG64)(ms - least) ? least : ms - (unsigned)spent;
    }
    if (ms && !F4RHI_LoadHolding()) Sleep(ms);
    return r;
}
MID(LoadingHold) { const DWORD slice = F4RHI_FastLoadOn() ? 2 : 8; const int limit = F4RHI_FastLoadOn() ? 8000 : 2000; for (int i = 0; i < limit && !F4RHI_LoadReady(); ++i) Sleep(slice); }   // the screen stays until the world can be drawn whole
MID(LoadingPoll)   // the loading thread's sleep of 50 ms ends when there is work
{
    if (c.rcx != 50) return;
    unsigned slice = F4RHI_GameLoadPoll(), slept = 0; if (!slice) return; if (slice > 25) slice = 25;
    do { Sleep(slice); slept += slice; } while (slept < 50 && *(volatile int*)(c.rbx + VER(0x1430, 0x14b0)) == 0 && *(volatile int*)(c.rbx + VER(0x135c, 0x13dc)) != 0);
    c.r14 += slept; c.Goto(AT(0x141ca3bec));
}

// Textures: unpacked ahead on several threads
struct MipChunk { uint64_t offset; unsigned packed, unpacked; unsigned short firstMip, lastMip; };
struct MipStream { void* detail; const MipChunk* chunks; const unsigned* sizes; char state[0x2c]; unsigned currentChunk, currentMip, first, last; };
struct MipReader { const char* input; const char* current; };
static bool MipsReady(MipReader* self, MipStream* s, char* dest)   // done on our threads; false: the game is to do it
{
    if (!F4RHI_TexInflate(self->input, s->chunks, s->sizes, s->first, s->last, dest)) return false;
    const char* at = self->input; unsigned i = s->first; for (; i <= s->last; ++i) at += s->chunks[i].packed;
    self->current = at; s->currentChunk = i; return true;
}
WRAP(ReadMips, bool, (MipReader* self, MipStream* s, char* dest)) { return MipsReady(self, s, dest) || o_ReadMips(self, s, dest); }
// 1.11.240: the reader is part of its caller there, which finds it in the stream itself (none: the read goes another way)
WRAP(ReadMipsOf, bool, (MipStream* s, char* dest)) { MipReader* const self = *(MipReader**)s->state; return (self && MipsReady(self, s, dest)) || o_ReadMipsOf(s, dest); }
static void TellReads(char* r)   // the requests of a list whose file data is there
{
    const int n = VER(0, 8);
    for (; r; r = *(char**)(r + 0xb0 + n))
        if (*(volatile unsigned*)(r + 0xf8 + n) >= *(unsigned*)(r + 0xfc + n) && *(void**)(r + 0xe0 + n) && *(int*)(r + 0x104 + n) != 1)
            F4RHI_TexAhead(*(void**)(r + 0xe0 + n), r + *(unsigned short*)(r + VER(0xe, 0x10)), (const unsigned*)(r + 0x80 + n), *(unsigned short*)(r + 0x100 + n), *(unsigned short*)(r + 0x102 + n));
}
MID(TextureQueue) { TellReads((char*)VER(c.rax, c.r13)); }
CALL(TextureUnpack, void*, (void* a, char* request, void* c, void* d)) { TellReads(*(char**)(request + 0xb0)); return o_TextureUnpack(a, request, c, d); }
CALL(TextureFree, void*, (void* heap, void* data, void* c, void* d)) { F4RHI_TexAheadDone(data); return o_TextureFree(heap, data, c, d); }
MID(TextureUnpackMid) { TellReads((char*)c.r12); }
MID(TextureFreeMid) { F4RHI_TexAheadDone(*(void**)(c.r13 + 0xe8)); }
CALL(TextureUpload, void*, (void* a, void* b, void* c, void* d)) { F4RHI_GameTexPace(0); return o_TextureUpload(a, b, c, d); }
MID(TextureUploadMips) { F4RHI_GameTexPace((unsigned)c.r15); }
MID(TextureSwaps) { if (const unsigned limit = F4RHI_GameTexSwaps()) c.flags = (c.flags & ~1ull) | ((unsigned)VER(c.rdx, c.rcx) < limit ? 1 : 0); }   // (the game goes on while below)

// --- menus and settings ------------------------------------------------------------------------------------------------------------------
// Our rows in the game's own display settings. A value of the menu's Flash movie, as the game passes it:
struct MovieValue {
    void* object; int type; int pad; union { bool flag; unsigned number; double real; void* pointer; const char* text; }; void* unused;
    enum { kFlag = 2, kUnsigned = 4, kReal = 5, kText = 6, kManaged = 0x40 };
    MovieValue() : object(nullptr), type(0), pad(0), pointer(nullptr), unused(nullptr) {}
    ~MovieValue() { if (type & kManaged) Fn<void(void*, MovieValue*, void*)>(AT(0x1420b9c80))(object, this, pointer); }
    void Set(const char* name, const MovieValue& v) { Fn<bool(void*, void*, const char*, const MovieValue*, bool)>(AT(0x1420d05e0))(object, pointer, name, &v, (type & 0x8f) == 10); }
    void Set(const char* name, unsigned v) { MovieValue m; m.type = kUnsigned; m.number = v; Set(name, m); }
    void Set(const char* name, double v) { MovieValue m; m.type = kReal; m.real = v; Set(name, m); }
    void Set(const char* name, const char* v) { MovieValue m; m.type = kText; m.text = v; Set(name, m); }
    void Push(const MovieValue& v) const { Fn<bool(void*, void*, const MovieValue*)>(AT(0x1420c2970))(object, pointer, &v); }
};
static_assert(sizeof(MovieValue) == 0x20, "the game's size");
WRAP(OptionRows, void, (char* menu, const MovieValue* options))
{
    o_OptionRows(menu, options);
    void* movie = menu ? *(void**)(menu + 0x40) : nullptr; if (!movie || !options || !options->object) return;
    for (int i = 0; i < 64; ++i) {
        F4RhiMenuRow row; row.size = sizeof row; if (!F4RHI_OptionsMenuRow(i, &row)) break;
        MovieValue entry; Fn<void(void*, MovieValue*, const char*, const MovieValue*, unsigned)>(AT(0x1420ff480))(movie, &entry, nullptr, nullptr, 0); if (!entry.object) break;
        entry.Set("text", row.text); entry.Set("movieType", (unsigned)row.movieType); entry.Set("ID", row.id); entry.Set("value", row.value); entry.Set("defaultVal", row.value);
        if (row.movieType == 1) {
            MovieValue choices; Fn<void(void*, MovieValue*)>(AT(0x1420ff050))(movie, &choices);
            if (choices.object) {
                for (int k = 0; k < row.choiceCount && k < 8; ++k) { MovieValue name; name.type = MovieValue::kText; name.text = row.choices[k]; choices.Push(name); }
                entry.Set("options", choices);
            }
        }
        options->Push(entry);
    }
}
WRAP(OptionChanged, void, (void* menu, unsigned id, double value))
{
    if (id >= 0xFF400000u && id < 0xFF400100u) { F4RHI_OptionsMenuChange(id, value); return; }   // one of ours
    o_OptionChanged(menu, id, value);
}
WRAP(LodSettings, void, ()) { o_LodSettings(); F4RHI_LodDistances(&G<float>(AT(0x145a54550))); }

// --- what the ray tracing has to know about the scene ------------------------------------------------------------------------------------
WRAP(GeometryGone, void*, (void* g, void* b, void* c, void* d)) { F4RHI_GeometryLife(g, 0); return o_GeometryGone(g, b, c, d); }
WRAP(GeometryNew, void*, (void* g, void* b, void* c, void* d)) { void* r = o_GeometryNew(g, b, c, d); F4RHI_GeometryLife(g, 1); return r; }
WRAP(GeometryNew2, void*, (void* g, void* b, void* c, void* d)) { void* r = o_GeometryNew2(g, b, c, d); F4RHI_GeometryLife(g, 1); return r; }

template <class R> static R Virtual(void* object, int at) { return (*(R (***)(void*))object)[at / 8](object); }
static bool Drawn(void* geometry) { void* type = Virtual<void*>(geometry, 0x10); return type != &G<char>(AT(0x1467230f8)) && type != &G<char>(AT(0x146733118)); }   // not an instance group or a particle system of NVIDIA's Flex
MID(RegisterPasses)   // rax: the shape's passes. The kinds of drawing among them are kept in a part of the stack the function leaves unused
{
    unsigned kinds = 0;
    if (c.rax) for (char* p = *(char**)c.rax; p; p = *(char**)(p + 0x38)) if (*(int*)(p + 0x48) != -1) kinds |= 1u << (*(unsigned char*)(p + 0x4c) & 31);
    c.sp<unsigned>(0xdc) = kinds;
}
MID(RegisterEnd)
{
    void* g = c.sp<void*>(0xc8); if (!Drawn(g)) return;
    const uint64_t accumulator = VER(c.rbx, c.r14); F4RHI_Geometry((void*)accumulator, g, G<void*>(AT(0x146723350)), *(unsigned*)(accumulator + 0x560), Virtual<void*>(g, 0x1f8) != nullptr, c.sp<unsigned>(0xdc));
}
MID(RegisterCaster)
{
    void* g = (void*)c.rbx; if (!g || !c.rax || !*(void**)c.rax || !Drawn(g)) return;
    F4RHI_Geometry((void*)c.rdi, g, G<void*>(AT(0x146723350)), *(unsigned*)(c.rdi + 0x560), -1, 1u << 25);
}
static thread_local uint64_t t_layout;
MID(MergeVertices) { t_layout = c.r9; }
MID(MergeShape)   // the buffers of a merged shape, before the game frees them
{
    if (GameNew()) {
        char* shape = (char*)c.r14; const unsigned* tris = (const unsigned*)(shape + 0x1a0);
        F4RHI_MergeShape(shape, (void*)c.r12, c.sp<unsigned>(0x34), t_layout, c.sp<unsigned>(0x38), (void*)c.rsi, c.sp<unsigned>(0x60), (void*)c.r13, c.sp<unsigned>(0x78),
                         c.sp<void*>(0x68), (unsigned)c.r8, tris[0] ? tris[0] : tris[1] ? tris[1] : tris[2]);
        return;
    }
    char* shape = (char*)c.r12; const unsigned* tris = (const unsigned*)(shape + 0x1a0);
    F4RHI_MergeShape(shape, (void*)c.r13, c.sp<unsigned>(0x38), t_layout, (unsigned)c.rsi, c.bp<void*>(-0x40), c.sp<unsigned>(0x70), c.bp<void*>(-0x38), c.sp<unsigned>(0x64),
                     c.sp<void*>(0x58), (unsigned)c.r15, tris[0] ? tris[0] : tris[1] ? tris[1] : tris[2]);
}

// --- motion vectors ----------------------------------------------------------------------------------------------------------------------
enum { kMvWind = 1, kMvLod = 2, kMvClear = 4 };   // bits of F4RHI_MvFlags
struct Wind {   // the wind time of the last frame; the game keeps that of the last draw
    unsigned frame = ~0u; float now = 0, previous = 0; bool seen = false;
    float operator()(float time)
    {
        const unsigned f = G<unsigned>(AT(0x146541f88));
        if (f != frame) { previous = seen && f - frame == 1u ? now : time; now = time; frame = f; seen = true; }
        return previous;
    }
};
static Wind s_windDraw, s_windBatch;
MID(TreeWind) { if (F4RHI_MvFlags() & kMvWind) { float* out = (float*)c.rax; out[2] = s_windDraw(out[3]); } }
MID(GrassWind) { if (F4RHI_MvFlags() & kMvWind) c.f(2) = s_windDraw(G<float>(AT(0x146721bac)) * G<float>(AT(0x14309856c)) * G<float>(AT(0x143098570))) * *(float*)(c.r8 + 0xf4); }
MID(BatchWind) { if (F4RHI_MvFlags() & kMvWind) *(float*)(c.rdx + c.r8 + 0x90) = s_windBatch(c.f(0)); }
MID(DistantObjects) { if (F4RHI_MvFlags() & kMvLod) { char* g = *(char**)c.r14; memcpy(g + 0xc0, g + 0x70, 0x40); } }   // they stand still: last frame's place is this one's
MID(MotionTarget) { if (F4RHI_MvFlags() & kMvClear) c.r9 = 0; }                     // cleared, not kept

// --- visibility --------------------------------------------------------------------------------------------------------------------------
// The game splits its visibility query in four jobs; on processors with more cores it is up to eight, each with a block of its own
enum { kWantJobs = 1, kLaunch = 2, kJobs = 3, kSkipShadow = 7, kMaxJobs = 8, kJobBytes = 0x19220 };   // F4RHI_Umbra
static int s_tiles = 4;
static int Jobs() { const int n = F4RHI_Umbra(kJobs, 0); return n > 4 && n <= kMaxJobs ? n : 4; }
static int Tiles(char* self)
{
    static char* slots; static int count;
    const int want = F4RHI_Umbra(kWantJobs, 0); if (want <= 4 || want > kMaxJobs) return 4;
    if (*(char**)(self + 0x108) != slots || count < want) {
        void* heap = &G<char>(AT(0x1438cc980)); if (G<int>(AT(0x1438cce00)) != 2) Fn<void(void*, void*)>(AT(0x141b0f450))(heap, &G<int>(AT(0x1438cce00)));
        char* block = (char*)Fn<void*(void*, uint64_t, unsigned, bool)>(AT(0x141b0efd0))(heap, (uint64_t)want * kJobBytes + 8, 0, false); if (!block) return 4;
        *(uint64_t*)block = want; block += 8;
        for (int i = 0; i < want; ++i) { char* job = block + (size_t)i * kJobBytes; Fn<void*(void*)>(AT(0x1427b3990))(job); *(unsigned*)(job + 0x19214) = i; }
        *(char**)(self + 0x108) = slots = block; count = want;
    }
    *(unsigned*)(**(char***)(self + 0x48) + 0xc4) = want < 6 ? want : 6;   // how many threads the job list may use
    return want;
}
static bool Launch(Ctx& c, uint64_t next) { if (!GameNew()) return false; c.r13 = s_tiles = Tiles((char*)c.rsi); c.r14 = c.r12 = 0; c.Goto(next); return true; }
MID(VisLaunch) { if (Launch(c, AT(0x1427ae390))) return; c.rbp = s_tiles = Tiles((char*)c.rdi); c.Goto(AT(0x1427ae390)); }
MID(VisLaunch2) { if (Launch(c, AT(0x1427ae430))) return; c.rbp = s_tiles = Tiles((char*)c.rdi); c.Goto(AT(0x1427ae430)); }
CALL(VisStart, void*, (void* a, void* b, void* c, void* d)) { F4RHI_Umbra(kLaunch, s_tiles); return o_VisStart(a, b, c, d); }
CALL(VisStart2, void*, (void* a, void* b, void* c, void* d)) { F4RHI_Umbra(kLaunch, s_tiles); return o_VisStart2(a, b, c, d); }
WRAP(VisQuery, bool, (void* self, void* camera, void* ids, void* objects, bool shadow, const void* light, float shadowFar, void* shadowIds, void* shadowObjects, bool rain, const void* rainLight, float rainFar, void* rainIds, void* rainObjects))
{
    if (shadow && F4RHI_Umbra(kSkipShadow, 0)) shadow = false;   // nothing asks for the sun's casters while its shadows are traced
    return o_VisQuery(self, camera, ids, objects, shadow, light, shadowFar, shadowIds, shadowObjects, rain, rainLight, rainFar, rainIds, rainObjects);
}
MID(VisCollect) { VER(c.rdi, c.r14) = Jobs() - 1; c.Goto(AT(0x1427ae6db)); }
MID(VisTile) { c.sp<int>(0x40) = Jobs(); c.Goto(AT(0x1427b5b1e)); }

// What stands behind something else is taken out of a culling group before its passes are collected (rhi/native/f4cull.h)
struct CullQueue { char* first; void* link; char* last; char* cursor; char* end; char* read; unsigned count; };
static bool s_cull;
static unsigned CullOne(const CullQueue& q)   // blocks of one BSCuller each (0x3a70 bytes: 512 spheres at 0x60, objects at 0x2060, five flags each at 0x3060), a link after it
{
    enum { kSize = 0x3a70 };
    char *at = q.read, *end = q.end, *page = q.first; if (at == end || !page) return 0;
    if (q.last && end >= q.last + kSize && *(char**)(q.last + kSize)) end = *(char**)(q.last + kSize);
    unsigned hidden = 0;
    while (at != end) {
        const unsigned n = *(unsigned*)(at + 0x3a68);
        if (n && n <= 512) { F4CullBatch b = { 0, n, (float*)(at + 0x60), (void**)(at + 0x2060), (unsigned char*)(at + 0x3060), 5, 0, nullptr }; hidden += F4RHI_CullBatch(&b); }
        at += kSize; if (at >= page + kSize) { page = *(char**)(page + kSize); if (!page) break; at = page; }
    }
    return hidden;
}
static void* Accumulate(void* (*before)(char*, void*, void*, void*), char* group, void* accumulator, void* c, void* d)
{
    unsigned hidden = 0;
    if (s_cull) {
        hidden = CullOne(*(CullQueue*)(group + 0x118)) + CullOne(*(CullQueue*)(group + 0xd8));
        const CullQueue& sub = *(CullQueue*)(group + 0x60); enum { kPage = 16 * 0x40 };           // and the queues of its rooms, sixteen to a block
        char *at = sub.read, *end = sub.end, *page = sub.first;
        if (at != end && page) {
            if (sub.last && end >= sub.last + kPage && *(char**)(sub.last + kPage)) end = *(char**)(sub.last + kPage);
            while (at != end) { hidden += CullOne(*(CullQueue*)at); at += 0x40; if (at >= page + kPage) { page = *(char**)(page + kPage); if (!page) break; at = page; } }
        }
    }
    void* r = before(group, accumulator, c, d);
    if (hidden) F4RHI_CullEnd();
    return r;
}
CALL(AccumBegin, bool, ())
{
    const char* camera = G<char*>(AT(0x146723240)); F4CullBatch b = { 0, 0, nullptr, nullptr, nullptr, 5, 1, (const float*)(camera + 0xa0) };
    s_cull = camera && F4RHI_CullBatch(&b) != 0;
    return o_AccumBegin();
}
CALL(AccumA, void*, (char* g, void* a, void* c, void* d)) { return Accumulate(o_AccumA, g, a, c, d); }
CALL(AccumB, void*, (char* g, void* a, void* c, void* d)) { return Accumulate(o_AccumB, g, a, c, d); }
CALL(AccumC, void*, (char* g, void* a, void* c, void* d)) { return Accumulate(o_AccumC, g, a, c, d); }
CALL(AccumD, void*, (char* g, void* a, void* c, void* d)) { return Accumulate(o_AccumD, g, a, c, d); }

// --- upscaling and the image effects -----------------------------------------------------------------------------------------------------
int HdrStage(int stage) { const int r = F4RHI_DlssHdr(stage, Renderer(), Targets(), &G<float>(AT(0x146541ef4))); if (r && stage) RatiosChanged(); return r; }
MID(HdrMenuBegin) { HdrStage(1); }
MID(HdrMenuEnd) { HdrStage(2); }
MID(ImagespaceBegin) { HdrStage(1); }     // the picture has its full size already: the effects work on whole targets
MID(ImagespaceEnd) { HdrStage(2); }
CALL(ImagespaceEnd2, void*, (void* a, void* b, void* c, void* d)) { void* r = o_ImagespaceEnd2(a, b, c, d); HdrStage(2); return r; }
MID(ImagespaceBegin2) { HdrStage(1); }    // (1.11.240 has the function twice, once within another)
MID(ImagespaceEndB) { HdrStage(2); }
CALL(ImagespaceEnd2B, void*, (void* a, void* b, void* c, void* d)) { void* r = o_ImagespaceEnd2B(a, b, c, d); HdrStage(2); return r; }
MID(PreUi) { F4RHI_SunGodrays(1, Renderer(), Targets()); }
MID(PreUiEnd) { HdrStage(0); }
static unsigned s_taaSource, s_taaDest;
MID(TaaTextures) { void** t = *(void***)(VER(c.rsi, c.rdi) + 0x48); auto id = Fn<unsigned(void*)>(AT(0x1428cda60)); s_taaSource = id(t[1]); s_taaDest = id(t[0]); }
MID(TaaDone) { F4RHI_DlssGame(Renderer(), Targets(), s_taaSource, s_taaDest, G<float>(AT(0x146541ef4)), G<float>(AT(0x146541ef8))); }

CALL(FlareColours, int, (void* to, size_t room, const float* from, size_t size))   // the places of the lens flares follow the render scale
{
    float ratio[2], scaled[64];
    if (size == sizeof scaled && F4RHI_FlareScale(Targets(), ratio)) { memcpy(scaled, from, sizeof scaled); for (int i = 0; i < 64; i += 4) { scaled[i] *= ratio[0]; scaled[i + 1] *= ratio[1]; } from = scaled; }
    return o_FlareColours(to, room, from, size);
}
MID(FlareColoursMid)
{
    float ratio[2]; if (!F4RHI_FlareScale(Targets(), ratio)) return;
    float* to = (float*)c.rcx; memcpy(to, (const float*)(g_exe + 0x3e5f130), 256); for (int i = 0; i < 64; i += 4) { to[i] *= ratio[0]; to[i + 1] *= ratio[1]; }   // (one version: 1.11.240)
    c.Goto(0x1421c2dc7);
}
// Lamps on water. The game asks whether the shader has a constant for the number of lamps; none has, so their places and colours were never
// written and the water was lit with what another draw had left there. Asked for instead: the constant with the places
MID(WaterLamps) { c.Goto(*(unsigned char*)(VER(c.rdx, c.rcx) + 0x68) == 0xff ? AT(0x14288d58e) : AT(0x14288d3f7)); }
MID(WaterLampCount) { if ((unsigned char)VER(c.rdx, c.rcx) == 0xff) c.Goto(AT(0x14288d43d)); }
MID(WaterLamp)   // a lamp that does not light water: black, at a radius that divides
{
    const char* lamp = (const char*)c.rcx; if (lamp[0x176] && c.r14) return;
    float* place = (float*)(c.rbp - 8); place[0] = place[1] = place[2] = 0.0f; place[3] = 1.0f; memset((char*)c.r9 + c.rbp - 8, 0, 16);
    c.Goto(AT(0x14288d563));
}
MID(WaterLampMid)
{
    const char* lamp = (const char*)c.rbp; if (lamp[0x176] && *(void* const*)(lamp + 0xb8)) return;
    const uint64_t at = ((unsigned)c.rsi - 1) * 16ull; float* place = (float*)(c.r13 + at); place[0] = place[1] = place[2] = 0.0f; place[3] = 1.0f; memset(c.sp<char*>(0x38) + at, 0, 16);
    c.Goto(AT(0x14288d563));
}
// --- the table ---------------------------------------------------------------------------------------------------------------------------
#include "patches_light.inl"
#include "patches_draw.inl"

// --- fast transitions (Phase 1) ----------------------------------------------------------------------------------------------------------
static double FastLoadMs(LARGE_INTEGER t0, LARGE_INTEGER t1)
{
    static LARGE_INTEGER freq = {}; if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    return freq.QuadPart ? (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart : 0.0;
}
WRAP(ShowLoadingMenu, void, (void* tes, void* loc, bool f1, bool f2))
{
    F4RHI_FastLoadEvent(1, loc, 0.0);
    o_ShowLoadingMenu(tes, loc, f1, f2);
}
WRAP(HideLoadingMenu, void, (void* tes, void* loc, bool skipFade, float dur, bool forceClose))
{
    F4RHI_FastLoadEvent(2, loc, 0.0);
    o_HideLoadingMenu(tes, loc, skipFade, dur, forceClose);
}
WRAP(LoadInterior, void, (void* tes, void* cell, const void* pos))
{
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    F4RHI_DoorPreloadEvent(1, cell);
    F4RHI_ExtCacheLoadInterior(0, tes, cell);
    o_LoadInterior(tes, cell, pos);
    F4RHI_ExtCacheLoadInterior(1, tes, cell);
    F4RHI_DoorPreloadEvent(5, cell);
    QueryPerformanceCounter(&t1);
    F4RHI_FastLoadEvent(3, cell, FastLoadMs(t0, t1));
}
WRAP(LeaveInterior, void, (void* tes, const void* pos))
{
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    F4RHI_DoorPreloadEvent(2, tes);
    F4RHI_ExtCacheLeaveInterior(0, tes);
    o_LeaveInterior(tes, pos);
    F4RHI_ExtCacheLeaveInterior(1, tes);
    F4RHI_DoorPreloadEvent(6, tes);
    QueryPerformanceCounter(&t1);
    F4RHI_FastLoadEvent(4, nullptr, FastLoadMs(t0, t1));
}
CALL(PurgeTexLoadInt1, void, (uint8_t v)) { if (!F4RHI_FastLoadSkipPurge(1)) o_PurgeTexLoadInt1(v); }
CALL(PurgeTexLoadInt2, void, (uint8_t v)) { if (!F4RHI_FastLoadSkipPurge(2)) o_PurgeTexLoadInt2(v); }
CALL(PurgeTexLoadInt3, void, (uint8_t v)) { if (!F4RHI_FastLoadSkipPurge(3)) o_PurgeTexLoadInt3(v); }
CALL(PurgeTexLeaveInt, void, (uint8_t v)) { if (!F4RHI_FastLoadSkipPurge(4)) o_PurgeTexLeaveInt(v); }
CALL(PurgeTexAreaShift, void, (uint8_t v)) { if (!F4RHI_FastLoadSkipPurge(5)) o_PurgeTexAreaShift(v); }

// --- BA2 & CSG fast decompression (Phase 2) ----------------------------------------------------------------------------------------------
WRAP(Ba2ReaderDtor, void, (void* self))
{
    F4RHI_Ba2Close(self, 0);
    o_Ba2ReaderDtor(self);
}
WRAP(Ba2ReaderOpen, unsigned, (void* self))
{
    return F4RHI_Ba2Open(self) ? 0u : o_Ba2ReaderOpen(self);
}
WRAP(Ba2ReaderRead, unsigned, (void* self, void* buf, uint64_t bytes, uint64_t* outRead))
{
    const int r = F4RHI_Ba2Read(self, buf, bytes, outRead);
    if (r > 0) return 0u;
    if (r < 0) return 3u;
    return o_Ba2ReaderRead(self, buf, bytes, outRead);
}
WRAP(Ba2ReaderSeek, unsigned, (void* self, int64_t offset, int whence, uint64_t* outPos))
{
    unsigned err = 0;
    if (F4RHI_Ba2Seek(self, offset, whence, outPos, &err)) return err;
    return o_Ba2ReaderSeek(self, offset, whence, outPos);
}
WRAP(Ba2ReaderPrefetch, unsigned, (void* self, unsigned priority))
{
    return F4RHI_Ba2Prefetch(self) ? 0u : o_Ba2ReaderPrefetch(self, priority);
}
WRAP(Ba2ReaderClose, void, (void* self))
{
    if (!F4RHI_Ba2Close(self, 1)) o_Ba2ReaderClose(self);
}
CALL(CsgInflate, int, (void* zstream, int flush))
{
    return F4RHI_CsgInflate(zstream, flush) ? 1 : o_CsgInflate(zstream, flush);
}

// --- exterior cell cache (Phase 3) -------------------------------------------------------------------------------------------------------
WRAP(CellDetach, void, (void* cell, uint8_t detachHavok, uint8_t duringUnload))
{
    F4RHI_ExtCacheCellDetach(cell, detachHavok, duringUnload, o_CellDetach);
}
MID(DetachRefKeep3D)
{
    if (F4RHI_ExtCacheKeepRef3D((void*)c.rbx)) c.Goto(AT(0x1403c3f7full));
}
WRAP(DetachCombinedArt, void, (void* cell))
{
    if (!F4RHI_ExtCacheSkipCombinedDetach(cell)) o_DetachCombinedArt(cell);
}
WRAP(UnloadCell, void, (void* dh, void* cell))
{
    F4RHI_ExtCacheOnUnloadCell(cell);
    o_UnloadCell(dh, cell);
}
WRAP(PurgeBufferedCells, void, (void* tes))
{
    F4RHI_DoorPreloadEvent(3, tes);
    F4RHI_ExtCacheOnPurge(tes);
    o_PurgeBufferedCells(tes);
}
WRAP(SetWorldSpace, void, (void* tes, void* world, uint8_t initPos))
{
    F4RHI_DoorPreloadEvent(4, world);
    F4RHI_ExtCacheOnSetWorldSpace(tes, world);
    o_SetWorldSpace(tes, world, initPos);
}

// --- predictive door pre-streaming (Phase 4) ---------------------------------------------------------------------------------------------
CALL(PreloadLinkedAreas, void, (void* player))
{
    if (!F4RHI_DoorPreloadTick(player)) o_PreloadLinkedAreas(player);
}
WRAP(AddToPreloadedExtBuffer, void, (void* tes, void* cell))
{
    if (F4RHI_DoorPreloadOnAddPreloadedExt(tes, cell)) o_AddToPreloadedExtBuffer(tes, cell);
}
WRAP(AddToExteriorBuffer, void, (void* tes, void* cell))
{
    F4RHI_DoorPreloadOnAddExtBuffer(tes, cell);
    o_AddToExteriorBuffer(tes, cell);
}
CALL(UnloadPreloadedExtCell, void, (void* dh, void* cell))
{
    if (F4RHI_DoorPreloadCanUnloadPreloadedExt(cell, o_AddToExteriorBuffer)) o_UnloadPreloadedExtCell(dh, cell);
}
CALL(UnloadReloadPreloadedExtCell, void, (void* dh, void* cell))
{
    if (F4RHI_DoorPreloadCanUnloadPreloadedExt(cell, o_AddToExteriorBuffer)) o_UnloadReloadPreloadedExtCell(dh, cell);
}

// The two lists of places: that of the version that runs is used
#define CALLSITE(n, g, rva)
#define IMM(n, g, rva, size, from, to)
#define WRAPSITE(n, g, rva, size, crc, ...) static const unsigned char k_##n[] = { __VA_ARGS__, 0 };
#define MIDSITE WRAPSITE
#include "sites.inc"
#undef WRAPSITE
#define WRAPSITE(n, g, rva, size, crc, ...) static const unsigned char k240_##n[] = { __VA_ARGS__, 0 };
#include "sites_240.inc"
#undef WRAPSITE
#undef MIDSITE
#undef CALLSITE
#undef IMM
#define CALLSITE(n, g, rva) { kCall, #n, g, rva, 5, 0, nullptr, (void*)h_##n, (void**)&o_##n },
#define IMM(n, g, rva, size, from, to) { kImm, #n, g, rva, size, 0, nullptr, nullptr, nullptr, from, to },
#define WRAPSITE(n, g, rva, size, crc, ...) { kWrap, #n, g, rva, size, crc, k_##n, (void*)h_##n, (void**)&o_##n },
#define MIDSITE(n, g, rva, size, crc, ...) { kMid, #n, g, rva, size, crc, k_##n, (void*)h_##n, nullptr },
static const HookSite kSites[] = {
#include "sites.inc"
};
#undef WRAPSITE
#undef MIDSITE
#define WRAPSITE(n, g, rva, size, crc, ...) { kWrap, #n, g, rva, size, crc, k240_##n, (void*)h_##n, (void**)&o_##n },
#define MIDSITE(n, g, rva, size, crc, ...) { kMid, #n, g, rva, size, crc, k240_##n, (void*)h_##n, nullptr },
static const HookSite kSites240[] = {
#include "sites_240.inc"
};

// High FPS Physics Fix (an F4SE plugin) keeps the game's speed apart from the frame rate as well. Both at once would correct everything twice: with it
// the game's timing is left to it. Its file is looked for too, for it may be started after us. (Afterglow does the same)
static bool Plugin(const char* file)
{
    if (!GetModuleHandleA(VER("f4se_1_10_163.dll", "f4se_1_11_240.dll"))) return false; if (GetModuleHandleA(file)) return true;
    char p[MAX_PATH + 48]; const DWORD n = GetModuleFileNameA(nullptr, p, MAX_PATH); char* const at = n && n < MAX_PATH ? strrchr(p, '\\') : nullptr; if (!at) return false;
    strcpy_s(at + 1, sizeof p - (at + 1 - p), "Data\\F4SE\\Plugins\\"); strcat_s(p, file); return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}
static bool PhysicsFix() { return GetModuleHandleA("HighFPSPhysicsFix.dll") || Plugin("HighFPSPhysicsFix.dll"); }

// For the loader (rhi\loader): called once, before any of the game's own code has run. 1: the hooks are in place; 0: this is not the unchanged 1.10.163 or 1.11.240
// (another version, or a program built from the source, which has all this in it), or the memory could not be written: nothing was changed
extern "C" __declspec(dllexport) int __cdecl F4RHI_HookGame(void)
{
    char* exe = (char*)GetModuleHandleA(nullptr); const auto* nt = (const IMAGE_NT_HEADERS64*)(exe + ((const IMAGE_DOS_HEADER*)exe)->e_lfanew);
    if (!GameNew() && nt->FileHeader.TimeDateStamp != 0x5ddc40fa) { HookLog("hooks: this is neither Fallout4.exe 1.10.163 nor 1.11.240 (time stamp %08x): nothing is changed in it", nt->FileHeader.TimeDateStamp); return 0; }
    for (const auto *s = IMAGE_FIRST_SECTION(nt), *e = s + nt->FileHeader.NumberOfSections; s != e; ++s) if (!memcmp(s->Name, ".f4", 3)) { HookLog("hooks: a program built from the source: it has the changes in it"); return 0; }
    HookLog("game: Fallout4.exe %s", VER("1.10.163", "1.11.240"));
    if (GetModuleHandleA(VER("f4se_1_10_163.dll", "f4se_1_11_240.dll"))) HookLog("compatibility: started by the script extender (F4SE)");
    static const char* const graphics[] = { "d3d11.dll", "dxgi.dll", "d3d12.dll" };
    for (const char* n : graphics) {   // ENB, ReShade and the like bring one of these and are loaded by the game in place of Windows' own
        char at[MAX_PATH] = "", own[MAX_PATH] = ""; const HMODULE m = GetModuleHandleA(n); if (!m || !GetModuleFileNameA(m, at, MAX_PATH) || !GetSystemDirectoryA(own, MAX_PATH)) continue;
        if (_strnicmp(at, own, strlen(own))) HookLog("compatibility: %s is not Windows' own but %s: another graphics mod (ENB, ReShade, DXVK), which can be without effect or in the way beside the renderer", n, at);
    }
    if (PhysicsFix()) { HooksLeaveOut("frametime"); HookLog("compatibility: High FPS Physics Fix is installed: the game's timing is left to it"); }
    char quiet[8]; const bool tell = !GetEnvironmentVariableA("F4RHI_BACKGROUND", quiet, sizeof quiet);
    if (Plugin("Upscaling.dll")) {   // (an F4SE plugin that brings DLSS and FSR into the game: with it and ours the picture is made smaller and enlarged twice, and only its upper left part is seen)
        HookLog("compatibility: the mod Upscaling (Data\\F4SE\\Plugins\\Upscaling.dll) does the same work as the renderer's own DLSS, FSR and XeSS; both at once give a wrong picture: the renderer does not start");
        if (tell) MessageBoxA(nullptr, "The mod \"Upscaling\" (Upscaling.dll) and Fallout 4 RT cannot run together: both change the resolution the game is drawn at.\n\nFallout 4 RT has DLSS, FSR and XeSS built in, so the mod is not needed. Turn it off in your mod manager, then start the game again.\n\nThe game now starts without ray tracing.", "Fallout 4 RT", MB_ICONWARNING | MB_SETFOREGROUND);
        return 0;
    }
    g_exe = exe;
    if (GameNew() ? HooksInstall(kSites240, sizeof kSites240 / sizeof *kSites240) : HooksInstall(kSites, sizeof kSites / sizeof *kSites)) {
        if (!GameNew() && o_DetachCombinedArt) F4RHI_ExtCacheBind(o_DetachCombinedArt);
        return 1;
    }
    if (tell) MessageBoxA(nullptr, "Fallout 4 RT could not start: this Fallout4.exe is not the usual one of version 1.10.163 or 1.11.240, or another mod changed it first. The game now starts without ray tracing.\n\nThe file f4rhi.log in the game folder has the details.", "Fallout 4 RT", MB_ICONWARNING | MB_SETFOREGROUND);
    g_exe = nullptr; return 0;
}
extern "C" __declspec(dllexport) void __cdecl F4RHI_HookCheck(const char* when) { if (g_exe) HooksLookForOthers(when); }
