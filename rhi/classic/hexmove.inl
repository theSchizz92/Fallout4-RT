// Walking over the hexes (docs\classic\DESIGN.md; facts: docs\classic\notes_grid_pathing.md 5 and 6, notes_camera_input_audio.md 6). Part of f4rhi.cpp.
//
// The mouse's arrow is ours: it moves by the mouse's own steps, and the hex under it is the first ground its ray meets which is not
// cut away. A click sends the player there: the way (hexpath.h) is found on the game's own thread (some 30 us), and from then on
// the player is driven through the one entry of the game's tables that turns keys into movement, so the gait, the turning, the
// collision and the steps are the game's. Everybody else gets the way as a ready-made path of the game's own path controller, whose
// two entries for new goals are watched meanwhile: another goal for somebody who is under way (or held) is refused.
//   right button: arrow with hexes on / off; with a weapon in hand outside a fight: clicks attack (red) or walk and use (yellow), and held for half a second it puts the weapon away.   left: go there, a way of 5 hexagons and more at a run (F4RHI_CLASSIC_RUNFROM=5, or classic runfrom N; 1: always), a shorter one at a walk; twice: run.   G and H, or comma and full stop (free in the game's own key list): a quarter turn of the camera (F4RHI_CLASSIC_TURNKEYS=71,72: other virtual key codes for the first two).
// With the clean step (cleanstep.inl; on by default) there is no run-up, no bow, no gliding on: he stays on the line and stands still on the hexagon's middle.
//   console: classic cleanstep 0|1 | steptrace FILE|0 | goto x y z [run] | go dx dy dz [run] | climb up|down [run] | pointer x y | click [run] | cancel | move 0/1 | grid 0/1/2 | turn degrees | npcgoto x y z [run] | npcgo dx dy dz [run] | cost x y z | wasd x y seconds | keys | cutlog 0/1
extern "C++" {
namespace floattext { static void Say(void* actor, const char* utf8, unsigned rgb, float seconds); static void Label(UINT key, const char* text, unsigned rgb, const char* second, unsigned rgb2, const float at[3], float weight); }
#if __has_include("bar.inl")
namespace bar { static void Log(const char* utf8); static bool Point(float x, float y, bool pressed); }
#endif
namespace byobjects { static bool TakenAway(const float* p, const float* way); static bool UnderLine(const float* p, const float* way); } namespace persons { static bool Off(const float* feet); }   // objects.inl: with whole objects cut away, the place met belongs to one that is not drawn
namespace hexmove {
using classic::Exe; using classic::At; using classic::Global; using hexes::V3; using world::Ground;
#define HEXMOVE_AIMING 1
static std::atomic<bool> aiming{ false };   // the combat's crosshair stands where the arrow is: nothing of ours is drawn there, and the left button is the combat's
static std::atomic<bool> moveMode{ true }; static int gridShown = 0; static std::atomic<bool> armed{ false }, flip{ false }, disarm{ false }, rooted{ false }; static bool pointerOwn = true, peace = false, asCross = false; static int costShown = -1;   // gridShown (F4RHI_CLASSIC_GRID): 0 the hex under the arrow only, as in the old games; 1 and the way; 2 and all hexes near the player. pointerOwn: we draw the arrow. armed: a weapon is in his hand, outside a fight; disarm: the right button was pressed then. rooted: he fires: an order to walk waits until the round has left
static std::atomic<float> ax{ 0.5f }, ay{ 0.5f }, aimX{ -1 }, aimY{ -1 };   // aimX, aimY: where the arrow was when the crosshair was last set (a frame ago)
static std::atomic<bool> always{ false };   // outside a fight with the weapon in hand: every click is an attack, wherever the arrow is (combat.inl, Crosshair)
static bool Aims() { return always || (aiming && fabsf(ax - aimX) < 0.02f && fabsf(ay - aimY) < 0.035f); }   // a click right after a jump of the mouse is meant for the ground there
static std::atomic<unsigned> clicks{ 0 }, runClicks{ 0 }; static int turnKeys[4] = { 'G', 'H', 0xbc, 0xbe };
static double mainMs = 0, worstMs = 0, hoverMs = 0, pickMs = 0; static UINT mainFrames = 0, hovers = 0;
static std::atomic<double> playAt{ 1e6 }; static goways::Clock play{ 1e6 };   // the time that is played: it stands while a menu is open or no picture comes (a fight's limits and everybody's walks go by it)
static double PlayMs() { return playAt.load(std::memory_order_relaxed); }
static void PlayTick() { playAt.store(play.Tick(NowMs(), classic::MenuOpen()), std::memory_order_relaxed); }   // main thread, every frame; more often does no harm
static float Away(const float* a, const float* b) { const float x = a[0] - b[0], y = a[1] - b[1]; return sqrtf(x * x + y * y); }
static char* Player() { return static_cast<char*>(Global(classic::kPlayer)); }
static bool InCell(void* actor) { __try { return At<void*>(actor, 0xb8) != nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool Place(void* actor, float* p) { __try { memcpy(p, &At<float>(actor, 0xd0), 12); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }

// ---- the mouse and the keys (the thread that reads the input; called from classic::Input for each event) ----
static void Turn(float by) { classic::wantHeading = view::Turn(classic::wantHeading + by); }
static std::atomic<double> lookAt{ -1e9 }; static int LookKey() { static const int k = [] { char e[16]; return GetEnvironmentVariableA("F4RHI_CLASSIC_LOOKKEY", e, sizeof e) ? atoi(e) : (int)VK_LMENU; }(); return k; }   // look.inl's key: when it was last seen held
static void Event(char* e, bool turning)
{
    const int device = At<int>(e, 8), type = At<int>(e, 0x10); int& handled = At<int>(e, 0x24);
    if (type == 1) { if (turning) return; const float s = 1.0f / 1080; const float x = ax + At<int>(e, 0x38) * s * RenderH() / (float)RenderW(), y = ay + At<int>(e, 0x3c) * s; ax = x < 0 ? 0.f : x > 0.999f ? 0.999f : x; ay = y < 0 ? 0.f : y > 0.999f ? 0.999f : y; return; }
    if (type != 0) return; const int k = At<int>(e, 0x30); const bool fresh = At<float>(e, 0x38) > 0 && At<float>(e, 0x3c) <= 0;
    if (device == 1 && k == 1) { static bool held = false; if (fresh) { held = false; if (armed) flip = true; else moveMode = !moveMode; } else if (armed && !held && At<float>(e, 0x38) > 0 && At<float>(e, 0x3c) > 0.5f) held = disarm = true; handled = 2; }   // (the switch is there at once; who goes on holding has the weapon put away)
    else if (device == 0 && k == LookKey()) { if (At<float>(e, 0x38) > 0) lookAt = NowMs(); handled = 2; }
    else if (device == 1 && k == 0 && moveMode && !Aims()) { if (fresh) { static double last = -1e9; static float lx = 0, ly = 0; const double now = NowMs(); if (now - last < 400 && fabsf(ax - lx) < 0.01f && fabsf(ay - ly) < 0.015f) ++runClicks; else ++clicks; last = now; lx = ax; ly = ay; } handled = 2; }
    else if (device == 0 && (k == turnKeys[0] || k == turnKeys[1] || k == turnKeys[2] || k == turnKeys[3])) { if (fresh) Turn(k == turnKeys[0] || k == turnKeys[2] ? -90.f : 90.f); handled = 2; }
}

// ---- the player's driver (the game's update thread) ----
enum { kGoing = 0, kThere, kStuck, kKeys };
struct Route { std::vector<hexpath::Point> way; bool run = false; std::atomic<int> state{ kGoing }; std::atomic<float> left{ 1e9f }, off{ 0 }; float worstOff = 0; double driveMs = 0; UINT steps = 0; double sumOff = 0, faced = 0; };   // faced: when he first looked where he goes
static std::atomic<Route*> route{ nullptr }; static struct { std::atomic<float> x{ 0 }, y{ 0 }; std::atomic<double> until{ 0 }; } keys;   // keys: what the console word wasd presses
using OutputFn = void (__fastcall*)(void* self, UINT form, float* out); using FilterFn = void (__fastcall*)(void* self, const float* before, float* out, float dt); static OutputFn outputWas = nullptr; static FilterFn filterWas = nullptr; static std::atomic<bool> driving{ false };
#include "cleanstep.inl"
#include "cleanothers.inl"
static std::atomic<float> slowAt{ 90.f };   // without the clean step a run becomes a walk so many units before the end (console word slowdown); with it he runs to the end
static int runFrom = 5;   // the player runs when the way to the hexagon chosen is so many hexagons long, else he walks (a second click: he runs). F4RHI_CLASSIC_RUNFROM
static void Drive(void* self, float* out)
{
    __try {
        Route* const r = route.load(std::memory_order_acquire); static float best = 0, faced = 0; static double since = 0, gained = 0; Route*& cur = clean::of; hexpath::Walker& walker = clean::walker; if (!r || r->state.load(std::memory_order_relaxed) != kGoing) { cur = nullptr; return; }
        const float* const keyed = &At<float>(self, 0x14); if (keyed[0] * keyed[0] + keyed[1] * keyed[1] > 0.01f) { r->state = kKeys; return; }
        char* const p = Player(); if (!p) return; const double t0 = NowMs(), tp = PlayMs(); const float* const at = &At<float>(p, 0xd0); const float facing = At<float>(p, 0xc8); if (cur != r) { cur = r; walker = hexpath::Walker(); best = 1e9f; since = gained = tp; faced = facing; }
        if (rooted.load(std::memory_order_relaxed)) { since = gained = tp; memset(out, 0, 12); out[4] = out[5] = out[6] = out[8] = 0; out[14] = facing; driving = true; return; }
        const bool cleanly = clean::On() && clean::ready; const hexpath::Step s = cleanly ? walker.Look(r->way, { at[0], at[1], at[2] }, facing, r->run) : walker.Next(r->way, { at[0], at[1], at[2] }, facing, r->run, 5, slowAt); r->left = s.left; r->off = s.off; r->sumOff += s.off; if (r->steps++ > (cleanly ? 0u : 30u) && s.off > r->worstOff) r->worstOff = s.off; if (!r->faced && fabsf(hexpath::Turned(s.heading, facing)) < 0.15f) r->faced = t0;
        if (s.there) { r->state = kThere; } else { if (s.left < best - 3) { best = s.left; since = gained = tp; } if (fabsf(facing - faced) > 0.15f) { faced = facing; since = tp; } if (tp - since > (cleanly ? s.left < 10 ? 250 : 500 : 700) || tp - gained > (cleanly ? 1500 : 3000)) { r->state = s.left < 32 ? kThere : kStuck; return; } }
        float d = fmodf(s.heading - facing, 6.2831853f); if (d > 3.14159265f) d -= 6.2831853f; if (d < -3.14159265f) d += 6.2831853f; d /= 60 * view::kRad; d = d > 1 ? 1.f : d < -1 ? -1.f : d;
        const int load = reinterpret_cast<int (*)(void*)>(Exe() + 0xdf76c0)(p) & 0xff;   // overloaded, or in a state in which one only walks
        out[0] = out[1] = out[2] = 0; out[4] = out[5] = 0; out[6] = d * 6; out[8] = s.there ? 0.f : load && s.speed > 1 ? 1.f : s.speed; float h = fmodf(s.heading, 6.2831853f); out[14] = h < 0 ? h + 6.2831853f : h; driving = true; if (cleanly) { out[6] = 0; clean::heading = s.heading; clean::steer = !s.there; clean::till = t0 + 1000; } r->driveMs += NowMs() - t0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("hexmove: the player could not be driven"); }
}
static void __fastcall HookOutput(void* self, UINT form, float* out)
{
    if (form == 0x14) { clean::steer = false; clean::asked = NowMs(); } driving = false; if (form == 0x14 && classic::On()) { if (keys.until > 0) { if (NowMs() < keys.until) { At<float>(self, 0x14) = keys.x; At<float>(self, 0x18) = keys.y; } else keys.until = 0; } outputWas(self, form, out); if (out[8] > 0) clean::till = 0; if (rooted.load(std::memory_order_relaxed)) { out[6] = out[8] = 0; driving = true; } Drive(self, out); } else outputWas(self, form, out);
}
static void __fastcall HookFilter(void* self, const float* before, float* out, float dt)   // the game holds the body's turning back while its camera is free, and turns it to the camera when a weapon is drawn: not on our way
{
    if (!driving) { filterWas(self, before, out, dt); return; } const float turn = out[6], way = out[2], speed = out[8]; filterWas(self, before, out, dt); out[6] = turn; out[2] = way; out[8] = speed;
}

// ---- everybody else: our paths, and no others meanwhile (the hooks run on any of the game's threads) ----
enum { kGates = 48 }; static struct { std::atomic<UINT> form{ 0 }; std::atomic<void*> request{ nullptr }; std::atomic<bool> run{ false }; } gates[kGates]; static std::atomic<int> gatesUsed{ 0 }; static std::atomic<UINT> refused{ 0 };
using GoalFn = bool (__fastcall*)(void* self, void* const* request); using PathFn = void (__fastcall*)(void* self, void* const* solution, void* const* request); static GoalFn goalWas = nullptr; static PathFn pathWas = nullptr;
static bool Allowed(void* self, void* const* request) { if (!gatesUsed.load(std::memory_order_acquire)) return true; __try { const UINT form = At<UINT>(self, 0x58); void* const r = request ? *request : nullptr; for (auto& q : gates) if (q.form.load(std::memory_order_relaxed) == form && form) { if (r && q.request.load(std::memory_order_acquire) == r) return true; refused.fetch_add(1, std::memory_order_relaxed); return false; } } __except (EXCEPTION_EXECUTE_HANDLER) {} return true; }
static bool __fastcall HookGoal(void* self, void* const* request) { return Allowed(self, request) ? goalWas(self, request) : false; }
static void __fastcall HookPath(void* self, void* const* solution, void* const* request) { if (Allowed(self, request)) pathWas(self, solution, request); }
static bool Slot(const char* what, size_t slot, size_t expect, void* mine, void** was)
{
    __try { void** const s = reinterpret_cast<void**>(Exe() + slot); if (*s != Exe() + expect) { Log("hexmove: %s: the table holds %p where %p was expected: left alone", what, *s, Exe() + expect); return false; } *was = *s; MemoryBarrier(); DWORD old; if (!VirtualProtect(s, 8, PAGE_READWRITE, &old)) return false; InterlockedExchangePointer(s, mine); VirtualProtect(s, 8, old, &old); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
#include "armed.inl"
static int hooks = -1;   // -1 not tried; bit 0 the player's way, bit 1 the others'
// Everybody's own AI writes its pace (as a rule walking) into the way he is on, every time it runs (0x140e3bc40, on the actors' threads): for those who are to run on one of ours, it writes running.
using PaceFn = void (__fastcall*)(void* process, void* actor, int mode, bool packageDecides); static PaceFn paceWas = nullptr; static std::atomic<UINT> paced{ 0 };
// Everybody is a quarter quicker here (F4RHI_CLASSIC_PACE, per cent): where the game works out an actor's top speeds (0x140dc3cd0), with its own function for the speed value (0x140dec1b0). No value of anybody's is changed, so none gets into a save.
using SpeedsFn = void (__fastcall*)(void* actor, void* type); static SpeedsFn speedsWas = nullptr; static float quick = 1.25f; static std::atomic<UINT> quickened{ 0 };
static void __fastcall HookSpeeds(void* actor, void* type) { speedsWas(actor, type); if (classic::On() && quick != 1) { reinterpret_cast<void (*)(void*, float)>(Exe() + 0xdec1b0)(static_cast<char*>(type) + 8, quick); quickened.fetch_add(1, std::memory_order_relaxed); } }
static void Brisk(void* request) { char* const m = request ? At<char*>(request, 0x100) : nullptr; if (m) for (size_t o : { 0x20, 0x24, 0x28 }) { float& v = At<float>(m, o); if (v > 0 && v < 1000) v *= 3; } }   // off, round and to a stop in a third of the time (the game has just written its own values)
static void __fastcall HookPace(void* process, void* actor, int mode, bool packageDecides)
{
    void* request = nullptr; if (actor && gatesUsed.load(std::memory_order_relaxed)) { const UINT f = At<UINT>(actor, 0x14); for (const auto& q : gates) if (q.form == f && f && q.run) { mode = 0x81; packageDecides = false; request = q.request; paced.fetch_add(1, std::memory_order_relaxed); break; } }
    paceWas(process, actor, mode, packageDecides); if (request) __try { Brisk(request); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void Hook()
{
    if (hooks >= 0) return; hooks = 0; if (Slot("movement output", 0x2d49268, 0xf44b50, (void*)HookOutput, (void**)&outputWas)) { hooks |= 1; Slot("movement filter", 0x2d44760, 0xec1700, (void*)HookFilter, (void**)&filterWas); HookArmed(); clean::Hook(); clean::HookOthers(); }
    if (Slot("path goals", 0x302fff0, 0x24ff5d0, (void*)HookGoal, (void**)&goalWas) && Slot("ready paths", 0x3030000, 0x24ffb50, (void*)HookPath, (void**)&pathWas)) hooks |= 2; { static const unsigned char first[] = { 0x48, 0x89, 0x5c, 0x24, 0x18 }; if (!detour::Entry("the pace of others", 0xe3bc40, first, sizeof first, (void*)HookPace, (void**)&paceWas)) paceWas = nullptr; }
    { static const unsigned char first[] = { 0x48, 0x89, 0x5c, 0x24, 0x10 }; char e[16]; if (GetEnvironmentVariableA("F4RHI_CLASSIC_PACE", e, sizeof e)) { const float v = (float)atof(e) / 100; if (v >= 0.5f && v <= 3) quick = v; } if (!detour::Entry("top speeds", 0xdc3cd0, first, sizeof first, (void*)HookSpeeds, (void**)&speedsWas)) speedsWas = nullptr; Log("hexmove: everybody's speed: %.0f %%", speedsWas ? quick * 100 : 100.f); } Log("hexmove: the player walks by hexes: %s; others: %s", hooks & 1 ? "yes" : "NO", hooks & 2 ? "yes" : "NO");
    char e[32]; int a, b; if (GetEnvironmentVariableA("F4RHI_CLASSIC_RUNFROM", e, sizeof e) && atoi(e) > 0) runFrom = atoi(e); if (GetEnvironmentVariableA("F4RHI_CLASSIC_GRID", e, sizeof e)) gridShown = atoi(e); if (GetEnvironmentVariableA("F4RHI_CLASSIC_TURNKEYS", e, sizeof e) && sscanf_s(e, "%d,%d", &a, &b) == 2) { turnKeys[0] = a; turnKeys[1] = b; }
}

// ---- handles, people, doors (main thread) ----
static void Drop(void* ref) { if (ref && (InterlockedDecrement(&At<long>(ref, 0x28)) & 0x3ff) == 0) { void* const o = static_cast<char*>(ref) + 0x20; (*reinterpret_cast<void (***)(void*)>(o))[1](o); } }
static char* Held(UINT handle) { void* ref = nullptr; __try { if (GameNew()) reinterpret_cast<void (*)(void**, UINT*)>(Exe() + 0x21e490)(&ref, &handle); else reinterpret_cast<void (*)(const UINT*, void**)>(Exe() + 0x23870)(&handle, &ref); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } return static_cast<char*>(ref); }   // with a reference: Drop it
static UINT HandleOf(void* ref) { UINT h = 0; __try { reinterpret_cast<UINT* (*)(void*, UINT*)>(Exe() + 0x411410)(ref, &h); } __except (EXCEPTION_EXECUTE_HANDLER) {} return h; }
struct Somebody { UINT handle, form; V3 at; }; static std::vector<Somebody> people; struct Door { UINT handle; V3 at, a, b; float turn; bool shut, locked, load; }; static std::vector<Door> doors, doorsNew;
static int PeopleRaw(Somebody* out, int most)
{
    int n = 0; __try { char* const lists = static_cast<char*>(Global(0x58cee98)); if (!lists) return 0; const UINT* h = At<UINT*>(lists, 0x40); const UINT count = At<UINT>(lists, 0x50); if (!h || count > 4096) return 0; char* const me = Player();
        for (UINT i = 0; i < count && n < most; ++i) { char* a = Held(h[i]); if (!a) continue; const UINT life = At<UINT>(a, 0x130) >> 17 & 15; if (a != me && life != 1 && life != 2 && life != 5 && At<void*>(a, 0xb8)) { Somebody& s = out[n++]; s.handle = h[i]; s.form = At<UINT>(a, 0x14); memcpy(&s.at, &At<float>(a, 0xd0), 12); } Drop(a); } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}
static void Quicken()   // main thread: whoever is here already keeps the speeds he had, so they are worked out anew when the mode comes and when it goes
{
    static int was = 0; const int now = classic::On() ? 1 : 0; if (now == was || !speedsWas || !Player()) return; was = now; static Somebody s[256]; const int n = PeopleRaw(s, 256); auto anew = [](void* a) { __try { reinterpret_cast<void (*)(void*)>(Exe() + 0xdb7dd0)(a); } __except (EXCEPTION_EXECUTE_HANDLER) {} }; anew(Player());
    for (int i = 0; i < n; ++i) if (char* a = Held(s[i].handle)) { anew(a); Drop(a); } Log("hexmove: speeds worked out anew for the player and %d others: %.0f %%", n, now ? quick * 100 : 100.f);
}
static void People() { static Somebody s[256]; const int n = PeopleRaw(s, 256); people.assign(s, s + n); }
static void DoorState(Door& d, char* ref) { __try { d.shut = reinterpret_cast<int (*)(void*)>(Exe() + 0x1439b0)(ref) == 3; char* const l = reinterpret_cast<char* (*)(void*)>(Exe() + 0x47fee0)(ref); d.locked = l && (l[0x10] & 1); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static int boxAt = -1;   // where a base form keeps its box (six shorts): found at the first door
static void Leaf(Door& d, char* base)   // the closed door from above: the long middle line of its box
{
    if (boxAt < 0) for (int o = 0x20; o < 0x90 && boxAt < 0; o += 2) { const short* const b = &At<short>(base, o); if (b[0] < b[3] && b[1] < b[4] && b[2] > -40 && b[2] < 40 && b[5] > 90 && b[5] < 400 && b[3] - b[0] < 400 && b[4] - b[1] < 400 && (b[3] - b[0] > 50 || b[4] - b[1] > 50) && b[0] > -300 && b[1] > -300) { boxAt = o; Log("hexmove: boxes at +0x%x: %d %d %d .. %d %d %d", o, b[0], b[1], b[2], b[3], b[4], b[5]); } }
    float x0 = -64, x1 = 64, y0 = 0, y1 = 0; if (boxAt >= 0) { const short* const b = &At<short>(base, boxAt); if (b[0] < b[3] && b[1] < b[4]) { if (b[3] - b[0] >= b[4] - b[1]) { x0 = b[0]; x1 = b[3]; y0 = y1 = (b[1] + b[4]) * 0.5f; } else { y0 = b[1]; y1 = b[4]; x0 = x1 = (b[0] + b[3]) * 0.5f; } } }
    const float c = cosf(d.turn), z = sinf(d.turn); d.a = { d.at.x + x0 * c + y0 * z, d.at.y - x0 * z + y0 * c, d.at.z }; d.b = { d.at.x + x1 * c + y1 * z, d.at.y - x1 * z + y1 * c, d.at.z };
}
static int DoorsRaw(char* cell, UINT from, UINT to, Door* out, int most, UINT* size)   // the doors among so many of the cell's things
{
    int n = 0; __try { char** const refs = At<char**>(cell, 0x70); const UINT count = At<UINT>(cell, 0x80); *size = count; if (!refs || count > 200000) { *size = 0; return 0; }
        for (UINT i = from; i < to && i < count && n < most; ++i) { char* const r = refs[i]; if (!r) continue; char* const base = At<char*>(r, 0xe0); if (!base || base[0x1a] != 0x20 || At<UINT>(r, 0x10) & 0x820) continue; Door& d = out[n++]; d.handle = HandleOf(r); memcpy(&d.at, &At<float>(r, 0xd0), 12); d.turn = At<float>(r, 0xc8); Leaf(d, base); d.load = reinterpret_cast<void* (*)(void*)>(Exe() + 0x47fc20)(r) != nullptr; d.shut = d.locked = false; DoorState(d, r); } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}
static int CellsRaw(char** out, int most) { int n = 0; __try { char* tes = static_cast<char*>(Global(0x5aa4288)); if (!tes) return 0; if (char* in = At<char*>(tes, 0x58)) { out[n++] = in; return n; } char* const g_ = At<char*>(tes, 0x18); if (!g_) return 0; const int len = At<int>(g_, 0x10); char** cells = At<char**>(g_, 0x18); if (len < 1 || len > 32 || !cells) return 0; for (int i = 0; i < len * len && n < most; ++i) if (cells[i] && abs(i / len - len / 2) <= 1 && abs(i % len - len / 2) <= 1) out[n++] = cells[i]; } __except (EXCEPTION_EXECUTE_HANDLER) {} return n; }
static void Doors()   // a few hundred things a frame, all of them again every few seconds
{
    static char* cells[16]; static int cellCount = 0, cell = 0; static UINT at = 0; static double rest = 0; if (NowMs() < rest) return; if (!cellCount) { cellCount = CellsRaw(cells, 16); cell = 0; at = 0; doorsNew.clear(); if (!cellCount) return; }
    char* now[16]; if (CellsRaw(now, 16) != cellCount || memcmp(now, cells, cellCount * sizeof *now)) { cellCount = 0; return; }   // (another cell meanwhile)
    static Door found[64]; UINT size = 0; const int n = DoorsRaw(cells[cell], at, at + 200, found, 64, &size); doorsNew.insert(doorsNew.end(), found, found + n); at += 200; if (at >= size) { at = 0; if (++cell >= cellCount) { doors.swap(doorsNew); cellCount = 0; rest = NowMs() + 3000; static int said = 0; if (said++ < 4) { int s = 0, l = 0, w = 0; for (const Door& d : doors) { s += d.shut; l += d.locked; w += d.load; } Log("hexmove: %zu doors round here, %d shut, %d locked, %d lead elsewhere", doors.size(), s, l, w); } } }
}
static bool OpenDoor(Door& d, void* who) { char* r = Held(d.handle); if (!r) return false; bool ok = false; DoorState(d, r); if (d.shut && !d.locked && !d.load) { __try { ok = reinterpret_cast<bool (*)(void*, void*, void*, int, bool, bool, bool)>(Exe() + 0x40c750)(r, who, nullptr, 1, false, false, false); } __except (EXCEPTION_EXECUTE_HANDLER) {} Log("hexmove: a door at %.0f %.0f %.0f is opened: %s", d.at.x, d.at.y, d.at.z, ok ? "yes" : "NO"); } Drop(r); return ok; }

// ---- the hexes as they are now, the ways ----
static std::shared_ptr<Ground> have; static std::vector<int> isle; static hexpath::Finder finder; static std::vector<unsigned char> shut; static UINT layer = 0; static double shutAt = 0;
static struct { std::mutex m; std::condition_variable wake; std::shared_ptr<Ground> in, of; std::vector<int> out; std::shared_ptr<hexpath::Walls> walls; } count; static std::shared_ptr<hexpath::Walls> walls;   // Islands, on a thread of its own
static void Count() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); for (;;) { std::shared_ptr<Ground> d; { std::unique_lock<std::mutex> l(count.m); count.wake.wait(l, [] { return count.in != nullptr; }); d.swap(count.in); } auto v = hexpath::Islands(d->grid); auto w = std::make_shared<hexpath::Walls>(); w->Build(d->s, d->grid.layout); std::lock_guard<std::mutex> l(count.m); count.of = d; count.walls = w; count.out = std::move(v); } }
static void Layer()   // hexes and their numbers come together, a moment after the hexes were made
{
    static std::shared_ptr<Ground> asked; std::shared_ptr<Ground> g_; { std::lock_guard<std::mutex> l(world::lock); g_ = world::ground; } static bool started = false; if (!started) { started = true; std::thread(Count).detach(); }
    if (g_ && g_ != asked) { asked = g_; std::lock_guard<std::mutex> l(count.m); count.in = g_; count.wake.notify_one(); }
    std::unique_lock<std::mutex> l(count.m, std::try_to_lock); if (l && count.of && count.of != have) { have = count.of; isle.swap(count.out); walls = count.walls; ++layer; world::shown = have; shutAt = 0; }
}
static int NodeAt(const V3& p, float up = 80, int rings = 1) { return have ? have->grid.Find(p, up, rings) : -1; }
static bool Crosses(const V3& p, const V3& q, V3 a, V3 b)   // from above; a-b a little longer than it is
{
    const float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy) + 1e-3f; a.x -= dx / l * 35; a.y -= dy / l * 35; b.x += dx / l * 35; b.y += dy / l * 35; auto side = [](const V3& a, const V3& b, const V3& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
    return (side(a, b, p) >= 0) != (side(a, b, q) >= 0) && (side(p, q, a) >= 0) != (side(p, q, b) >= 0);
}
static bool fightOn = false;   // the combat says so: people stand still then, and nobody steps aside
static void DoorCuts(bool closed, std::vector<unsigned char>& into, goways::Cuts& cuts)   // steps through a locked door, and for who opens none through any that is shut
{
    for (const Door& d : doors) if ((d.locked || closed) && d.shut && !d.load) {
        const V3 m = { (d.a.x + d.b.x) * 0.5f, (d.a.y + d.b.y) * 0.5f, 0 }; const hexes::Hex h = have->grid.layout.At(m.x, m.y); for (int q = -2; q <= 2; ++q) for (int r = -2; r <= 2; ++r) for (int k = have->grid.First({ h.q + q, h.r + r }); k >= 0; k = have->grid.nodes[k].next) { const auto& o = have->grid.nodes[k]; if (fabsf(o.at.z - d.at.z) > 90) continue; for (const auto& l : o.links) if (Crosses(o.at, l.over, d.a, d.b) || Crosses(l.over, have->grid.nodes[l.to].at, d.a, d.b)) { cuts.push_back({ k, l.to }); into[k] |= 0x80; } } }
}
static bool (*fightPut)(void* actor, const float* at, int axes) = nullptr;   // puts somebody at a place (the first so many of x, y, z). Set by the combat
static void (*fightHalt)(void* actor) = nullptr;   // an animal's running animation is told to end. Set by the combat
static bool (*fightRoom)(UINT form, const float* to) = nullptr;   // a fight: is he on the player's side and can he walk (to: null)? Then that hexagon is his. Set by the combat
static void Mark(bool friends) { shut.assign(have->grid.nodes.size(), 0); finder.cuts.clear(); for (const Somebody& s : people) if (fightOn) { if (friends || !fightRoom || !fightRoom(s.form, nullptr)) goways::Stands(have->grid, s.at, shut.data(), finder.cuts); } else { const int k = NodeAt(s.at, 60, 0); if (k >= 0) shut[k] |= 1; } DoorCuts(false, shut, finder.cuts); }
static void Shut()   // for the player: somebody stands there; the door there is locked
{
    if (!have || NowMs() - shutAt < 250) return; shutAt = NowMs(); People(); Mark(true);
}
// ... and for one of the others: everybody but himself, the player too; what his kind cannot do; and where he was held up lately
struct Body { bool beast = false, big = false, noDoors = false, flies = false; int size = -1; float wide = 0; }; struct Bad { UINT form; V3 at; double t; }; static std::vector<Bad> badPlaces; static std::vector<unsigned char> shutOf; static goways::Cuts cutsOf, doorsOf;
static float Over(const float* p) { const int n = NodeAt({ p[0], p[1], p[2] }, 120, 2); return n >= 0 ? p[2] - have->grid.nodes[n].at.z : 0; }   // how high over the ground
static Body BodyOf(char* a)
{
    Body b; __try { if (char* const race = At<char*>(a, 0x418)) { b.size = At<int>(race, 0x1ac); b.noDoors = At<UINT>(race, 0x1a0) >> 20 & 1; b.big = b.size >= 2 && b.size <= 3; } b.beast = clean::Spared(a); b.flies = b.beast && ((At<UINT>(a, 0x130) >> 14 & 7) || Over(&At<float>(a, 0xd0)) > 30); b.wide = reinterpret_cast<float (*)(void*)>(Exe() + 0xd86500)(a); } __except (EXCEPTION_EXECUTE_HANDLER) {} return b;   // size: 0 small, 1 as a person, 2 large, 3 very large (the race's own data)
}
static bool ShutFor(UINT form, const Body& b, const std::vector<V3>& avoid, bool all = true)   // all: places marked as too small for large creatures are left out. False: nothing is known yet
{
    if (!have) return false; shutAt = 0; Shut(); const auto& g = have->grid; shutOf.assign(g.nodes.size(), 0); cutsOf.clear(); DoorCuts(b.noDoors, shutOf, cutsOf); doorsOf = cutsOf; for (const Somebody& s : people) if (s.form != form) goways::Stands(g, s.at, shutOf.data(), cutsOf); float p[3]; if (form != 0x14 && Player() && Place(Player(), p)) goways::Stands(g, { p[0], p[1], p[2] }, shutOf.data(), cutsOf);
    const double t = PlayMs(); for (size_t i = badPlaces.size(); i-- > 0;) if (t - badPlaces[i].t > 60000) badPlaces.erase(badPlaces.begin() + i); else if (badPlaces[i].form == form) { const int k = NodeAt(badPlaces[i].at, 60, 0); if (k >= 0) shutOf[k] |= 4; } for (const V3& v : avoid) { const int k = NodeAt(v, 60, 0); if (k >= 0) shutOf[k] |= 4; }
    if (b.big && all) for (size_t i = 0; i < g.nodes.size(); ++i) if (g.nodes[i].slim) shutOf[i] |= 8; return true;
}
static bool WayFor(int a, int b, std::vector<int>& way) { way.clear(); if (a < 0 || b < 0 || a >= (int)isle.size() || b >= (int)isle.size() || isle[a] != isle[b] || shutOf.size() != isle.size()) return false; finder.cuts.swap(cutsOf); const bool ok = finder.Path(have->grid, a, b, shutOf.data(), 400, way); finder.cuts.swap(cutsOf); return ok; }   // after ShutFor
static bool Way(int a, int b, std::vector<int>& way, const V3* self = nullptr) { way.clear(); if (a < 0 || b < 0 || a >= (int)isle.size() || b >= (int)isle.size() || isle[a] != isle[b]) return false; (void)self; return finder.Path(have->grid, a, b, shut.size() == isle.size() ? shut.data() : nullptr, 400, way); }
static bool WayPast(int a, int b, std::vector<int>& way) { if (Way(a, b, way)) return true; if (fightOn) return false; finder.block = 0x7e; const bool ok = Way(a, b, way); finder.block = 0x7f; return ok; }   // outside a fight, where somebody stands in the only way: he makes room when one walks up to him
static bool WayByFriends(int a, int b, std::vector<int>& way)   // in a fight: past those of his own side, who are sent out of the way first (RoomFirst), where there is no other way or only a much longer one
{
    const bool open = WayPast(a, b, way); if (!fightOn || !fightRoom || (open && !goways::Rather((int)way.size(), 0)) || a < 0 || b < 0 || a >= (int)isle.size() || b >= (int)isle.size() || isle[a] != isle[b]) return open; bool any = false; for (const Somebody& s : people) any = any || fightRoom(s.form, nullptr); if (!any) return open;
    std::vector<int> by; Mark(false); const bool ok = Way(a, b, by); Mark(true); if (ok && (!open || goways::Rather((int)way.size(), (int)by.size()))) way.swap(by); return open || ok;
}

static int (*fightSteps)() = nullptr;            // in his turn of a fight: how many hexagons the player can still go; -1: no limit. Set by the combat
static bool (*fightBars)(int node) = nullptr;   // a fight: nobody's walk may end in this hexagon
// ---- the player's order ----
static struct { bool on = false, run = false; std::vector<V3> avoid; std::vector<V3> aside; int tried = 0; V3 from{}, to{}; double t0 = 0, settle = 0, wait = 700; int tries = 0, end = 0; UINT layer = 0, hexes = 0; float units = 0; bool use = false, arrived = false, blocked = false; } order; namespace use { static void Shorten(std::vector<hexpath::Point>& w); static bool Open(const V3& a, const V3& b); } static std::shared_ptr<Route> mine; static std::vector<std::pair<double, std::shared_ptr<Route>>> old;
static std::vector<V3> held;   // where this order's body was held up before
static void Lay(std::shared_ptr<Route> r) { if (mine) old.push_back({ NowMs(), mine }); mine = r; route.store(r.get(), std::memory_order_release); }   // the old one lives on for a while: the driver may still read it
static void Cancel(const char* why) { if (!order.on) return; order.on = false; Lay(nullptr); Log("hexmove: the order is dropped: %s", why); }
static bool Order(const float* target, bool run, bool again = false)
{
    float p[3]; if (!Player() || !Place(Player(), p) || !have) return false; Hook(); if (!(hooks & 1)) return false; const V3 at = { p[0], p[1], p[2] }; const std::vector<V3> aside = again ? std::move(order.aside) : std::vector<V3>(); order.aside.clear(); const bool step = !aside.empty(); order.arrived = order.blocked = false; if (!again) { order.tried = 0; order.use = false; held.clear(); } const int a = step ? NodeAt(aside.back(), 60, 1) : NodeAt(at, 120, 2), b = NodeAt({ target[0], target[1], target[2] }); std::vector<int> way; if (!again) order.avoid.clear(); for (const V3& v : order.avoid) { const int k = NodeAt(v, 40, 0); if (k >= 0 && k != a && k < (int)shut.size()) shut[k] |= 4; } const double t = NowMs();
    if (!WayPast(a, b, way) && again && !order.avoid.empty()) { order.avoid.clear(); shutAt = 0; Shut(); WayPast(a, b, way); }   // the place that held the player up is the only way: once more, from another side
    if (way.empty()) { Log("hexmove: no way from %.0f %.0f %.0f to %.0f %.0f %.0f (%s)", p[0], p[1], p[2], target[0], target[1], target[2], a < 0 ? "the player stands on no hex" : b < 0 ? "there is no hex" : isle[a] != isle[b] ? "nothing leads there" : "shut off"); if (again) Cancel("no way any more"); return false; }
    if (const int most = fightSteps && !order.use ? fightSteps() : -1; most >= 0 && way.size() > 1) { size_t n = (size_t)most + 1 < way.size() ? (size_t)most + 1 : way.size(); while (n > 1 && fightBars && fightBars(way[n - 1])) --n; way.resize(n); }   // as far as the points last, and not to beside a hexagon's middle
    const double ms = NowMs() - t; auto r = std::make_shared<Route>(); r->way = hexpath::Points(have->grid, way, walls.get()); if (r->way.size() < 2) r->way = { { at, false }, { have->grid.nodes[way.back()].at, false } }; r->way.front() = { at, false }; if (r->way.size() > 2) { const V3 &q0 = r->way[1].at, &q1 = r->way[2].at; if ((q0.x - at.x) * (q1.x - q0.x) + (q0.y - at.y) * (q1.y - q0.y) < 0) r->way.erase(r->way.begin() + 1); } double straightMs = 0; if (clean::On() && !order.use && !(fightSteps && fightSteps() >= 0)) { straightMs = NowMs(); if (step) r->way.front() = { aside.back(), false }; const auto w = std::move(r->way); r->way = hexpath::Straight(w, [&](size_t i, size_t j) { return use::Open(w[i].at, w[j].at); }); r->way.front() = { at, false }; straightMs = NowMs() - straightMs; }   /* in his turn of a fight he goes over the hexagons' middles: there each of them is counted by the distance gone */ for (size_t i = aside.size(); i-- > 0;) r->way.insert(r->way.begin() + 1, { aside[i], true });   // not back to the first hex's middle
    run = run || (int)way.size() > runFrom; if (!step) use::Shorten(r->way); r->run = run; if (!again) { order.tries = 0; order.t0 = t; order.from = at; } order.on = true; order.run = run; order.to = r->way.back().at; order.hexes = (UINT)way.size() - 1; order.units = hexpath::Length(r->way); order.end = 0; order.layer = layer; Lay(r);
    Log("hexmove: %s to the hex at %.0f %.0f %.0f: %u hexes, %.0f units, from %.0f %.0f %.0f; found in %.3f ms (%d nodes looked at), laid straight in %.3f ms", step ? "a step aside, then" : again ? "a new way" : run ? "run" : "walk", order.to.x, order.to.y, order.to.z, order.hexes, order.units, p[0], p[1], p[2], ms, finder.looked, straightMs); return true;
}
template <class F> static bool DoorsOnWay(const float* p, size_t n, F at, void* who)   // opens what is shut close ahead on a way
{
    bool opened = false; for (Door& d : doors) { if (!d.shut || d.load || d.locked) continue; const V3 m = { (d.a.x + d.b.x) * 0.5f, (d.a.y + d.b.y) * 0.5f, 0 }; if (Away(&m.x, p) > 170 || fabsf(d.at.z - p[2]) > 90) continue;
        for (size_t i = 0; i + 1 < n; ++i) { const V3 a = at(i), b = at(i + 1); if (fabsf(a.z - d.at.z) < 80 && Crosses(a, b, d.a, d.b)) { if (OpenDoor(d, who)) { opened = true; d.shut = false; } break; } } }
    return opened;
}
static bool Clear(const V3& a, const V3& b)   // nothing solid between two places, for a body's width, at the shin, the hip and the chest
{
    const float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy) + 1e-3f, sx = -dy / l * 17, sy = dx / l * 17; for (float up : { 34.f, 62.f, 95.f }) for (int k = -1; k <= 1; ++k) { const float o[3] = { a.x + sx * k, a.y + sy * k, a.z + up }, t[3] = { b.x + sx * k + dx / l * 14, b.y + sy * k + dy / l * 14, b.z + up }; if (world::Pick(o, t, 41) <= 1) { const UINT h = world::hitLayer; if (h == 1 || h == 2 || h == 4 || h == 10 || h == 13 || h == 17 || h == 29 || h == 31) return false; } } return true;
}
// ---- held up by something the hexes know nothing of ----
static bool Solid(UINT l) { return l == 1 || l == 2 || l == 4 || l == 10 || l == 13 || l == 17 || l == 29 || l == 31; }
static int rays_ = 0;
static bool Wide(const V3& a, const V3& b)   // may a body go from a to b? Its width, from over a step's height to the top of the head
{
    const float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy) + 1e-3f, ux = dx / l, uy = dy / l;
    for (float up : { 58.f, 32.f, 88.f, 45.f, 112.f, 73.f }) for (int k : { 0, -1, 1 }) { const float s = k * 18.f, on_ = k ? 8.f : 20.f, o[3] = { a.x - uy * s, a.y + ux * s, a.z + up }, t[3] = { b.x - uy * s + ux * on_, b.y + ux * s + uy * on_, b.z + up }; ++rays_; if (world::Pick(o, t, 41) <= 1 && Solid(world::hitLayer)) return false; }
    return true;
}
static bool Round(const float* p, const std::vector<hexpath::Point>& way, const std::vector<V3>& held, std::vector<V3>& aside, UINT form, double most)   // a small search over the ground round the body, each step asked of the game's collision: past what holds it up and back onto the way. Its places go to aside; held: where it was held up before; nobody else is walked into
{
    enum { R = 13, W = 2 * R + 1 }; const float kStep = 18, far_ = R * kStep; const double t0 = NowMs(); rays_ = 0; const V3 me = { p[0], p[1], p[2] }; static std::vector<V3> bodies; bodies.clear(); for (const Somebody& s : people) if (s.form != form && Away(p, &s.at.x) < 280) bodies.push_back(s.at); if (float q[3]; form != 0x14 && Player() && Place(Player(), q)) bodies.push_back({ q[0], q[1], q[2] });
    float gone = 1e9f; size_t k = 0; for (size_t i = 0; i < way.size(); ++i) { const float d = Away(p, &way[i].at.x) + fabsf(way[i].at.z - p[2]); if (d < gone) { gone = d; k = i; } }
    std::vector<V3> goals; for (size_t i = k; i + 1 < way.size() && goals.size() < 40; ++i) { const V3 a = way[i].at, b = way[i + 1].at; const int n = (int)(Away(&a.x, &b.x) / 20) + 1; for (int j = 1; j <= n; ++j) { const float u = (float)j / n; const V3 q = { a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u, a.z + (b.z - a.z) * u }; const float d = Away(p, &q.x); if (d > 75 && d < far_ - 12) goals.push_back(q); } if (Away(p, &b.x) > far_) break; } if (goals.empty()) return false;
    struct Cell { float g, z; short from; bool done; }; static Cell c[W * W]; for (Cell& q : c) q = { 0, 0, -1, false }; auto at = [&](int i) { return V3{ me.x + (i % W - R) * kStep, me.y + (i / W - R) * kStep, c[i].z }; };
    auto rest = [&](const V3& q) { float d = 1e9f; for (const V3& o : goals) d = fminf(d, Away(&q.x, &o.x) + (fabsf(q.z - o.z) > 45 ? 200 : 0)); return d; };
    struct Try { float f, g; short from, to; bool operator<(const Try& o) const { return f > o.f; } }; std::vector<Try> open(1, { 0, 0, -1, (short)(R * W + R) }); c[R * W + R].z = me.z; int end = -1, looked = 0;
    while (!open.empty() && NowMs() - t0 < most) {
        std::pop_heap(open.begin(), open.end()); const Try e = open.back(); open.pop_back(); Cell& q = c[e.to]; if (q.done) continue;
        if (e.from >= 0) {   // the ground there, and nothing in between
            const V3 o = at(e.from); V3 a = at(e.to); bool bad = false; for (const V3& h : held) { const float d = Away(&a.x, &h.x); bad |= d < 16 && d < Away(&o.x, &h.x); } for (const V3& h : bodies) { const float d = Away(&a.x, &h.x); bad |= d < 42 && d < Away(&o.x, &h.x) && fabsf(h.z - o.z) < 90; } if (bad) continue;
            const float from[3] = { a.x, a.y, o.z + 50 }, to[3] = { a.x, a.y, o.z - 45 }, s = world::Pick(from, to, 41); ++rays_; if (s > 1) continue; a.z = o.z + 50 - 95 * s; if (a.z - o.z > 24 || !Wide(o, a)) continue; q.z = a.z;
        }
        q.done = true; q.g = e.g; q.from = e.from; ++looked; const V3 a = at(e.to); if (rest(a) < 20) { end = e.to; break; }
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) { const int x = e.to % W + dx, y = e.to / W + dy; if ((!dx && !dy) || x < 0 || y < 0 || x >= W || y >= W || c[y * W + x].done) continue; const float g_ = e.g + (dx && dy ? 1.414f : 1) * kStep; V3 b = at(y * W + x); b.z = a.z; open.push_back({ g_ + rest(b), g_, e.to, (short)(y * W + x) }); std::push_heap(open.begin(), open.end()); }
    }
    const double ms = NowMs() - t0; if (end < 0) { Log("hexmove: no way round it within %.0f units: %d places, %d rays, %.1f ms", far_, looked, rays_, ms); return false; }
    std::vector<V3> l; for (int i = end; c[i].from >= 0; i = c[i].from) l.push_back(at(i)); std::reverse(l.begin(), l.end()); aside.clear(); for (size_t i = 0; i < l.size(); ++i) { if (i && i + 1 < l.size()) { const float ax_ = l[i].x - l[i - 1].x, ay_ = l[i].y - l[i - 1].y, bx = l[i + 1].x - l[i].x, by = l[i + 1].y - l[i].y; if (fabsf(ax_ * by - ay_ * bx) < 1) continue; } aside.push_back(l[i]); }
    Log("hexmove: round it: %zu places, %.0f units; %d looked at, %d rays, %.1f ms", aside.size(), c[end].g, looked, rays_, ms); return !aside.empty();
}
static void Around(const float* p)   // what is there: for the log
{
    static int said = 0; if (said++ >= 6) return; for (float up : { 20.f, 45.f, 70.f, 100.f }) { char line[900]; int n = sprintf_s(line, "hexmove: held up; %3.0f over the feet, units free every 45 degrees from north:", up); for (int a = 0; a < 8; ++a) { const float h = a * 0.7853982f, o[3] = { p[0], p[1], p[2] + up }, t[3] = { p[0] + sinf(h) * 90, p[1] + cosf(h) * 90, p[2] + up }; const float f = world::Pick(o, t, 41); const char* name = ""; __try { char* node = f <= 1 ? static_cast<char*>(world::hitNode) : nullptr; const char* e = node ? At<const char*>(node, 0x10) : nullptr; if (e) name = e + 0x18; } __except (EXCEPTION_EXECUTE_HANDLER) {} n += f > 1 ? sprintf_s(line + n, sizeof line - n, " -") : sprintf_s(line + n, sizeof line - n, " %.0f(%u %.24s)", f * 90, world::hitLayer, name); } Log("%s", line); }
}
static void Bypass(const float* p)   // held up: back, to one side, past it. Asked of the game's collision; each call gives another way, none when there is none left
{
    const V3 me = { p[0], p[1], p[2] }; V3 on = order.to; float gone = 1e9f; size_t k = 0; for (size_t i = 0; i < mine->way.size(); ++i) { const float d = Away(p, &mine->way[i].at.x); if (d < gone) { gone = d; k = i; } } for (size_t i = k; i < mine->way.size(); ++i) if (Away(p, &mine->way[i].at.x) > 55) { on = mine->way[i].at; break; }
    const float h = atan2f(on.x - me.x, on.y - me.y), fx = sinf(h), fy = cosf(h); static const float sides[] = { 45, -45, 70, -70, 100, -100, 140, -140 }, backs[] = { 0, 35, 70 }, ahead[] = { 80, 130, 45 };
    auto stand = [&](V3& q) { const int n = NodeAt(q, 70, 0); if (n < 0) return false; const float z = have->grid.nodes[n].at.z; q.z = fabsf(z - me.z) < 25 ? me.z : z; return true; };
    const int all = 8 * 3 * 3; for (; order.tried < all; ++order.tried) { const int t = order.tried; const float side = sides[t % 8], back = backs[t / 8 % 3], on_ = ahead[t / 24]; V3 b = { me.x - fx * back, me.y - fy * back, me.z }, c = { b.x + fy * side, b.y - fx * side, me.z }, d = { me.x + fy * side + fx * on_, me.y - fx * side + fy * on_, me.z }; if ((back > 0 && !stand(b)) || !stand(c) || !stand(d) || (back > 0 && !Clear(me, b)) || !Clear(b, c) || !Clear(c, d)) continue;
        ++order.tried; order.aside.clear(); if (back > 0) order.aside.push_back(b); order.aside.push_back(c); order.aside.push_back(d); order.avoid.clear(); Log("hexmove: round it: %.0f back, %.0f to the %s, %.0f on", back, fabsf(side), side > 0 ? "right" : "left", on_); return; }
    Log("hexmove: no clear way round it here");
}
static void Follow()   // main thread, every frame
{
    const double t = NowMs(); while (!old.empty() && t - old.front().first > 2000) old.erase(old.begin()); if (!order.on || !mine) return; float p[3]; if (!Place(Player(), p)) return; const int s = mine->state;
    if (order.end) { if (t < order.settle) return; const float dx = p[0] - order.to.x, dy = p[1] - order.to.y; Log("hexmove: arrived: stands at %.1f %.1f %.1f, %.1f units from the hex's middle (%.1f in height), after %.2f s; %u hexes, %.0f units; at most %.1f units beside the way, %.1f on average; looked where he goes after %.2f s; %s; the driver took %.4f ms a frame", p[0], p[1], p[2], sqrtf(dx * dx + dy * dy), p[2] - order.to.z, (order.settle - order.wait - order.t0) / 1000, order.hexes, order.units, mine->worstOff, mine->steps ? mine->sumOff / mine->steps : 0, mine->faced ? (mine->faced - order.t0) / 1000 : -1.0, order.wait < 700 ? "clean step" : "the game's own step", mine->steps ? mine->driveMs / mine->steps : 0); order.on = false; Lay(nullptr); return; }
    if (s == kThere && order.use) { order.arrived = true; return; } if (s == kThere) { order.end = 1; order.wait = clean::On() ? 150 : 700; order.settle = t + order.wait; return; }   // (nothing glides on with the clean step)
    if (s == kKeys) { Cancel("the keys move the player"); return; }
    static double doorAt = 0; const bool look = t - doorAt > 120 || s == kStuck; bool opened = false; if (look) { doorAt = t; opened = DoorsOnWay(p, mine->way.size(), [](size_t i) { return mine->way[i].at; }, Player()); }
    if (s != kStuck) return; if (order.tries++ >= (fightOn ? 4 : 7)) { Log("hexmove: blocked at %.0f %.0f %.0f, %.0f units before the end, after %d new ways", p[0], p[1], p[2], mine->left.load(), order.tries - 1); order.blocked = true; Cancel("blocked"); return; }
    { float near_ = 1e9f; size_t k = 0; for (size_t i = 0; i + 1 < mine->way.size(); ++i) { const V3 &a = mine->way[i].at, &b = mine->way[i + 1].at; const float vx = b.x - a.x, vy = b.y - a.y, l = vx * vx + vy * vy, u = l > 0 ? fminf(1, fmaxf(0, ((p[0] - a.x) * vx + (p[1] - a.y) * vy) / l)) : 0, ex = a.x + u * vx - p[0], ey = a.y + u * vy - p[1], d = ex * ex + ey * ey; if (d < near_) { near_ = d; k = i; } }
        const V3 q = mine->way[k + 1 < mine->way.size() ? k + 1 : k].at; Log("hexmove: no step forward for 0.5 s at %.0f %.0f %.0f, next place %.0f %.0f %.0f%s", p[0], p[1], p[2], q.x, q.y, q.z, opened ? " (a door is being opened)" : "");
        if (!opened) { const int own = NodeAt({ p[0], p[1], p[2] }, 120, 2); for (size_t i = k + 1; i < mine->way.size() && i < k + 5; ++i) { const V3& w = mine->way[i].at; const int n = NodeAt(w, 40, 0); if (n >= 0 && n != own) { order.avoid.push_back(have->grid.nodes[n].at); break; } }
            Around(p); if (Round(p, mine->way, held, order.aside, 0x14, 8)) order.avoid.clear(); else Bypass(p); held.push_back({ p[0] + sinf(At<float>(Player(), 0xc8)) * 14, p[1] + cosf(At<float>(Player(), 0xc8)) * 14, p[2] }); } }   // round the next hex, for the rest of this order
    shutAt = 0; Shut();
    const float to[3] = { order.to.x, order.to.y, order.to.z }; if (!Order(to, order.run, true)) order.blocked = true;
}

// ---- everybody else's orders (main thread) ----
struct Npc { UINT handle, form; void* request; void* solution; V3 to; double t0; bool run; int hexes; float units; float was[3]; double stillAt; int gate; bool hold; std::vector<V3> way; double doorAt; float begin[3], mark[3]; double wentAt, markAt; float top; UINT gait[2]; float asked[4]; Body body; std::vector<hexpath::Point> pts; hexpath::Walker walker; goways::Progress on; std::vector<V3> avoid, held; int tries; float gone, sent; V3 target; goways::Flight air; double flown; }; static std::vector<Npc> npcs;   // pts: the way as it is now; gone: what he got on on the ways before this one; sent: its length
static void* Alloc(size_t n) { if (*reinterpret_cast<UINT*>(Exe() + 0x38cce00) != 2) reinterpret_cast<void (*)(void*, void*)>(Exe() + 0x1b0f450)(Exe() + 0x38cc980, Exe() + 0x38cce00); return reinterpret_cast<void* (*)(void*, size_t, UINT, bool)>(Exe() + 0x1b0efd0)(Exe() + 0x38cc980, n, 0, false); }
static void Free(void* p) { reinterpret_cast<void (*)(void*, void*, bool)>(Exe() + 0x1b0f2e0)(Exe() + 0x38cc980, p, false); }
static void Release(Npc& n)
{
    __try { if (n.request && InterlockedDecrement(&At<long>(n.request, 8)) == 0) (*reinterpret_cast<void (***)(void*, UINT)>(n.request))[0](n.request, 1); if (n.solution && InterlockedDecrement(&At<long>(n.solution, 0)) == 0) { reinterpret_cast<void (*)(void*)>(Exe() + 0x249c4f0)(n.solution); Free(n.solution); } } __except (EXCEPTION_EXECUTE_HANDLER) {} n.request = n.solution = nullptr;
}
static int Gate(UINT form, void* request) { int at = -1; for (int i = 0; i < kGates; ++i) if (gates[i].form == form) at = i; for (int i = 0; i < kGates && at < 0; ++i) if (!gates[i].form) at = i; if (at < 0) return -1; if (gates[at].form != form) gatesUsed.fetch_add(1); gates[at].request = request; gates[at].form = form; return at; }
static void Ungate(UINT form) { for (auto& q : gates) if (q.form == form) { q.run = false; q.form = 0; q.request = nullptr; gatesUsed.fetch_sub(1); } }
static bool GiveRaw(char* actor, const V3* p, int n, bool run, Npc& o)
{
    __try {
        if (!At<void*>(actor, 0x300) || n < 2) return false; void* const pathing = Global(0x58cd038); void* const bs = Global(0x58ceb18); void* const cell = At<void*>(actor, 0xb8); void* const space = reinterpret_cast<void* (*)(void*)>(Exe() + 0x40f290)(actor); if (!pathing || !bs || !cell) return false;
        void* const r = Alloc(0x140); if (!r) return false; reinterpret_cast<void* (*)(void*)>(Exe() + 0x77b570)(r); InterlockedIncrement(&At<long>(r, 8)); o.request = r; const float goal[3] = { p[n - 1].x, p[n - 1].y, p[n - 1].z };
        reinterpret_cast<void (*)(void*, void**, const float*, void*, void*, float, void*, bool)>(Exe() + 0xdaf050)(actor, &o.request, goal, cell, space, 8.0f, nullptr, false); At<UINT>(r, 0xd8) |= 0x800; At<float>(r, 0x88) = 8; if (char* m = At<char*>(r, 0x100)) { memcpy(o.asked, m + 0x10, 16); At<float>(m, 0x1c) = run ? 2.0f : 1.0f; }
        alignas(16) static char places[512][0x30]; struct { void* heap; void* data; UINT capacity, pad; UINT size, pad2; } list = { nullptr, places, 512, 0, 0, 0 }; if (n > 511) n = 511; reinterpret_cast<void* (*)(void*, void*, void*)>(Exe() + 0x768570)(pathing, places[0], actor); list.size = 1;
        for (int i = 1; i < n; ++i) { const float at[3] = { p[i].x, p[i].y, p[i].z }; reinterpret_cast<void* (*)(void*, void*, const float*, void*, void*)>(Exe() + 0x768860)(pathing, places[list.size++], at, cell, space); }
        const bool made = reinterpret_cast<bool (*)(void*, void*, void**)>(Exe() + 0x24911e0)(bs, &list, &o.solution); for (UINT i = 0; i < list.size; ++i) reinterpret_cast<void (*)(void*)>(Exe() + 0x24891c0)(places[i]); if (!made || !o.solution) return false;
        o.gate = Gate(o.form, r); if (o.gate >= 0) gates[o.gate].run = run; const bool took = reinterpret_cast<bool (*)(void*, void**, void**, bool)>(Exe() + 0xdae740)(actor, &o.request, &o.solution, false); if (took && run && paceWas) HookPace(At<void*>(actor, 0x300), actor, 0x81, false); return took;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 5) Log("hexmove: giving somebody a path failed inside the game"); return false; }
}
static int DoneRaw(char* actor, void** request) { __try { void* const mover = reinterpret_cast<void* (*)(void*)>(Exe() + 0xdadfb0)(actor); if (!mover) return 2; bool ok = false; const bool done = reinterpret_cast<bool (*)(void*, void**, bool*)>(Exe() + 0xf20a70)(mover, request, &ok); return done ? ok ? 1 : 2 : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 2; } }
static void Halt(char* actor) { __try { reinterpret_cast<void (*)(void*)>(Exe() + 0xdaeec0)(actor); reinterpret_cast<void (*)(void*, float)>(Exe() + 0xdaeda0)(actor, 3.0f); } __except (EXCEPTION_EXECUTE_HANDLER) {} }   // the way is cleared too: one that had not begun yet would be walked later
static UINT FormOf(void* actor) { __try { return actor ? At<UINT>(actor, 0x14) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static struct { UINT form = 0; float gone = 0; bool arrived = false; } went;   // the last walk that ended: units got on along the way
static void End(size_t i, const char* how, char* actor)
{
    Npc& n = npcs[i]; went.form = n.form; went.gone = n.gone + n.sent - goways::Left(n.pts, n.walker); went.arrived = !strcmp(how, "arrived") || !strcmp(how, "ran past its place") || !strcmp(how, "is as near as it gets"); float p[3] = {}; if (actor && Place(actor, p)) Log("hexmove: %08x %s: stands at %.1f %.1f %.1f, %.1f units from the hex's middle (%.1f in height), after %.2f s; %d hexes, %.0f units, %.0f of them gone; under way after %.2f s, at most %.0f units a second (state %08x %08x, asked %.1f %.1f %.1f %.1f; led at %.0f); %d new ways", n.form, how, p[0], p[1], p[2], Away(p, &n.to.x), p[2] - n.to.z, (PlayMs() - n.t0) / 1000, n.hexes, n.units, went.gone, n.wentAt ? (n.wentAt - n.t0) / 1000 : -1.0, n.top, n.gait[0], n.gait[1], n.asked[0], n.asked[1], n.asked[2], n.asked[3], clean::LeadOf(n.form) ? clean::LeadOf(n.form)->pace.load() : 0.f, n.tries); else Log("hexmove: %08x %s", n.form, how); if (actor && fightOn && fightHalt && n.body.beast && !n.body.flies) fightHalt(actor); for (auto& q : gates) if (q.form == n.form) q.run = false; clean::Unlead(n.form); if (!n.hold) Ungate(n.form); Release(n); npcs.erase(npcs.begin() + i);
}
// -- the names other parts of the classic mode call (main thread) --
struct Leaves { UINT handle; V3 to; }; static struct { bool on = false, run = false, put = false; float to[3] = {}; double t0 = 0; size_t length = 0; std::vector<Leaves> who; } room;   // the player waits a moment: a friend in his only way walks out of it
bool Moving(void* actor) { if (actor && actor == Player()) return order.on || room.on; const UINT f = FormOf(actor); for (const Npc& n : npcs) if (n.form == f && f) return true; return false; }
void Stop(void* actor) { if (!actor) return; if (actor == Player()) { room.on = false; Cancel("told to stop"); return; } const UINT f = FormOf(actor); for (size_t i = 0; i < npcs.size(); ++i) if (npcs[i].form == f) { Halt(static_cast<char*>(actor)); End(i, "was told to stop", static_cast<char*>(actor)); return; } Halt(static_cast<char*>(actor)); }
void Hold(void* actor, bool on) { const UINT f = FormOf(actor); if (!f || actor == Player()) return; Hook(); for (Npc& n : npcs) if (n.form == f) { n.hold = on; if (on) return; return; } if (on) { Gate(f, nullptr); Halt(static_cast<char*>(actor)); } else Ungate(f); }   // on: from now on no goals but ours, also while standing
int Cost(const float from[3], const float to[3]) { if (!have) return -1; Shut(); const int a = NodeAt({ from[0], from[1], from[2] }, 120, 2), b = NodeAt({ to[0], to[1], to[2] }); std::vector<int> way; return Way(a, b, way) ? (int)way.size() - 1 : -1; }   // hexes to walk, -1: no way
void Cost(int points) { costShown = points; }   // the number in the hex under the arrow, -1: none
static bool Send(Npc& n, char* a, const std::vector<V3>& aside, int most)   // a way for him from where he stands, over the places in aside first, and the game sent along it. most: hexagons, longer ones are none
{
    float p[3]; if (!Place(a, p)) return false; const V3 me = { p[0], p[1], p[2] }; std::vector<int> way; bool found = false; const int from = NodeAt(aside.empty() ? me : aside.back(), 120, 2), to = NodeAt(n.target);
    for (int k = 0; k < (n.body.big ? 2 : 1) && !found; ++k) found = ShutFor(n.form, n.body, n.avoid, !k) && WayFor(from, to, way); if (!found || (int)way.size() - 1 > most) return false;
    auto pts = hexpath::Points(have->grid, way, walls.get()); if (pts.size() > 2 && aside.empty() && (pts[0].at.x - p[0]) * (pts[1].at.x - pts[0].at.x) + (pts[0].at.y - p[1]) * (pts[1].at.y - pts[0].at.y) < 0) pts.erase(pts.begin()); if (!aside.empty() && pts.size() > 1) pts.erase(pts.begin()); for (size_t i = aside.size(); i-- > 0;) pts.insert(pts.begin(), { aside[i], true }); pts.insert(pts.begin(), { me, false });
    std::vector<V3> w; for (const auto& q : pts) w.push_back(q.at); clean::Unlead(n.form); Release(n); n.to = pts.back().at; n.hexes = (int)way.size() - 1; if (n.body.flies) { Halt(a); n.air = { me, std::min(80.f, std::max(35.f, Over(p))), 0 }; n.flown = PlayMs(); } else if (!GiveRaw(a, w.data(), (int)w.size(), n.run, n)) return false;
    n.pts = std::move(pts); n.walker = hexpath::Walker(); n.sent = n.units = hexpath::Length(n.pts); n.on.Start(PlayMs()); if (!n.body.beast) clean::LeadOn(n.form, w, n.run); n.way = std::move(w); return true;   // (animals follow the game's own follower to the end of the way: nobody leads them to the middle)
}
static bool RoomFirst(const float* target, bool run);
bool ActorGoTo(void* actor, const float target[3], bool run)
{
    if (!actor || !have) return false; Shut(); if (actor == Player()) return RoomFirst(target, run) || Order(target, run); Hook(); if (!(hooks & 2)) return false; float p[3]; if (!Place(actor, p)) return false; const UINT form = FormOf(actor); bool held = false; for (auto& q : gates) held |= q.form == form;
    for (size_t i = 0; i < npcs.size(); ++i) if (npcs[i].form == form) { held = npcs[i].hold; clean::Unlead(form); Release(npcs[i]); npcs.erase(npcs.begin() + i); break; }
    Npc n = {}; n.handle = HandleOf(actor); n.form = form; n.body = BodyOf(static_cast<char*>(actor)); n.body.flies = n.body.flies && fightOn && fightPut; n.target = { target[0], target[1], target[2] }; n.t0 = n.stillAt = PlayMs(); n.run = run; n.hold = held; memcpy(n.was, p, 12); memcpy(n.begin, p, 12); memcpy(n.mark, p, 12); n.markAt = n.t0; const double t = NowMs(); went.form = 0;
    if (!Send(n, static_cast<char*>(actor), {}, 400)) { Log("hexmove: %08x: no way from %.0f %.0f %.0f to %.0f %.0f %.0f, or the game did not take it", form, p[0], p[1], p[2], target[0], target[1], target[2]); if (!held) Ungate(form); Release(n); return false; }
    Log("hexmove: %08x %s from %.0f %.0f %.0f to the hex at %.0f %.0f %.0f: %d hexes, %.0f units; given in %.3f ms", form, run ? "runs" : "walks", p[0], p[1], p[2], n.to.x, n.to.y, n.to.z, n.hexes, n.units, NowMs() - t); npcs.push_back(std::move(n)); return true;
}
static bool RoomFirst(const float* target, bool run)   // a fight: the player's only way leads through one of his own side, in a doorway or a passage. That one goes to the nearest hexagon beside the way, and then the player goes
{
    float p[3]; room.on = false; if (!fightOn || !fightRoom || !have || !Player() || !Place(Player(), p)) return false; shutAt = 0; Shut(); const auto& g = have->grid; const int a = NodeAt({ p[0], p[1], p[2] }, 120, 2), b = NodeAt({ target[0], target[1], target[2] }); std::vector<int> way, round_; const bool open = Way(a, b, round_); if (!WayByFriends(a, b, way) || (open && way.size() == round_.size())) return false; room.length = way.size(); room.who.clear(); room.put = false;
    if (const int most = fightSteps ? fightSteps() : -1; most >= 0 && (int)way.size() > most + 1) way.resize(most + 1); goways::Field round; bool any = false;
    for (const Somebody& s : std::vector<Somebody>(people)) { if (!fightRoom(s.form, nullptr)) continue; if (!goways::InWay(g, way, s.at)) continue;
        char* const who = Held(s.handle); if (!who) continue; int to = -1; if (ShutFor(s.form, BodyOf(who), {})) { round.Flood(g, NodeAt(s.at, 120, 2), shutOf.data(), cutsOf, 14); for (int n : round.order) { if (!(fightBars && fightBars(n)) && !goways::Narrow(g, n) && n != a && !goways::InWay(g, way, g.nodes[n].at)) { to = n; break; } } }
        const bool walks = to >= 0 && ActorGoTo(who, &g.nodes[to].at.x, true), goes = walks || (to >= 0 && fightPut && fightPut(who, &g.nodes[to].at.x, 3)); Log("hexmove: %08x stands in the player's way: %s", s.form, walks ? "it makes room" : goes ? "the game does not let it walk now: it is put beside it" : "it has nowhere to go"); if (goes) { fightRoom(s.form, &g.nodes[to].at.x); any = true; room.who.push_back({ s.handle, g.nodes[to].at }); } Drop(who); if (!goes) return false; }
    if (!any) return Order(&g.nodes[way.back()].at.x, run); room.on = true; room.run = run; memcpy(room.to, target, 12); room.t0 = PlayMs(); return true;   // (nobody within the points he has: as far as they last)
}
static void Room()   // every frame: has he gone?
{
    static double looked = 0; if (!room.on || PlayMs() - looked < 60) return; looked = PlayMs(); float p[3]; if (!fightOn || !Player() || !Place(Player(), p) || order.on) { room.on = false; return; } shutAt = 0; Shut(); std::vector<int> way; const bool free_ = Way(NodeAt({ p[0], p[1], p[2] }, 120, 2), NodeAt({ room.to[0], room.to[1], room.to[2] }), way) && !goways::Rather((int)way.size(), (int)room.length); if (!free_ && PlayMs() - room.t0 < 3000) {
        if (!room.put && PlayMs() - room.t0 > 1200) { room.put = true; for (const Leaves& l : room.who) if (char* const who = Held(l.handle)) { float q[3]; if (fightPut && Place(who, q) && Away(q, &l.to.x) > 40) { fightPut(who, &l.to.x, 3); Log("hexmove: %08x has not gone out of the way: it is put beside it", FormOf(who)); } Drop(who); } } return; }
    room.on = false; Log("hexmove: %s after %.2f s", free_ ? "the way is free" : "the way is still shut", (PlayMs() - room.t0) / 1000); if (free_) Order(room.to, room.run);
}
static float Went(UINT form) { for (const Npc& n : npcs) if (n.form == form) return n.gone + n.sent - goways::Left(n.pts, n.walker); return went.form == form ? went.gone : 0; }   // units he got on along his way, now or on the last one
// What hovers (bloodbugs, bloatflies, stingwings) has no feet: the game's follower takes its way and then lets it hang on the spot for seconds, three times out of five. In a fight we fly it along its way ourselves: evenly, its nose ahead, over the ground as high as it was
static bool Fly(Npc& n, char* a, double t)   // true: it is there
{
    const float dt = (float)std::min(50., t - n.flown) / 1000; n.flown = t; if (dt <= 0) return false; V3 go; const bool there = n.air.Step(n.pts, n.walker, dt, n.run, go);
    if (go.x * go.x + go.y * go.y > 1e-4f) { const float by = hexpath::Turned(atan2f(go.x, go.y), At<float>(a, 0xc8)), turn = 9 * dt; __try { reinterpret_cast<void (*)(void*, float)>(Exe() + 0xd720c0)(a, At<float>(a, 0xc8) + (by > turn ? turn : by < -turn ? -turn : by)); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    fightPut(a, &n.air.at.x, 3); n.top = std::max(n.top, n.air.pace); return there;
}
static bool Again(Npc& n, char* a, const float* p)   // he gets no nearer: another way at once, round who or what stands there. False: there is none
{
    if (++n.tries > (n.body.beast ? 2 : 3)) return false; size_t k = n.walker.at + 1; while (k + 1 < n.pts.size() && Away(p, &n.pts[k].at.x) < 30) ++k; const V3 next = k < n.pts.size() ? n.pts[k].at : n.to; const float hx = next.x - p[0], hy = next.y - p[1], hl = sqrtf(hx * hx + hy * hy) + 1e-3f; shutAt = 0; Shut();
    UINT who = 0; const auto before = [&](const float* q, UINT form) { const float x = q[0] - p[0], y = q[1] - p[1]; if (x * x + y * y < 105 * 105 && fabsf(q[2] - p[2]) < 90 && x * hx + y * hy > 0) who = form; }; for (const Somebody& s : people) if (s.form != n.form) before(&s.at.x, s.form); if (float q[3]; Player() && Place(Player(), q)) before(q, 0x14);
    n.held.push_back({ p[0] + hx / hl * 14, p[1] + hy / hl * 14, p[2] }); const float gone = n.sent - goways::Left(n.pts, n.walker); const int most = std::max(1, n.hexes - (int)(gone / 70)) + 4; std::vector<V3> aside; const bool past = !who && !n.body.big && Round(p, n.pts, n.held, aside, n.form, 4);
    if (!past) { const int own = NodeAt({ p[0], p[1], p[2] }, 120, 2); for (size_t i = k; i < n.pts.size() && i < k + 4; ++i) { const int o = NodeAt(n.pts[i].at, 60, 0); if (o >= 0 && o != own) { n.avoid.push_back(have->grid.nodes[o].at); break; } } }
    const bool ok = Send(n, a, aside, most); if (ok) n.gone += gone; Log("hexmove: %08x gets no nearer at %.0f %.0f %.0f, next place %.0f %.0f, %s %08x: %s", n.form, p[0], p[1], p[2], next.x, next.y, who ? "behind" : "nobody there", who, ok ? past ? "round it" : "another way" : "no other way"); return ok;
}
static void Others()   // every frame
{
    const double t = PlayMs(); for (size_t i = npcs.size(); i-- > 0;) { Npc& n = npcs[i]; char* a = Held(n.handle); if (!a) { End(i, "is gone", nullptr); continue; } float p[3]; if (!Place(a, p)) { Drop(a); continue; }
        if (t - n.markAt > 100) { if (!n.wentAt && Away(p, n.begin) > 4) n.wentAt = t; const float v = Away(p, n.mark) / (float)(t - n.markAt) * 1000; if (v > n.top) { n.top = v; n.gait[0] = At<UINT>(a, 0x130); n.gait[1] = At<UINT>(a, 0x134); } memcpy(n.mark, p, 12); n.markAt = t; }
        if (n.body.flies) { if (Fly(n, a, t)) End(i, "arrived", a); Drop(a); continue; }
        n.walker.Locate(n.pts, { p[0], p[1], p[2] }); const float left = goways::Left(n.pts, n.walker); if (!n.body.noDoors && t - n.doorAt > 150) { n.doorAt = t; if (DoorsOnWay(p, n.way.size(), [&](size_t i) { return n.way[i]; }, a)) n.on.Wait(t + 700); } if (t - n.t0 < 150) { Drop(a); continue; }
        const int d = DoneRaw(a, &n.request); const clean::Lead* const l = clean::All() ? clean::LeadOf(n.form) : nullptr; const float off = Away(p, &n.to.x); const bool there = off < (n.body.beast ? 40 : 16) && fabsf(p[2] - n.to.z) < 90;   // led to the middle itself: the game's own way ends some way before it
        if (n.body.beast && left < 2 && (off > 60 || t - n.on.since > 300)) { Halt(a); End(i, there ? "arrived" : "ran past its place", a); Drop(a); continue; }   // an animal's run carries it on: it stays where that ends, and gets the nearest hexagon
        const bool held = n.on.Held(t, left, At<float>(a, 0xc8), n.body.beast ? 1300 : 600, 500); if (l ? l->there != 0 : d == 1 || (there && t - n.on.since > 250)) End(i, there || l ? "arrived" : "ended without arriving", a);
        else if (held || (d == 2 && !l)) { if (there) End(i, "arrived", a); else if (n.body.beast && fightOn && Away(p, &n.to.x) < 130 && fabsf(p[2] - n.to.z) < 90) { Halt(a); End(i, "is as near as it gets", a); }   // (a big one circles round a place so near for seconds: from there it is moved onto it)
            else if (!Again(n, a, p)) { const size_t k = n.walker.at + 1; const V3 q = k < n.pts.size() ? n.pts[k].at : n.to; badPlaces.push_back({ n.form, q, t }); Halt(a); End(i, held ? "is blocked" : "ended without arriving", a); } } Drop(a); }
}

// ---- the hex under the arrow ----
static bool CutAway(const float* p)   // is this place taken away from the picture? The same heights the shaders cut at
{
    if (cutaway::wish.only && !cutaway::wish.indoors) return false;   // outdoors the map cuts nothing (objcut::Only)
    const int x = (int)floorf(p[0] / world::kCell), y = (int)floorf(p[1] / world::kCell); const world::Cell& c = world::Of(x, y); if (c.x != x || c.y != y) return false; float top = c.level;
    __if_exists(world::fine) {   // the finer map: walls on the camera's side low, and indoors nothing far from every floor
        const int fx = (int)floorf(p[0] / 32), fy = (int)floorf(p[1] / 32); if (cutaway::wish.indoors && world::now) { const int a = fx - world::now->x0 * 2, b = fy - world::now->y0 * 2; if (a >= 0 && b >= 0 && a < world::M && b < world::M && !world::now->near_[b * world::M + a]) return true; }
        const auto& f = world::fine[(fy & (world::M - 1)) * world::M + (fx & (world::M - 1))]; if (top < world::kNone && f.x == fx && f.y == fy) top += (fminf(top, c.floor + 56) - top) * f.low;
        if (cutaway::wish.indoors && world::mending) { const auto& m = world::mends[(fy & (world::M - 1)) * world::M + (fx & (world::M - 1))]; if (m.x == fx && m.y == fy && m.share > 0.5f) top = m.gone ? inplan::kGone : m.h; }
    }
    return top < world::kNone && p[2] > top - 1;
}
static bool CutAway(const float* p, const V3& way, UINT layer) { return (CutAway(p) && !byobjects::UnderLine(p, &way.x)) || (layer != 13 && layer != 17 && byobjects::TakenAway(p, &way.x)); }   // of what a ray has met; the landscape stays
static int Under(float sx, float sy, float* hit, int* rays, UINT* layer_)   // the first ground the ray meets that is not cut away; behind a wall or a thing: the ground there
{
    *rays = 0; view::Pose pose; float me[3]; if (!have || !classic::ReadPose(pose) || !Place(Player(), me)) return -1; const view::Ray r = view::Through(pose, sx, sy); if (r.dir.z > -0.05f) return -1; V3 from, end; if (!view::OnLevel(r, me[2] + 1200, from)) from = r.from; if (view::Dot(view::operator-(from, r.from), r.dir) < 0) from = r.from; if (!view::OnLevel(r, me[2] - 1200, end)) return -1;
    using view::operator+; using view::operator-; using view::operator*; float p[3] = { from.x, from.y, from.z }; const float to[3] = { end.x, end.y, end.z }; const V3 body = { me[0], me[1], me[2] + 66 }, eye = pose.at - body; const V3 toEye = eye * (1 / sqrtf(view::Dot(eye, eye)));
    for (int i = 0; i < 24; ++i) { const float f = world::Pick(p, to, 41); ++*rays; if (f > 1) break; for (int k = 0; k < 3; ++k) p[k] += f * (to[k] - p[k]); const UINT l = world::hitLayer; const V3 h = { p[0], p[1], p[2] }; memcpy(hit, p, 12); *layer_ = l;
        const V3 d = h - body; const float t = view::Dot(d, toEye); const V3 aside = d - toEye * t; const bool open = world::reach > 0 && t > world::reach * 0.3f && view::Dot(aside, aside) < world::reach * world::reach && p[2] > me[2] + 26;   // the opening round the player
        const bool solid = l == 1 || l == 2 || l == 4 || l == 10 || l == 13 || l == 17 || l == 29 || l == 31; if (solid && !open && !CutAway(p, r.dir, l)) { const int n = have->grid.Find(h, 34, 0); if (n >= 0) return n; const int m = view::Under(have->grid, r, p[2] + 8, me[2] - 1000); return m >= 0 ? m : have->grid.Find(h, 60, 1); }
        const V3 on_ = h + r.dir * 7.0f; p[0] = on_.x; p[1] = on_.y; p[2] = on_.z; if (p[2] <= to[2]) break; }
    return view::Under(have->grid, r, me[2] + 60, me[2] - 1000);
}

#include "use.inl"
#include "look.inl"

// ---- every frame, main thread ----
static struct { int node = -1, from = -1; UINT layer = 0; std::vector<int> way; std::vector<V3> line; bool reach = false; float ax = -1, ay = -1; view::Pose pose{}; double at = 0; float hit[3] = {}; int rays = 0; UINT met = 0; } hover;
static void Hover()
{
    float me[3]; if (!Place(Player(), me)) return; view::Pose q; if (!classic::ReadPose(q)) return; const double t = NowMs(); const float x = ax, y = ay; const bool same = hover.layer == layer && x == hover.ax && y == hover.ay && fabsf(q.at.x - hover.pose.at.x) + fabsf(q.at.y - hover.pose.at.y) + fabsf(q.at.z - hover.pose.at.z) < 1; if (same && t - hover.at < 500) return; if (t - hover.at < 40) return;
    hover.at = t; hover.ax = x; hover.ay = y; hover.pose = q; const int n = Under(x, y, hover.hit, &hover.rays, &hover.met); pickMs += NowMs() - t; ++hovers; const int from = NodeAt({ me[0], me[1], me[2] }, 120, 2);
    static bool barred = false; const bool bar_ = n >= 0 && fightBars && fightBars(n);
    if (n != hover.node || from != hover.from || hover.layer != layer || bar_ != barred) { barred = bar_; hover.node = n; hover.from = from; hover.layer = layer; hover.reach = n >= 0 && !bar_ && WayByFriends(from, n, hover.way) && !(shut.size() == isle.size() && (shut[n] & 0x7f)); hover.line.clear(); if (hover.reach) for (const auto& p : hexpath::Points(have->grid, hover.way, walls.get())) hover.line.push_back(p.at); }
    hoverMs += NowMs() - t;
}
enum : unsigned { kRed = 0xff1f1400u };   // red light
static bool overBar = false;   // the arrow is over the interface bar: neither hex nor thing is meant
static void Lines()
{
    float me[3]; if (!Place(Player(), me) || !have) return; const auto& grid = have->grid; const int from = NodeAt({ me[0], me[1], me[2] }, 120, 2); if (from < 0) return; const bool mode = moveMode;
    if (gridShown >= 2) {   // the hexes round the player, thinner towards the edge
        enum { R = 11 }; static std::vector<std::pair<int, int>> near_; static int of = -1; static UINT ofLayer = 0; if (of != from || ofLayer != layer) { of = from; ofLayer = layer; near_.clear(); const hexes::Hex h = grid.nodes[from].hex; for (int q = -R; q <= R; ++q) for (int r = -R; r <= R; ++r) { const hexes::Hex k = { h.q + q, h.r + r }; const int d = hexes::Distance(h, k); if (d > R) continue; for (int n = grid.First(k); n >= 0; n = grid.nodes[n].next) if (isle[n] == isle[from] && fabsf(grid.nodes[n].at.z - me[2]) < 260) near_.push_back({ n, d }); } }
        for (const auto& e : near_) { const auto& n = grid.nodes[e.first]; if (CutAway(&n.at.x)) continue; const hexes::V3 m = grid.layout.Middle(n.hex); const float c[3] = { m.x, m.y, n.at.z }; const unsigned a = (unsigned)(120 * (1 - (float)e.second / (R + 1))); ground::Hex(c, kRed | a, 1.6f); } }
    if (order.on && mine) { static std::vector<V3> l; if (gridShown >= 1) { l.clear(); for (const auto& p : mine->way) l.push_back(p.at); if (l.size() > 1) ground::Path(&reinterpret_cast<const float (&)[3]>(l[0]), (int)l.size(), kRed | 0x70); }
        const hexes::V3 m = grid.layout.Middle(grid.layout.At(order.to.x, order.to.y)); const float c[3] = { m.x, m.y, order.to.z }; if (!order.use || use::go.hexes) ground::Hex(c, kRed | 0x80, 3.2f); }   // where the player goes: the same hex, dimmer
    if (!mode || aiming) return; if (!overBar && hover.node >= 0 && hover.layer == layer && !use::pointed.on) { const auto& n = grid.nodes[hover.node]; const hexes::V3 m = grid.layout.Middle(n.hex); const float c[3] = { m.x, m.y, n.at.z }; ground::Hex(c, kRed | 0xf0, 3.2f);
        if (!hover.reach) ground::Cross(c, kRed | 0xf0, 4); else { if (gridShown >= 1 && hover.line.size() > 1 && !order.on) ground::Path(&reinterpret_cast<const float (&)[3]>(hover.line[0]), (int)hover.line.size(), kRed | 0x80); if (costShown >= 0) ground::Number(c, costShown, kRed | 0xf0); } }
    if (pointerOwn) { if (peace && !overBar) asCross = true; else ground::Pointer(ax, ay, 0xffe070ffu); }   // outside a fight the arrow is a yellow crosshair (combat.inl, Crosshair); over the bar's buttons it stays an arrow
}
static int cutLog = 0; static void CutLog() { static double at = 0; if (!cutLog || NowMs() - at < 500) return; at = NowMs(); float p[3]; if (!Place(Player(), p)) return; const world::Cell& c = world::Of((int)floorf(p[0] / 64), (int)floorf(p[1] / 64)); const bool cut = c.level < world::kNone; Log("cutlog: feet %.0f %.0f %.0f; this cell: floor %.0f, ceiling %.0f, cut from %.0f (over the feet: %.0f); %s", p[0], p[1], p[2], c.floor, c.ceil >= world::kNone ? -1 : c.ceil, cut ? c.level : -1, cut ? c.level - p[2] : -1, world::under ? "under a roof" : "in the open"); }
// Is the player seen? Rays from the knees, the chest and the head to the camera; what the cutaway takes away does not count. For tests (console: seen 1)
static int seenLog = 0; static void SeenLog()
{
    static double at = 0, from = 0, worst = 0; static int was = 0; static UINT looks = 0, hiddenLooks = 0; if (!seenLog || NowMs() - at < 100) return; at = NowMs(); float p[3]; view::Pose q; if (!Place(Player(), p) || !classic::ReadPose(q)) return; int hidden = 0; float by[3] = {}; UINT layerOf = 0;
    for (float up : { 30.f, 75.f, 112.f }) { V3 a = { p[0], p[1], p[2] + up }; const float to[3] = { q.at.x, q.at.y, q.at.z }; for (int i = 0; i < 16; ++i) { const float o[3] = { a.x, a.y, a.z }; const float f = world::Pick(o, to, 41); if (f > 1) break; const UINT l = world::hitLayer; const float h[3] = { a.x + f * (to[0] - a.x), a.y + f * (to[1] - a.y), a.z + f * (to[2] - a.z) }; const float ux = to[0] - h[0], uy = to[1] - h[1], uz = to[2] - h[2], d = sqrtf(ux * ux + uy * uy + uz * uz);
            if (l != 8 && l != 30 && l != 33 && l != 12 && l != 15 && l != 41 && Away(h, p) + fabsf(h[2] - a.z) > 24 && !CutAway(h)) { if (!hidden) { memcpy(by, h, 12); layerOf = l; } ++hidden; break; } if (d < 20) break; a = { h[0] + ux / d * 4, h[1] + uy / d * 4, h[2] + uz / d * 4 }; } }
    ++looks; hiddenLooks += hidden == 3; if (hidden > worst) worst = hidden; if (hidden == was) return;
    if (hidden) Log("seen: %s hidden at %.0f %.0f %.0f, camera heading %.0f: by something at %.0f %.0f, %.0f over the feet (layer %u)", hidden == 3 ? "wholly" : "partly", p[0], p[1], p[2], classic::heading.now, by[0], by[1], by[2] - p[2], layerOf); else Log("seen: the player is seen again at %.0f %.0f %.0f; so far wholly hidden in %u of %u looks", p[0], p[1], p[2], hiddenLooks, looks); was = hidden; (void)from;
}
static bool Ours() { return classic::Hears() && !classic::MenuOpen() && !classic::OwnScreen() && !classic::Sits(); }   // the view from above is shown and the player stands free: hexes, arrow, outlines and clicks
static bool watch = false; static void Watch()   // tests (console: watch 1): the log says when the game's own cameras and screens come and go
{
    if (!watch) return; __try { static const struct { const char* name; size_t get; } menus[] = { { "Console", 0x204aad0 }, { "Dialogue", 0x204af50 }, { "Loading", 0x204b6d0 }, { "Pause", 0x204bc10 }, { "Pipboy", 0x204bd30 }, { "Container", 0x204ab90 }, { "Barter", 0x204a830 }, { "Workshop", 0x204ca50 }, { "Terminal", 0x204c570 }, { "SleepWait", 0x204c2d0 }, { "LevelUp", 0x204b670 }, { "Fader", 0x204b1f0 }, { "MessageBox", 0x204ba90 }, { "Book", 0x204a890 }, { "Lockpicking", 0x204b7f0 }, { "Examine", 0x204b130 }, { "Cooking", 0x204abf0 }, { "HUD", 0x204b4f0 }, { "Favorites", 0x204b250 }, { "Scope", 0x204c1b0 }, { "PowerArmorMod", 0x204beb0 }, { "MultiActivate", 0x204baf0 }, { "Cursor", 0x204ad70 } };
        char* const p = static_cast<char*>(Player()); char* const c = static_cast<char*>(Global(classic::kCamera)); char* const s = c ? At<char*>(c, 0x28) : nullptr; const int id = s ? (int)At<UINT>(s, 0x20) : -1; UINT open = 0; for (size_t i = 0; i < std::size(menus); ++i) open |= (UINT)classic::MenuNamed(menus[i].get) << i;
        const UINT a = At<UINT>(p, 0x130), b = At<UINT>(p, 0x134), d = At<UINT>(p, 0xdfc);
        if (d & 0x18000) {   // the game walks him to a piece of furniture, or away from it
            static double at = 0; if (NowMs() - at > 1000) { at = NowMs(); char* const ai = At<char*>(p, 0x300); char* const high = ai ? At<char*>(ai, 8) : nullptr; char* const more = high ? At<char*>(high, 0x2b8) : nullptr; char* const pack = ai ? reinterpret_cast<char* (*)(void*)>(Exe() + 0xe72bb0)(ai) : nullptr; const float* const q = &At<float>(p, 0xd0); UINT h = 0; const UINT* const f = reinterpret_cast<const UINT* (*)(void*, UINT*)>(Exe() + 0xe75370)(ai, &h);
                Log("hexmove: led by the game: to a place %d, from it %d; at %.1f %.1f %.1f facing %.0f; timer %.2f of 3; furniture %08x, state %u, its animations: %u asked, loaded %d; package type %d, done %d, at once %d", d >> 15 & 1, d >> 16 & 1, q[0], q[1], q[2], At<float>(p, 0xc8) / view::kRad, *reinterpret_cast<float*>(Exe() + 0x5ac7bb0), f ? *f : 0, b >> 18 & 3, more ? At<UINT>(more, 0xb8) : 999, ai ? (int)reinterpret_cast<bool (*)(void*, void*)>(Exe() + 0xe38aa0)(ai, p) : -1, pack ? At<unsigned char>(pack, 0x24) : -1, ai ? (int)reinterpret_cast<bool (*)(void*, void*)>(Exe() + 0xe2a570)(ai, p) : -1, ai ? (int)reinterpret_cast<bool (*)(void*)>(Exe() + 0xe38a80)(ai) : -1); } } const int control = classic::controlsSeen ? (int)reinterpret_cast<bool (*)(void*)>(Exe() + 0xf445b0)(classic::controlsSeen) : -1; static int wasC = -2; static UINT wasOpen = ~0u, wasA = 0, wasD = 0; static int wasId = -2; if (open == wasOpen && control == wasC && id == wasId && !((b ^ wasA) & 0xc0000) && !((d ^ wasD) & 0x18000)) return; wasC = control; wasOpen = open; wasId = id; wasA = b; wasD = d; char l[400]; int n = 0; l[0] = 0; for (size_t i = 0; i < std::size(menus); ++i) if (open >> i & 1) n += sprintf_s(l + n, sizeof l - n, " %s", menus[i].name);
        Log("hexmove: camera state %d, sitting %u (%08x %08x %08x), control %d, open:%s: %s", id, classic::Sits(), a, b, d, control, l, classic::On() && Ours() ? "the view from above" : "the game's own"); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void Frame()
{
    if (!OnMainThread()) return; PlayTick(); ground::Frame(); Watch(); if (!classic::On()) { Lay(nullptr); order.on = false; Quicken(); return; } const double t = NowMs(); float p[3]; if (!Player() || !Place(Player(), p) || (p[0] == 0 && p[1] == 0)) return; Hook(); if (!InCell(Player())) return; Quicken();
    const bool ours = Ours(); Layer(); if (!have) return; Doors(); Shut(); static unsigned c = 0, r = 0; static float clicked[3]; const unsigned nc = clicks, nr = runClicks; overBar = false;
#if __has_include("bar.inl")
    if (moveMode && Ours()) { overBar = bar::Point(ax, ay, nc != c || nr != r); if (overBar) { c = nc; r = nr; } }   // a press there is the bar's
#endif
    if (!ours || (use::fightPoints && !use::fightPoints())) { c = nc; r = nr; }   // (nor in the others' turns)
    if (nc != c || nr != r) { const bool twice = nr != r; c = nc; r = nr; use::pointed.at = 0; use::pointed.ax = -1; use::Point(); hover.at = 0; Hover(); static UINT last = 0; if (use::pointed.on) { last = use::pointed.t.handle; use::Start(last, twice); } else if (twice && last && use::stage == use::kOnTheWay) use::Start(last, true); else if (last = 0, use::stage = use::kIdle; twice && order.on && !order.use) Order(clicked, true); else if (hover.node >= 0 && hover.reach) { memcpy(clicked, &have->grid.nodes[hover.node].at, 12); if (!RoomFirst(clicked, twice)) Order(clicked, twice); } }
    use::Scan(p); if (moveMode && ours) { Hover(); if (overBar) use::pointed.on = false; else use::Point(); } else use::pointed.on = false; Follow(); use::Frame(); Others(); Room(); if (ours) { Lines(); look::Frame(p); } CutLog(); SeenLog(); FacingLog(); clean::Write(); clean::WriteOthers();
    const double ms = NowMs() - t; mainMs += ms; if (ms > worstMs) worstMs = ms; if (++mainFrames == 1200) { Log("hexmove: %.4f ms a frame of the game's thread over 1200 frames (worst %.2f); of it the hex under the arrow %.4f (%.3f ms each time, %.3f of it rays)", mainMs / mainFrames, worstMs, hoverMs / mainFrames, hovers ? hoverMs / hovers : 0, hovers ? pickMs / hovers : 0); mainMs = worstMs = hoverMs = pickMs = 0; mainFrames = hovers = 0; }
}

// ---- console words ----
// Made-up keys and mouse buttons for tests: put into the game's own queue of input right after its keyboard was read (0x141b2f010), so they take every way a real one takes. No window gets anything
struct Press { int device, key; double at, until; bool down, done; }; static std::vector<Press> presses; static SRWLOCK pressLock = SRWLOCK_INIT;   // (the keyboard is read by another thread than the console's in the open world)
 static void (*pollWas)(void*, float) = nullptr;
static void SendMade(double t)
{
    __try { void* const queue = Global(0x5a5fa60); if (!queue) return; auto send = [&](Press& p, float value, float held) { reinterpret_cast<void (*)(void*, int, int, int, float, float)>(Exe() + 0x1b2d3f0)(queue, p.device, 0, p.key, value, held); };
        for (size_t i = 0; i < presses.size(); ++i) { Press& p = presses[i]; if (p.done || t < p.at) continue; const float held = (float)((t - p.at) / 1000); const bool wheel = p.device == 1 && p.key >= 0x800; if (!p.down) { send(p, p.key == 0x900 ? -120.f : wheel ? 120.f : 1.f, 0); p.down = true; } else if (t < p.until && !wheel) send(p, 1, held); else { send(p, 0, held); p.done = true; } } } __except (EXCEPTION_EXECUTE_HANDLER) { Log("hexmove: the made-up key failed"); }
    int n = 0; for (size_t i = 0; i < presses.size(); ++i) n += presses[i].done; if (n == (int)presses.size()) presses.clear();
}
static void Poll(void* device, float dt) { pollWas(device, dt); AcquireSRWLockExclusive(&pressLock); if (!presses.empty()) SendMade(NowMs()); ReleaseSRWLockExclusive(&pressLock); }
static bool Made(int device, int key, float ms)   // device 0: a virtual key code; 1: 0 left, 1 right
{
    if (!pollWas) { void** const slot = reinterpret_cast<void**>(Exe() + 0x2e0dd38); static const unsigned char queue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10 }; if (*slot != Exe() + 0x1b2f010 || memcmp(Exe() + 0x1b2d3f0, queue, sizeof queue)) { Log("hexmove: the keyboard's table is not what was expected"); return false; } pollWas = reinterpret_cast<void (*)(void*, float)>(*slot); DWORD old; if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false; *slot = (void*)Poll; VirtualProtect(slot, 8, old, &old); }
    const double t = NowMs(); AcquireSRWLockExclusive(&pressLock); presses.push_back({ device, key, t, t + ms, false, false }); ReleaseSRWLockExclusive(&pressLock); return true;
}
static void Keys()   // which keys the game's own play uses
{
    __try { char* const map = static_cast<char*>(Global(0x59da210)); if (!map) return; for (int c = 0; c < 33; ++c) { char* const ctx = At<char*>(map, 8 + 8 * c); if (!ctx) continue; char* const m = At<char*>(ctx, 0); const UINT n = At<UINT>(ctx, 0x10); if (!m || n > 500) continue; char line[1200]; int l = sprintf_s(line, "keys, context %d:", c); for (UINT i = 0; i < n && l < 1100; ++i) { const char* name = At<const char*>(m, 0x18 * i); l += sprintf_s(line + l, sizeof line - l, " %s=0x%x", name ? name + 0x18 : "?", At<int>(m, 0x18 * i + 8)); } Log("%s", line); } } __except (EXCEPTION_EXECUTE_HANDLER) { Log("keys: could not be read"); }
}
static void* Nearest(float* at) { shutAt = 0; Shut(); float p[3]; if (!Place(Player(), p)) return nullptr; const Somebody* b = nullptr; float best = 1e9f; for (const Somebody& s : people) { const float d = Away(p, &s.at.x) + fabsf(p[2] - s.at.z); if (d < best) { best = d; b = &s; } } if (!b) return nullptr; memcpy(at, &b->at, 12); char* a = Held(b->handle); Drop(a); return a; }   // (it is loaded: it outlives this frame)
static float Level(float x, float y, float z) { const int k = NodeAt({ x, y, z }, 500, 1); return k < 0 ? z : have->grid.nodes[k].at.z; }   // the ground nearest to that height
static bool Console(const char* c)
{
    char w[24] = "", s[24] = ""; float v[4] = {}; if (use::Console(c) || look::Console(c)) { Log("console: classic %s", c); return true; } const int n = sscanf_s(c, "%23s %f %f %f %f", w, (unsigned)sizeof w, v, v + 1, v + 2, v + 3); if (n < 1) return false; float p[3] = {}; if (Player()) Place(Player(), p); bool ok = true;
    if (!strcmp(w, "goto") && n >= 4) ok = ActorGoTo(Player(), v, n > 4 && v[3] > 0); else if (!strcmp(w, "go") && n >= 3) { const float t[3] = { p[0] + v[0], p[1] + v[1], Level(p[0] + v[0], p[1] + v[1], p[2] + v[2]) }; ok = ActorGoTo(Player(), t, n > 4 && v[3] > 0); }
    else if (!strcmp(w, "climb")) { float run = 0; sscanf_s(c, "%*s %23s %f", s, (unsigned)sizeof s, &run); const float sign = !strcmp(s, "down") ? -1.f : 1.f; const int a = NodeAt({ p[0], p[1], p[2] }, 120, 2); int b = -1; if (a >= 0) { auto got = have->grid.Reach(a, 150, [](int k) { return shut.size() == isle.size() && (shut[k] & 0x7f) != 0; }); std::vector<std::pair<int, int>> to; for (const auto& e : got) { const auto& q = have->grid.nodes[e.first]; const float dz = (q.at.z - p[2]) * sign; if (dz > 170 && q.links.size() == 6 && q.high - q.low < 8) to.push_back({ e.second, e.first }); } std::sort(to.begin(), to.end()); std::vector<int> way; for (size_t i = 0; i < to.size() && i < 400 && b < 0; i += 8) if (Way(a, to[i].second, way)) b = to[i].second; } if (b < 0) { Log("hexmove: climb: no other floor can be reached from here"); ok = false; } else { const float t[3] = { have->grid.nodes[b].at.x, have->grid.nodes[b].at.y, have->grid.nodes[b].at.z }; ok = ActorGoTo(Player(), t, run > 0); } }
    else if ((!strcmp(w, "pointer") && n >= 3) || (!strcmp(w, "pointat") && n >= 4)) { if (w[5] == 'a') { view::Pose pose; float sx = -1, sy = -1; classic::ReadPose(pose); view::Seen(pose, { v[0], v[1], v[2] }, sx, sy); v[0] = sx; v[1] = sy; } ax = v[0]; ay = v[1]; hover.at = 0; Hover(); if (hover.node >= 0) { const auto& q = have->grid.nodes[hover.node]; view::Pose pose; classic::ReadPose(pose); float sx = -1, sy = -1; const V3 m = have->grid.layout.Middle(q.hex); view::Seen(pose, { m.x, m.y, q.at.z }, sx, sy); Log("hexmove: arrow at %.3f %.3f: %d rays, meets %.0f %.0f %.0f (layer %u); hex %d %d at %.0f %.0f %.0f, seen at %.3f %.3f; %s, %zu hexes; feet %.0f %.0f %.0f", v[0], v[1], hover.rays, hover.hit[0], hover.hit[1], hover.hit[2], hover.met, q.hex.q, q.hex.r, q.at.x, q.at.y, q.at.z, sx, sy, hover.reach ? "can be reached" : "cannot be reached", hover.way.size(), p[0], p[1], p[2]); } else Log("hexmove: arrow at %.3f %.3f: no hex there; %d rays, last met %.0f %.0f %.0f, layer %u; feet %.0f %.0f %.0f", v[0], v[1], hover.rays, hover.hit[0], hover.hit[1], hover.hit[2], hover.met, p[0], p[1], p[2]); }
    else if (!strcmp(w, "click")) { if (n > 1 && v[0] > 0) ++runClicks; else ++clicks; } else if (!strcmp(w, "cancel")) Cancel("the console"); else if (!strcmp(w, "move") && n > 1) moveMode = v[0] > 0; else if (!strcmp(w, "grid") && n > 1) gridShown = (int)v[0]; else if (!strcmp(w, "turn") && n > 1) Turn(v[0]);
    else if (!strcmp(w, "npcgoto") && n >= 4) { float at[3]; void* a = Nearest(at); ok = a && ActorGoTo(a, v, n > 4 && v[3] > 0); } else if (!strcmp(w, "npcgo") && n >= 3) { float at[3]; void* a = Nearest(at); const float t[3] = { p[0] + v[0], p[1] + v[1], Level(p[0] + v[0], p[1] + v[1], p[2] + v[2]) }; ok = a && ActorGoTo(a, t, n > 4 && v[3] > 0); } else if (!strcmp(w, "npcstop")) { float at[3]; if (void* a = Nearest(at)) Stop(a); } else if (!strcmp(w, "npchold") && n > 1) { float at[3]; if (void* a = Nearest(at)) Hold(a, v[0] > 0); }
    else if (!strcmp(w, "npcs")) { float at[3]; Nearest(at); std::sort(people.begin(), people.end(), [&](const Somebody& a, const Somebody& b) { return Away(p, &a.at.x) < Away(p, &b.at.x); }); for (size_t i = 0; i < people.size() && i < 8; ++i) Log("hexmove: somebody: %08x at %.0f %.0f %.0f, %.0f units away, %d hexes", people[i].form, people[i].at.x, people[i].at.y, people[i].at.z, Away(p, &people[i].at.x), Cost(p, &people[i].at.x)); }
    else if (!strcmp(w, "pointaway"))   // the arrow to the nearest hex in the picture nobody can get to
    {
        view::Pose q; classic::ReadPose(q); const int a = NodeAt({ p[0], p[1], p[2] }, 120, 2); std::vector<std::pair<float, int>> l; for (size_t i = 0; a >= 0 && i < isle.size(); ++i) { const V3& o = have->grid.nodes[i].at; float x, y; if (isle[i] != isle[a] && have->grid.nodes[i].links.size() >= 4 && !CutAway(&o.x) && view::Seen(q, o, x, y) && y < 0.75f) l.push_back({ Away(&o.x, p), (int)i }); } std::sort(l.begin(), l.end()); ok = false;
        for (size_t i = 0; i < l.size() && i < 80 && !ok; ++i) { float x, y; view::Seen(q, have->grid.nodes[l[i].second].at, x, y); ax = x; ay = y; hover.at = 0; hover.ax = -1; Hover(); if (hover.node == l[i].second && !hover.reach && fabsf(hover.hit[2] - have->grid.nodes[hover.node].at.z) < 20) { ok = true; Log("hexmove: arrow on a hex nobody can get to, at %.0f %.0f %.0f", hover.hit[0], hover.hit[1], hover.hit[2]); } }
    }
    else if (!strcmp(w, "aiming") && n > 1) { aiming = v[0] > 0; aimX = ax.load(); aimY = ay.load(); alignas(8) char e[0x48] = {}; At<int>(e, 8) = 1; At<float>(e, 0x38) = 1; const unsigned was = clicks; Event(e, false); Log("hexmove: aiming %d: a made-up click is %s", (int)aiming, At<int>(e, 0x24) == 2 ? "ours" : "left to the game"); clicks = was; }
    else if (!strcmp(w, "press")) { unsigned key = 0; float ms = 60; sscanf_s(c, "%*s %x %f", &key, &ms); ok = Made(0, (int)key, ms); } else if (!strcmp(w, "button") && n > 1) ok = Made(1, (int)v[0], n > 2 ? v[1] : 60);
    else if (!strcmp(w, "cleanstep") && n > 1) { clean::said = v[0] > 0; Log("hexmove: the clean step is %s", clean::On() ? clean::ready ? "on" : "asked for, but the game's tables were not as expected" : "off"); } else if (!strcmp(w, "cleanothers") && n > 1) { clean::others = v[0] > 0; Log("hexmove: the clean step of others is %s", clean::All() ? "on" : "off"); } else if (!strcmp(w, "cleanbeasts") && n > 1) { clean::beasts = v[0] > 0; Log("hexmove: animals and other creatures: %s", v[0] > 0 ? "the clean step as well" : "the game's own movement"); } else if (!strcmp(w, "evenpace") && n > 1) { clean::even = v[0] > 0 && clean::bendWas; Log("hexmove: the even pace of others is %s", clean::Even() ? "on" : "off"); } else if (!strcmp(w, "crowdtrace")) clean::Crowd(c); else if (!strcmp(w, "steptrace") || !strcmp(w, "stepmark")) { if (w[4] == 'm') clean::Crowd(c); clean::Trace(c); }
    else if (!strcmp(w, "runfrom") && n > 1) { runFrom = v[0] < 1 ? 1 : (int)v[0]; Log("hexmove: he runs from %d hexagons on", runFrom); }
    else if (!strcmp(w, "slowdown") && n > 1) { slowAt = v[0]; Log("hexmove: runs to %.0f units before the end", v[0]); }
    else if (!strcmp(w, "watch") && n > 1) watch = v[0] > 0;
    else if (!strcmp(w, "seen") && n > 1) seenLog = (int)v[0]; else if (!strcmp(w, "facing") && n > 1) facingLog = v[0] > 0;
    else if (!strcmp(w, "points") && n > 1) Cost((int)v[0]);
    else if (!strcmp(w, "isles")) { std::map<int, std::array<float, 7>> m; for (size_t i = 0; i < isle.size(); ++i) { const V3& o = have->grid.nodes[i].at; auto f = m.find(isle[i]); if (f == m.end()) m[isle[i]] = { o.x, o.x, o.y, o.y, o.z, o.z, 1 }; else { auto& e = f->second; e[0] = fminf(e[0], o.x); e[1] = fmaxf(e[1], o.x); e[2] = fminf(e[2], o.y); e[3] = fmaxf(e[3], o.y); e[4] = fminf(e[4], o.z); e[5] = fmaxf(e[5], o.z); e[6] += 1; } } const int k = NodeAt({ p[0], p[1], p[2] }, 120, 2); for (const auto& e : m) if (e.second[6] > 8) Log("hexmove: hexes that hang together, number %d%s: %.0f of them, x %.0f..%.0f, y %.0f..%.0f, z %.0f..%.0f", e.first, k >= 0 && isle[k] == e.first ? " (the player's)" : "", e.second[6], e.second[0], e.second[1], e.second[2], e.second[3], e.second[4], e.second[5]); }
    else if (!strcmp(w, "doors")) { for (const Door& d : doors) Log("hexmove: door at %.0f %.0f %.0f, leaf %.0f %.0f to %.0f %.0f (turned %.0f), %.0f units away: %s%s%s", d.at.x, d.at.y, d.at.z, d.a.x, d.a.y, d.b.x, d.b.y, d.turn / view::kRad, Away(p, &d.at.x), d.shut ? "shut" : "open", d.locked ? ", locked" : "", d.load ? ", leads elsewhere" : ""); }
    else if (!strcmp(w, "cost") && n >= 4) Log("hexmove: cost to %.0f %.0f %.0f: %d", v[0], v[1], v[2], Cost(p, v)); else if (!strcmp(w, "wasd") && n >= 4) { keys.x = v[0]; keys.y = v[1]; keys.until = NowMs() + v[2] * 1000; } else if (!strcmp(w, "keys")) Keys(); else if (!strcmp(w, "cutlog") && n > 1) cutLog = (int)v[0];
    else if (!strcmp(w, "where")) Log("hexmove: the player stands at %.1f %.1f %.1f, facing %.0f; camera heading %.1f (wanted %.1f)", p[0], p[1], p[2], At<float>(Player(), 0xc8) / view::kRad, classic::heading.now, classic::wantHeading.load()); else return false;
    Log("console: classic %s%s", c, ok ? "" : ": NOT DONE"); return true;
}
}   // namespace hexmove
}
