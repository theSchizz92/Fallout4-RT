// fast_transition.inl: Phase 1 location-transition optimizations and per-transition telemetry (F4RHI_FASTLOAD=1).
// Part of f4rhi.cpp (included right after hitch/game_load.inl).
//
// What it does when F4RHI_FASTLOAD=1:
//   1. Raises iPostProcessMillisecondsLoadingQueuedPriority:BackgroundLoad (exe+0x384dcf8) from 20 ms to 100 ms
//      (configurable via F4RHI_FASTLOAD_POSTMS), letting IOManager::UpdateQueue drain completed I/O batches faster.
//   2. Suppresses redundant BSTextureDB::PurgeUnusedTextures calls during TES::LoadInterior (0x1400f7dfa, 0x1400f814c,
//      0x1400f8204), TES::LeaveInterior (0x1400f871a), and TES::HandleQueuedLoadedAreaShift (0x1400f61a5) when system
//      RAM & commit have comfortable headroom (tiered by ramprof: 16 GB vs 32 GB+).
//   3. Logs concise per-transition wall-clock timing and memory metrics for LoadInterior / LeaveInterior / HideLoadingMenu.
namespace fastload {

struct Config {
    bool on = false;
    unsigned postMs = 100;
};

static const Config& Cfg()
{
    static const Config c = [] {
        Config v; char e[32];
        v.on = GetEnvironmentVariableA("F4RHI_FASTLOAD", e, sizeof e) && e[0] != '0';
        if (GetEnvironmentVariableA("F4RHI_FASTLOAD_POSTMS", e, sizeof e)) {
            const unsigned long n = strtoul(e, nullptr, 10);
            if (n >= 20 && n <= 250) v.postMs = (unsigned)n;
        }
        return v;
    }();
    return c;
}

static std::atomic<double> g_menuShowAt{ 0 };
static std::atomic<unsigned> g_purgeSkipped{ 0 }, g_purgeTotal{ 0 };

static bool PatchPostProcessMs(char* exe, unsigned targetMs, unsigned* outWas)
{
    *outWas = 0;
    __try {
        const char* name = *reinterpret_cast<const char* const*>(exe + 0x384dd00);   // (one version: 1.10.163)
        if (name && !strcmp(name, "iPostProcessMillisecondsLoadingQueuedPriority:BackgroundLoad")) {
            unsigned* val = reinterpret_cast<unsigned*>(exe + 0x384dcf8);   // (one version: 1.10.163)
            *outWas = *val;
            if (*outWas >= 1 && *outWas < targetMs) *val = targetMs;
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

static void InitOnce()
{
    static bool done = false; if (done) return; done = true;
    const Config& c = Cfg();
    if (!c.on || GameNew()) return;
    char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
    const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < 0x3850000u) return;
    unsigned was = 0;
    const bool ok = PatchPostProcessMs(exe, c.postMs, &was);
    const ramprof::Profile& rp = ramprof::Get();
    Log("fastload: active (F4RHI_FASTLOAD=1, ram profile=%s -> %u GB tier); iPostProcessMillisecondsLoadingQueuedPriority %u -> %u ms%s",
        rp.modeName, rp.tier, was, ok ? c.postMs : was, ok ? "" : " (setting not matched)");
}

static void Frame()
{
    if (OnMainThread()) InitOnce();
}

static bool ShouldSkipTexturePurge(int site)
{
    const Config& c = Cfg();
    if (!c.on) return false;
    g_purgeTotal.fetch_add(1, std::memory_order_relaxed);
    ramprof::Snap m;
    ramprof::Read(&m);
    const ramprof::Profile& p = ramprof::Get();
    const bool isMid = (site == 1 || site == 2 || site == 5);
    const unsigned long long maxWs = isMid ? p.purgeMidWsMax : p.purgeEndWsMax;
    const unsigned long long maxCommit = isMid ? p.purgeMidCommitMax : p.purgeEndCommitMax;
    const unsigned maxLoad = isMid ? p.purgeMidLoadMax : p.purgeEndLoadMax;
    if (m.commit > 0 && m.workingSet < maxWs && m.commit < maxCommit && m.availCommit > p.purgeAvailCommitMin && m.memoryLoad <= maxLoad) {
        g_purgeSkipped.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

static void OnEvent(int kind, const void* cell, double ms)
{
    if (kind == 1) {   // ShowLoadingMenu
        g_menuShowAt.store(NowMs(), std::memory_order_relaxed);
        return;
    }
    if (kind == 2) {   // HideLoadingMenu
        const double t0 = g_menuShowAt.exchange(0, std::memory_order_relaxed);
        if (t0 > 0) {
            const double dur = (NowMs() - t0) / 1000.0;
            Log("fastload: loading menu closed after %.2f s", dur);
        }
        return;
    }
    if (kind == 3 || kind == 4) {   // 3 = LoadInterior done, 4 = LeaveInterior done
        const unsigned skipped = g_purgeSkipped.exchange(0, std::memory_order_relaxed);
        const unsigned total = g_purgeTotal.exchange(0, std::memory_order_relaxed);
        ramprof::Snap m; ramprof::Read(&m);
        if (kind == 3) {
            Log("fastload: LoadInterior (cell %p) took %.2f s (tex purges skipped %u/%u; ws %.0f MB, commit %.0f MB, availCommit %.0f MB, ramLoad %u%%)",
                cell, ms / 1000.0, skipped, total, m.workingSet / 1048576.0, m.commit / 1048576.0, m.availCommit / 1048576.0, m.memoryLoad);
        } else {
            Log("fastload: LeaveInterior took %.2f s (tex purges skipped %u/%u; ws %.0f MB, commit %.0f MB, availCommit %.0f MB, ramLoad %u%%)",
                ms / 1000.0, skipped, total, m.workingSet / 1048576.0, m.commit / 1048576.0, m.availCommit / 1048576.0, m.memoryLoad);
        }
    }
}

}   // namespace fastload

extern "C" __declspec(dllexport) int __cdecl F4RHI_FastLoadOn(void) { return fastload::Cfg().on ? 1 : 0; }
extern "C" __declspec(dllexport) int __cdecl F4RHI_FastLoadSkipPurge(int site) { return fastload::ShouldSkipTexturePurge(site) ? 1 : 0; }
extern "C" __declspec(dllexport) void __cdecl F4RHI_FastLoadEvent(int kind, const void* cell, double ms) { fastload::OnEvent(kind, cell, ms); }
