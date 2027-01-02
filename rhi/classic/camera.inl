// The classic mode's camera, its mouse and its ears (docs\classic\DESIGN.md; facts: docs\classic\notes_camera_input_audio.md). Part of f4rhi.cpp.
//
// The game goes on believing that it is in third person. What its third-person states do each frame (they are entries of the
// states' function tables) is replaced: the camera's node is put where view::Place says. That runs on the game's own update
// thread, after the player has moved, so the picture does not trail behind. No byte of the game's code is changed.
//   F4RHI_CLASSIC=1 : on (also a row of the Display menu, "Classic view", at once either way).   F4RHI_CLASSIC_VIEW=heading,down,width : how it starts (30, 25.66, 1870): degrees clockwise from north, degrees below the horizon, units seen side to side.
//   "classic heading|down|width|fov|on N" in the F4RHI_CONSOLE list (tests).
extern "C++" {
namespace aimed { static bool Key(int key); }   // aimed.inl: the number keys while a body part is chosen
namespace bar { static float Size(); }   // bar.inl
namespace cutobj { static bool Console(const char* w, float v); }   // cutobj.inl: "classic objdump N", "classic objstat 1"
namespace classic {
static char* Exe() { static char* const e = reinterpret_cast<char*>(GetModuleHandleA(nullptr)); return e; }
template <class T> static T& At(void* p, size_t o) { return *reinterpret_cast<T*>(static_cast<char*>(p) + o); }
static void* Global(size_t rva) { return *reinterpret_cast<void**>(Exe() + rva); }
// This view is for 1.10.163 only (F4RHI_Frame does not call it in 1.11.240); what others use of it is here for both.
static const size_t kPlayer = RVA(0x5aa4388), kCamera = RVA(0x58ceb28), kUi = RVA(0x58d0898), kMenuCursor = RVA(0x5a67210), kDialogueCamera = RVA(0x3796150), kRealDelta = RVA(0x5b5b6d4);
using view::operator+; using view::operator-; using view::operator*;
// Asked for (menu, keys, tests), read by the update thread.
static std::atomic<bool> on{ false }; static std::atomic<float> wantHeading{ 30 }, wantDown{ 25.66f }, wantWidth{ 1870 }, wantFov{ 20 };
static view::Pose pose; static std::atomic<unsigned> poseGen{ 0 };   // the last camera set; odd while it is written
static std::atomic<unsigned long long> updates{ 0 }, inputs{ 0 }; static bool hooked = false;

static bool ReadPose(view::Pose& p) { for (int i = 0; i < 100; ++i) { const unsigned a = poseGen.load(std::memory_order_acquire); if (!a || (a & 1)) { if (!a) return false; continue; } p = pose; std::atomic_thread_fence(std::memory_order_acquire); if (poseGen.load(std::memory_order_relaxed) == a) return true; } return false; }

// ---- the camera ----
using UpdateFn = void (__fastcall*)(void* state, void* next); using FreeFn = void (__fastcall*)(void* state, bool on, bool turn); using InputFn = void (__fastcall*)(void* controls, void* events); using EarFn = void (__fastcall*)(void* listener, const float* v); using Ear2Fn = void (__fastcall*)(void* listener, const float* front, const float* top);
static struct Slot { const char* what; size_t slot, expect; void* to; void* was; } slots[] = {
    { "third person", 0x2d07a90, 0x1251020 }, { "dialogue camera", 0x2d07b50, 0x839530 }, { "furniture camera", 0x2d84360, 0x12461e0 }, { "bleedout camera", 0x2d844b0, 0x12426c0 },
    { "free rotation, third person", 0x2d07ad0, 0x12520f0 }, { "free rotation, dialogue", 0x2d07b90, 0x12520f0 }, { "free rotation, furniture", 0x2d843a0, 0x12520f0 }, { "free rotation, bleedout", 0x2d844f0, 0x12520f0 },
    { "player input", 0x2d491f0, 0xf443b0 }, { "listener's place", 0x2e09d68, 0x1af55f0 }, { "listener's direction", 0x2e09d70, 0x1af56e0 },
};
static view::Eased heading, down, width, fov; static view::V3 target; static bool fresh = true;
// The keys that move the view: Q and E turn it while held; with F4RHI_CLASSIC_WASD=1 (Settings > Gameplay) the keys for walking move it over the ground
// and the player stays. It stays where it was put, also while he walks, and comes back to him with Home. What hides things is cut away round the player, so it goes no farther than kPan.
enum { kLeftTurn, kRightTurn, kAhead, kBack, kLeft, kRight, kViewKeys }; static std::atomic<double> held[kViewKeys]; static std::atomic<bool> panHome{ false }; static const float kPan = 2400;
static bool Held(int k, double now) { const double t = held[k].load(std::memory_order_relaxed); return t > 0 && now - t < 400; }   // (a key held is told anew in every frame; one let go while the window was away is forgotten)
static bool Panning() { static std::atomic<double> asked{ -1e9 }; static std::atomic<bool> is{ false }; const double t = NowMs(); if (t - asked > 300) { asked = t; char e[16]; is = f4opt::Env("F4RHI_CLASSIC_WASD", e, sizeof e) && atoi(e) > 0; } return is; }
static std::atomic<float> panAsk[2] = { 1e9f, 1e9f };   // "classic pan RIGHT AHEAD" (tests): the view so many units to the right in the picture and up it from him
static view::V3 pan = {}, panSpeed = {}; static float wasAt[2] = {};
static void MoveView(const float* at, float dt)
{
    const double now = NowMs(); const float turn = (Held(kRightTurn, now) ? 1.f : 0.f) - (Held(kLeftTurn, now) ? 1.f : 0.f); if (turn != 0) wantHeading = view::Turn(wantHeading + turn * 110 * dt);
    const float stepX = at[0] - wasAt[0], stepY = at[1] - wasAt[1]; wasAt[0] = at[0]; wasAt[1] = at[1]; const bool may = Panning();
    if (may && !panHome && (pan.x != 0 || pan.y != 0)) { pan.x -= stepX; pan.y -= stepY; }   // moved away once, the view stays over its place while he walks; Home goes back to him
    float ahead = may ? (Held(kAhead, now) ? 1.f : 0.f) - (Held(kBack, now) ? 1.f : 0.f) : 0, aside = may ? (Held(kRight, now) ? 1.f : 0.f) - (Held(kLeft, now) ? 1.f : 0.f) : 0; const float l = hypotf(ahead, aside); if (l > 1) { ahead /= l; aside /= l; }
    const float h = heading.now * view::kRad, v = width.now * 0.6f, soft = 1 - expf(-dt * 10); panSpeed.x += ((sinf(h) * ahead * 1.6f + cosf(h) * aside) * v - panSpeed.x) * soft; panSpeed.y += ((cosf(h) * ahead * 1.6f - sinf(h) * aside) * v - panSpeed.y) * soft;   // (the ground is seen aslant: up and down the picture it goes faster to look the same)
    if (const float right_ = panAsk[0].exchange(1e9f), up_ = panAsk[1].load(); right_ < 1e8f) { panHome = false; pan.x = sinf(h) * up_ + cosf(h) * right_; pan.y = cosf(h) * up_ - sinf(h) * right_; }
    if (l > 0) panHome = false; pan.x += panSpeed.x * dt; pan.y += panSpeed.y * dt;
    if (!may || panHome) { const float back = expf(-dt * 5); pan.x *= back; pan.y *= back; } const float r = hypotf(pan.x, pan.y); if (r > kPan) { pan.x *= kPan / r; pan.y *= kPan / r; } if (r < 0.5f && l == 0) { pan.x = pan.y = 0; panHome = false; }
}
static struct { std::atomic<unsigned> gen; float at[3], front[3]; } ear;

static bool Update(void* state)   // the game's update thread
{
    __try {
        char* const player = static_cast<char*>(Global(kPlayer)); char* const camera = static_cast<char*>(Global(kCamera)); char* const root = camera ? At<char*>(camera, 0x20) : nullptr; if (!player || !root) return false;
        const float* at = &At<float>(player, 0xd0); if (at[0] == 0 && at[1] == 0) return false;
        float dt = *reinterpret_cast<float*>(Exe() + kRealDelta); dt = dt > 0 && dt < 0.1f ? dt : 0.016f;
        if (!fresh) MoveView(at, dt); heading.want = view::Turn(wantHeading); down.want = wantDown; width.want = wantWidth; fov.want = wantFov; const view::V3 to = { at[0], at[1], at[2] + 60 }; const view::V3 d = to - target;
        if (fresh || view::Dot(d, d) > 600 * 600) { fresh = false; pan = panSpeed = {}; wasAt[0] = at[0]; wasAt[1] = at[1]; heading.now = heading.want; down.now = down.want; width.now = width.want; fov.now = fov.want; target = to; At<float>(camera, 0x184) = 1; reinterpret_cast<void (*)(void*)>(Exe() + 0xd96fc0)(player); Log("classic: the camera is set anew at %.0f %.0f %.0f", at[0], at[1], at[2]); }
        heading.MoveTurn(dt, 0.35f); down.Move(dt, 0.35f); width.Move(dt, 0.3f); fov.Move(dt, 0.3f); target.x = to.x; target.y = to.y; target.z += d.z * (1 - expf(-dt * 12));   // steps and kerbs do not shake the picture
        view::Pose p = view::Place(target + pan, heading.now, down.now, fov.now, width.now, (float)RenderW() / (float)RenderH()); p.at = p.at - p.up * (width.now * (float)RenderH() / (float)RenderW() * bar::Size() * 0.0694f);   // the player stands in the middle of what the interface bar leaves free (it is 100/720 of the picture high)
        const unsigned gen = poseGen.load(std::memory_order_relaxed); poseGen.store(gen | 1, std::memory_order_relaxed); std::atomic_thread_fence(std::memory_order_release); pose = p; poseGen.store((gen | 1) + 1, std::memory_order_release);
        if (At<char>(state, 0x12a)) { reinterpret_cast<void (*)(void*, bool)>(Exe() + 0xea0cc0)(player, false); At<char>(state, 0x12a) = 0; }
        At<float>(camera, 0x168) = fov.now; At<char>(camera, 0x1a4) = 0;
        const float yaw = heading.now * view::kRad, facing = At<float>(player, 0xc8); const bool screen = reinterpret_cast<bool (*)(void*)>(Exe() + 0xdb0240)(player);
        At<float>(state, 0xf0) = At<float>(state, 0xf4) = yaw; At<float>(state, 0xc0) = screen ? yaw : view::Between(facing / view::kRad, heading.now) * view::kRad; At<char>(state, 0x128) = 1; memcpy(&At<float>(state, 0x48), &p.at, 12);
        const view::V3 rows[3] = { p.right, p.forward, p.up }; for (int i = 0; i < 3; ++i) { float* r = &At<float>(root, 0x30 + 16 * i); r[0] = rows[i].x; r[1] = rows[i].y; r[2] = rows[i].z; } memcpy(&At<float>(root, 0x60), &p.at, 12);
        alignas(16) char data[0x20] = {}; reinterpret_cast<void (*)(void*, void*)>(Exe() + 0x1ba3be0)(root, data);
        const float eye = reinterpret_cast<float (*)(void*)>(Exe() + 0x124a040)(camera); const unsigned e = ear.gen.load(std::memory_order_relaxed); ear.gen.store(e | 1, std::memory_order_relaxed); std::atomic_thread_fence(std::memory_order_release);
        ear.at[0] = at[0]; ear.at[1] = at[1]; ear.at[2] = at[2] + (eye > 20 && eye < 400 ? eye : 120); ear.front[0] = sinf(yaw); ear.front[1] = cosf(yaw); ear.front[2] = 0; ear.gen.store((e | 1) + 1, std::memory_order_release);
        updates.fetch_add(1, std::memory_order_relaxed); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("classic: the camera's update failed"); return false; }
}
static std::atomic<double> lentTo{ 0 };   // until then the game's own camera shows the picture: a lock to be picked is drawn before the camera that is there when its screen opens, and from above it is not seen
static void Lend(double ms) { lentTo = NowMs() + ms; }
template <int I> static void __fastcall HookUpdate(void* state, void* next) { if (!on.load(std::memory_order_relaxed) || NowMs() < lentTo.load(std::memory_order_relaxed) || !Update(state)) { fresh = true; reinterpret_cast<UpdateFn>(slots[I].was)(state, next); } }
template <int I> static void __fastcall HookFree(void* state, bool o, bool turn) { if (!on.load(std::memory_order_relaxed)) reinterpret_cast<FreeFn>(slots[I].was)(state, o, turn); }   // (it would turn the player round to the camera, and the camera back)

// ---- the ears: at the player's head, left and right as on the screen ----
static bool ReadEar(float* at, float* front) { for (int i = 0; i < 100; ++i) { const unsigned a = ear.gen.load(std::memory_order_acquire); if (!a) return false; if (a & 1) continue; memcpy(at, ear.at, 12); memcpy(front, ear.front, 12); std::atomic_thread_fence(std::memory_order_acquire); if (ear.gen.load(std::memory_order_relaxed) == a) return true; } return false; }
static bool Hears() { __try { char* c = static_cast<char*>(Global(kCamera)); char* s = c ? At<char*>(c, 0x28) : nullptr; return on.load(std::memory_order_relaxed) && s && At<unsigned>(s, 0x20) >= 7; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static void __fastcall HookEarPlace(void* l, const float* v) { float at[3], front[3]; if (Hears() && ReadEar(at, front)) { static std::atomic<bool> said{ false }; if (!said.exchange(true)) Log("classic: the listener is at the player's head (%.0f %.0f %.0f), not at the camera (%.0f %.0f %.0f)", at[0], at[1], at[2], v[0], v[1], v[2]); v = at; } reinterpret_cast<EarFn>(slots[9].was)(l, v); }
static void __fastcall HookEarTurn(void* l, const float* f, const float* t) { float at[3], front[3]; static const float up[3] = { 0, 0, 1 }; if (Hears() && ReadEar(at, front)) { f = front; t = up; } reinterpret_cast<Ear2Fn>(slots[10].was)(l, f, t); }

// ---- mouse and keys ----
static std::atomic<bool> middle{ false };
static bool MenuOpen() { char* ui = static_cast<char*>(Global(kUi)); return ui && At<unsigned>(ui, 0x1e0) > 0; }
// A terminal, a lock being picked, a workbench: the keys and the arrow are theirs, and the game's own camera shows them. (Those that hold the game are known by MenuOpen.) Main thread.
static bool MenuNamed(size_t name) { __try { void* const ui = Global(kUi); return ui && reinterpret_cast<bool (*)(void*, const void*)>(Exe() + RVA(0x2042160))(ui, reinterpret_cast<const void* (*)()>(Exe() + name)()); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool OwnScreen() { static double at = 0; static bool is = false; const double t = NowMs(); if (t - at > 15) { at = t; is = false; for (const size_t name : { 0x204c570, 0x204b7f0, 0x204b130, 0x204abf0, 0x204beb0 }) is = is || MenuNamed(name); } return is; }
static unsigned Sits() { __try { char* const p = static_cast<char*>(Global(kPlayer)); return p ? At<unsigned>(p, 0x134) >> 18 & 3 : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }   // getting into a piece of furniture, in it (a terminal is used so), getting out; 0: none of it
static bool Led() { __try { char* const p = static_cast<char*>(Global(kPlayer)); return Sits() || (p && At<unsigned>(p, 0xdfc) & 0x18000); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }   // ... or led to it by the game
static bool Talks() { static double at = 0; static bool is = false; const double t = NowMs(); if (t - at > 50) { at = t; is = MenuNamed(0x204af50) || MenuNamed(0x204ca50); } return is; }   // a conversation, the workshop: the letters are theirs
static void ViewKey(char* e)   // Q, E, Home, and the keys for walking when they move the view
{
    const int k = At<int>(e, 0x30); float& value = At<float>(e, 0x38); const bool down_ = value > 0; int which = -1; if (Talks()) return;
    if (k == 'Q') which = kLeftTurn; else if (k == 'E') which = kRightTurn;
    else if (k == VK_HOME) { if (down_ && Panning()) { panHome = true; At<int>(e, 0x24) = 2; } return; }
    else if (Panning()) { const char* const name = reinterpret_cast<const char* (*)(void*)>(Exe() + 0x1b41fe0)(e + 0x28); if (name) which = !_stricmp(name, "Forward") ? kAhead : !_stricmp(name, "Back") ? kBack : !_stricmp(name, "StrafeLeft") ? kLeft : !_stricmp(name, "StrafeRight") ? kRight : -1; }
    if (which < 0) return; held[which] = down_ ? NowMs() : 0.0; if (which <= kRightTurn) At<int>(e, 0x24) = 2; else value = 0;   // (walking: the game gets the key as let go, so that he stops)
}
static void* controlsSeen = nullptr;
static bool Pipboy() { char* const m = static_cast<char*>(Global(0x59d9dd0)); return (m && (At<char>(m, 0x1c6) || At<char>(m, 0x1c7))) || MenuNamed(0x204bd30); }   // from the arm coming up to the arm going down: the game shows it through his eyes (0x14124a8a0) and goes back by itself; put out of them, it stays open unseen
static void Eyes(char* camera)   // a new game, a save made in first person: out of his eyes as soon as he stands somewhere, behind the loading screen already
{
    char* const state = At<char*>(camera, 0x28); char* const player = static_cast<char*>(Global(kPlayer)); if (!state || At<unsigned>(state, 0x20) != 0 || !player || !At<void*>(player, 0xb8) || (At<float>(player, 0xd0) == 0 && At<float>(player, 0xd4) == 0)) return;
    static double last = -1e9; const double now = NowMs(); if (Pipboy()) { last = now; return; } if (now - last < 300) return; last = now; reinterpret_cast<void (*)(void*)>(Exe() + 0x124a520)(camera); static int said = 0; if (said++ < 20) Log("classic: out of the player's eyes");
}
static bool KeyLog() { static const bool v = EnvIs("F4RHI_CLASSIC_KEYLOG", "1"); return v; }
static void TellKeys(void* controls, void* events)   // F4RHI_CLASSIC_KEYLOG=1 (diagnostic): every key that comes here, and what stands in its way
{
    if (KeyLog()) for (char* e = static_cast<char*>(events); e; e = At<char*>(e, 0x18)) if (At<int>(e, 0x10) == 0 && (At<float>(e, 0x3c) == 0 || At<float>(e, 0x38) == 0)) { const char* const name = reinterpret_cast<const char* (*)(void*)>(Exe() + 0x1b41fe0)(e + 0x28); Log("classic: key: device %d, code %x, \"%s\", value %.2f, held %.2f, handled %d; menu %d, own screen %d, led %d, in control %d, talks %d", At<int>(e, 8), At<int>(e, 0x30), name ? name : "", At<float>(e, 0x38), At<float>(e, 0x3c), At<int>(e, 0x24), MenuOpen(), OwnScreen(), Led(), reinterpret_cast<bool (*)(void*)>(Exe() + 0xf445b0)(controls), Talks()); }
}
static void Input(void* controls, void* events)
{
    controlsSeen = controls;
    TellKeys(controls, events);
    __try {
        char* camera = static_cast<char*>(Global(kCamera)); const bool own = OwnScreen() || Led(); if (camera && !own) Eyes(camera); if (!camera || MenuOpen() || own || !reinterpret_cast<bool (*)(void*)>(Exe() + 0xf445b0)(controls)) { middle = false; return; }
        char* state = At<char*>(camera, 0x28);
        for (char* e = static_cast<char*>(events); e; e = At<char*>(e, 0x18)) {
            const int device = At<int>(e, 8), type = At<int>(e, 0x10); int& handled = At<int>(e, 0x24); hexmove::Event(e, middle); if (type == 0 && device == 0) ViewKey(e);
            if (type == 1) { if (middle) { wantHeading = view::Turn(wantHeading + At<int>(e, 0x38) * 0.15f); const float d = wantDown + At<int>(e, 0x3c) * 0.08f; wantDown = d < 20 ? 20.f : d > 75 ? 75.f : d; } handled = 2; }
            else if (type == 0 && device == 0) { if (At<float>(e, 0x38) > 0 && At<float>(e, 0x3c) == 0 && aimed::Key(At<int>(e, 0x30))) handled = 2; }
            else if (type == 0 && device == 1) { const int k = At<int>(e, 0x30); const float v = At<float>(e, 0x38);
                if (k == 2) { middle = v > 0; handled = 2; } else if (k == 0x800 || k == 0x900) { if (v != 0) { const float w = wantWidth * (k == 0x800 ? 0.88f : 1.136f); wantWidth = w < 900 ? 900.f : w > 4200 ? 4200.f : w; } handled = 2; } }
        }
        inputs.fetch_add(1, std::memory_order_relaxed);
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("classic: the input could not be read"); }
}
static void __fastcall HookInput(void* controls, void* events) { if (on.load(std::memory_order_relaxed)) { Input(controls, events); if (!MenuOpen()) combat::Input(events); } reinterpret_cast<InputFn>(slots[8].was)(controls, events); }

// ---- on and off ----
static bool Hook()
{
    if (hooked) return true; void* const to[] = { (void*)HookUpdate<0>, (void*)HookUpdate<1>, (void*)HookUpdate<2>, (void*)HookUpdate<3>, (void*)HookFree<4>, (void*)HookFree<5>, (void*)HookFree<6>, (void*)HookFree<7>, (void*)HookInput, (void*)HookEarPlace, (void*)HookEarTurn }; static_assert(std::size(to) == std::size(slots));
    __try {
        for (size_t i = 0; i < std::size(slots); ++i) { void* const now = Global(slots[i].slot); if (now != Exe() + slots[i].expect) { Log("classic: %s: the table holds %p where %p was expected: this is another game executable; the mode stays off", slots[i].what, now, Exe() + slots[i].expect); return false; } }
        for (size_t i = 0; i < std::size(slots); ++i) { void** s = reinterpret_cast<void**>(Exe() + slots[i].slot); slots[i].was = *s; slots[i].to = to[i]; DWORD old; if (!VirtualProtect(s, 8, PAGE_READWRITE, &old)) return false; InterlockedExchangePointer(s, to[i]); VirtualProtect(s, 8, old, &old); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    hooked = true; Log("classic: %zu entries of the game's function tables replaced", std::size(slots)); return true;
}
static void Set(bool to)
{
    if (to == on.load()) return; if (to && !Hook()) return; static int dialogueCamera = 1; int* const dc = reinterpret_cast<int*>(Exe() + kDialogueCamera);
    __try { if (to) { dialogueCamera = *dc; *dc = 0; } else *dc = dialogueCamera; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    on = to; Log("classic: %s", to ? "on" : "off");
}
static bool On() { return on.load(std::memory_order_relaxed); }
static bool NoHaze() { static const bool keep = EnvIs("F4RHI_CLASSIC_HAZE", "1"); return !keep && Hears(); }   // fog and sun shafts are left out (the game's own cameras, a terminal's for example, keep them)
// Says when the picture changes in a way nobody asked for: another camera of the game's (0 the player's eyes, 2 VATS, 5 between two, 8 third person, 12 talk), another angle of view, another distance.
static void Watch()
{
    __try {
        char* const c = static_cast<char*>(Global(kCamera)); char* const w = static_cast<char*>(Global(0x5aa4358)); char* const s = c ? At<char*>(c, 0x28) : nullptr; char* const n = w ? At<char*>(w, 0x140) : nullptr; char* const p = static_cast<char*>(Global(kPlayer)); if (!s || !n || !p) return;
        static unsigned was = 99; static float lens = 0, away = 0; static int said = 0; const unsigned id = At<unsigned>(s, 0x20); const float f = At<float>(w, 0x15c); const float* a = &At<float>(n, 0xa0); const float* b = &At<float>(p, 0xd0); const view::V3 d = { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; const float r = sqrtf(view::Dot(d, d));
        if (id == was && fabsf(f - lens) < 0.5f && fabsf(r - away) < 0.15f * away) return; if (said++ < 200) Log("classic: the picture changed: the game's camera %u (was %u), angle of view %.1f (was %.1f), %.0f units away (was %.0f); wanted: %.1f, width %.0f%s", id, was, f, lens, r, away, wantFov.load(), wantWidth.load(), Led() ? " (the player is led to a piece of furniture or in it)" : NowMs() < lentTo.load() || OwnScreen() ? " (for a lock or a screen of the game's)" : ""); was = id; lens = f; away = r;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void Frame()   // every frame, main thread
{
    if (on && OnMainThread()) Watch();
    static int asked = -1; static UINT looked = 0; if (!OnMainThread()) return;   // asked: what the option says; 2: that has been done
    if (asked >= 0 && ++looked % 15 == 0) { char e[16]; const int now = f4opt::Env("F4RHI_CLASSIC", e, sizeof e) && atoi(e) > 0; if (now != (asked > 0)) { asked = now; if (!now) Set(false); } }   // (only a change: "classic on 0" of a test stays)
    if (asked < 0) { char e[64]; asked = f4opt::Env("F4RHI_CLASSIC", e, sizeof e) && atoi(e) > 0; float h, d, w; if (GetEnvironmentVariableA("F4RHI_CLASSIC_VIEW", e, sizeof e) && sscanf_s(e, "%f,%f,%f", &h, &d, &w) == 3) { wantHeading = h; wantDown = d; wantWidth = w; } if (!asked) return; }
    __try { if (!on && asked == 1 && Global(kPlayer) && Global(kCamera)) { asked = 2; Set(true); } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (on) combat::Frame();
    if (on) { static UINT n = 0; if (++n % 3600 == 300) { view::Pose p; const bool ok = ReadPose(p); Log("classic: camera set %llu times, input seen %llu times; now at %.0f %.0f %.0f, heading %.1f, %.1f down%s", updates.load(), inputs.load(), p.at.x, p.at.y, p.at.z, heading.now, down.now, ok ? "" : " (not set yet)"); } }
}
static bool Console(const char* c)   // "heading 120"
{
    if (!strncmp(c, "combat ", 7)) return combat::Console(c + 7); char w[16]; float v = 0, v2 = 0; if (sscanf_s(c, "pan %f %f", &v, &v2) == 2) { panAsk[1] = v2; panAsk[0] = v; Log("console: classic pan %g %g", v, v2); return true; } if (hexmove::Console(c)) return true; if (sscanf_s(c, "%15s %f", w, (unsigned)sizeof w, &v) != 2) return false;
    if (!strcmp(w, "heading")) wantHeading = v; else if (!strcmp(w, "down")) wantDown = v; else if (!strcmp(w, "width")) wantWidth = v; else if (!strcmp(w, "fov")) wantFov = v; else if (!strcmp(w, "on")) Set(v > 0); else if (!strcmp(w, "anew")) fresh = true; else if (!strcmp(w, "walls")) world::Walls((int)v); else if (!strcmp(w, "room")) world::Room(v); else if (!strcmp(w, "ceilings")) world::Spread(); else if (!strcmp(w, "inside")) world::Inside((int)v); else if (!strcmp(w, "level")) world::Level(v < 0 ? -1 : 1); else if (!strcmp(w, "smallroof")) world::SmallRoof((int)v); else if (!strcmp(w, "cutobj")) objcut::Test((int)v); else if (!strcmp(w, "cutground")) objcut::TestGround((int)v); else if (cutobj::Console(w, v)) {} else if (!strcmp(w, "cut") || !strcmp(w, "cutstep") || !strcmp(w, "cutdump") || !strcmp(w, "cutnoise") || !strcmp(w, "cutarch") || !strcmp(w, "cutinside") || !strcmp(w, "cutlight") || !strcmp(w, "cuteven") || !strcmp(w, "cutplain") || !strcmp(w, "cutopen") || !strcmp(w, "cutrooms") || !strcmp(w, "cutjumps") || !strcmp(w, "cuthold") || !strcmp(w, "cutglide") || !strcmp(w, "cutback") || !strcmp(w, "cutpieces") || !strcmp(w, "cutflat")) world::Cut(w, v); else return false;
    Log("console: classic %s %g", w, v); return true;
}
}   // namespace classic
}
