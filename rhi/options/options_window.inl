// Our options in a window of their own (docs/port/options_menu.md section 7; CHANGES.md 3.13). Part of f4rhi.cpp; needs options_glue.inl, classic/camera.inl, classic/visibility.inl (detour).
//
// Settings > Display keeps three rows of ours: DLSS quality, frame generation and "Ray tracing options", which opens this window; so does F10 in play.
//   - It is drawn by the processor into the finished picture, like the frame counter (camera/path.inl): no second Windows window, no shader, no state of the game's.
//   - It stands on the left. In play the world is stopped and stays in view on the right, so a live change is seen as it is made. The pause menu it was opened from is
//     closed first (its settings saved, as its own "back" does); over the main menu it lies on top.
//   - While it is open every event of keyboard, mouse and controller is ours. The game hands its one queue of events to one receiver after another through
//     exe+0x1b2d300; that function is entered through a jump. Keys that were down when the window opened are let go for the game first, and the key that closed
//     it is kept from the game until it is up.
//   F4RHI_OPTIONS_WINDOW=0: no window; every row stands in the Display list, as before it.   =2: taken as there without the game (offline tests).
// Threads: in play the game hands its events out on a worker thread, everything else here is the main thread's. What the two share is under `lock`.

#pragma comment(lib, "gdi32.lib")

