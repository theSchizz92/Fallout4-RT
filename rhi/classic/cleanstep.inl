// The clean step (docs\classic\DESIGN.md 5): the player goes as in the old games. Part of hexmove.inl, inside its namespace.
//
// He looks where he goes at once (a half turn takes 0.09 s, on the spot), runs at full speed from the first frame, stays on the line of his way and stands
// still on its last place. F4RHI_CLASSIC_CLEANSTEP (Settings > Gameplay, live), console: classic cleanstep 0|1. At 0 everything here only passes on.
//   What is asked: the game's own agent for the player's movement (0x140283b00) asks him three things through a table of his (+0x4c0), and for as long as we drive him the answer is no:
//     may animations of starting, stopping and turning carry the body (0x140ec1a70)?  is the speed to rise and fall slowly (0x140ec1b40)?  is a slow start held back 0.2 s (0x140ec1d30)?
//   What is changed: every step of his body, from his speed or out of an animation, goes through one entry of his table (0x140dbcb30: seconds, the step as the body sees it, the turn) to the
//   character controller, which looks after walls, stairs, slopes and falling. The step given there is the game's in length and the way's in direction, and the last one ends on the way's end.
//   The physics goes in ticks of its own; how that is reckoned with: hexpath::Speed.
//   Left alone: knocked down, staggering, in furniture, and whatever animation has the body to itself. No position is written, no value of anybody's is changed: nothing gets into a save.
//   classic steptrace FILE | 0 : a line of figures each frame (tests); classic stepmark WORDS : names the lines that follow
#include <share.h>
static bool Slot(const char* what, size_t slot, size_t expect, void* mine, void** was);   // hexmove.inl
namespace clean {
static std::atomic<int> said{ -1 }; static bool ready = false;   // said: by the console; -1: as the settings say
static bool On() { if (const int s = said.load(std::memory_order_relaxed); s >= 0) return s > 0; static std::atomic<double> asked{ -1e9 }; static std::atomic<bool> is{ true }; const double t = NowMs(); if (t - asked > 300) { asked = t; char e[16]; is = !(f4opt::Env("F4RHI_CLASSIC_CLEANSTEP", e, sizeof e) && atoi(e) == 0); } return is; }
static Route* of = nullptr; static hexpath::Walker walker;   // the way he is on, and where on it (the driver's)
static bool steer = false; static float heading = 0;   // steer: this frame's step is ours
static std::atomic<double> asked{ 0 };   // when the game last asked where he is to go. It does not while it leads him itself (onto a chair): then his steps are its own
static std::atomic<double> till{ 0 };   // so long the answers above are no: a second longer than he is driven, so that he stands when he has arrived
static bool Now() { const double t = NowMs(); return t < till.load(std::memory_order_relaxed) && t - asked.load(std::memory_order_relaxed) < 250 && classic::On() && On(); }
using AskFn = bool (__fastcall*)(void* self); using DampFn = bool (__fastcall*)(void* self, float* up, float* down); static AskFn carryWas = nullptr, holdWas = nullptr; static DampFn dampWas = nullptr;
static bool __fastcall HookCarry(void* self) { return !Now() && carryWas(self); }
static bool __fastcall HookHold(void* self) { return !Now() && holdWas(self); }
static bool __fastcall HookDamp(void* self, float* up, float* down) { return !Now() && dampWas(self, up, down); }
static bool Taken(char* a)   // an animation has the body to itself, or he lies, staggers or sits
{
    if (At<UINT>(a, 0x130) >> 21 & 15 || At<UINT>(a, 0x134) >> 9 & 1 || At<UINT>(a, 0x134) >> 18 & 3) return true; void* const c = At<void*>(a, 0x318); if (!c) return false;
    void* const m = (*reinterpret_cast<void* (***)(void*, void*)>(c))[3](c, Exe() + 0x65946b8); return m && !(*reinterpret_cast<bool (***)(void*)>(m))[4](m);   // as the game asks it (0x140d7d8a0)
}
struct Line { double t; float dt, at[3], facing, heading, game, wants, ours, left, off, end[2]; unsigned char on, steer, taken, graph, state; float body[2], span; }; enum { kLines = 4096 }; static Line* lines = nullptr; static std::atomic<UINT> put{ 0 }; static UINT got = 0; static std::atomic<bool> tracing{ false }; static FILE* file = nullptr;
using MoveFn = void (__fastcall*)(void* actor, float dt, const float* step, const float* turn); static MoveFn moveWas = nullptr;
static bool Tick(char* a, float dt, V3& p, float& span)   // where his body was at the last tick of the physics, and how long after it the next picture is (hexpath::Speed). The game: 0x141dc56a0, 0x141dc5720, 0x141d6ea00
{
    char* const ai = At<char*>(a, 0x300), *const mid = ai ? At<char*>(ai, 8) : nullptr, *const c = mid ? At<char*>(mid, 0x3e0) : nullptr; if (!c) return false; void** const t = *reinterpret_cast<void***>(c); if (!reinterpret_cast<bool (*)(void*)>(t[0x230 / 8])(c)) return false;
    alignas(16) float h[4] = {}; reinterpret_cast<void (*)(void*, float*, bool)>(t[0x198 / 8])(c, h, true); const float rest = *reinterpret_cast<const float*>(Exe() + 0x6542c24), all = *reinterpret_cast<const float*>(Exe() + 0x6542c2c), k = 69.99125f; const float* const at = &At<float>(a, 0xd0);
    p = { h[0] * k, h[1] * k, h[2] * k }; span = rest > 0 ? rest + dt : all; return span > 0.5f * dt && span < 0.3f && fabsf(p.x - at[0]) + fabsf(p.y - at[1]) < 80;   // rest: left over since the last tick; 0 when this picture's time is in `all` already
}
static void __fastcall HookMove(void* actor, float dt, const float* step, const float* turn)
{
    static V3 rest{}; static double restTill = 0; static float top = 0;   // rest: where he is held after the last step, until the body's ticks have brought it there
    const bool now = Now(), trace = tracing.load(std::memory_order_relaxed); if ((!now && !trace) || !(dt > 0)) { restTill = 0; moveWas(actor, dt, step, turn); return; }
    alignas(16) float s[4] = { step[0], step[1], step[2], 0 }; float r[3] = { turn[0], turn[1], turn[2] };
    __try {
        const double t0 = NowMs(); char* const p = static_cast<char*>(actor); const float* const at = &At<float>(p, 0xd0); const float facing = At<float>(p, 0xc8), game = sqrtf(s[0] * s[0] + s[1] * s[1]) / dt; Route* const w = route.load(std::memory_order_acquire); const bool taken = Taken(p), graph = reinterpret_cast<bool (*)(void*)>(Exe() + 0xd7d8a0)(p);
        char* const ai = At<char*>(p, 0x300); char* const high = ai ? At<char*>(ai, 0x10) : nullptr; const float wants = graph && high ? At<float>(high, 0x140) : game;   // units a second. Where the running animation itself moves the body, its first steps are short: the speed he is to have is noted beside it
        V3 go{}, body{}; float span = 0; if (!now || taken) restTill = 0;
        if (now && !taken) {
            s[0] = s[1] = 0; if (steer || game > 1) r[2] = 0; const bool ours = steer && w && of == w; bool goes = ours; float by = 0;
            if (ours) { const float d = hexpath::Turned(heading, facing), most = 36 * dt; by = d > most ? most : d < -most ? -most : d; r[2] = by; if (fabsf(d - by) < 1.2f) go = walker.Go(w->way, { at[0], at[1], at[2] }, wants * dt); rest = { at[0] + go.x, at[1] + go.y, at[2] }; restTill = t0 + 300; top = wants; } else goes = t0 < restTill;
            if (goes) {
                if (Tick(p, dt, body, span)) { const V3 v = hexpath::Speed(rest, body, span, top * 1.6f); go = { v.x * dt, v.y * dt, 0 }; if (!ours && fabsf(rest.x - body.x) + fabsf(rest.y - body.y) < 0.2f) { restTill = 0; go = {}; } } else if (!ours) go = {};
                const float h = facing + by, c = cosf(h), z = sinf(h); s[0] = go.x * c - go.y * z; s[1] = go.x * z + go.y * c; }
            if (ours) w->driveMs += NowMs() - t0;
        }
        const float ours = sqrtf(go.x * go.x + go.y * go.y);
        if (trace && lines) { const UINT n = put.load(std::memory_order_relaxed); static hexpath::Walker gauge; static Route* gaugeOf = nullptr; if (w && w != gaugeOf) gauge = hexpath::Walker(); gaugeOf = w; static float end[2]; if (w && !w->way.empty()) { end[0] = w->way.back().at.x; end[1] = w->way.back().at.y; } Line& l = lines[n % kLines]; l = { t0, dt, { at[0], at[1], at[2] }, facing, w ? steer ? heading : -9 : -9, game, wants, ours / dt, w ? w->left.load() : -1, w && w->way.size() > 1 ? gauge.Locate(w->way, { at[0], at[1], at[2] }) : -1, { end[0], end[1] }, (unsigned char)now, (unsigned char)steer, (unsigned char)taken, (unsigned char)graph, (unsigned char)(w ? w->state.load() : 9), { body.x, body.y }, span }; put.store(n + 1, std::memory_order_release); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int told = 0; if (told++ < 3) Log("hexmove: the clean step failed: this one is the game's"); memcpy(s, step, 12); memcpy(r, turn, 12); }
    moveWas(actor, dt, s, r);
}
static void Hook()
{
    const bool a = Slot("animations that carry the player", 0x2d44768, 0xec1a70, (void*)HookCarry, (void**)&carryWas), b = Slot("the player's speeding up", 0x2d44780, 0xec1b40, (void*)HookDamp, (void**)&dampWas), c = Slot("the player's slow start", 0x2d44788, 0xec1d30, (void*)HookHold, (void**)&holdWas), d = Slot("the player's step", 0x2d43e50, 0xdbcb30, (void*)HookMove, (void**)&moveWas);
    ready = a && b && c && d; Log("hexmove: the clean step: %s", !ready ? "NOT possible" : On() ? "on" : "off");
}
static void Trace(const char* c)   // main thread
{
    char w[24] = "", s[260] = ""; sscanf_s(c, "%23s %259[^\r\n]", w, (unsigned)sizeof w, s, (unsigned)sizeof s); if (!strcmp(w, "stepmark")) { if (file) { fprintf(file, "# %.1f %s\n", NowMs(), s); } return; }
    tracing = false; if (file) { fclose(file); file = nullptr; Log("hexmove: the trace ends after %u lines", got); } if (!s[0] || !strcmp(s, "0")) return; if (file = _fsopen(s, "w", _SH_DENYNO); !file) { Log("hexmove: %s could not be written", s); return; } if (!lines) lines = new Line[kLines]; got = put; fprintf(file, "t,dt,x,y,z,facing,heading,game,wants,ours,left,off,endx,endy,on,steer,taken,graph,state,bodyx,bodyy,span\n"); tracing = true;
}
static void Write()   // every frame, main thread
{
    if (!file) return; const UINT n = put.load(std::memory_order_acquire); if (n - got > kLines - 8) got = n - (kLines - 8); for (; got != n; ++got) { const Line& l = lines[got % kLines]; fprintf(file, "%.2f,%.5f,%.3f,%.3f,%.3f,%.4f,%.4f,%.1f,%.1f,%.1f,%.2f,%.2f,%.2f,%.2f,%d,%d,%d,%d,%d,%.3f,%.3f,%.5f\n", l.t, l.dt, l.at[0], l.at[1], l.at[2], l.facing, l.heading, l.game, l.wants, l.ours, l.left, l.off, l.end[0], l.end[1], l.on, l.steer, l.taken, l.graph, l.state, l.body[0], l.body[1], l.span); }
    static double at = 0; if (NowMs() - at > 1000) { at = NowMs(); fflush(file); }
}
}   // namespace clean
