// Offline test of the settings store's exports in f4rhi.dll. No device is made, nothing is drawn: the DLL is loaded
// from the folder of this program (a scratch copy; run.ps1 puts it there) and only F4RHI_Option* are called.
#include "../options.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

int main()
{
    char path[MAX_PATH]; GetModuleFileNameA(nullptr, path, MAX_PATH); *(strrchr(path, '\\') + 1) = 0; strcat_s(path, "f4rhi.dll");
    SetEnvironmentVariableA("F4RHI_OPTIONS_INGAME", "1");
    if (!GetEnvironmentVariableA("F4RHI_DEFAULTS", 0, 0)) SetEnvironmentVariableA("F4RHI_DEFAULTS", "0");   // the checks below start from "nothing set" (e.g. soft shadows off, then switched on from the menu); with the play configuration built in they would start on
    HMODULE dll = LoadLibraryA(path); if (!dll) { printf("FAIL: %s did not load (error %lu)\n", path, GetLastError()); return 1; }
    auto count = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(dll, "F4RHI_OptionCount"));
    auto find = reinterpret_cast<int (__cdecl*)(const char*)>(GetProcAddress(dll, "F4RHI_OptionFind"));
    auto info = reinterpret_cast<int (__cdecl*)(int, F4RhiOptionInfo*)>(GetProcAddress(dll, "F4RHI_OptionInfo"));
    auto get = reinterpret_cast<int (__cdecl*)(int, char*, int)>(GetProcAddress(dll, "F4RHI_OptionGet"));
    auto set = reinterpret_cast<int (__cdecl*)(int, const char*)>(GetProcAddress(dll, "F4RHI_OptionSet"));
    if (!count || !find || !info || !get || !set) { printf("FAIL: an F4RHI_Option export is missing\n"); return 1; }
    const int n = count(); CHECK(n == 75); char v[64];
    for (int i = 0; i < n; ++i) {
        F4RhiOptionInfo in = {}; in.size = sizeof in; CHECK(info(i, &in) == 1); CHECK(get(i, v, sizeof v) >= 0); CHECK(find(in.name) == i);
        printf("%2d %-26s %-7s %-8s %-12s %s\n", i, in.name, in.type == 0 ? "toggle" : in.type == 1 ? "choice" : "slider", in.cls == 0 ? "live" : "restart", v[0] ? v : "(unset)", in.label);
    }
    F4RhiOptionInfo tiny = {}; tiny.size = 8; CHECK(info(0, &tiny) == 0); CHECK(info(n, &tiny) == 0); CHECK(get(-1, v, sizeof v) == -1);
    // every live option takes a value and reports "applied" (1); every restart option reports "saved" (2)
    const struct { const char* name; const char* value; int want; } sets[] = {
        { "F4RHI_GODRAYS_SCALE", "20", 1 }, { "F4RHI_LIGHTFILL_SCALE", "0.5", 1 }, { "F4RHI_LIGHTSHADOWS_SHADE", "40", 1 }, { "F4RHI_CASTER_RANGE", "12000", 1 }, { "F4RHI_PLAYERSHADOW", "1", 1 }, { "F4RHI_GI_INDOORS", "2", 1 }, { "F4RHI_GI_INDOORS", "3", 0 }, { "F4RHI_CLASSIC_BOUNCES", "2", 1 }, { "F4RHI_CLASSIC_BOUNCES", "3", 0 }, { "F4RHI_PIPBOYLIGHT_MODE", "2", 1 }, { "F4RHI_PIPBOYLIGHT_MODE", "3", 0 },
        { "F4RHI_CHARLIGHT", "1", 1 }, { "F4RHI_PIPBOYLIGHT_WIDTH", "200", 1 }, { "F4RHI_PIPBOYLIGHT_WIDTH", "300", 0 }, { "F4RHI_TEX_DETAIL", "50", 1 }, { "F4RHI_LODCASTERS_RANGE", "96000", 1 }, { "F4RHI_FRESH", "0", 1 }, { "F4RHI_FRESH", "3", 1 }, { "F4RHI_TEX_DETAIL", "120", 0 }, { "F4RHI_SHARPEN", "35", 1 }, { "F4RHI_SHARPEN", "-5", 0 }, { "F4RHI_CHARLIGHT", "2", 0 }, { "F4RHI_FPSCAP", "120", 1 }, { "F4RHI_COUNTER", "1", 1 }, { "F4RHI_COUNTER", "0", 1 }, { "F4RHI_HDR_BRIGHTNESS", "150", 1 }, { "F4RHI_HDR_BRIGHTNESS", "300", 0 }, { "F4RHI_HDR_COLOUR", "40", 1 }, { "F4RHI_HDR_COLOUR", "101", 0 }, { "F4RHI_FAR_COLOUR", "1", 1 }, { "F4RHI_GI_COLOUR", "25", 1 }, { "F4RHI_GI_SUNSCALE", "2", 1 }, { "F4RHI_GI_SUNSCALE", "5", 0 }, { "F4RHI_DLSS_RR_HUE", "0", 1 }, { "F4RHI_DLSS_RR_HUE", "101", 0 }, { "F4RHI_RAYREGEN", "nolamps", 1 }, { "F4RHI_RAYREGEN", "1", 1 }, { "F4RHI_RAYREGEN", "2", 0 }, { "F4RHI_RAYREGEN", "0", 1 }, { "F4RHI_FAR_COLOUR", "0.4", 0 }, { "F4RHI_LOADSCALE", "1", 1 }, { "F4RHI_PIPBOYSCALE", "2", 1 }, { "F4RHI_POSTSCALE", "1", 1 }, { "F4RHI_FLARESCALE", "1", 1 },
        { "F4RHI_DLSS", "quality", 1 }, { "F4RHI_DLSS_RR", "1", 1 }, { "F4RHI_UPSCALER", "dlss", 1 }, { "F4RHI_HDR", "1", 2 }, { "F4RHI_SHADOWS", "1", 2 }, { "F4RHI_GI", "1", 2 }, { "F4RHI_REFLEX", "2", 2 }, { "F4RHI_FG", "2", 1 }, { "F4RHI_FG", "5", 0 }, { "F4RHI_PLACED", "2", 2 }, { "F4RHI_LOADHOLD", "5", 2 },
        { "F4RHI_DOORPRELOAD", "1", 1 }, { "F4RHI_DOORPRELOAD", "0", 1 }, { "F4RHI_EXTCACHE", "1", 2 }, { "F4RHI_RAM_PROFILE", "32", 2 }, { "F4RHI_RAM_PROFILE", "64", 0 },
        { "F4RHI_DLSS", "ultra", 0 }, { "F4RHI_HDR_PAPERWHITE", "20", 0 }, { "F4RHI_SMOOTH", "yes", 0 } };
    for (const auto& s : sets) { const int i = find(s.name); const int r = i >= 0 ? set(i, s.value) : -1; if (r != s.want) { printf("FAIL: %s=%s answered %d, wanted %d\n", s.name, s.value, r, s.want); ++g_fail; }
                                 else if (r) { CHECK(get(i, v, sizeof v) > 0 && !_stricmp(v, s.value)); } }
    F4RhiOptionInfo in = {}; in.size = sizeof in; CHECK(info(find("F4RHI_HDR"), &in) && in.pending == 1 && in.source == 3); const char* const nowLive[] = { "F4RHI_DLSS", "F4RHI_DLSS_RR", "F4RHI_UPSCALER", "F4RHI_FG" }; for (const char* name : nowLive) CHECK(info(find(name), &in) && in.cls == 0 && in.pending == 0 && in.source == 3); CHECK(info(find("F4RHI_FPSCAP"), &in) && in.pending == 0 && in.source == 3);
    // the rows for the game's own Settings > Display list (F4RHI_OPTIONS_INGAME=1, set by main before the DLL loads)
    struct Row { unsigned size; unsigned id; int movieType; int choiceCount; double value; const char* text; const char* choices[8]; };
    auto rowOf = reinterpret_cast<int (__cdecl*)(int, Row*)>(GetProcAddress(dll, "F4RHI_OptionsMenuRow"));
    auto change = reinterpret_cast<int (__cdecl*)(unsigned, double)>(GetProcAddress(dll, "F4RHI_OptionsMenuChange"));
    CHECK(rowOf && change);
    if (rowOf && change) {
        int rows = 0; Row r = {}; r.size = sizeof r;
        for (; rows < 64 && rowOf(rows, &r); ++rows) {
            printf("row %2d id %08x type %d value %.3f %s", rows, r.id, r.movieType, r.value, r.text); for (int c = 0; c < r.choiceCount; ++c) printf(" [%s]", r.choices[c]); printf("\n");
            CHECK(r.id >= 0xFF400000u && r.id < 0xFF400100u); CHECK(r.movieType >= 0 && r.movieType <= 2); CHECK((r.movieType == 1) == (r.choiceCount > 0)); CHECK(r.value >= 0 && (r.movieType == 1 || r.value <= 1));
        }
        CHECK(rows == 53);   // the 42 live options that menus offer and 11 restart ones
        {   // the order (options.h MenuOrder): every offered live option once, the list followed exactly, an option below the one it needs
            int places = 0; const f4opt::MenuPlace* k = f4opt::MenuOrder(&places); int at[64], live = 0, liveRows = 0; CHECK(places == rows);
            for (int i = 0; i < rows; ++i) { r.size = sizeof r; rowOf(i, &r); at[i] = (int)(r.id - 0xFF400000u); for (int j = 0; j < i; ++j) CHECK(at[j] != at[i]); F4RhiOptionInfo oi = {}; oi.size = sizeof oi; CHECK(info(at[i], &oi)); liveRows += oi.cls == 0; if (i < places && strcmp(k[i].name, oi.name)) { printf("FAIL: row %d is %s, the order says %s\n", i, oi.name, k[i].name); ++g_fail; } }
            for (int i = 0; i < n; ++i) { F4RhiOptionInfo oi = {}; oi.size = sizeof oi; info(i, &oi); live += oi.cls == 0 && strcmp(oi.group, "Gameplay") && (!oi.offered || oi.offered[0]); } CHECK(live == liveRows);
            auto rowNamed = [&](const char* name) { for (int i = 0; i < places; ++i) if (!strcmp(k[i].name, name)) return i; return -1; };
            for (int i = 0; i < places; ++i) if (k[i].under[0]) {   // up through its parents: each stands above, and every row between belongs under it too
                const int p = rowNamed(k[i].under); CHECK(p >= 0 && p < i);
                for (int j = p + 1; j < i; ++j) { bool within = false; for (int q = j; q >= 0 && k[q].under[0]; q = rowNamed(k[q].under)) if (!strcmp(k[q].under, k[i].under)) { within = true; break; } if (!within) { printf("FAIL: %s stands between %s and %s\n", k[j].name, k[i].under, k[i].name); ++g_fail; } } }
        }
        {   // no row writes over another: what each row handed out is still there when all have been asked for
            static Row all[64]; static char texts[64][96], names[64][8][40];
            for (int i = 0; i < rows; ++i) { all[i].size = sizeof(Row); rowOf(i, &all[i]); strcpy_s(texts[i], all[i].text); for (int c = 0; c < all[i].choiceCount; ++c) strcpy_s(names[i][c], all[i].choices[c]); }
            for (int i = 0; i < rows; ++i) { CHECK(!strcmp(texts[i], all[i].text)); for (int c = 0; c < all[i].choiceCount; ++c) CHECK(!strcmp(names[i][c], all[i].choices[c])); for (int j = 0; j < i; ++j) CHECK(all[i].text - all[j].text >= 96 || all[j].text - all[i].text >= 96); }
        }
        {   // the classic view's rows stand on Settings > Gameplay (group "Gameplay") and on no other page; the switches that were withdrawn on none
            const char* const ours[] = { "F4RHI_CLASSIC_SELF", "F4RHI_CLASSIC_WASD", "F4RHI_CLASSIC_SECTIONS", "F4RHI_CLASSIC_PIPLIGHT", "F4RHI_CLASSIC_BOUNCES" }; for (const char* name : ours) {
                const int at = find(name); F4RhiOptionInfo oi = {}; oi.size = sizeof oi; CHECK(at >= 0 && info(at, &oi) && oi.cls == 0 && !strcmp(oi.group, "Gameplay")); CHECK((oi.offered && !oi.offered[0]) == !strcmp(name, "F4RHI_CLASSIC_BOUNCES"));
                for (int i = 0; i < rows; ++i) { r.size = sizeof r; rowOf(i, &r); CHECK(r.id != 0xFF400000u + (unsigned)at); } }
            const int at = find("F4RHI_CLASSIC_PIPLIGHT"); CHECK(change(0xFF400000u + at, 2.0) == 1 && get(at, v, sizeof v) > 0 && !strcmp(v, "0")); CHECK(change(0xFF400000u + at, 1.0) == 1 && get(at, v, sizeof v) > 0 && !strcmp(v, "1")); CHECK(change(0xFF400000u + at, 0.0) == 1 && get(at, v, sizeof v) > 0 && !strcmp(v, "2"));   // its three steps: beam (at first), all round, off
        }
        for (int i = 0; i < rows; ++i) { r.size = sizeof r; rowOf(i, &r); F4RhiOptionInfo oi = {}; oi.size = sizeof oi; CHECK(info((int)(r.id - 0xFF400000u), &oi)); CHECK(!oi.offered || oi.offered[0]); CHECK(strcmp(oi.name, "F4RHI_PLAYERSHADOW") != 0); if (!strcmp(oi.name, "F4RHI_GI")) CHECK(r.movieType == 2 && r.choiceCount == 0 && r.value == 1.0); CHECK((strstr(r.text, "(restart)") != nullptr) == (oi.cls == 1)); }
        const unsigned base = 0xFF400000u; const int dlssAt = find("F4RHI_DLSS"), raysAt = find("F4RHI_GODRAYS_SCALE"), softAt = find("F4RHI_SOFTSHADOWS"), capAt = find("F4RHI_FPSCAP"), reachAt = find("F4RHI_CASTER_RANGE"), shadeAt = find("F4RHI_LIGHTSHADOWS_SHADE");
        auto flush = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(dll, "F4RHI_OptionsFlush")); CHECK(flush != nullptr);
        auto inFile = [&](const char* line) { char ini[MAX_PATH]; strcpy_s(ini, path); strcpy_s(strrchr(ini, '\\') + 1, 16, "f4rhi.ini"); FILE* f = nullptr; static char text[8192]; size_t n = 0; if (!fopen_s(&f, ini, "rb") && f) { n = fread(text, 1, sizeof text - 1, f); fclose(f); } text[n] = 0; return strstr(text, line) != nullptr; };
        CHECK(change(base + dlssAt, 2.0) == 1 && get(dlssAt, v, sizeof v) > 0 && !strcmp(v, "balanced"));   // the stepper's third choice
        CHECK(change(base + raysAt, 0.5) == 1 && get(raysAt, v, sizeof v) > 0 && !strcmp(v, "25"));        // a slider's 0..1 onto 0..50
        CHECK(change(base + raysAt, 0.5) == 1);                                                              // the same again: nothing to do
        CHECK(change(base + raysAt, 0.501) == 1 && get(raysAt, v, sizeof v) > 0 && !strcmp(v, "25"));      // a tick within the same step
        CHECK(change(base + softAt, 1.0) == 2 && get(softAt, v, sizeof v) > 0 && !strcmp(v, "1"));          // a checkbox
        CHECK(change(base + capAt, 4.0) == 1 && get(capAt, v, sizeof v) > 0 && !strcmp(v, "144"));          // a number shown as named steps
        CHECK(change(base + reachAt, 1.0) == 1 && get(reachAt, v, sizeof v) > 0 && !strcmp(v, "40000")); CHECK(change(base + reachAt, 0.0) == 1 && get(reachAt, v, sizeof v) > 0 && !strcmp(v, "10000"));
        CHECK(change(base + shadeAt, 0.0) == 1 && get(shadeAt, v, sizeof v) > 0 && !strcmp(v, "4")); CHECK(change(base + shadeAt, 1.0) == 1 && get(shadeAt, v, sizeof v) > 0 && !strcmp(v, "128"));
        CHECK(change(base + dlssAt, 9.0) == 0); CHECK(change(base + capAt, 6.0) == 0); CHECK(change(base + 200, 1.0) == 0); CHECK(change(27, 1.0) == 0);   // out of range; one of the game's own IDs
        CHECK(!inFile("F4RHI_FPSCAP=144") && !inFile("F4RHI_DLSS=balanced"));   // nothing written while the menu is being used
        CHECK(flush && flush() == 1); CHECK(inFile("F4RHI_FPSCAP=144") && inFile("F4RHI_DLSS=balanced") && inFile("F4RHI_GODRAYS_SCALE=25") && inFile("F4RHI_LIGHTSHADOWS_SHADE=128"));
        { const int giAt = find("F4RHI_GI"), bodyAt = find("F4RHI_PLAYERSHADOW");   // not offered in menus, still in the store
          CHECK(set(giAt, "restir") == 2 && change(base + giAt, 1.0) == 1 && get(giAt, v, sizeof v) > 0 && !strcmp(v, "restir"));   // on already, by a value the menu does not offer: kept
          CHECK(change(base + giAt, 0.0) == 2 && get(giAt, v, sizeof v) > 0 && !strcmp(v, "0")); CHECK(change(base + giAt, 1.0) == 2 && get(giAt, v, sizeof v) > 0 && !strcmp(v, "1"));
          CHECK(change(base + bodyAt, 1.0) == 0); CHECK(set(bodyAt, "0") == 1 && set(bodyAt, "1") == 1); }
        for (int i = 0; i < rows; ++i) { r.size = sizeof r; rowOf(i, &r); if (r.id == base + dlssAt) CHECK(r.value == 2.0); if (r.id == base + capAt) CHECK(r.value == 4.0 && r.movieType == 1 && r.choiceCount == 6); if (r.id == base + raysAt) CHECK(r.value == 0.5); }
    }
    // every live option is applied at once, also from the menu: an option the owner (OptionApply) does not know would wait for a restart
    for (int i = 0; i < n; ++i) {
        F4RhiOptionInfo oi = {}; oi.size = sizeof oi; if (!info(i, &oi) || oi.cls != 0) continue;
        char to[32]; if (oi.type == 2) sprintf_s(to, "%.6g", oi.max); else if (oi.type == 1) { const char* c = strrchr(oi.choices, '|'); strcpy_s(to, c ? c + 1 : oi.choices); } else strcpy_s(to, "1");
        const int a = set(i, to); if ((a & 3) != 1) { printf("FAIL: live option %s=%s answered %d, wanted 1\n", oi.name, to, a); ++g_fail; }
    }
    printf("options dll test: %s\n", g_fail ? "FAILED" : "passed");
    return g_fail ? 1 : 0;
}