namespace optwin {
using classic::At; using classic::Exe; using classic::Global;
enum : unsigned { kOpener = kIngameIdBase + 0xF0 };   // the ID of the row that opens the window: no option has it
static const size_t kQueue = RVA(0x5a5fa60), kMain = RVA(0x5aa4278), kMessages = RVA(0x58d0ac8), kHandOut = RVA(0x1b2d300), kAddButton = RVA(0x1b2d3f0), kAddStick = RVA(0x1b2d5e0), kAddMessage = RVA(0x204cb90), kSaveSettings = RVA(0xbbd100), kPauseName = RVA(0x204bc10), kMainName = RVA(0x204b970), kLoadingName = RVA(0x204b6d0);

// ---- what stands where ----
// needs: the conditions under which the row does anything, "&" between them: NAME (anything but 0) or NAME=value. cost: measured where a figure is given.
struct Place { const char* name; int tab; const char* head; const char* needs; const char* cost; };
static const char* const kTabs[] = { "Ray tracing", "Reflections", "Lamps", "Air and water", "Performance", "Picture" }; enum { kTabCount = 6 };
static const Place kPlaces[] = {
    { "F4RHI_SHADOWS",            0, "Sun", "", "Saves time: with a low sun a frame took 8 ms with it and 17 ms without (at 2560 x 1440)." },
    { "F4RHI_SOFTSHADOWS",        0, "Sun", "F4RHI_SHADOWS", "Not measured separately." },
    { "F4RHI_CASTER_RANGE",       0, "Sun", "F4RHI_SHADOWS", "Not measured separately." },
    { "F4RHI_LODCASTERS_RANGE",   0, "Sun", "F4RHI_SHADOWS", "0.04 ms a frame at 350 m, 0.13 ms at Maximum. Up to about 90 MB of video memory." },
    { "F4RHI_CONTACTSHADOWS",     0, "Sun", "", "No measurable cost." },
    { "F4RHI_GI",                 0, "Bounced light", "", "About 1.1 ms a frame outdoors, up to 2.7 ms in large rooms." },
    { "F4RHI_GI_SUNSCALE",        0, "Bounced light", "F4RHI_GI", "Free." },
    { "F4RHI_GI_COLOUR",          0, "Bounced light", "F4RHI_GI", "Free." },
    { "F4RHI_GI_INDOORS",         0, "Bounced light", "F4RHI_GI", "Many: 0.4 to 0.8 ms a frame indoors." },
    { "F4RHI_AO",                 0, "Bounced light", "", "About 2 ms a frame outdoors (at 2560 x 1440)." },
    { "F4RHI_CHARLIGHT",          0, "Characters", "", "Free. Off leaves out one pass of the game." },
    { "F4RHI_METAL",              1, "Material", "F4RHI_GGX", "Free without reflections." },
    { "F4RHI_RTREFLECT",          1, "Rays", "", "Metal: 0.3 to 1.1 ms a frame. Lite: 0.3 to 0.6 ms." },
    { "F4RHI_RTREFLECT_RAYS",     1, "Rays", "F4RHI_RTREFLECT=metal", "Every pixel: 0.3 to 1.1 ms a frame, most where there is much metal. 1 in 2: up to 0.7. 1 in 4: up to 0.6." },
    { "F4RHI_LIGHTSHADOWS",       2, "Rooms", "", "0.6 to 1.1 ms a frame indoors." },
    { "F4RHI_LIGHTFILL_SCALE",    2, "Rooms", "F4RHI_LIGHTSHADOWS", "Free." },
    { "F4RHI_LIGHTSHADOWS_SHADE", 2, "Rooms", "F4RHI_LIGHTSHADOWS", "Free." },
    { "F4RHI_PIPBOYLIGHT_MODE",   2, "Your own light", "F4RHI_LIGHTSHADOWS", "0.2 to 0.4 ms a frame while it is lit." },
    { "F4RHI_PIPBOYLIGHT_WIDTH",  2, "Your own light", "F4RHI_LIGHTSHADOWS&F4RHI_PIPBOYLIGHT_MODE=2", "Free." },
    { "F4RHI_GODRAYS",            3, "Sunbeams", "", "0.1 to 0.2 ms a frame." },
    { "F4RHI_GODRAYS_SCALE",      3, "Sunbeams", "F4RHI_GODRAYS", "Free." },
    { "F4RHI_FOG_STYLE",          3, "Sunbeams", "", "Free." },
    { "F4RHI_AIR",                3, "Sunbeams", "F4RHI_GODRAYS&F4RHI_FOG_STYLE=0", "0.02 to 0.04 ms a frame." },
    { "F4RHI_AIR_WARM",           3, "Sunbeams", "F4RHI_GODRAYS&F4RHI_FOG_STYLE=0&F4RHI_AIR", "Free." },
    { "F4RHI_FOG_FAR",            3, "Distance", "F4RHI_FOG_STYLE=0", "Free." },
    { "F4RHI_FOG_BRIGHT",         3, "Distance", "", "Free." },
    { "F4RHI_WAVES",              3, "Water and grass", "", "Not measured." },
    { "F4RHI_GRASS_FAR",          3, "Water and grass", "", "Far: 0.05 to 0.14 ms a frame. Farthest: 0.3 ms." },
    { "F4RHI_DLSS",               4, "Upscaling", "", "9.6 ms a frame at Quality and 8.0 ms at Balanced in the same place." },
    { "F4RHI_UPSCALER",           4, "Upscaling", "F4RHI_DLSS", "8.5 ms a frame with DLSS and Ray Reconstruction, 6.4 ms with FSR or XeSS, whose picture is noisier." },
    { "F4RHI_DLSS_RR",            4, "Upscaling", "F4RHI_DLSS&F4RHI_UPSCALER=dlss", "About 1.5 ms a frame." },
    { "F4RHI_DLSS_RR_HUE",        4, "Upscaling", "F4RHI_DLSS&F4RHI_UPSCALER=dlss&F4RHI_DLSS_RR", "Free." },
    { "F4RHI_RAYREGEN",           4, "Upscaling", "", "By AMD's figures for an RX 9070 XT, at 2560 x 1440 rendered: about 2 ms a frame without the lamps, about 8 ms with them." },
    { "F4RHI_DLSS_HDR",           4, "Upscaling", "F4RHI_DLSS", "0.1 to 0.4 ms a frame." },
    { "F4RHI_TEX_DETAIL",         4, "Upscaling", "F4RHI_DLSS", "0.05 ms a frame." },
    { "F4RHI_SHARPEN",            4, "Upscaling", "F4RHI_DLSS", "Under 0.1 ms a frame." },
    { "F4RHI_FG",                 4, "Frame rate", "", "About 10 ms of additional input latency. Recommended when the game renders fewer than about 80 frames per second; above that, the refresh rate of the display limits the benefit." },
    { "F4RHI_FPSCAP",             4, "Frame rate", "", "Free." },
    { "F4RHI_REFLEX",             4, "Frame rate", "", "Free." },
    { "F4RHI_COUNTER",            4, "Frame rate", "", "No measurable cost." },
    { "F4RHI_DOORPRELOAD",        4, "Loading", "", "Free in play; shortens cold door loads by 23 to 31 %." },
    { "F4RHI_FOV_FIRST",          5, "Field of view", "", "Not measured." },
    { "F4RHI_FOV_THIRD",          5, "Field of view", "", "Not measured." },
    { "F4RHI_FOV_HANDS",          5, "Field of view", "", "Not measured." },
    { "F4RHI_CLASSIC",            5, "Camera", "", "Depends on how much of the city is in view." },
    { "F4RHI_HDR",                5, "Colour", "", "No measurable cost." },
    { "F4RHI_HDR_BRIGHTNESS",     5, "Colour", "F4RHI_HDR", "Free." },
    { "F4RHI_HDR_COLOUR",         5, "Colour", "F4RHI_HDR", "Free." },
    { "F4RHI_FAR_COLOUR",         5, "Colour", "F4RHI_GGX", "Free." },
    { "F4RHI_PIPBOYSCALE",        5, "Repairs while DLSS is on", "F4RHI_DLSS", "Saves time while the Pip-Boy is open." },
    { "F4RHI_POSTSCALE",          5, "Repairs while DLSS is on", "F4RHI_DLSS", "Free. Without it these effects fill only a corner of the picture." },
    { "F4RHI_FLARESCALE",         5, "Repairs while DLSS is on", "F4RHI_DLSS", "Free. Without it the glare shows through walls." },
    { "F4RHI_LOADSCALE",          5, "Repairs while DLSS is on", "F4RHI_DLSS", "Free." },
};
struct Line { int option; /* -1: the button "Grass file" (grass/far_grass.inl, Job) */ const char* head; const char* needs; const char* cost; int depth; };
static std::vector<Line> lines[kTabCount];
static const char* Under(const char* name) { int n = 0; const f4opt::MenuPlace* k = f4opt::MenuOrder(&n); for (int i = 0; i < n; ++i) if (!strcmp(k[i].name, name)) return k[i].under; return ""; }
static void Arrange()   // once: every option that menus offer on the Display side stands on exactly one page; one the list above forgets comes at the end of the last
{
    if (!lines[0].empty()) return; bool done[f4opt::Table::MAX] = {}; const f4opt::Table& t = f4opt::T(); std::vector<int> all; for (int r = 0; r < f4opt::Table::MAX; ++r) { const int i = IngameOption(r); if (i < 0) break; all.push_back(i); }
    for (const Place& p : kPlaces) { const int i = f4opt::IndexOf(p.name); bool offered = false; for (int a : all) offered = offered || a == i; if (i < 0 || !offered || done[i]) continue; done[i] = true;
        int depth = 0; for (const char* u = Under(p.name); u[0] && depth < 3; u = Under(u)) for (const Place& q : kPlaces) if (q.tab == p.tab && !strcmp(q.head, p.head) && !strcmp(q.name, u)) { ++depth; break; } lines[p.tab].push_back({ i, p.head, p.needs, p.cost, depth }); if (!strcmp(p.name, "F4RHI_GRASS_FAR")) lines[p.tab].push_back({ -1, p.head, "", "", 0 }); }
    for (int i : all) if (!done[i]) { Log("options window: %s has no page: shown at the end of the last", t.o[i].name); lines[kTabCount - 1].push_back({ i, "Other", "", "Not measured.", 0 }); }
}

// ---- values ----
static bool Value(int option, char* v, size_t size) { v[0] = 0; if (!f4opt::Get(option, v, size)) return false; fovopt::Shown(f4opt::T().o[option].name, v, size); return true; }
static int Choice(const IngameShape& s, bool number, const char* v)   // which of the named steps a value is; a number: the nearest
{
    int at = -1; double best = 1e300; size_t n; for (int c = 0; c < 8; ++c) { const char* p = IngamePart(s.values, c, &n); if (!p) break; if (number) { const double d = fabs(atof(p) - atof(v)); if (d < best) { best = d; at = c; } } else if (strlen(v) == n && !_strnicmp(p, v, n)) return c; } return at;
}
static void NameOf(int option, const char* v, char* out, size_t size)   // a value as the window writes it
{
    F4RhiOptionInfo in = {}; in.size = sizeof in; if (!f4opt::Info(option, &in)) { out[0] = 0; return; } const IngameShape s = IngameShapeOf(option, in); size_t n = 0;
    if (s.movieType == 2) strcpy_s(out, size, v[0] && strcmp(v, "0") ? "On" : "Off"); else if (s.movieType == 1) { const int c = Choice(s, in.type == f4opt::SLIDER, v); const char* p = c < 0 ? nullptr : IngamePart(s.names, c, &n); if (p) strncpy_s(out, size, p, n); else strcpy_s(out, size, v); } else sprintf_s(out, size, "%s", v[0] ? v : "the game's own");
}
static bool Holds(const char* needs, char* missing, size_t size)   // false: `missing` says which condition is not met
{
    for (const char* p = needs; *p; ) { const char* e = strchr(p, '&'); char one[64]; strncpy_s(one, p, e ? (size_t)(e - p) : strlen(p)); p = e ? e + 1 : ""; char* want = strchr(one, '='); if (want) *want++ = 0; const int i = f4opt::IndexOf(one); char v[f4opt::VALUE]; if (i < 0 || !f4opt::Get(i, v, sizeof v)) continue;
        if (want ? !_stricmp(v, want) : v[0] && strcmp(v, "0")) continue; F4RhiOptionInfo in = {}; in.size = sizeof in; f4opt::Info(i, &in); char name[48] = "On"; if (want) NameOf(i, want, name, sizeof name); if (missing) sprintf_s(missing, size, want ? "Does nothing now. It needs \"%s\": %s." : "Does nothing now. It needs \"%s\".", IngameShapeOf(i, in).label, name); return false; }
    return true;
}
static void Started(int option, char* v, size_t size) { const f4opt::Option& o = f4opt::T().o[option]; F4RhiOptionInfo in = {}; in.size = sizeof in; if (!f4opt::Env(o.name, v, (DWORD)size)) strcpy_s(v, size, f4opt::Info(option, &in) ? in.builtin : ""); }   // what a restart option began this session with
static bool Waits(int option) { const f4opt::Option& o = f4opt::T().o[option]; if (!o.pending) return false; char a[f4opt::VALUE] = "", b[f4opt::VALUE] = ""; Started(option, a, sizeof a); f4opt::Get(option, b, sizeof b); return _stricmp(a, b) != 0; }
static int Waiting() { int n = 0; for (int i = 0; i < f4opt::Count(); ++i) n += Waits(i); return n; }

// ---- what the user does ----
struct In { int kind, device, code; float x, y; };   // 0 pressed, 1 still down, 2 let go, 3 the mouse moved by x, y, 4 the wheel (x: up or down), 5 the stick (code: 0 none, 1 up, 2 right, 3 down, 4 left)
struct Held { int device, code; float secs; };
static SRWLOCK lock = SRWLOCK_INIT; static std::vector<In> came; static std::vector<Held> held; static bool stickOut = false, rawMouse = false; static int cursorX = INT_MIN, cursorY = 0;
static bool open = false, holding = false, lettingGo = false; static void* told[8]; static int toldCount = 0; static int byDevice = -1, byCode = 0; static double shutAt = 0; static UINT64 upAt = 0;   // under `lock`
static void Hear(char* e)   // the queue's events since the last time, in order; under `lock`
{
    __try {
        for (int n = 0; e && n < 200; e = At<char*>(e, 0x18), ++n) {
            const int device = At<int>(e, 8), type = At<int>(e, 0x10); In i = { -1, device, 0, 0, 0 };
            if (type == 0) { i.code = At<int>(e, 0x30); const float value = At<float>(e, 0x38), secs = At<float>(e, 0x3c);
                if (device == 1 && i.code >= 0x800) { if (value == 0) continue; i.kind = 4; i.x = i.code == 0x800 ? 1.f : -1.f; }
                else { i.kind = value == 0 ? 2 : secs == 0 ? 0 : 1; size_t h = 0; while (h < held.size() && (held[h].device != device || held[h].code != i.code)) ++h; if (value == 0) { if (h < held.size()) held.erase(held.begin() + h); } else if (h < held.size()) held[h].secs = secs; else held.push_back({ device, i.code, secs }); } }
            else if (type == 1) { i.kind = 3; i.x = (float)At<int>(e, 0x38); i.y = (float)At<int>(e, 0x3c); rawMouse = true; }
            else if (type == 2) { const int x = At<int>(e, 0x38), y = At<int>(e, 0x3c); if (!rawMouse && cursorX != INT_MIN) { i.kind = 3; i.x = (float)(x - cursorX); i.y = (float)(y - cursorY); } cursorX = x; cursorY = y; }   // (only where the mouse does not tell its own movement)
            else if (type == 4) { if (At<int>(e, 0x30) != 0xb) continue; i.kind = 5; i.code = At<int>(e, 0x44); stickOut = At<float>(e, 0x38) != 0 || At<float>(e, 0x3c) != 0; }
            if (i.kind >= 0 && came.size() < 256) came.push_back(i);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) Log("options window: an event could not be read"); }
}
struct Ear { virtual void Events(void* first) { Hear(static_cast<char*>(first)); } int last = -1; };   // as the game's own receivers are laid out: one function, then the number of the last event they had
static Ear ear; using HandOutFn = void (__fastcall*)(void* queue, void* receiver); static HandOutFn handOut = nullptr;
static void AddButton(void* queue, int device, int code, float value, float secs) { reinterpret_cast<void (*)(void*, int, int, int, float, float)>(Exe() + kAddButton)(queue, device, 0, code, value, secs); }

// The pause menu goes the way its movie sends it (0x140b7f6c0, call 0); first its settings are saved, as on the way back out of the page (0x140bbd100). Main thread, where the interface has its input.
static bool pauseAway = false;
// Over the main menu the settings page stays where it was behind the window, with the values it was given. They are given again the way its own "reset to defaults" shows new ones
// (each entry's value, then UpdateList with allowValueOverwrite on): the row that opened the window stands in its middle again, and DLSS and frame generation show what was chosen here.
// Main thread, before the frame's work begins.
static bool rowsOld = false;
static bool RowOf(UINT id, F4RhiMenuRow* r) { bool found = false; g_rowsQuiet = true; for (int page = 0; page < 2 && !found; ++page) for (int i = 0; i < 64 && !found; ++i) { r->size = sizeof *r; if (!IngameRow(i, r, page == 1)) break; found = r->id == id; } g_rowsQuiet = false; return found; }
static double AsNumber(const gamemenu::Value& v) { const UINT t = v.type & 0x8f; return t == 5 ? v.number : t == 4 ? (double)(UINT)v.whole : t == 3 ? (double)(int)v.whole : t == 2 ? (double)(v.whole & 1) : -1; }
static void RefreshRows()
{
    using gamemenu::Value; const auto Member = [](const Value& of, const char* name, Value* v) { return (of.type & 0x8f) >= 8 && of.owner && reinterpret_cast<bool (*)(void*, void*, const char*, Value*, bool)>(Exe() + RVA(0x20a8060))(of.owner, of.object, name, v, (of.type & 0x8f) == 10); };
    __try {
        char* const ui = static_cast<char*>(Global(classic::kUi)); if (!ui) return; const void* const* const name = reinterpret_cast<const void* const* (*)()>(Exe() + kMainName)(); const UINT n = At<UINT>(ui, 0x1a0); void** const menus = n && n < 64 ? At<void**>(ui, 0x190) : nullptr; char* menu = nullptr;
        for (UINT i = 0; menus && i < n; ++i) if (menus[i] && At<const void*>(menus[i], 0x50) == *name) menu = static_cast<char*>(menus[i]); if (!menu || !At<void*>(menu, 0x40)) return;
        Value panel, fader, list, rows; int changed = 0; const bool there = Member(At<Value>(menu, 0x20), "OptionsPanel_mc", &panel) && Member(panel, "Fader_mc", &fader) && Member(fader, "List_mc", &list) && Member(list, "entryList", &rows) && (rows.type & 0x8f) == 9;
        const UINT count = there ? reinterpret_cast<UINT (*)(void*, void*)>(Exe() + RVA(0x20a1e60))(rows.owner, rows.object) : 0;
        for (UINT i = 0; i < count && i < 128; ++i) {
            Value e, id, was; F4RhiMenuRow r; if (!reinterpret_cast<bool (*)(void*, void*, UINT, Value*)>(Exe() + RVA(0x20a5b50))(rows.owner, rows.object, i, &e)) continue;
            if (Member(e, "ID", &id) && AsNumber(id) >= kIngameIdBase && RowOf((UINT)AsNumber(id), &r) && Member(e, "value", &was) && AsNumber(was) != r.value) { gamemenu::Number(e, "value", r.value); ++changed; }
            gamemenu::Release(was); gamemenu::Release(id); gamemenu::Release(e);
        }
        if (changed) { Value yes; yes.type = 2; yes.whole = 1; gamemenu::Set(list, "allowValueOverwrite", yes); reinterpret_cast<bool (*)(void*, void*, Value*, const char*, const Value*, size_t, bool)>(Exe() + RVA(0x20b1d20))(list.owner, list.object, nullptr, "UpdateList", nullptr, 0, (list.type & 0x8f) == 10); yes.whole = 0; gamemenu::Set(list, "allowValueOverwrite", yes); }
        if (there) g_openerMoved = false; Log("options window: the settings page behind it: %s, %u rows, %d shown anew", there ? "found" : "not found", count, changed);
        gamemenu::Release(rows); gamemenu::Release(list); gamemenu::Release(fader); gamemenu::Release(panel);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("options window: the settings page behind it could not be brought up to date"); }
}
static void ClosePause()
{
    __try {
        char* const ui = static_cast<char*>(Global(classic::kUi)); void* const messages = Global(kMessages); if (!ui || !messages) return; const void* const* const name = reinterpret_cast<const void* const* (*)()>(Exe() + kPauseName)(); const UINT n = At<UINT>(ui, 0x1a0); void** const list = n && n < 64 ? At<void**>(ui, 0x190) : nullptr;
        for (UINT i = 0; list && i < n; ++i) if (list[i] && At<const void*>(list[i], 0x50) == *name) { reinterpret_cast<void (*)(void*)>(Exe() + kSaveSettings)(list[i]); reinterpret_cast<void (*)(void*, const void*, int)>(Exe() + kAddMessage)(messages, name, 3); Log("options window: the pause menu is closed, its settings saved"); return; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("options window: the pause menu could not be closed"); }
}

static int testKey[3] = { -1, 0, 0 };   // tests: a key of the keyboard (0) or the pad (2), pressed for a frame through the game's own queue
static void TestKey(int device, int code) { AcquireSRWLockExclusive(&lock); testKey[0] = device; testKey[1] = code; testKey[2] = 2; ReleaseSRWLockExclusive(&lock); }
static void __fastcall HandOut(void* queue, void* receiver)
{
    bool pass = true, pause = false;
    AcquireSRWLockExclusive(&lock);
    if (testKey[0] >= 0) { static UINT64 at = 0; if (at != g_presentIndex) { at = g_presentIndex; AddButton(queue, testKey[0], testKey[1], testKey[2] == 2 ? 1.f : 0.f, testKey[2] == 2 ? 0.f : 0.1f); if (!--testKey[2]) testKey[0] = -1; } }
    handOut(queue, &ear);   // ours first; each event reaches us once
    if (open || holding) {
        if (lettingGo) { lettingGo = false; for (const Held& h : held) if (h.device >= 0 && h.device <= 2) AddButton(queue, h.device, h.code, 0, h.secs); if (stickOut) reinterpret_cast<void (*)(void*, int, int, float, float, int, int)>(Exe() + kAddStick)(queue, 0, 0xb, 0, 0, 0, 0); }
        bool seen = false; for (int i = 0; i < toldCount; ++i) seen = seen || told[i] == receiver;
        if (seen || toldCount == 8) { pass = false; At<UINT>(receiver, 8) = At<UINT>(queue, VER(0xef0, 0x1490)); }   // as 0x141b2d3a0: what has come so far is never told to it
        else told[toldCount++] = receiver;   // once more: it hears that every key is up
        if (holding && !open) { bool down = false; for (const Held& h : held) down = down || (h.device == byDevice && h.code == byCode); if (down && NowMs() - shutAt < 1500) upAt = 0; else if (!upAt) upAt = g_presentIndex + 1; else if (g_presentIndex > upAt) holding = false; came.clear(); }   // up: two presents more, until every receiver has passed over that too
    } else {
        came.clear();
    }
    pause = pauseAway && OnMainThread() && receiver == Global(classic::kUi); if (pause) pauseAway = false;
    ReleaseSRWLockExclusive(&lock);
    if (pause) ClosePause();
    if (pass) handOut(queue, receiver);
}

// ---- open and shut ----
static int state = -1; static bool dead = false;   // state 1: the game's input is ours to take
static bool Ready() { if (state < 0) state = EnvIs("F4RHI_OPTIONS_WINDOW", "2") ? 1 : 0; return state == 1 && !dead; }
static void Start()   // once, at the first present
{
    if (!IngameAsked()) { state = 0; return; }
    if (EnvIs("F4RHI_OPTIONS_WINDOW", "0")) { state = 0; Log("options window: off (F4RHI_OPTIONS_WINDOW=0): all rows stand in Settings > Display"); return; } if (EnvIs("F4RHI_OPTIONS_WINDOW", "2")) { state = 1; return; }
    state = 0; if (!GameKnown()) return;
    static const unsigned char first[] = { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20 }, add[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10 }, save[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x40 };
    static const unsigned char add2[] = { 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18 }, save2[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10 };   // 1.11.240
    if (memcmp(Exe() + kAddButton, VER(add, add2), sizeof add) || memcmp(Exe() + kSaveSettings, VER(save, save2), sizeof save)) { Log("options window: not the executable that was expected: no window, all rows stand in Settings > Display"); return; }
    if (detour::Entry("the options window: the game's input", kHandOut, first, sizeof first, reinterpret_cast<void*>(HandOut), reinterpret_cast<void**>(&handOut))) { state = 1; Log("options window: ready: Settings > Display > Ray tracing options, or F10 in play"); }
}
enum { kNowhere, kMainMenu, kPauseMenu, kPlay };
static int WhereWeAre()
{
    if (!handOut) return kMainMenu;   // (an offline test)
    __try { if (classic::MenuNamed(kLoadingName)) return kNowhere; if (classic::MenuNamed(kMainName)) return kMainMenu; char* const p = static_cast<char*>(Global(classic::kPlayer)); const bool world = p && At<void*>(p, 0xb8); if (classic::MenuNamed(kPauseName)) return world ? kPauseMenu : kNowhere; return world && !classic::MenuOpen() ? kPlay : kNowhere; } __except (EXCEPTION_EXECUTE_HANDLER) { return kNowhere; }
}
struct Hit { RECT r; int kind, at, choice; }; static std::vector<Hit> hits;   // what the mouse can point at. kind 0 a page, 1 a row, 2 one of its choices, 3 its slider, 4 reset, 5 close
static int tab = 0, row = 0; static bool grassAsked = false, dirty = true, world = false, frozen = false, byPad = false, arrow = false; static int resetAsked = -1; static float mx = 0, my = 0;
static void Get(const char* name, char* v, size_t n) { if (!f4opt::Get(f4opt::IndexOf(name), v, n)) v[0] = 0; }
static bool drag = false; static Hit dragged;   // a slider held by the mouse
static bool Open(bool row_)
{
    if (!Ready() || open) return false; const int at = WhereWeAre(); if (at == kNowhere) { Log("options window: not here (a menu of the game's or a loading screen is up)"); return false; }
    Arrange(); world = at != kMainMenu; rowsOld = !world; if (row_) { tab = 0; row = 0; } dirty = true; resetAsked = -1; arrow = false;
    AcquireSRWLockExclusive(&lock); open = true; holding = false; lettingGo = true; toldCount = 0; came.clear(); drag = false; hits.clear(); pauseAway = at == kPauseMenu; ReleaseSRWLockExclusive(&lock);
    Log("options window: opened from %s", at == kPlay ? "play" : at == kPauseMenu ? "the pause menu" : "the main menu"); return true;
}
static void Shut(int device, int code)
{
    AcquireSRWLockExclusive(&lock); open = false; holding = true; byDevice = device; byCode = code; shutAt = NowMs(); upAt = 0;
    rowsOld = !world;
    ReleaseSRWLockExclusive(&lock);
    F4RHI_OptionsFlush(); Log("options window: closed");
}
// At the very start of a frame of the game's (Main::OnIdle), before it asks whether time runs: the same flag as its console's "tfc 1" sets.
static void FrameStart()
{
    if (state != 1 || !handOut) return; if (rowsOld) { rowsOld = false; RefreshRows(); } if (!open && !frozen) return;
    __try { char* const m = static_cast<char*>(Global(kMain)); if (!m) return; bool& stopped = At<bool>(m, 0x2a); const bool still = open && world && !fargrass::Busy(); if (still && !stopped) { stopped = true; frozen = true; } else if (!still && frozen) { stopped = false; frozen = false; } } __except (EXCEPTION_EXECUTE_HANDLER) { frozen = false; }
}

// ---- the picture ----
enum { kW = 1500, kH = 1690 };   // at 2160 lines
static float s = 1; static int W = 0, H = 0, X = 0, Y = 0; static HDC dc = nullptr; static HBITMAP bitmap = nullptr; static UINT* px = nullptr; static HFONT fTitle, fTab, fHead, fRow, fBold, fText;
enum : COLORREF { cBack = RGB(13, 17, 15), cBox = RGB(20, 26, 23), cEdge = RGB(74, 102, 82), cText = RGB(226, 232, 226), cDim = RGB(156, 168, 158), cOff = RGB(98, 108, 101), cGreen = RGB(122, 214, 140), cSel = RGB(28, 50, 36), cSeg = RGB(33, 42, 37), cDark = RGB(8, 16, 10), cAmber = RGB(255, 196, 92) };
static int S(double v) { return (int)(v * s + 0.5); }
static RECT Box(int x, int y, int w, int h) { return { x, y, x + w, y + h }; }
static void Fill(const RECT& r, COLORREF c) { SetBkColor(dc, c); ExtTextOutA(dc, 0, 0, ETO_OPAQUE, &r, nullptr, 0, nullptr); }
static void Put(HFONT f, COLORREF c, RECT r, const char* t, UINT how = 0) { SelectObject(dc, f); SetTextColor(dc, c); SetBkMode(dc, TRANSPARENT); DrawTextA(dc, t, -1, &r, how | DT_NOPREFIX | ((how & DT_WORDBREAK) ? 0u : (UINT)(DT_SINGLELINE | DT_VCENTER))); }
static int Wide(HFONT f, const char* t) { SelectObject(dc, f); SIZE z = {}; GetTextExtentPoint32A(dc, t, (int)strlen(t), &z); return z.cx; }
static HFONT Font(double h, int weight) { return CreateFontA(-S(h), 0, 0, 0, weight, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, 0, "Segoe UI"); }
static bool Fit(int w, int h)   // the window's size and place in a picture of w x h; under the frame counter where that is on
{
    char c[64]; const DWORD n = f4opt::Env("F4RHI_COUNTER", c, sizeof c); const bool counter = n && (n >= sizeof c || strcmp(c, "0")); float want = h / 2160.f; const int top = counter ? 314 : (int)(185 * want), room = h - top - (int)(24 * want); if (want * kH > room) want = (float)room / kH; if (want * kW > w * 0.6f) want = w * 0.6f / kW; if (want < 0.25f) return false;
    X = (int)(60 * h / 2160.f); if (Y != top) { Y = top; dirty = true; } if (px && fabsf(want - s) < 0.001f) return true;
    s = want; W = S(kW); H = S(kH); dirty = true; if (!dc) dc = CreateCompatibleDC(nullptr); BITMAPINFO b = {}; b.bmiHeader = { sizeof b.bmiHeader, W, -H, 1, 32 }; UINT* bits = nullptr; HBITMAP m = CreateDIBSection(dc, &b, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0); if (!dc || !m || !bits) { dead = true; return false; }
    SelectObject(dc, m); if (bitmap) DeleteObject(bitmap); bitmap = m; px = bits; for (HFONT* f : { &fTitle, &fTab, &fHead, &fRow, &fBold, &fText }) if (*f) DeleteObject(*f);
    fTitle = Font(46, FW_SEMIBOLD); fTab = Font(32, FW_SEMIBOLD); fHead = Font(27, FW_SEMIBOLD); fRow = Font(34, FW_NORMAL); fBold = Font(34, FW_SEMIBOLD); fText = Font(29, FW_NORMAL); return true;
}
static void Frame_(const RECT& r, COLORREF c, int n) { Fill({ r.left, r.top, r.right, r.top + n }, c); Fill({ r.left, r.bottom - n, r.right, r.bottom }, c); Fill({ r.left, r.top, r.left + n, r.bottom }, c); Fill({ r.right - n, r.top, r.right, r.bottom }, c); }
static int Inset(const RECT& r) { const int i = (r.bottom - r.top - S(40)) / 2; return i > S(8) ? S(8) : i > S(1) ? i : S(1); }   // above and below a button: none to spare on a page full of rows
static void Control(const Line& l, int at, const RECT& r, bool live)   // the right-hand side of a row: its choices side by side, or a slider with its number
{
    F4RhiOptionInfo in = {}; in.size = sizeof in; f4opt::Info(l.option, &in); const IngameShape sh = IngameShapeOf(l.option, in); char v[f4opt::VALUE]; Value(l.option, v, sizeof v); const int right = W - S(40), my_ = (r.top + r.bottom) / 2;
    if (sh.movieType == 0) {
        const RECT number = { right - S(130), r.top, right, r.bottom }; Put(fRow, live ? cText : cOff, number, v[0] ? v : "-", DT_RIGHT); const RECT track = Box(right - S(140 + 440), my_ - S(4), S(440), S(8)); double x = sh.hi > sh.lo ? (atof(v) - sh.lo) / (sh.hi - sh.lo) : 0; x = x < 0 || !v[0] ? 0 : x > 1 ? 1 : x; const int k = track.left + (int)(x * (track.right - track.left));
        Fill(track, cSeg); Fill({ track.left, track.top, k, track.bottom }, live ? cGreen : cOff); Fill({ k - S(8), my_ - S(18), k + S(8), my_ + S(18) }, live ? cText : cOff); hits.push_back({ { track.left, r.top, track.right, r.bottom }, 3, at, 0 }); return; }
    char name[8][40]; int n = 0, wide = 0, w[8], pad = S(40); if (sh.movieType == 2) { strcpy_s(name[0], "Off"); strcpy_s(name[1], "On"); n = 2; } else for (size_t len; n < 8; ++n) { const char* p = IngamePart(sh.names, n, &len); if (!p) break; strncpy_s(name[n], p, len < 39 ? len : 39); }
    for (int i = 0; i < n; ++i) wide += w[i] = Wide(fText, name[i]); if (wide + n * pad > S(800)) pad = (S(800) - wide) / n; const int now = sh.movieType == 2 ? (v[0] && strcmp(v, "0") ? 1 : 0) : Choice(sh, in.type == f4opt::SLIDER, v); int x = right - wide - n * pad - (n - 1) * S(4);
    for (int i = 0; i < n; ++i) { const RECT b = { x, r.top + Inset(r), x + w[i] + pad, r.bottom - Inset(r) }; Fill(b, i != now ? cSeg : live ? cGreen : cOff); Put(fText, i != now ? (live ? cText : cOff) : cDark, b, name[i], DT_CENTER); hits.push_back({ b, 2, at, i }); x = b.right + S(4); }
}
static void GrassRow(int at, const RECT& r)   // the button's row: what is there, and the button
{
    FILETIME when; const UINT64 size = fargrass::FileSize(&when); char t[96] = "Not built"; if (size) { FILETIME here; SYSTEMTIME d; FileTimeToLocalFileTime(&when, &here); FileTimeToSystemTime(&here, &d); sprintf_s(t, "Built %04d-%02d-%02d", d.wYear, d.wMonth, d.wDay); }
    const char* const name = grassAsked ? "Press again to start" : size ? "Rebuild" : "Build"; const int w = Wide(fText, name) + S(48), right = W - S(40); const RECT b = { right - w, r.top + Inset(r), right, r.bottom - Inset(r) };
    Put(fText, cDim, { S(48) + Wide(at == row ? fBold : fRow, "Grass file") + S(18), r.top + S(3), W, r.bottom }, t); Fill(b, grassAsked ? cAmber : cGreen); Put(fText, cDark, b, name, DT_CENTER); hits.push_back({ b, 6, at, 0 });
}
enum { kJobH = 470 };
static void DrawJob()   // the panel while the grass file is built, and its result, at the top of the bitmap
{
    char title[64], line[128], text[400], foot[96]; const double part = fargrass::JobWords(byPad, title, line, text, foot); const int h = S(kJobH); const RECT all = { 0, 0, W, h }; hits.clear(); Fill({ 0, 0, W, H }, cBack); Frame_(all, cEdge, S(3) > 1 ? S(3) : 1);
    Put(fTitle, cText, Box(S(56), S(30), W - S(112), S(70)), title); int y = S(124);
    if (part >= 0) { Put(fBold, cGreen, Box(S(56), y, W - S(112), S(50)), line); const RECT bar = Box(S(56), y + S(64), W - S(112), S(26)); Fill(bar, cSeg); Fill({ bar.left, bar.top, bar.left + (int)((bar.right - bar.left) * (part > 1 ? 1 : part)), bar.bottom }, cGreen); y += S(120); }
    Put(fText, cText, Box(S(56), y, W - S(112), S(150)), text, DT_WORDBREAK); Put(fText, fargrass::job.asked ? cAmber : cDim, Box(S(56), h - S(70), W - S(112), S(44)), foot, DT_RIGHT); GdiFlush();
}
static void Draw()
{
    if (fargrass::Busy()) { DrawJob(); return; } hits.clear(); const std::vector<Line>& page = lines[tab]; const int n = (int)page.size(); const RECT all = { 0, 0, W, H }; Fill(all, cBack); Frame_(all, cEdge, S(3) > 1 ? S(3) : 1);
    Put(fTitle, cText, Box(S(48), S(22), S(1000), S(70)), "Ray tracing options"); Put(fHead, cDim, Box(S(48) + Wide(fTitle, "Ray tracing options") + S(28), S(34), S(500), S(56)), F4RHI_VERSION); Put(fText, cDim, Box(W - S(748), S(22), S(700), S(70)), world ? "The world stands still" : "", DT_RIGHT);
    int x = S(48); for (int i = 0; i < kTabCount; ++i) { const int w = Wide(fTab, kTabs[i]) + S(44); const RECT b = Box(x, S(106), w, S(64)); Fill(b, i == tab ? cGreen : cSeg); Put(fTab, i == tab ? cDark : cText, b, kTabs[i], DT_CENTER); hits.push_back({ b, 0, i, 0 }); x += w + S(6); } Fill(Box(S(48), S(170), W - S(96), S(3)), cGreen);
    int heads = 0; for (int i = 0; i < n; ++i) heads += !i || strcmp(page[i].head, page[i - 1].head); const int room = S(884); int rh = S(64), hh = S(58); if (n * rh + heads * hh > room) { rh = room * 64 / (n * 64 + heads * 58); hh = rh * 58 / 64; } int y = S(186);
    for (int i = 0; i < n; ++i) {
        const Line& l = page[i]; if (!i || strcmp(l.head, page[i - 1].head)) { Put(fHead, cGreen, Box(S(48), y + S(8), S(1200), hh - S(8)), l.head); y += hh; }
        if (l.option < 0) { const RECT r = { S(24), y, W - S(24), y + rh }; if (i == row) { Fill(r, cSel); Fill({ r.left, r.top, r.left + S(6), r.bottom }, cGreen); } hits.push_back({ r, 1, i, 0 }); Put(i == row ? fBold : fRow, cText, { S(48), r.top, W, r.bottom }, "Grass file"); GrassRow(i, r); y += rh; continue; }
        F4RhiOptionInfo in = {}; in.size = sizeof in; f4opt::Info(l.option, &in); const bool live = Holds(l.needs, nullptr, 0), waits = Waits(l.option); const RECT r = { S(24), y, W - S(24), y + rh }; const char* label = IngameShapeOf(l.option, in).label;
        if (i == row) { Fill(r, cSel); Fill({ r.left, r.top, r.left + S(6), r.bottom }, cGreen); } hits.push_back({ r, 1, i, 0 });
        const int lx = S(48 + 40 * l.depth); Put(i == row ? fBold : fRow, live ? cText : cOff, { lx, r.top, W, r.bottom }, label);
        if (in.cls == f4opt::RESTART) Put(fText, waits ? cAmber : cDim, { lx + Wide(i == row ? fBold : fRow, label) + S(18), r.top + S(3), W, r.bottom }, waits ? "after a restart" : "restart"); Control(l, i, r, live); y += rh;
    }
    // what the chosen row does
    const RECT box = Box(S(24), S(1086), W - S(48), S(436)); Fill(box, cBox); const int bx = S(48), bw = W - S(96);
    if (row < n && page[row].option < 0) {
        Put(fBold, cText, Box(bx, box.top + S(14), bw, S(48)), "Grass file");
        Put(fText, cText, Box(bx, box.top + S(68), bw, S(240)), "Records the grass of the whole Commonwealth for \"Grass distance\". The game goes to the main menu, travels across the map by itself and returns to the main menu. This takes about 10 minutes and about 220 MB of disk space. No saves are made. Build it again after installing a mod that changes the grass or the landscape.", DT_WORDBREAK);
        Put(fText, world ? cAmber : cDim, Box(bx, box.top + S(324), bw, S(40)), world ? "Save your game first. Progress since your last save will be lost." : "It can be cancelled at any time. A cancelled build starts again from the beginning.");
    } else if (row < n) {
        const Line& l = page[row]; F4RhiOptionInfo in = {}; in.size = sizeof in; f4opt::Info(l.option, &in); char t[256], d[48], miss[160] = ""; NameOf(l.option, in.builtin, d, sizeof d); Put(fBold, cText, Box(bx, box.top + S(14), bw, S(48)), IngameShapeOf(l.option, in).label); sprintf_s(t, "Default: %s", in.builtin[0] ? d : "the game's own"); Put(fText, cDim, Box(bx, box.top + S(14), bw, S(48)), t, DT_RIGHT);
        Put(fText, cText, Box(bx, box.top + S(68), bw, S(160)), in.description, DT_WORDBREAK); sprintf_s(t, "Cost: %s", l.cost); Put(fText, cDim, Box(bx, box.top + S(236), bw, S(80)), t, DT_WORDBREAK);
        char metal[8]; Get("F4RHI_METAL", metal, sizeof metal); char value[f4opt::VALUE]; Value(l.option, value, sizeof value); if (!strcmp(in.name, "F4RHI_RTREFLECT") && !_stricmp(value, "metal") && strcmp(metal, "1")) strcpy_s(miss, "The choice Metal needs \"Metal surfaces\", which is off."); if (!strcmp(in.name, "F4RHI_GRASS_FAR") && !fargrass::FileSize()) strcpy_s(miss, "Requires the grass file. Build it with the row \"Grass file\"."); if (!strcmp(in.name, "F4RHI_DLSS_RR")) strcpy_s(miss, cards::whyRr); if (!strcmp(in.name, "F4RHI_RAYREGEN")) { strcpy_s(miss, cards::whyRg); if (!miss[0] && strcmp(value, "0")) if (const char* why = RayRegenWhyNot()) strcpy_s(miss, why); }
        const bool live = Holds(l.needs, miss[0] ? nullptr : miss, sizeof miss); const char* note = !live || miss[0] ? miss : Waits(l.option) ? "Changed. It takes effect when the game is started again." : in.envSet ? "The start file of the game sets this too, and wins at the next start." : in.cls == f4opt::RESTART ? "Takes effect when the game is started again." : "Takes effect at once."; Put(fText, live && !miss[0] && !Waits(l.option) ? cDim : cAmber, Box(bx, box.top + S(324), bw, S(40)), note);
    } else Put(fText, cText, Box(bx, box.top + S(20), bw, S(200)), row == n ? (tab == kTabCount - 1 ? "Puts every row of this page back to its default, except the fields of view." : "Puts every row of this page back to its default.") : world ? "Back to the game. Everything is saved." : "Back to the menu. Everything is saved.", DT_WORDBREAK);
    if (row < n && page[row].option >= 0) Put(fHead, cDim, Box(bx, box.bottom - S(54), bw, S(40)), "Measured at 3840 x 2160 on an RTX 5090, where a frame takes 7 to 8 ms, unless it says otherwise.");
    // the bottom line
    char t[96]; const int w = Waiting(); if (w) sprintf_s(t, w == 1 ? "1 change waits for a restart" : "%d changes wait for a restart", w); else strcpy_s(t, "Changes are saved as you make them"); Put(fRow, w ? cAmber : cDim, Box(S(48), S(1540), S(800), S(64)), t);
    const char* const reset = resetAsked == tab ? "Once more to reset" : "Reset this page"; const int cw = Wide(fBold, "Close") + S(64), rw = Wide(fBold, "Once more to reset") + S(64); const RECT c = Box(W - S(40) - cw, S(1540), cw, S(64)), rs = Box(c.left - S(16) - rw, S(1540), rw, S(64));
    Fill(rs, row == n ? cSel : cSeg); if (row == n) Frame_(rs, cGreen, S(3)); Put(fBold, resetAsked == tab ? cAmber : cText, rs, reset, DT_CENTER); hits.push_back({ rs, 4, n, 0 }); Fill(c, row == n + 1 ? cSel : cSeg); if (row == n + 1) Frame_(c, cGreen, S(3)); Put(fBold, cText, c, "Close", DT_CENTER); hits.push_back({ c, 5, n + 1, 0 });
    Put(fHead, cDim, Box(S(48), S(1622), W - S(96), S(48)), byPad ? "Stick: choose and change     A: next value     LB, RB: page     X: reset this page     B: close" : "Mouse or arrow keys: choose, change      Enter: next value      Tab: next page      F10 or Esc: close"); GdiFlush();
}

// ---- doing it ----
static void Change(const Line& l, double to) { if (!Holds(l.needs, nullptr, 0)) return; F4RHI_OptionsMenuChange(kIngameIdBase + (unsigned)l.option, to); dirty = true; }
static void GrassButton() { dirty = true; if (!grassAsked) { grassAsked = true; return; } grassAsked = false; Log("options window: the grass file is to be built, asked for from %s", world ? "play" : "the main menu"); arrow = drag = false; fargrass::JobStart(); world = false; }   // (it ends at the main menu)
static void Step(int way, bool round)   // the chosen row's value one step on; round: from the last choice to the first
{
    const Line& l = lines[tab][row]; if (l.option < 0) { if (round) GrassButton(); return; } F4RhiOptionInfo in = {}; in.size = sizeof in; f4opt::Info(l.option, &in); const IngameShape sh = IngameShapeOf(l.option, in); char v[f4opt::VALUE]; Value(l.option, v, sizeof v);
    if (sh.movieType == 2) { const bool on = v[0] && strcmp(v, "0"); if (round || on != (way > 0)) Change(l, on ? 0 : 1); return; }
    if (sh.movieType == 1) { int n = 0; size_t len; while (n < 8 && IngamePart(sh.values, n, &len)) ++n; const int now = Choice(sh, in.type == f4opt::SLIDER, v); int to = now < 0 ? 0 : now + way; if (round && to >= n) to = 0; if (to >= 0 && to < n && to != now) Change(l, to); return; }
    if (round) return; const double x = ((v[0] ? atof(v) : sh.lo) + way * sh.step - sh.lo) / (sh.hi - sh.lo); Change(l, x < 0 ? 0 : x > 1 ? 1 : x);
}
static void Reset()
{
    if (resetAsked != tab) { resetAsked = tab; dirty = true; return; } resetAsked = -1; dirty = true; int n = 0;
    for (const Line& l : lines[tab]) { if (l.option < 0) continue; F4RhiOptionInfo in = {}; in.size = sizeof in; char v[f4opt::VALUE]; if (!f4opt::Info(l.option, &in) || !in.builtin[0] || !f4opt::Get(l.option, v, sizeof v) || !_stricmp(v, in.builtin) || (in.type == f4opt::SLIDER && atof(v) == atof(in.builtin))) continue; f4opt::Apply() = OptionApply; if (f4opt::Set(l.option, in.builtin, false)) ++n; }
    if (n) g_optionsSaveAt.store(GetTickCount64() + 1000, std::memory_order_relaxed); Log("options window: page \"%s\" reset: %d options changed", kTabs[tab], n);
}
static void Page(int to) { grassAsked = false; tab = (to + kTabCount) % kTabCount; row = 0; resetAsked = -1; dirty = true; drag = false; hits.clear(); }   // (what was under the mouse is not there any more)
enum { aNone, aUp, aDown, aLeft, aRight, aPress, aBack, aPrev, aNext, aReset };
static int Meaning(int device, int code)
{
    if (device == 2) switch (code) { case 1: return aUp; case 2: return aDown; case 4: return aLeft; case 8: return aRight; case 0x1000: return aPress; case 0x2000: return aBack; case 0x100: return aPrev; case 0x200: return aNext; case 0x4000: return aReset; }
    if (device == 0) switch (code) { case VK_UP: case 'W': return aUp; case VK_DOWN: case 'S': return aDown; case VK_LEFT: case 'A': return aLeft; case VK_RIGHT: case 'D': return aRight; case VK_RETURN: case VK_SPACE: case 'E': return aPress; case VK_ESCAPE: return aBack; case VK_PRIOR: return aPrev; case VK_NEXT: case VK_TAB: return aNext; case 'R': return aReset; }
    return aNone;
}
static void Do(int a, int device, int code)
{
    const int n = (int)lines[tab].size(); if (a != aReset && !(a == aPress && row == n) && resetAsked >= 0) { resetAsked = -1; dirty = true; } if (grassAsked && a != aPress) { grassAsked = false; dirty = true; }
    switch (a) {
    case aUp: if (row > 0) row = row > n ? n - 1 : row - 1; dirty = true; break;
    case aDown: if (row < n) ++row; dirty = true; break;
    case aLeft: if (row < n) Step(-1, false); else row = n; dirty = true; break;
    case aRight: if (row < n) Step(1, false); else row = n + 1; dirty = true; break;
    case aPress: if (row < n) Step(1, true); else if (row == n) Reset(); else Shut(device, code); dirty = true; break;
    case aBack: Shut(device, code); break;
    case aPrev: Page(tab - 1); break; case aNext: Page(tab + 1); break; case aReset: Reset(); break;
    }
}
static const Hit* Under(int x, int y) { const Hit* found = nullptr; for (const Hit& h : hits) if (x >= h.r.left && x < h.r.right && y >= h.r.top && y < h.r.bottom) found = &h; return found; }   // (the last is the one on top)
static void Slide(const Hit& h) { const double x = (double)(mx - h.r.left) / (h.r.right - h.r.left); Change(lines[tab][h.at], x < 0 ? 0 : x > 1 ? 1 : x); }
static void Act(const std::vector<In>& list, double now)
{
    static int repDevice = -1, repCode = 0, stick = 0; static double repAt = 0; if (!open) return;
    if (fargrass::Busy()) {   // nothing but "cancel" and, at the end, "close"
        for (const In& i : list) { if (i.kind) continue; const int a = i.device == 1 ? (i.code == 0 && fargrass::job.phase == fargrass::Job::kDone ? aPress : aNone) : Meaning(i.device, i.code); if (i.device == 0 || i.device == 2) byPad = i.device == 2; if (a != aBack && a != aPress) continue; fargrass::JobKey(a == aBack); dirty = true; if (!fargrass::Busy()) { Shut(i.device, i.code); return; } } return;
    }
    for (const In& i : list) {
        if (!open) return; if (i.kind <= 2 && i.device == 2 && !byPad) { byPad = true; dirty = true; } if ((i.kind == 0 && i.device == 0) || i.kind == 3) if (byPad) { byPad = false; dirty = true; }
        if (i.kind == 3) { if (!arrow && !mx && !my) { mx = W * 0.5f; my = H * 0.4f; } arrow = true; mx += i.x; my += i.y; mx = mx < 0 ? 0 : mx > W - 2 ? (float)(W - 2) : mx; my = my < 0 ? 0 : my > H - 2 ? (float)(H - 2) : my; if (drag) { Slide(dragged); continue; } if (const Hit* h = Under((int)mx, (int)my)) if (h->kind && h->at != row) { row = h->at; dirty = true; } continue; }
        if (i.kind == 4) { const Hit* h = Under((int)mx, (int)my); if (arrow && h && h->kind == 3) Step(i.x > 0 ? 1 : -1, false); continue; }
        if (i.kind == 5) { const int a = i.code == 1 ? aUp : i.code == 2 ? aRight : i.code == 3 ? aDown : i.code == 4 ? aLeft : aNone; if (i.code != stick) { stick = i.code; repAt = now + 400; if (a) { if (!byPad) byPad = dirty = true; arrow = false; Do(a, 2, 0); } } else if (a && now >= repAt) { repAt = now + 80; Do(a, 2, 0); } continue; }
        if (i.device == 1) {
            if (i.code == 0 && i.kind == 2) drag = false; if (i.code != 0 || i.kind != 0) continue; const Hit* h = Under((int)mx, (int)my); if (!arrow || !h) continue; const Hit at = *h; if (at.kind != 4 && resetAsked >= 0) { resetAsked = -1; dirty = true; } if (at.kind != 6 && grassAsked) { grassAsked = false; dirty = true; } if (at.kind == 6) { row = at.at; GrassButton(); if (fargrass::Busy()) return; continue; }
            if (at.kind == 0) { if (at.at != tab) Page(at.at); } else if (at.kind == 2) Change(lines[tab][at.at], at.choice); else if (at.kind == 3) { drag = true; dragged = at; Slide(at); } else if (at.kind == 4) Reset(); else if (at.kind == 5) Shut(1, 0); continue; }
        const int a = Meaning(i.device, i.code); if (!a) continue;
        if (i.kind == 0) { repDevice = i.device; repCode = i.code; repAt = now + 400; arrow = false; Do(a, i.device, i.code); } else if (i.kind == 1 && a <= aRight && repDevice == i.device && repCode == i.code && now >= repAt) { repAt = now + 80; Do(a, i.device, i.code); }
    }
}

// ---- onto the screen ----
static std::vector<UINT> shown_; static ComPtr<ID3D11Texture2D> tex, tip; static ComPtr<ID3D11Device> of; static DXGI_FORMAT as = DXGI_FORMAT_UNKNOWN;
static USHORT half[256];
static void Convert(int kind, const UINT* from, int n, void* to)   // as the counter does (camera/path.inl): the back buffer holds the same signal values in every format
{
    if (kind == 4) { UINT64* o = static_cast<UINT64*>(to); for (int i = 0; i < n; ++i) { const UINT c = from[i]; o[i] = 0x3c00ull << 48 | (UINT64)half[c & 255] << 32 | (UINT64)half[c >> 8 & 255] << 16 | half[c >> 16 & 255]; } return; }
    UINT* o = static_cast<UINT*>(to); for (int i = 0; i < n; ++i) { const UINT c = from[i], r = c >> 16 & 255, g_ = c >> 8 & 255, b = c & 255; o[i] = kind == 1 ? 0xff000000u | b << 16 | g_ << 8 | r : kind == 3 ? 0xff000000u | c : 0xc0000000u | (b * 1023 / 255) << 20 | (g_ * 1023 / 255) << 10 | r * 1023 / 255; }
}
enum { kTipW = 32, kTipH = 48 };
static bool InArrow(int x, int y, bool* edge)   // the mouse arrow, drawn by rule: a slanted triangle with a black edge
{
    const auto in = [](int a, int b) { return a >= 0 && b >= 0 && b < 34 && a <= b * 0.68f && a <= (34 - b) * 1.9f; }; *edge = !(in(x - 2, y) && in(x + 2, y) && in(x, y - 2) && in(x, y + 2)); return in(x, y);
}
static void Give(const game::RendererData* rd)
{
    ComPtr<ID3D11Texture2D> bb; if (!rd || !rd->renderWindow[0].swapChain || FAILED(rd->renderWindow[0].swapChain->GetBuffer(0, IID_PPV_ARGS(&bb)))) return; D3D11_TEXTURE2D_DESC d; bb->GetDesc(&d); if (!Fit((int)d.Width, (int)d.Height)) return; const bool job = fargrass::Busy(); const int ph = job ? S(kJobH) : H, ox = job ? ((int)d.Width - W) / 2 : X, oy = job ? ((int)d.Height - ph) / 2 : Y; if (ox < 0 || oy < 0 || ox + W > (int)d.Width || oy + ph > (int)d.Height) return;
    const int kind = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? 1 : d.Format == DXGI_FORMAT_R10G10B10A2_UNORM ? 2 : d.Format == DXGI_FORMAT_B8G8R8A8_UNORM ? 3 : d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 4 : 0;
    ComPtr<ID3D11Device> dev; bb->GetDevice(&dev); ComPtr<ID3D11DeviceContext> cx; if (dev) dev->GetImmediateContext(&cx); if (!kind || !cx) { dead = true; Log("options window: the picture's format is %d: the window cannot be drawn; the rows stand in Settings > Display again", (int)d.Format); Shut(-1, 0); return; }
    if (kind == 4 && !half[255]) for (int i = 1; i < 256; ++i) { int e; const float m = frexpf(i / 255.0f, &e); half[i] = (USHORT)(((e + 14) << 10) + (int)((m * 2 - 1) * 1024 + 0.5f)); }
    static int tw = 0, th = 0; const UINT bytes = kind == 4 ? 8 : 4;
    if (!tex || of != dev || as != d.Format || tw != W || th != H) { of = dev; as = d.Format; tw = W; th = H; D3D11_TEXTURE2D_DESC t = {}; t.Width = (UINT)W; t.Height = (UINT)H; t.MipLevels = t.ArraySize = 1; t.Format = d.Format; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_DEFAULT; t.BindFlags = D3D11_BIND_SHADER_RESOURCE; tex.Reset(); tip.Reset(); HRESULT hr = dev->CreateTexture2D(&t, nullptr, &tex); t.Width = kTipW; t.Height = kTipH; if (SUCCEEDED(hr)) hr = dev->CreateTexture2D(&t, nullptr, &tip); if (FAILED(hr)) { dead = true; Log("options window: no texture (0x%08lx)", hr); Shut(-1, 0); return; } shown_.clear(); dirty = true; }
    if (dirty) {   // drawn anew, then only the lines that came out different are sent, in strips of at most 128
        dirty = false; const double t0 = NowMs(); Draw(); const bool first = shown_.empty(); if (first) shown_.resize((size_t)W * H); static std::vector<unsigned char> strip; int sent = 0;
        const auto same = [&](int y) { return !first && !memcmp(px + (size_t)y * W, shown_.data() + (size_t)y * W, (size_t)W * 4); };
        for (int y = 0; y < H; ) { if (same(y)) { ++y; continue; } int e = y + 1; while (e < H && e - y < 128 && !same(e)) ++e; const int rows = e - y; strip.resize((size_t)W * rows * bytes); Convert(kind, px + (size_t)y * W, W * rows, strip.data()); const D3D11_BOX part = { 0, (UINT)y, 0, (UINT)W, (UINT)e, 1 }; cx->UpdateSubresource(tex.Get(), 0, &part, strip.data(), (UINT)W * bytes, 0); memcpy(shown_.data() + (size_t)y * W, px + (size_t)y * W, (size_t)W * rows * 4); sent += rows; y = e; }
        static int said = 0; if (said++ < 5) Log("options window: drawn in %.1f ms, %d of %d lines new", NowMs() - t0, sent, H);
    }
    { const D3D11_BOX whole = { 0, 0, 0, (UINT)W, (UINT)ph, 1 }; cx->CopySubresourceRegion(bb.Get(), 0, (UINT)ox, (UINT)oy, 0, tex.Get(), 0, &whole); }
    if (!arrow || job) return; static UINT mark[kTipW * kTipH]; static UINT64 wide[kTipW * kTipH]; const int ax = (int)mx, ay = (int)my, w = ax + kTipW > W ? W - ax : (int)kTipW, h = ay + kTipH > H ? H - ay : (int)kTipH; if (w < 1 || h < 1) return;
    for (int y = 0; y < kTipH; ++y) for (int x = 0; x < kTipW; ++x) { bool edge; const bool in = InArrow(x, y, &edge); mark[y * kTipW + x] = in ? (edge ? 0x000000u : 0xf0f5f0u) : x < w && y < h ? px[(size_t)(ay + y) * W + ax + x] & 0xffffffu : 0u; }
    Convert(kind, mark, kTipW * kTipH, wide); cx->UpdateSubresource(tip.Get(), 0, nullptr, wide, kTipW * bytes, 0); const D3D11_BOX part = { 0, 0, 0, (UINT)w, (UINT)h, 1 }; cx->CopySubresourceRegion(bb.Get(), 0, (UINT)(X + ax), (UINT)(Y + ay), 0, tip.Get(), 0, &part);
}
static void Frame(const game::RendererData* rd)   // every frame of the main thread, over the finished picture and the frame counter
{
    static SRWLOCK one = SRWLOCK_INIT; if (state != 1 || dead) return; const bool job = fargrass::Busy(), main_ = OnMainThread(); if (!main_ && !(job && open)) return; if (!TryAcquireSRWLockExclusive(&one)) return; struct Free { ~Free() { ReleaseSRWLockExclusive(&one); } } release;
    if (job) { static ULONGLONG at = 0; const ULONGLONG t = GetTickCount64(); if (t - at > 250) { at = t; dirty = true; } } if (!main_) { Give(rd); return; }   // the loading screens are drawn by a thread of their own: the panel stays up over them
    if (!g_background) { static bool was = false; const bool down = (GetAsyncKeyState(VK_F10) & 0x8000) && GetForegroundWindow() == g_gameWindow; if (down && !was && !job) { if (open) Shut(-1, 0); else Open(false); } was = down; }
    if (!open) { if (tex && !holding) { tex.Reset(); tip.Reset(); shown_.clear(); shown_.shrink_to_fit(); } return; }
    std::vector<In> list; AcquireSRWLockExclusive(&lock); list.swap(came); ReleaseSRWLockExclusive(&lock); Act(list, NowMs()); if (open) Give(rd);
}
// "options open | page N | row N | shut | press DEVICE CODE | mouse X Y (a click there) | picture FILE [WIDTH HEIGHT]", and "card MAKER [ANSWER]" (cards.inl Ask), open or not (tests; in the console list, and without the game through F4RHI_OptionsWindowTest)
static bool Console(const char* c)
{
    int a = 0, b = 0; float x = 0, y = 0; char file[260] = ""; if (!strcmp(c, "open")) return Open(false); if (!strcmp(c, "shut")) { if (open) Shut(-1, 0); return true; }
    if (!strncmp(c, "card", 4) && (!c[4] || c[4] == ' ')) { cards::Ask(c[4] ? c + 5 : nullptr); for (std::vector<Line>& l : lines) l.clear(); Arrange(); Page(tab); return true; } if (!open) return false;
    if (sscanf_s(c, "page %d", &a) == 1 && a >= 0 && a < kTabCount) { Page(a); return true; } if (sscanf_s(c, "row %d", &a) == 1 && a >= 0 && a <= (int)lines[tab].size() + 1) { row = a; dirty = true; return true; }
    if (sscanf_s(c, "press %d %x", &a, &b) == 2) { Act({ { 0, a, b, 0, 0 }, { 2, a, b, 0, 0 } }, NowMs()); return true; }
    if (sscanf_s(c, "mouse %f %f", &x, &y) == 2) { if (!px) return false; if (dirty) { Draw(); shown_.clear(); } arrow = true; mx = x * s; my = y * s; Act({ { 3, 1, 0, 0, 0 }, { 0, 1, 0, 0, 0 }, { 2, 1, 0, 0, 0 } }, NowMs()); return true; }
    if (sscanf_s(c, "grass %d %d", &a, &b) == 2) { using fargrass::job; job.phase = (fargrass::Job::Phase)a; job.blocks = 182; job.done = b; job.from = NowMs() - b * 3300.0; job.good = b == 182; strcpy_s(job.what, job.good ? "215 MB, the whole Commonwealth." : "Cancelled. Nothing was changed."); dirty = true; return true; }   // the panel as it would look: phase, blocks done
    a = 3840; b = 2160; if (sscanf_s(c, "picture %259s %d %d", file, (unsigned)sizeof file, &a, &b) >= 1) {
        if (!Fit(a, b)) return false; Draw(); BITMAPINFOHEADER h = { sizeof h, W, -H, 1, 32 }; BITMAPFILEHEADER fh = {}; fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof h; fh.bfSize = fh.bfOffBits + (DWORD)(W * H * 4); FILE* f = nullptr; if (fopen_s(&f, file, "wb") || !f) return false; fwrite(&fh, sizeof fh, 1, f); fwrite(&h, sizeof h, 1, f); fwrite(px, 4, (size_t)W * H, f); fclose(f); shown_.clear(); dirty = true; return true; }
    return false;
}
}   // namespace optwin
extern "C++" { static void GrassFileReady()   // a new grass file is in its place: the row that uses it goes on if it was off
{
    const int i = f4opt::IndexOf("F4RHI_GRASS_FAR"); char v[f4opt::VALUE] = ""; if (i < 0 || (f4opt::Get(i, v, sizeof v) && v[0] && strcmp(v, "0"))) return; f4opt::Apply() = OptionApply; if (f4opt::Set(i, "3", false)) g_optionsSaveAt.store(GetTickCount64() + 1000, std::memory_order_relaxed);
} }
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionsWindowTest(const char* words) { return words && optwin::Ready() && !optwin::handOut && optwin::Console(words) ? 1 : 0; }   // without the game only
