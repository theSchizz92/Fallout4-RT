// Offline test of the settings store (rhi\options\options.h). No GPU, no game. Build and run: rhi\options\test\run.ps1.
// The store's file is f4rhi.ini beside this program, so run it from a scratch folder. The program runs itself in
// phases (argv[1]) because the store reads the file once per process.
#include "../options.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)
static bool Is(const char* name, const char* want) { char b[64] = "?"; const DWORD n = f4opt::Env(name, b, sizeof b); return want ? n == strlen(want) && !strcmp(b, want) : n == 0; }
static bool g_applied = false;
static bool ApplyAll(int, const char*, const char*) { g_applied = true; return true; }

int main(int argc, char** argv)
{
    const int phase = argc > 1 ? atoi(argv[1]) : 1;
    f4opt::Table& t = f4opt::T(); const int dlss = f4opt::IndexOf("F4RHI_DLSS"), rays = f4opt::IndexOf("F4RHI_GODRAYS_SCALE"), gi = f4opt::IndexOf("F4RHI_GI"), body = f4opt::IndexOf("F4RHI_PLAYERSHADOW");
    CHECK(t.count == 61 && t.count <= f4opt::Table::MAX); { F4RhiOptionInfo b = {}; b.size = sizeof b; const int i = f4opt::IndexOf("F4RHI_GI_INDOORS"); CHECK(i >= 0 && f4opt::Info(i, &b) && b.cls == f4opt::LIVE && b.type == f4opt::CHOICE && !strcmp(b.choices, "0|1|2")); CHECK(f4opt::Set(i, "3") == 0); } CHECK(dlss >= 0 && rays >= 0 && gi >= 0 && body >= 0); CHECK(f4opt::IndexOf("F4RHI_NOPE") < 0); CHECK(f4opt::IndexOf("X") < 0);
    char v[64]; int src = -1;
    if (phase == 1) {   // no file, F4RHI_GI=1 and F4RHI_TESTONLY=7 in the environment: exactly the environment
        CHECK(!t.fileRead);
        CHECK(Is("F4RHI_GI", "1")); CHECK(Is("F4RHI_DLSS", nullptr)); CHECK(GetLastError() == ERROR_ENVVAR_NOT_FOUND); CHECK(Is("F4RHI_TESTONLY", "7")); CHECK(Is("F4RHI_ABSENT", nullptr));
        CHECK(f4opt::Env("F4RHI_GI", nullptr, 0) == 2);   // the size needed, as GetEnvironmentVariableA answers
        CHECK(f4opt::Get(dlss, v, sizeof v, &src) && !strcmp(v, "0") && src == f4opt::SRC_DEFAULT);
        CHECK(f4opt::Get(gi, v, sizeof v, &src) && !strcmp(v, "1") && src == f4opt::SRC_ENV);
        CHECK(f4opt::Set(dlss, "nonsense") == 0); CHECK(f4opt::Set(rays, "101") == 0); CHECK(f4opt::Set(body, "2") == 0); CHECK(f4opt::Set(99, "1") == 0);
        CHECK(GetFileAttributesA(t.path) == INVALID_FILE_ATTRIBUTES);   // nothing refused creates the file
        CHECK(f4opt::Set(dlss, "Balanced") == 2);   // restart class: saved, not in effect
        CHECK(Is("F4RHI_DLSS", nullptr)); CHECK(f4opt::Get(dlss, v, sizeof v, &src) && !strcmp(v, "balanced") && src == f4opt::SRC_SESSION);
        F4RhiOptionInfo in = {}; in.size = sizeof in; CHECK(f4opt::Info(dlss, &in) && in.pending == 1 && in.cls == f4opt::RESTART && in.type == f4opt::CHOICE && !strcmp(in.name, "F4RHI_DLSS"));
        CHECK(f4opt::Set(rays, "20") == 2);   // live class but nobody to apply it yet: waits
        CHECK(Is("F4RHI_GODRAYS_SCALE", nullptr));
        f4opt::Apply() = ApplyAll;
        CHECK(f4opt::Set(rays, "35") == 1 && g_applied); CHECK(Is("F4RHI_GODRAYS_SCALE", "35"));
        CHECK(f4opt::Set(gi, "restir") == (2 | 4));   // the environment variable is set: said so
        CHECK(Is("F4RHI_GI", "1"));
        CHECK(GetFileAttributesA(t.path) != INVALID_FILE_ATTRIBUTES);
    } else if (phase == 2) {   // the file of phase 1, F4RHI_GI=1 still in the environment, plus a line that is not ours
        CHECK(t.fileRead);
        CHECK(Is("F4RHI_DLSS", "balanced")); CHECK(Is("F4RHI_GODRAYS_SCALE", "35")); CHECK(Is("F4RHI_GI", "1")); CHECK(Is("F4RHI_SHADOWS", nullptr));
        CHECK(f4opt::Get(dlss, v, sizeof v, &src) && src == f4opt::SRC_INI); CHECK(f4opt::Get(gi, v, sizeof v, &src) && !strcmp(v, "1") && src == f4opt::SRC_ENV);
        CHECK(strstr(t.extra, "SomethingElse=5") != nullptr);
        f4opt::Apply() = ApplyAll; CHECK(f4opt::Set(body, "1") == 1);   // saved again: the foreign line must survive (phase 3 looks)
    } else if (phase == 3) {   // F4RHI_INI=0: the file is ignored and not written
        CHECK(!t.fileRead); CHECK(Is("F4RHI_DLSS", nullptr)); CHECK(Is("F4RHI_GI", "1"));
        f4opt::Apply() = ApplyAll; CHECK(f4opt::Set(rays, "5") == (1 | 8));
    }
    printf("options_test phase %d: %s\n", phase, g_fail ? "FAILED" : "passed");
    return g_fail ? 1 : 0;
}
