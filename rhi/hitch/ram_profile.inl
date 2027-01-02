// ram_profile.inl: Unified 16 GB / 32 GB+ system memory telemetry and cache budgets (Phase 3).
// Part of f4rhi.cpp (included before hitch/load_hold.inl, fast_transition.inl, ba2_ahead.inl, ext_cell_cache.inl).
//
// Note on Windows WDDM 3.x memory accounting:
//   - D3D12 placed VRAM heaps (~2.5-3.5 GB) are charged to process PrivateUsage (commit), NOT physical WorkingSetSize.
//   - Windows Standby File Cache can lower ullAvailPhys below 1 GB during BA2 reads without real memory pressure.
//   - Therefore all guards evaluate WorkingSetSize (physical RAM), PrivateUsage (process commit), ullAvailPageFile
//     (OS-wide remaining commit), and dwMemoryLoad together.
namespace ramprof {

struct Snap {
    unsigned long long workingSet = 0;   // actual physical RAM in process working set
    unsigned long long commit = 0;       // process PrivateUsage (includes WDDM placed heap commit charge)
    unsigned long long totalPhys = 0;
    unsigned long long availPhys = 0;
    unsigned long long availCommit = 0;  // ms.ullAvailPageFile: system-wide commit remaining
    unsigned memoryLoad = 0;             // 0..100
};

static void Read(Snap* o)
{
    *o = Snap{};
    PROCESS_MEMORY_COUNTERS_EX pm = {};
    pm.cb = sizeof pm;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof pm)) {
        o->workingSet = (unsigned long long)pm.WorkingSetSize;
        o->commit = (unsigned long long)pm.PrivateUsage;
    }
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) {
        o->totalPhys = (unsigned long long)ms.ullTotalPhys;
        o->availPhys = (unsigned long long)ms.ullAvailPhys;
        o->availCommit = (unsigned long long)ms.ullAvailPageFile;
        o->memoryLoad = (unsigned)ms.dwMemoryLoad;
    }
}

struct Profile {
    unsigned tier = 16;                  // 16 or 32
    const char* modeName = "auto";
    unsigned long long totalPhys = 0;

    // ExtCache enter / hold caps (Windows Standby file cache from BA2 reads pushes dwMemoryLoad to 96-98%,
    // so memory safety is enforced via process WorkingSetSize, process PrivateUsage, and OS ullAvailPageFile!)
    unsigned long long extEnterWsMax          = 8500ULL << 20;
    unsigned long long extEnterCommitMax      = 13200ULL << 20;
    unsigned long long extEnterAvailCommitMin = 3072ULL << 20;
    unsigned extEnterLoadMax                  = 100;

    unsigned long long extHoldWsMax           = 9500ULL << 20;
    unsigned long long extHoldCommitMax       = 13800ULL << 20;
    unsigned long long extHoldAvailCommitMin  = 2304ULL << 20;
    unsigned extHoldLoadMax                   = 101;

    unsigned long long blasHoldMax            = 768ULL << 20;

    // Texture purge skip caps (mid vs end of transition)
    unsigned long long purgeMidWsMax          = 8500ULL << 20;
    unsigned long long purgeMidCommitMax      = 13000ULL << 20;
    unsigned long long purgeEndWsMax          = 7500ULL << 20;
    unsigned long long purgeEndCommitMax      = 12200ULL << 20;
    unsigned long long purgeAvailCommitMin    = 3072ULL << 20;
    unsigned purgeMidLoadMax                  = 100;
    unsigned purgeEndLoadMax                  = 100;

    // BA2 ahead caps
    size_t ba2AheadMost                       = 256u << 20;
    size_t ba2Keep                            = 64u << 20;
    unsigned long long ba2CommitAheadMax      = 13200ULL << 20;
    unsigned long long ba2CommitSyncMax       = 13800ULL << 20;
    unsigned long long ba2AvailCommitMin      = 2560ULL << 20;

    // Phase 4 predictive door pre-streaming caps
    unsigned long long doorPreloadWsMax          = 7800ULL << 20;
    unsigned long long doorPreloadCommitMax      = 12600ULL << 20;
    unsigned long long doorPreloadAvailCommitMin = 3072ULL << 20;
    unsigned doorPreloadMaxTargets               = 1;
    float doorPreloadEnterDist                   = 600.0f;
    float doorPreloadCancelDist                  = 950.0f;
};

static const Profile& Get()
{
    static const Profile p = [] {
        Profile v;
        MEMORYSTATUSEX ms = {};
        ms.dwLength = sizeof ms;
        if (GlobalMemoryStatusEx(&ms))
            v.totalPhys = (unsigned long long)ms.ullTotalPhys;

        char e[32] = "";
        const DWORD n = f4opt::Env("F4RHI_RAM_PROFILE", e, sizeof e);
        bool highTier = false;
        if (n && !_stricmp(e, "32")) {
            v.modeName = "32";
            highTier = true;
        } else if (n && !_stricmp(e, "16")) {
            v.modeName = "16";
            highTier = false;
        } else {
            v.modeName = "auto";
            highTier = (v.totalPhys >= (24ULL << 30));
        }

        if (highTier) {
            v.tier = 32;
            v.extEnterWsMax          = 20000ULL << 20;
            v.extEnterCommitMax      = 25000ULL << 20;
            v.extEnterAvailCommitMin = 4096ULL << 20;
            v.extEnterLoadMax        = 100;

            v.extHoldWsMax           = 22000ULL << 20;
            v.extHoldCommitMax       = 26500ULL << 20;
            v.extHoldAvailCommitMin  = 2560ULL << 20;
            v.extHoldLoadMax         = 101;

            v.blasHoldMax            = 1536ULL << 20;

            v.purgeMidWsMax          = 19000ULL << 20;
            v.purgeMidCommitMax      = 24500ULL << 20;
            v.purgeEndWsMax          = 17500ULL << 20;
            v.purgeEndCommitMax      = 23000ULL << 20;
            v.purgeAvailCommitMin    = 4096ULL << 20;
            v.purgeMidLoadMax        = 100;
            v.purgeEndLoadMax        = 100;

            v.ba2AheadMost           = 768u << 20;
            v.ba2Keep                = 256u << 20;
            v.ba2CommitAheadMax      = 24500ULL << 20;
            v.ba2CommitSyncMax       = 26000ULL << 20;
            v.ba2AvailCommitMin      = 3072ULL << 20;

            v.doorPreloadWsMax          = 19500ULL << 20;
            v.doorPreloadCommitMax      = 24500ULL << 20;
            v.doorPreloadAvailCommitMin = 4096ULL << 20;
            v.doorPreloadMaxTargets     = 2;
            v.doorPreloadEnterDist      = 800.0f;
            v.doorPreloadCancelDist     = 1150.0f;
        }
        return v;
    }();
    return p;
}

}   // namespace ramprof
