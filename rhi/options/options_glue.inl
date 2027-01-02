// The settings store's side inside f4rhi.cpp (rhi\options\options.h, docs/port/CHANGES.md 3.13; dev notes options_menu.md): how a LIVE option's
// new value is put to work, the start-up log line, and the exports a menu uses. Included after every feature's .inl,
// because it writes to their state.
//
// Threads: F4RHI_OptionSet may be called from any thread. A live value is one word (a float or an int) written here and
// read by the render or main thread on its next frame; no lock is taken on the readers' side.

static bool OptionApply(int, const char* name, const char* value)
{
    const float f = (float)atof(value); const char* n = name + 6;
    if (!strcmp(n, "GODRAYS_SCALE")) { if (gr.read) gr.scale = f; return true; }   // (not read yet: the first read gets the session value through f4opt::Env)
    if (!strcmp(n, "LIGHTFILL_SCALE")) { if (lcls.wanted >= 0) lcls.fillScale = f; return true; }
    if (!strcmp(n, "LIGHTSHADOWS_SHADE")) { if (lcls.wanted < 0) return true; if (lcls.wanted == 0 || !(f > 0) || !(lcls.shade > 0)) return false; lcls.shade = f; return true; }   // (0 and "classification off" are start-up decisions, f4rhi.cpp LightClassWanted)
    if (!strcmp(n, "CASTER_RANGE")) { if (cf.read) { if (cf.skinRange == cf.range) cf.skinRange = f; cf.range = f; } return true; }
    if (!strcmp(n, "PLAYERSHADOW")) { g_playerShadowAsk.store(-1, std::memory_order_relaxed); return true; }
    if (!strcmp(n, "PIPBOYLIGHT_MODE")) { pip.modeAt = 0; return true; }   // (PipboySettings reads it again within half a second, through f4opt::Env)
    if (!strcmp(n, "PIPBOYLIGHT_WIDTH")) { pip.modeAt = 0; return true; }   // (the same)
    if (!strcmp(n, "RTREFLECT_RAYS")) return true;   // (ReflectRays reads it again a few frames later)
    if (!strcmp(n, "GI_INDOORS")) return true;   // (GiIndoors reads it again within half a second)
    if (!strcmp(n, "CHARLIGHT")) return true;   // (read again within half a second, beside the game's other held switches)
    if (!strcmp(n, "FPSCAP")) { g_fpsCap.store(-1, std::memory_order_relaxed); return true; }   // (FrameCap reads it again, through f4opt::Env)
    if (!strcmp(n, "HDR_BRIGHTNESS")) { g_hdrAgain = true; return true; }   // (ColourTick, at the next frame; without HDR output nothing to do)
    if (!strcmp(n, "LOADSCALE")) { g_loadScale.asked = -1; return true; }       // (a bracket already open closes on its own state: stage 2 looks at `saved`)
    if (!strcmp(n, "PIPBOYSCALE")) { g_menuScale.pipAsked = -1; return true; }
    if (!strcmp(n, "POSTSCALE")) { g_menuScale.postAsked = -1; return true; }
    if (!strcmp(n, "DLSS") || !strcmp(n, "UPSCALER") || !strcmp(n, "DLSS_RR") || !strcmp(n, "FG")) { if (g.mode == 2) return false; g_upLiveAt.store(NowMs() + 250); return true; }   // (UpscalerLive takes them over; without a device yet the start does)
    for (const char* k : { "WAVES", "FOG_BRIGHT", "FOG_FAR", "FOG_STYLE", "AIR", "AIR_WARM", "GRASS_FAR", "LODCASTERS_RANGE", "FRESH", "CLASSIC", "CLASSIC_SELF", "CLASSIC_WASD", "CLASSIC_CLEANSTEP", "CLASSIC_SECTIONS", "CLASSIC_BOUNCES", "CLASSIC_PIPLIGHT", "HDR_COLOUR", "FAR_COLOUR", "GI_COLOUR", "GI_SUNSCALE", "DLSS_RR_HUE", "RAYREGEN", "COUNTER", "TEX_DETAIL", "SHARPEN", "DOORPRELOAD" }) if (!strcmp(n, k)) return true;   // (read again within half a second, through f4opt::Env)
    if (!strncmp(n, "FOV_", 4)) { fovopt::again = true; return true; }
    if (!strcmp(n, "FLARESCALE")) { g_flareAsked = -1; return true; }
    if (!strcmp(n, "DLSS_HDR")) return true;   // (DlssHdrPresent reads it again within a quarter of a second)
    return false;
}

