// ext_cell_cache.inl: Phase 3 exterior 5x5 GridCellArray + Precombine + RT BLAS cache (F4RHI_EXTCACHE=1).
// Part of f4rhi.cpp (included right after hitch/fast_transition.inl).
//
// How it works (verified against Fallout4.exe 1.10.163 & f4_decomp):
//   - During TES::LoadInterior (0x1400f7d50), the game calls TESObjectCELL::Detach(false, false) on all 25 exterior
//     grid cells. Normally, DetachRefHelper (0x1403c3ed0) calls ref->Set3D(nullptr) on exterior cells (while ALREADY
//     keeping 3D alive on buffered interior cells!), and DetachCombinedObjectArt (0x1403b42e0) tears down all
//     CombinedObjects / .csg precombines even though UnregisterCombinedObjectVisibility (0x1403b4830) and
//     pObjRoot->DetachChild(spCell3D) already hid them.
//   - When F4RHI_EXTCACHE=1 and the RAM profile guard passes:
//       1. During LoadInterior's exterior grid detach, MID(DetachRefKeep3D) at 0x1403c3f79 redirects to 0x1403c3f7f
//          (Bethesda's own interior-buffer 3D retention path), and WRAP(DetachCombinedArt) skips tearing down
//          CombinedObjects / pCombinedGeoEntry.
//       2. While indoors (and for 360 outdoor frames after LeaveInterior), HoldExteriorBlas() pauses the 600-frame
//          scene.blas and 900-frame g_readback age-out sweeps (capped by blasHoldMax).
//       3. On TES::LeaveInterior (0x1400f8250), the engine's own iSaveGridX/Y + AttachToWorld + AttachModels +
//          AttachCombinedObjectArt fast path re-attaches all 25 cells in O(1) with 0 .nif/.csg reads and ~0 BLAS builds.
//       4. Any non-overlapping cached cells, UnloadCell, PurgeBufferedCells (pcb / save-load / reset), SetWorldSpace,
//          or post-interior memory-guard eviction cleanly calls ReleaseCachedCell3D (DetachCombinedArt + DetachHavok +
//          Set3D(nullptr) on remaining refs) so zero 3D or precombines ever leak.
namespace extcache {

static SRWLOCK g_lock = SRWLOCK_INIT;
static std::vector<void*> g_cachedCells;
static void* g_cachedWorldSpace = nullptr;

static void (*g_origDetachCombinedArt)(void*) = nullptr;

static thread_local bool t_cachingExteriorDetach = false;
static thread_local bool t_forceCombinedDetach = false;

static std::atomic<bool> g_inLoadInterior{ false };
static std::atomic<bool> g_allowCacheEnter{ false };
static std::atomic<bool> g_hasCached{ false };
static std::atomic<bool> g_restoreHoldActive{ false };
static std::atomic<unsigned long long> g_blasGraceUntilFrame{ 0 };

static std::atomic<unsigned> g_enterCells{ 0 }, g_enterRefs{ 0 }, g_enterCombined{ 0 };
static std::atomic<unsigned long long> g_hits{ 0 }, g_evictions{ 0 };
static std::atomic<unsigned long long> g_cellsCachedTotal{ 0 }, g_cellsReusedTotal{ 0 };
static std::atomic<unsigned long long> g_refsKeptTotal{ 0 }, g_combinedKeptTotal{ 0 };

static bool Enabled()
{
    static const bool on = [] {
        char e[16] = "";
        return f4opt::Env("F4RHI_EXTCACHE", e, sizeof e) && e[0] != '0';
    }();
    return on;
}

static void InitOnce()
{
    static bool done = false;
    if (done) return;
    done = true;
    const ramprof::Profile& p = ramprof::Get();
    if (!Enabled()) {
        Log("extcache: off (F4RHI_EXTCACHE=0; ram profile=%s -> %u GB tier, totalPhys=%.1f GB)",
            p.modeName, p.tier, p.totalPhys / 1073741824.0);
        return;
    }
    Log("extcache: active (F4RHI_EXTCACHE=1, profile=%s -> %u GB tier, totalPhys=%.1f GB; enterWs<=%.1f GB, enterCommit<=%.1f GB, holdWs<=%.1f GB, holdCommit<=%.1f GB, blasHold<=%u MB)",
        p.modeName, p.tier, p.totalPhys / 1073741824.0,
        p.extEnterWsMax / 1073741824.0, p.extEnterCommitMax / 1073741824.0,
        p.extHoldWsMax / 1073741824.0, p.extHoldCommitMax / 1073741824.0,
        (unsigned)(p.blasHoldMax >> 20));
}

static void Frame()
{
    if (OnMainThread()) InitOnce();
}

// --- Plain-C SEH helpers (isolated from C++ unwinding objects to avoid MSVC C2712) ---------------------------------------
static bool IsSaveLoadingSafe(const char* exe)
{
    if (!GameKnown()) return true;
    __try {
        const char* sl = *reinterpret_cast<const char* const*>(exe + RVA(0x5a73360));
        if (!sl) return false;
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(sl + 0x360);
        return ((flags >> 1) & 1u) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

static void* ReadTesInteriorSafe(const void* tes)
{
    __try {
        return tes ? *reinterpret_cast<void* const*>(static_cast<const char*>(tes) + 0x58) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static void* ReadTesWorldSpaceSafe(const void* tes)
{
    __try {
        return tes ? *reinterpret_cast<void* const*>(static_cast<const char*>(tes) + 0xd8) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static bool ReadCellHeaderSafe(const void* cell, uint16_t* outFlags, uint8_t* outState)
{
    *outFlags = 0;
    *outState = 0;
    __try {
        if (!cell) return false;
        const char* c = static_cast<const char*>(cell);
        *outFlags = *reinterpret_cast<const uint16_t*>(c + 0x40);
        *outState = *reinterpret_cast<const uint8_t*>(c + 0x44);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void DetachCombinedSafe(void* cell, void (*fn)(void*))
{
    if (!cell || !fn) return;
    __try {
        void* loadedData = *reinterpret_cast<void* const*>(static_cast<const char*>(cell) + 0xd0);
        if (loadedData) {
            fn(cell);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static void DetachHavokSafe(char* exe, void* cell)
{
    if (!exe || !cell) return;
    __try {
        auto fn = reinterpret_cast<void (__fastcall*)(void*)>(exe + RVA(0x3c5670));
        fn(cell);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static void UnlockCellSpinLock(void* cell)
{
    char* lk = static_cast<char*>(cell) + 0xc0;
    volatile long* owner = reinterpret_cast<volatile long*>(lk);
    volatile long* count = reinterpret_cast<volatile long*>(lk + 4);
    const long cur = *count;
    const long rem = cur - 1;
    if (rem == 0) {
        *owner = 0;
        _mm_mfence();
        _InterlockedCompareExchange(count, 0, cur);
    } else if (cur > 1) {
        _InterlockedDecrement(count);
    }
}

static unsigned ReleaseRefs3DSafe(char* exe, void* cell)
{
    if (!exe || !cell) return 0;
    unsigned released = 0;
    bool locked = false;
    __try {
        auto lockEnter = reinterpret_cast<void (__fastcall*)(void*)>(exe + RVA(0x3c4720));
        lockEnter(cell);
        locked = true;

        void* const player = *reinterpret_cast<void* const*>(exe + RVA(0x5aa4388));
        void** const refs = *reinterpret_cast<void***>(static_cast<char*>(cell) + 0x70);
        const uint32_t count = *reinterpret_cast<const uint32_t*>(static_cast<const char*>(cell) + 0x80);

        if (refs && count > 0 && count < 200000u) {
            for (int i = (int)count - 1; i >= 0; --i) {
                void* ref = refs[i];
                if (!ref || ref == player) continue;
                volatile long* refCnt = reinterpret_cast<volatile long*>(static_cast<char*>(ref) + 0x28);
                _InterlockedIncrement(refCnt);
                void** vt = *reinterpret_cast<void***>(ref);
                if (vt) {
                    auto get3D = reinterpret_cast<void* (__fastcall*)(const void*)>(vt[0x460 / 8]);
                    if (get3D && get3D(ref) != nullptr) {
                        auto set3DNull = reinterpret_cast<void (__fastcall*)(void*, void*)>(vt[0x420 / 8]);
                        if (set3DNull) {
                            set3DNull(ref, nullptr);
                            ++released;
                        }
                    }
                }
                const long after = _InterlockedDecrement(refCnt);
                if ((after & 0x3ff) == 0) {
                    void** hvt = *reinterpret_cast<void***>(static_cast<char*>(ref) + 0x20);
                    if (hvt && hvt[1]) {
                        auto delThis = reinterpret_cast<void (__fastcall*)(void*)>(hvt[1]);
                        delThis(static_cast<char*>(ref) + 0x20);
                    }
                }
            }
        }
        UnlockCellSpinLock(cell);
        locked = false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (locked) {
            __try { UnlockCellSpinLock(cell); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    return released;
}

static void ReleaseCachedCell3D(void* cell)
{
    if (GameNew()) return;
    uint16_t flags = 0;
    uint8_t state = 0;
    if (!ReadCellHeaderSafe(cell, &flags, &state)) return;
    if ((flags & 1u) != 0) return;   // interior cell: never touch
    if (state != 4u) return;         // only release cells still detached in CS_LOADED (4)

    char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
    void (*combFn)(void*) = g_origDetachCombinedArt
        ? g_origDetachCombinedArt
        : reinterpret_cast<void (__fastcall*)(void*)>(exe + 0x3b42e0);   // (one version: 1.10.163)

    t_forceCombinedDetach = true;
    DetachCombinedSafe(cell, combFn);
    t_forceCombinedDetach = false;

    DetachHavokSafe(exe, cell);
    ReleaseRefs3DSafe(exe, cell);
}

static void AddCachedCell(void* cell)
{
    AcquireSRWLockExclusive(&g_lock);
    bool found = false;
    for (void* p : g_cachedCells) {
        if (p == cell) { found = true; break; }
    }
    if (!found) g_cachedCells.push_back(cell);
    g_hasCached.store(!g_cachedCells.empty(), std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);
}

static bool RemoveOneCached(void* cell)
{
    bool removed = false;
    AcquireSRWLockExclusive(&g_lock);
    for (size_t i = 0; i < g_cachedCells.size(); ++i) {
        if (g_cachedCells[i] == cell) {
            g_cachedCells[i] = g_cachedCells.back();
            g_cachedCells.pop_back();
            removed = true;
            break;
        }
    }
    g_hasCached.store(!g_cachedCells.empty(), std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);
    return removed;
}

static void EvictAll(const char* why)
{
    std::vector<void*> toRelease;
    AcquireSRWLockExclusive(&g_lock);
    toRelease.swap(g_cachedCells);
    g_cachedWorldSpace = nullptr;
    g_hasCached.store(false, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);

    if (toRelease.empty()) return;
    unsigned released = 0;
    for (void* cell : toRelease) {
        uint16_t flags = 0; uint8_t state = 0;
        if (ReadCellHeaderSafe(cell, &flags, &state) && !(flags & 1u) && state == 4u) {
            ReleaseCachedCell3D(cell);
            ++released;
        }
    }
    g_evictions.fetch_add(1, std::memory_order_relaxed);
    g_restoreHoldActive.store(false, std::memory_order_relaxed);
    Log("extcache: evicted %u/%zu cached exterior cells (%s)", released, toRelease.size(), why);
}

static void OnLoadInterior(int stage, void* tes, void* cell)
{
    if (!Enabled()) return;
    const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
    if (stage == 0) {
        g_inLoadInterior.store(false, std::memory_order_relaxed);
        g_allowCacheEnter.store(false, std::memory_order_relaxed);
        if (!tes || !cell || IsSaveLoadingSafe(exe)) {
            if (g_hasCached.load(std::memory_order_relaxed)) EvictAll("save load");
            return;
        }
        void* prevInterior = ReadTesInteriorSafe(tes);
        if (prevInterior == nullptr) {
            ramprof::Snap m; ramprof::Read(&m);
            const ramprof::Profile& p = ramprof::Get();
            const bool ok = (m.commit > 0 && m.workingSet <= p.extEnterWsMax && m.commit <= p.extEnterCommitMax
                && m.availCommit >= p.extEnterAvailCommitMin && m.memoryLoad <= p.extEnterLoadMax);
            if (!ok) {
                Log("extcache: skipped caching exterior on LoadInterior (memory guard: ws %.0f MB, commit %.0f MB, availCommit %.0f MB, load %u%%)",
                    m.workingSet / 1048576.0, m.commit / 1048576.0, m.availCommit / 1048576.0, m.memoryLoad);
                if (g_hasCached.load(std::memory_order_relaxed)) EvictAll("enter memory guard");
                return;
            }
            if (g_hasCached.load(std::memory_order_relaxed)) EvictAll("refresh on new exterior enter");
            AcquireSRWLockExclusive(&g_lock);
            g_cachedWorldSpace = ReadTesWorldSpaceSafe(tes);
            ReleaseSRWLockExclusive(&g_lock);
            g_enterCells.store(0, std::memory_order_relaxed);
            g_enterRefs.store(0, std::memory_order_relaxed);
            g_enterCombined.store(0, std::memory_order_relaxed);
            g_inLoadInterior.store(true, std::memory_order_relaxed);
            g_allowCacheEnter.store(true, std::memory_order_relaxed);
        }
        return;
    }

    // stage == 1 (after o_LoadInterior)
    const bool didCache = g_inLoadInterior.exchange(false, std::memory_order_relaxed)
                       && g_allowCacheEnter.exchange(false, std::memory_order_relaxed);
    if (!g_hasCached.load(std::memory_order_relaxed)) return;

    ramprof::Snap m; ramprof::Read(&m);
    const ramprof::Profile& p = ramprof::Get();
    if (m.commit > 0 && (m.workingSet > p.extHoldWsMax || m.commit > p.extHoldCommitMax
        || m.availCommit < p.extHoldAvailCommitMin || m.memoryLoad >= p.extHoldLoadMax)) {
        EvictAll("post-LoadInterior memory guard");
        return;
    }
    if (didCache) {
        Log("extcache: cached %u exterior cells (%u ref 3Ds, %u precombine sets; ws %.0f MB, commit %.0f MB, availCommit %.0f MB, load %u%%, blas %.1f MB)",
            g_enterCells.load(std::memory_order_relaxed),
            g_enterRefs.load(std::memory_order_relaxed),
            g_enterCombined.load(std::memory_order_relaxed),
            m.workingSet / 1048576.0, m.commit / 1048576.0, m.availCommit / 1048576.0,
            m.memoryLoad, scene.blasBytes / 1048576.0);
    }
}

static void OnLeaveInterior(int stage, void* tes)
{
    (void)tes;
    if (!Enabled()) return;
    if (stage == 0) return;

    std::vector<void*> list;
    AcquireSRWLockExclusive(&g_lock);
    list.swap(g_cachedCells);
    g_cachedWorldSpace = nullptr;
    g_hasCached.store(false, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);

    if (list.empty()) return;

    unsigned reused = 0, released = 0;
    for (void* cell : list) {
        uint16_t flags = 0; uint8_t state = 0;
        if (!ReadCellHeaderSafe(cell, &flags, &state)) continue;
        if (state >= 6u) {
            ++reused;
        } else if (!(flags & 1u) && state == 4u) {
            ReleaseCachedCell3D(cell);
            ++released;
        }
    }

    if (reused > 0) {
        const unsigned long long hits = g_hits.fetch_add(1, std::memory_order_relaxed) + 1;
        g_cellsReusedTotal.fetch_add(reused, std::memory_order_relaxed);
        g_restoreHoldActive.store(true, std::memory_order_relaxed);
        g_blasGraceUntilFrame.store(scene.frame + 360ULL, std::memory_order_relaxed);
        Log("extcache: HIT! reused %u/%zu cached exterior cells (%u non-overlapping released; %llu hits so far; blas %.1f MB ready)",
            reused, list.size(), released, hits, scene.blasBytes / 1048576.0);
    } else {
        g_restoreHoldActive.store(false, std::memory_order_relaxed);
        Log("extcache: miss on exit (0/%zu reused, %u non-overlapping released)", list.size(), released);
    }
}

static void OnCellDetach(void* cell, unsigned char detachHavok, unsigned char duringUnload, void (*orig)(void*, unsigned char, unsigned char))
{
    if (!Enabled() || !cell) {
        orig(cell, detachHavok, duringUnload);
        return;
    }
    uint16_t flags = 0; uint8_t state = 0;
    const bool valid = ReadCellHeaderSafe(cell, &flags, &state);
    const bool isExt = valid && ((flags & 1u) == 0);
    const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));

    if (isExt && !detachHavok && !duringUnload
        && g_inLoadInterior.load(std::memory_order_relaxed)
        && g_allowCacheEnter.load(std::memory_order_relaxed)
        && (state == 7u || state == 8u)
        && !IsSaveLoadingSafe(exe)) {
        t_cachingExteriorDetach = true;
        orig(cell, detachHavok, duringUnload);
        t_cachingExteriorDetach = false;
        AddCachedCell(cell);
        g_enterCells.fetch_add(1, std::memory_order_relaxed);
        g_cellsCachedTotal.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    if (isExt && (state == 7u || state == 8u) && g_hasCached.load(std::memory_order_relaxed)) {
        RemoveOneCached(cell);
    }
    orig(cell, detachHavok, duringUnload);
}

static int KeepRef3D(void* cell)
{
    (void)cell;
    if (!t_cachingExteriorDetach) return 0;
    g_enterRefs.fetch_add(1, std::memory_order_relaxed);
    g_refsKeptTotal.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

static int SkipCombinedDetach(void* cell)
{
    (void)cell;
    if (t_cachingExteriorDetach && !t_forceCombinedDetach) {
        g_enterCombined.fetch_add(1, std::memory_order_relaxed);
        g_combinedKeptTotal.fetch_add(1, std::memory_order_relaxed);
        return 1;
    }
    return 0;
}

static void OnUnloadCell(void* cell)
{
    if (!g_hasCached.load(std::memory_order_relaxed) || !cell) return;
    if (RemoveOneCached(cell)) {
        ReleaseCachedCell3D(cell);
    }
}

static void OnPurge(void* tes)
{
    (void)tes;
    if (g_hasCached.load(std::memory_order_relaxed)) {
        EvictAll("PurgeBufferedCells");
    }
}

static void OnSetWorldSpace(void* tes, void* world)
{
    (void)tes;
    if (!g_hasCached.load(std::memory_order_relaxed) || !world) return;
    AcquireSRWLockShared(&g_lock);
    void* const cachedWs = g_cachedWorldSpace;
    ReleaseSRWLockShared(&g_lock);
    if (cachedWs && world != cachedWs) {
        EvictAll("SetWorldSpace");
    }
}

static bool HoldExteriorBlas()
{
    if (!Enabled()) return false;
    if (scene.blasBytes > ramprof::Get().blasHoldMax) return false;
    if (g_hasCached.load(std::memory_order_relaxed) && loadhold::IsInteriorNow()) return true;
    const unsigned long long grace = g_blasGraceUntilFrame.load(std::memory_order_relaxed);
    return grace > 0 && scene.frame <= grace;
}

static bool FastRestoreHold()
{
    return g_restoreHoldActive.load(std::memory_order_relaxed);
}

static void ClearRestoreHold()
{
    g_restoreHoldActive.store(false, std::memory_order_relaxed);
}

}   // namespace extcache

extern "C" __declspec(dllexport) void __cdecl F4RHI_ExtCacheBind(void (*origDetachCombined)(void*)) { extcache::g_origDetachCombinedArt = origDetachCombined; }
extern "C" __declspec(dllexport) void __cdecl F4RHI_ExtCacheLoadInterior(int stage, void* tes, void* cell) { extcache::OnLoadInterior(stage, tes, cell); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_ExtCacheLeaveInterior(int stage, void* tes) { extcache::OnLeaveInterior(stage, tes); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_ExtCacheCellDetach(void* cell, unsigned char detachHavok, unsigned char duringUnload, void (*orig)(void*, unsigned char, unsigned char)) { extcache::OnCellDetach(cell, detachHavok, duringUnload, orig); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_ExtCacheKeepRef3D(void* cell) { return extcache::KeepRef3D(cell); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_ExtCacheSkipCombinedDetach(void* cell) { return extcache::SkipCombinedDetach(cell); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_ExtCacheOnUnloadCell(void* cell) { extcache::OnUnloadCell(cell); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_ExtCacheOnPurge(void* tes) { extcache::OnPurge(tes); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_ExtCacheOnSetWorldSpace(void* tes, void* world) { extcache::OnSetWorldSpace(tes, world); }