static bool g_rowsQuiet = false;
static bool g_openerMoved = false;   // the row "Ray tracing options" was pressed and its page has not been given its values again
namespace optwin { static void Start(); static bool Ready(); static bool Open(bool fromRow); }   // options_window.inl
// One line with every option's value in effect and where it comes from. Once, from the first present.
static void OptionsLog()
{
    f4opt::Apply() = OptionApply;
    f4opt::Table& t = f4opt::T(); std::string line; char v[f4opt::VALUE]; int n[4] = {};
    for (int i = 0; i < t.count; ++i) {
        int src = 0; f4opt::Get(i, v, sizeof v, &src); ++n[src & 3];
        line += i ? ", " : ""; line += t.o[i].name + 6; line += "="; line += v[0] ? v : "(unset)"; line += src == f4opt::SRC_ENV ? " (env)" : src == f4opt::SRC_INI ? " (ini)" : "";
    }
    char off[8]; const bool ignored = GetEnvironmentVariableA("F4RHI_INI", off, sizeof off) && off[0] == '0';
    Log("options: %d from the environment, %d from %s%s, %d at the built-in default (unmarked; %s): %s", n[f4opt::SRC_ENV], n[f4opt::SRC_INI], t.path[0] ? t.path : "f4rhi.ini",
        ignored ? " (ignored: F4RHI_INI=0)" : t.fileRead ? "" : " (no such file)", n[f4opt::SRC_DEFAULT], f4opt::DefaultsOn() ? "the play configuration" : "everything off: F4RHI_DEFAULTS=0 or another mode than native", line.c_str());
    {   // the switches outside the table that the play configuration set (options.h PlaySwitches), as they read now
        int count = 0; const f4opt::PlayValue* k = f4opt::PlaySwitches(&count); std::string s; char e[64];
        for (int i = 0; i < count; ++i) { s += i ? ", " : ""; s += k[i].name + 6; s += "="; s += GetEnvironmentVariableA(k[i].name, e, sizeof e) ? e : "(unset)"; s += i < f4opt::Table::SWITCHES && t.seeded[i] ? "" : " (env)"; }
        Log("options: switches without a menu row (unmarked: built-in default; env: from the environment or not defaulted): %s", s.c_str());
    }
    optwin::Start();
}

extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionCount(void) { f4opt::Apply() = OptionApply; return f4opt::Count(); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionFind(const char* name) { return f4opt::IndexOf(name); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionInfo(int index, F4RhiOptionInfo* info) { return f4opt::Info(index, info) ? 1 : 0; }
// The value a menu shows, as text. Returns its length, or -1 for a bad index.
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionGet(int index, char* value, int size) { return value && size > 0 && f4opt::Get(index, value, (size_t)size) ? (int)strlen(value) : -1; }
// 0 refused, 1 applied live, 2 saved for the next start; +4 the environment variable will win at the next start; +8 not written to f4rhi.ini.
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionSet(int index, const char* value)
{
    f4opt::Apply() = OptionApply;
    const int r = f4opt::Set(index, value);
    if (index >= 0 && index < f4opt::Count()) Log("options: %s = %s: %s%s%s", f4opt::T().o[index].name, value ? value : "(null)", !r ? "refused" : (r & 3) == 1 ? "applied now" : "saved, in effect after a restart",
        r & 4 ? "; the environment variable is set and wins at the next start" : "", r & 8 ? "; f4rhi.ini was not written" : "");
    return r;
}

// ---- F4RHI_OPTIONS_INGAME=1 (on in the play configuration, options.h PlaySwitches): our options as rows of the game's own Settings > Display list ----
// The game side (src\f4staging\f4blk_140bc0000_2_f2.cpp, SendDisplayOptions 0x140bc2040)
// asks for rows 0, 1, 2, ... until the answer is 0 and appends each to the array the menu's movie passed in; a change
// comes back by its ID (f4blk_140bc0000_3_f2.cpp, OnSettingsValueChange 0x140bc3910). What a row must carry is in
// docs/port/options_menu.md section 5: text, movieType (0 slider with a value of 0..1, 1 stepper with `options` and an
// index, 2 checkbox with 0 / 1), ID, value, defaultVal. Both need the executable rebuilt.
//
// With the window of our own (options_window.inl; F4RHI_OPTIONS_WINDOW, on) the Display list gets three rows: DLSS quality,
// frame generation, and one that opens the window, where all of them are. Without it the list gets every row, as described here.
//
// Which options have a row: EVERY option of class LIVE that menus offer (so an option that becomes live gets its row by
// itself) and the restart options named in kIngameRestart, marked "(restart)". Their order is f4opt::MenuOrder (options.h):
// the most noticeable first; an option it does not name comes at the end. kIngameLook only says how
// a row reads in the game's menu (a player's label, a narrower slider range, or named steps in place of a slider);
// an option without an entry there is shown with the table's label, range and step.
struct F4RhiMenuRow { unsigned size; unsigned id; int movieType; int choiceCount; double value; const char* text; const char* choices[8]; };
enum : unsigned { kIngameIdBase = 0xFF400000u };   // IDs no form of the game has (0xFF: forms made at run time, never sound categories)
struct IngameLook { const char* name; const char* label; double lo, hi, step; const char* steps; const char* stepLabels; };
static const IngameLook kIngameLook[] = {
    { "F4RHI_GODRAYS_SCALE",      "God ray strength",                    0, 50, 1, nullptr, nullptr },
    { "F4RHI_LIGHTFILL_SCALE",    "Fill light brightness",               0, 1, 0.05, nullptr, nullptr },
    { "F4RHI_LIGHTSHADOWS_SHADE", "Lamp fitting shadow length",          4, 128, 4, nullptr, nullptr },   // (0 is a start-up decision: OptionApply)
    { "F4RHI_CASTER_RANGE",       "Off-screen shadow distance",          10000, 40000, 1000, nullptr, nullptr },
    { "F4RHI_PLAYERSHADOW",       "Own body shadow in first person",     0, 0, 0, nullptr, nullptr },
    { "F4RHI_PIPBOYLIGHT_MODE",   "Pip-Boy light",                       0, 0, 0, nullptr, "Game's own|Shadows|Flashlight" },
    { "F4RHI_FPSCAP",             "Frame rate cap",                      0, 0, 0, "0|60|90|120|144|165", "Off|60|90|120|144|165" },
    { "F4RHI_LOADSCALE",          "Full-size loading screens",           0, 0, 0, nullptr, nullptr },
    { "F4RHI_PIPBOYSCALE",        "Fast Pip-Boy (keeps DLSS scale)",     0, 0, 0, nullptr, "Off|Pip-Boy|All menus" },
    { "F4RHI_POSTSCALE",          "Full-size VATS and screen effects",   0, 0, 0, nullptr, nullptr },
    { "F4RHI_FLARESCALE",         "Sun glare hidden by buildings",       0, 0, 0, nullptr, nullptr },
    { "F4RHI_UPSCALER",           "Upscaler",                            0, 0, 0, nullptr, "DLSS|FSR|XeSS" },
    { "F4RHI_DLSS",               "Upscaler quality",                    0, 0, 0, nullptr, "Off|Quality|Balanced|Performance|Native" },
    { "F4RHI_FG",                 "DLSS frame generation",               0, 0, 0, nullptr, "Off|2x" },
    { "F4RHI_REFLEX",             "NVIDIA Reflex",                       0, 0, 0, nullptr, "Off|On|On + Boost" },
    { "F4RHI_SHADOWS",            "Ray-traced sun shadows",              0, 0, 0, nullptr, nullptr },
    { "F4RHI_AO",                 "Ray-traced ambient occlusion",        0, 0, 0, nullptr, nullptr },
    { "F4RHI_CONTACTSHADOWS",     "Contact shadows",                     0, 0, 0, nullptr, nullptr },
};
static const char* const kIngameRestart[] = { "F4RHI_REFLEX", "F4RHI_SHADOWS", "F4RHI_SOFTSHADOWS", "F4RHI_GI", "F4RHI_CONTACTSHADOWS", "F4RHI_AO", "F4RHI_LIGHTSHADOWS", "F4RHI_METAL", "F4RHI_RTREFLECT", "F4RHI_GODRAYS", "F4RHI_HDR" };
static bool IngameAsked() { static int v = -1; if (v < 0) v = EnvIs("F4RHI_OPTIONS_INGAME", "1") ? 1 : 0; return v == 1; }

// gameplay: the rows of the Gameplay page (the group of that name; classic/gamemenu.inl puts them there), else those of the Display page.
// The option of menu row `row` (-1 past the end): f4opt::MenuOrder's, then those it leaves out (live ones in table order, then kIngameRestart's).
static int IngameOption(int row, bool gameplay = false)
{
    const f4opt::Table& t = f4opt::T(); if (row < 0) return -1;
    auto offered = [&t, gameplay](int i) { return (!t.o[i].offer || t.o[i].offer[0]) && !strcmp(t.o[i].group, "Gameplay") == gameplay && cards::Shows(t.o[i].name); };   // (the table's "not offered in menus" mark; what only another maker's cards can run)
    auto shown = [&](int i) { if (i < 0 || !offered(i)) return false; if (t.o[i].cls == f4opt::LIVE) return true; for (const char* name : kIngameRestart) if (!strcmp(name, t.o[i].name)) return true; return false; };
    int n = 0; const f4opt::MenuPlace* k = f4opt::MenuOrder(&n);
    auto placed = [&](int i) { for (int p = 0; p < n; ++p) if (!strcmp(k[p].name, t.o[i].name)) return true; return false; };
    for (int p = 0; p < n; ++p) { const int i = f4opt::IndexOf(k[p].name); if (shown(i) && row-- == 0) return i; }
    for (int i = 0; i < t.count; ++i) if (t.o[i].cls == f4opt::LIVE && shown(i) && !placed(i) && row-- == 0) return i;
    for (const char* name : kIngameRestart) { const int i = f4opt::IndexOf(name); if (i >= 0 && t.o[i].cls != f4opt::LIVE && shown(i) && !placed(i) && row-- == 0) return i; }
    return -1;
}

// How option `index` is shown: the control (0 slider, 1 stepper, 2 checkbox), and for a stepper its values and names.
struct IngameShape { int movieType; const char* label; double lo, hi, step; const char* values; const char* names; };
static IngameShape IngameShapeOf(int index, const F4RhiOptionInfo& in)
{
    IngameShape s = { in.type == f4opt::TOGGLE ? 2 : in.type == f4opt::CHOICE ? 1 : 0, in.label, in.min, in.max, in.step > 0 ? in.step : 1, in.choices, in.choiceLabels };
    if (in.type == f4opt::CHOICE && in.offered && in.offered[0]) {   // only some of the values are offered: "0|1" is a checkbox, anything else a shorter stepper named by its values
        if (!strcmp(in.offered, "0|1")) s.movieType = 2; else { s.values = in.offered; s.names = in.offered; }
    }
    for (const IngameLook& k : kIngameLook) if (!strcmp(k.name, f4opt::T().o[index].name)) {
        if (k.label) s.label = k.label;
        if (in.type == f4opt::SLIDER && k.steps) { s.movieType = 1; s.values = k.steps; s.names = k.stepLabels ? k.stepLabels : k.steps; }
        else if (in.type == f4opt::SLIDER && k.hi > k.lo) { s.lo = k.lo < in.min ? in.min : k.lo; s.hi = k.hi > in.max ? in.max : k.hi; if (k.step > 0) s.step = k.step; }
        else if (in.type == f4opt::CHOICE && k.stepLabels && s.movieType == 1) s.names = k.stepLabels;
    }
    if (!strcmp(f4opt::T().o[index].name, "F4RHI_DLSS")) { char v[f4opt::VALUE]; if (f4opt::Get(f4opt::IndexOf("F4RHI_UPSCALER"), v, sizeof v) && !_stricmp(v, "dlss")) s.label = "DLSS quality"; }   // ("Upscaler quality" with FSR or XeSS)
    return s;
}
static const char* IngamePart(const char* list, int at, size_t* len)   // element `at` of a '|' list, or null
{
    for (const char* c = list; c && *c; --at) { const char* b = strchr(c, '|'); if (!at) { *len = b ? (size_t)(b - c) : strlen(c); return c; } c = b ? b + 1 : nullptr; }
    return nullptr;
}

static int IngameRow(int row, F4RhiMenuRow* out, bool gameplay)
{
    if (!IngameAsked() || !out || out->size < sizeof(F4RhiMenuRow)) return 0;
    f4opt::Apply() = OptionApply;
    if (!gameplay && row == 2 && optwin::Ready()) { out->id = kIngameIdBase + 0xF0; out->movieType = 1; out->choiceCount = 3; out->choices[0] = out->choices[1] = out->choices[2] = "Open"; out->value = 1; out->text = "Ray tracing options"; return 1; }   // (the list knows no button: a choice that reads the same whichever way it is turned, standing in the middle; any change of it opens the window)
    const int index = gameplay || !optwin::Ready() ? IngameOption(row, gameplay) : row < 2 ? f4opt::IndexOf(row ? "F4RHI_FG" : "F4RHI_DLSS") : -1; F4RhiOptionInfo in = {}; in.size = sizeof in; char v[f4opt::VALUE];
    if (index < 0 || !f4opt::Info(index, &in) || !f4opt::Get(index, v, sizeof v)) return 0;
    static char texts[f4opt::Table::MAX][96]; static char labels[f4opt::Table::MAX][8][40];   // (the movie copies them; one thread, the game's)
    const IngameShape s = IngameShapeOf(index, in); fovopt::Shown(in.name, v, sizeof v);
    sprintf_s(texts[index], "%s%s", s.label, in.cls == f4opt::RESTART ? " (restart)" : "");
    out->id = kIngameIdBase + (unsigned)index; out->text = texts[index]; out->choiceCount = 0; out->value = 0; out->movieType = s.movieType;
    if (s.movieType == 2) out->value = in.type == f4opt::CHOICE ? (v[0] && strcmp(v, "0") ? 1.0 : 0.0) : !strcmp(v, "1") ? 1.0 : 0.0;   // (a choice shown as a checkbox: any value but 0 reads as on)
    else if (s.movieType == 1) {
        double best = 1e300; size_t vn, nn;
        for (int c = 0; c < 8; ++c) {
            const char* value = IngamePart(s.values, c, &vn); const char* name = IngamePart(s.names, c, &nn); if (!value || !name) break;
            strncpy_s(labels[index][c], name, nn < 39 ? nn : 39); out->choices[c] = labels[index][c]; out->choiceCount = c + 1;
            if (in.type == f4opt::SLIDER) { const double d = fabs(atof(value) - atof(v)); if (d < best) { best = d; out->value = c; } }   // a number: the nearest step is shown
            else if (strlen(v) == vn && !_strnicmp(value, v, vn)) out->value = c;
        }
    } else { const double x = s.hi > s.lo ? (atof(v) - s.lo) / (s.hi - s.lo) : 0; out->value = x < 0 ? 0 : x > 1 ? 1 : x; }
    if (row == 0 && !g_rowsQuiet) Log("options in the game's menu: rows handed to Settings > %s (F4RHI_OPTIONS_INGAME=1)", gameplay ? "Gameplay" : "Display");
    return 1;
}
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionsMenuRow(int row, F4RhiMenuRow* out) { const int r = IngameRow(row, out, false); if (r && out->id == kIngameIdBase + 0xF0) g_openerMoved = false; return r; }

// f4rhi.ini is written a second after the last change from the game's menu, not at every tick of a slider.
static std::atomic<ULONGLONG> g_optionsSaveAt{ 0 };
static void OptionsTick()   // every present (FrameCap); presents go on while the menu is open
{
    ULONGLONG at = g_optionsSaveAt.load(std::memory_order_relaxed);
    if (at && GetTickCount64() >= at && g_optionsSaveAt.compare_exchange_strong(at, 0)) { if (!f4opt::Flush()) Log("options: f4rhi.ini could not be written"); }
}
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionsFlush(void) { g_optionsSaveAt.store(0, std::memory_order_relaxed); return f4opt::Flush() ? 1 : 0; }   // now (tests; a menu that closes)

// A row's new value from the game's menu: 0 / 1 (checkbox), the index of the choice (stepper), 0..1 (slider).
// Returns as F4RHI_OptionSet (0 refused, 1 applied, 2 after a restart, +4), without the file being written yet.
extern "C" __declspec(dllexport) int __cdecl F4RHI_OptionsMenuChange(unsigned id, double value)
{
    if (id == kIngameIdBase + 0xF0) { if (value == 1 && !g_openerMoved) return 1; g_openerMoved = true; return IngameAsked() && optwin::Open(true) ? 1 : 0; }   // (the middle without a move before: the page's "reset to defaults")
    const int index = (int)(id - kIngameIdBase); F4RhiOptionInfo in = {}; in.size = sizeof in; char now[f4opt::VALUE], to[f4opt::VALUE] = "";
    if (!IngameAsked() || id < kIngameIdBase || !f4opt::Info(index, &in) || !f4opt::Get(index, now, sizeof now) || !(value == value) || (in.offered && !in.offered[0])) return 0;
    f4opt::Apply() = OptionApply;
    const IngameShape s = IngameShapeOf(index, in);
    if (s.movieType == 2) strcpy_s(to, value >= 0.5 ? "1" : "0");
    else if (s.movieType == 1) { size_t n = 0; const char* c = value >= 0 && value < 8 ? IngamePart(s.values, (int)(value + 0.5), &n) : nullptr; if (c && n < sizeof to) strncpy_s(to, c, n); }
    else { const double x = value < 0 ? 0 : value > 1 ? 1 : value; double v = s.lo + floor(x * (s.hi - s.lo) / s.step + 0.5) * s.step; if (v > s.hi) v = s.hi; sprintf_s(to, "%.6g", v); }
    if (!to[0]) return 0;
    if (s.movieType == 2 && in.type == f4opt::CHOICE && to[0] == '1' && now[0] && strcmp(now, "0")) return 1;   // (already on, by a value the menu does not offer: left as it is)
    if (!_stricmp(to, now) || (in.type == f4opt::SLIDER && atof(to) == atof(now))) return 1;   // (a slider reports while it is dragged: nothing new)
    const int r = f4opt::Set(index, to, false);
    if (r) g_optionsSaveAt.store(GetTickCount64() + 1000, std::memory_order_relaxed);
    static int said = 0; if (said++ < 40) Log("options: %s = %s from the game's menu: %s", in.name, to, !r ? "refused" : (r & 3) == 1 ? "applied now" : "in effect after a restart");
    return r;
}
