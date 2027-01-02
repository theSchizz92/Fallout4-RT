// door_preload.inl: Phase 4 predictive door pre-streaming via ExtraTeleport (F4RHI_DOORPRELOAD=1).
// Part of f4rhi.cpp (included right after hitch/ext_cell_cache.inl).
//
// How it works (byte-verified against Fallout4.exe 1.10.163.0 & f4_decomp):
//   - Hooks the single CALL site to PlayerCharacter::PreloadLinkedAreas (0x140e9df4e -> 0x140ebe2a0) inside
//     PlayerCharacter::Update on the Main Gameplay Simulation Thread (never runs on menus/loading/render thread).
//   - Unlike Bethesda's disabled vanilla PreloadLinkedAreas (bPreloadLinkedAreas=0), which aggressively calls
//     TES::ClearOldestBufferedCell() and destroys Phase 3 extcache whenever the player walks away from a door,
//     door_preload.inl:
//       1. Scans BGSLoadedReferenceCollection::EnumTeleportDoorsCloseToPoint (0x14037a860) every ~200 ms.
//       2. Scores nearby enabled ExtraTeleport doors by distance and 2D player facing direction, selecting at most
//          doorPreloadMaxTargets (1 on 16 GB RAM, 2 on 32 GB+ RAM) guarded by ramprof::Profile.
//       3. For cold interior targets: calls TES::PreloadInterior (0x1400fc340) -> ExteriorCellLoader::QueueCellLoad
//          at IO_TASK_PRIORITY_VERY_LOW (5), which preloads .csg precombines (BGSCombinedCellGeometryDB::RequestPreload),
//          temp refs, 3D, NIF meshes (ba2_ahead) and textures (tex_ahead) into pInteriorBuffer.
//       4. For exterior / child-WorldSpace targets (e.g. Diamond City / Goodneighbor gates or uncached exits):
//          preserves Phase 3 extcache when already cached, otherwise calls TES::PreloadWorld(..., /*bufferSingleCell=*/true)
//          (0x1400fc0d0) into isolated PreloadedExtCellBufferA without mutating pGridCellA or iSaveGridX/Y.
//       5. When walking beyond cancelDist, cancels still-pending (state==0) CellLoaderTasks via
//          ExteriorCellLoader::TryCancelTaskByKey (0x140392ed0) without evicting already-buffered cells.
namespace doorpreload {

struct Config {
    double scanMs = 200.0;
    float enterDist = 600.0f;
    float cancelDist = 950.0f;
};

static const Config& Cfg()
{
    static const Config c = [] {
        Config v;
        const ramprof::Profile& p = ramprof::Get();
        v.enterDist = p.doorPreloadEnterDist;
        v.cancelDist = p.doorPreloadCancelDist;
        char e[32] = "";
        if (GetEnvironmentVariableA("F4RHI_DOORPRELOAD_MS", e, sizeof e)) {
            const double ms = atof(e);
            if (ms >= 50.0 && ms <= 1000.0) v.scanMs = ms;
        }
        if (GetEnvironmentVariableA("F4RHI_DOORPRELOAD_DIST", e, sizeof e)) {
            const float d = (float)atof(e);
            if (d >= 150.0f && d <= 3000.0f) {
                v.enterDist = d;
                v.cancelDist = d + 350.0f;
            }
        }
        if (GetEnvironmentVariableA("F4RHI_DOORPRELOAD_CANCEL", e, sizeof e)) {
            const float d = (float)atof(e);
            if (d >= v.enterDist + 100.0f && d <= 4500.0f) v.cancelDist = d;
        }
        return v;
    }();
    return c;
}

static bool Enabled()
{
    char e[16] = "";
    return f4opt::Env("F4RHI_DOORPRELOAD", e, sizeof e) && e[0] != '0';
}

struct PlayerSnap {
    void* tes = nullptr;
    void* loadedRefs = nullptr;
    void* extLoader = nullptr;
    void* interiorCell = nullptr;
    void* worldSpace = nullptr;
    void* playerParentCell = nullptr;
    int32_t curGridX = 0, curGridY = 0;
    int32_t saveGridX = 0x7fffffff, saveGridY = 0x7fffffff;
    float pos[3] = {};
    float rotZ = 0.0f;
    bool runningCellTests = false;
};

struct DoorList {
    enum { kMax = 32 };
    void* refs[kMax];
    unsigned count;
};

struct DoorInfo {
    void* doorRef = nullptr;
    void* doorParentCell = nullptr;
    void* targetCell = nullptr;
    void* targetWorld = nullptr;
    uint32_t doorFormID = 0;
    uint32_t targetCellFormID = 0;
    uint32_t targetWorldFormID = 0;
    uint16_t targetCellFlags = 0;
    uint8_t targetCellState = 0;
    bool targetBuffered = false;
    float doorPos[3] = {};
    float targetPos[3] = {};
};

struct Candidate {
    DoorInfo info;
    bool isInterior = false;
    int cellX = 0, cellY = 0;
    float dist = 0.0f;
    float score = 0.0f;
};

struct ActiveTarget {
    bool used = false;
    bool isInterior = false;
    bool canceled = false;
    uint8_t wave = 0;               // 0 = wave 1 done, 1 = wave 2 done, 2 = wave 3 (.csg 5x5) done
    uint8_t cancelKeyCount = 0;
    uint16_t csgQueued = 0;
    void* cell = nullptr;
    void* world = nullptr;
    uint32_t cancelKeys[9] = {};
    int8_t queuedOffsets[9][2] = {};
    uint32_t doorFormID = 0;
    uint32_t targetFormID = 0;
    int cellX = 0, cellY = 0;
    float doorPos[3] = {};
    double queuedAtMs = 0.0;
};

static const int8_t kKernel3x3[9][2] = {
    { 0, 0 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
    { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 }
};

static ActiveTarget g_active[4] = {};
static double g_lastScanMs = 0.0;
static double g_cooldownUntilMs = 0.0;
static double g_nextEvictMs = 0.0;
static bool g_memSkipLoggedThisArea = false;

static std::atomic<unsigned long long> g_warmedTotal{ 0 };
static std::atomic<unsigned long long> g_hitsTotal{ 0 };
static std::atomic<unsigned long long> g_cancelsTotal{ 0 };
static std::atomic<unsigned long long> g_memSkipsTotal{ 0 };
static std::atomic<unsigned long long> g_reclaimsTotal{ 0 };
static std::atomic<unsigned long long> g_preloadedProtectedTotal{ 0 };

// Deterministic A/B benchmark helper state (doortest snap_int / snap_any / snap_world / enter / reclaim)
static std::atomic<int> g_testSnapMode{ 0 };         // 1 = snap_int, 2 = snap_any, 3 = snap_world
static std::atomic<uint32_t> g_testDoorFormID{ 0 };
static std::atomic<bool> g_testMovePending{ false };
static std::atomic<bool> g_testReclaimPending{ false };

// --- Plain-C SEH helpers (no C++ unwinding objects inside __try, avoiding MSVC C2712) -----------------------------------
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

static bool ReadPlayerAndTesSafe(const char* exe, const void* player, PlayerSnap* out)
{
    memset(out, 0, sizeof *out);
    out->saveGridX = 0x7fffffff;
    out->saveGridY = 0x7fffffff;
    __try {
        if (!exe || !player) return false;
        void* tes = *reinterpret_cast<void* const*>(exe + RVA(0x5aa4288));
        void* loadedRefs = *reinterpret_cast<void* const*>(exe + 0x59d64c8);   // (one version: 1.10.163)
        void* extLoader = *reinterpret_cast<void* const*>(exe + 0x59d66b0);   // (one version: 1.10.163)
        if (!tes || !loadedRefs || !extLoader) return false;

        const char* t = static_cast<const char*>(tes);
        const char* p = static_cast<const char*>(player);
        out->tes = tes;
        out->loadedRefs = loadedRefs;
        out->extLoader = extLoader;
        out->curGridX = *reinterpret_cast<const int32_t*>(t + 0x48);
        out->curGridY = *reinterpret_cast<const int32_t*>(t + 0x4c);
        out->interiorCell = *reinterpret_cast<void* const*>(t + 0x58);
        out->saveGridX = *reinterpret_cast<const int32_t*>(t + 0x78);
        out->saveGridY = *reinterpret_cast<const int32_t*>(t + 0x7c);
        out->runningCellTests = (*reinterpret_cast<const uint8_t*>(t + 0xc5) != 0)
                             || (*reinterpret_cast<const uint8_t*>(t + 0xc6) != 0);
        out->worldSpace = *reinterpret_cast<void* const*>(t + 0xd8);

        out->playerParentCell = *reinterpret_cast<void* const*>(p + 0xb8);
        out->rotZ = *reinterpret_cast<const float*>(p + 0xc8);
        const float* loc = reinterpret_cast<const float*>(p + 0xd0);
        out->pos[0] = loc[0];
        out->pos[1] = loc[1];
        out->pos[2] = loc[2];
        return out->playerParentCell != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// CRITICAL (0x14037c5c0): callback returning true STOPS enumeration; false CONTINUES!
static bool __fastcall EnumDoorCb(void* doorRef, int64_t ctx)
{
    DoorList* list = reinterpret_cast<DoorList*>(ctx);
    if (!doorRef || !list) return false;
    if (list->count >= DoorList::kMax) return true;
    list->refs[list->count++] = doorRef;
    return list->count >= DoorList::kMax;
}

static void EnumDoorsSafe(const char* exe, const void* loadedRefs, const float pos[3], float radius, DoorList* out)
{
    out->count = 0;
    __try {
        auto fn = reinterpret_cast<void (__fastcall*)(const void*, const float*, float, const float*, float,
            bool (__fastcall*)(void*, int64_t), int64_t)>(const_cast<char*>(exe + 0x37a860));   // (one version: 1.10.163)
        fn(loadedRefs, pos, radius, pos, radius, &EnumDoorCb, reinterpret_cast<int64_t>(out));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out->count = 0;
    }
}

static bool InspectDoorSafe(const char* exe, void* tes, void* doorRef, DoorInfo* out)
{
    memset(out, 0, sizeof *out);
    __try {
        if (!doorRef || !tes) return false;
        const char* r = static_cast<const char*>(doorRef);
        const uint32_t formFlags = *reinterpret_cast<const uint32_t*>(r + 0x10);
        if (formFlags & 0x800u) return false;   // disabled reference

        auto getTeleport = reinterpret_cast<void* (__fastcall*)(const void*)>(const_cast<char*>(exe + 0x47fc20));   // (one version: 1.10.163)
        void* tel = getTeleport(doorRef);
        if (!tel) return false;

        out->doorRef = doorRef;
        out->doorFormID = *reinterpret_cast<const uint32_t*>(r + 0x14);
        out->doorParentCell = *reinterpret_cast<void* const*>(r + 0xb8);
        const float* dloc = reinterpret_cast<const float*>(r + 0xd0);
        out->doorPos[0] = dloc[0];
        out->doorPos[1] = dloc[1];
        out->doorPos[2] = dloc[2];

        const float* tloc = reinterpret_cast<const float*>(static_cast<const char*>(tel) + 0x0c);
        out->targetPos[0] = tloc[0];
        out->targetPos[1] = tloc[1];
        out->targetPos[2] = tloc[2];

        auto getTelCell = reinterpret_cast<void* (__fastcall*)(void*)>(const_cast<char*>(exe + 0xdffb0));   // (one version: 1.10.163)
        auto getTelWorld = reinterpret_cast<void* (__fastcall*)(void*)>(const_cast<char*>(exe + 0xe00d0));   // (one version: 1.10.163)
        out->targetCell = getTelCell(tel);
        out->targetWorld = getTelWorld(tel);

        if (out->targetCell) {
            const char* c = static_cast<const char*>(out->targetCell);
            out->targetCellFormID = *reinterpret_cast<const uint32_t*>(c + 0x14);
            out->targetCellFlags = *reinterpret_cast<const uint16_t*>(c + 0x40);
            out->targetCellState = *reinterpret_cast<const uint8_t*>(c + 0x44);
            if (out->targetCellFlags & 1u) {
                auto isIntBuf = reinterpret_cast<bool (__fastcall*)(void*, const void*)>(const_cast<char*>(exe + 0x100450));   // (one version: 1.10.163)
                out->targetBuffered = isIntBuf(tes, out->targetCell);
            } else {
                auto isExtBuf = reinterpret_cast<bool (__fastcall*)(void*, const void*)>(const_cast<char*>(exe + 0x100720));   // (one version: 1.10.163)
                out->targetBuffered = isExtBuf(tes, out->targetCell);
            }
        }
        if (out->targetWorld) {
            out->targetWorldFormID = *reinterpret_cast<const uint32_t*>(static_cast<const char*>(out->targetWorld) + 0x14);
        }
        return (out->targetCell != nullptr) || (out->targetWorld != nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void PreloadInteriorSafe(const char* exe, void* tes, void* cell)
{
    __try {
        if (!tes || !cell) return;
        auto fn = reinterpret_cast<void (__fastcall*)(void*, void*)>(const_cast<char*>(exe + 0xfc340));   // (one version: 1.10.163)
        fn(tes, cell);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// CRITICAL: ALWAYS pass bufferSingleCell=true (isolated PreloadedExtCellBufferA, never mutates pGridCellA / extcache!).
static void PreloadWorldSingleSafe(const char* exe, void* tes, void* world, int cx, int cy)
{
    __try {
        if (!tes || !world) return;
        auto fn = reinterpret_cast<void (__fastcall*)(void*, void*, int, int, bool)>(const_cast<char*>(exe + 0xfc0d0));   // (one version: 1.10.163)
        fn(tes, world, cx, cy, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static void TryCancelTaskSafe(const char* exe, void* extLoader, uint32_t key)
{
    __try {
        if (!extLoader || !key) return;
        auto fn = reinterpret_cast<void (__fastcall*)(void*, uint32_t)>(const_cast<char*>(exe + 0x392ed0));   // (one version: 1.10.163)
        fn(extLoader, key);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Non-blocking .csg precombine preload (0x14035d830, priority 5 = IO_TASK_PRIORITY_VERY_LOW).
// Never call CDX::PreloadGrid (0x14035db90), which blocks on BSSystemFileStreamer::WaitInactive(30000).
static bool RequestCsgPreloadSafe(const char* exe, uint32_t worldFormID, int cx, int cy, void* world)
{
    if (GameNew() || !exe || !world || !worldFormID) return false;
    __try {
        void* spTask = nullptr;
        auto fn = reinterpret_cast<uint32_t (__fastcall*)(uint32_t, int, int, void*, void**, int)>(const_cast<char*>(exe + 0x35d830));   // (one version: 1.10.163)
        const uint32_t err = fn(worldFormID, cx, cy, world, &spTask, 5);
        if (spTask) {
            volatile long* refCnt = reinterpret_cast<volatile long*>(static_cast<char*>(spTask) + 0x30);
            if (_InterlockedDecrement(refCnt) == 0) {
                auto releaseFn = *reinterpret_cast<void (__fastcall* const*)(void*, uint32_t)>(*reinterpret_cast<void* const*>(spTask));
                releaseFn(spTask, 1u);
            }
            return true;
        }
        return err == 0u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Evicts at most 1 stale, detached interior cell from the LRU tail of TES::pInteriorBuffer (idx = cap-1 down to 1).
// Never touches idx 0, TransitionCellA (formFlags & 0x10), locked cells, active/nearby targets, or extcache exterior cells.
static bool EvictOneStaleInteriorSafe(const char* exe, const PlayerSnap& snap, const Candidate* cands, unsigned candCount, uint32_t* outFormID)
{
    *outFormID = 0;
    if (GameNew() || !exe || !snap.tes) return false;
    __try {
        void** intBuf = *reinterpret_cast<void** const*>(static_cast<const char*>(snap.tes) + 0x60);
        const uint32_t intCap = *reinterpret_cast<const uint32_t*>(exe + 0x36d4870);   // (one version: 1.10.163)
        if (!intBuf || intCap < 2u || intCap > 64u) return false;

        auto isRefLocked = reinterpret_cast<bool (__fastcall*)(void*)>(const_cast<char*>(exe + 0x3c1ff0));   // (one version: 1.10.163)
        auto removeIntCell = reinterpret_cast<void (__fastcall*)(void*, void*)>(const_cast<char*>(exe + 0xfbd00));   // (one version: 1.10.163)

        for (int idx = static_cast<int>(intCap) - 1; idx >= 1; --idx) {
            void* cell = intBuf[idx];
            if (!cell) continue;
            if (cell == snap.interiorCell || cell == snap.playerParentCell) continue;

            bool busy = false;
            for (unsigned c = 0; c < candCount; ++c) {
                if (cands[c].info.targetCell == cell) { busy = true; break; }
            }
            if (busy) continue;
            for (int k = 0; k < 4; ++k) {
                if (g_active[k].used && !g_active[k].canceled && g_active[k].cell == cell) { busy = true; break; }
            }
            if (busy) continue;

            const char* cp = static_cast<const char*>(cell);
            const uint32_t formFlags = *reinterpret_cast<const uint32_t*>(cp + 0x10);
            const uint32_t formID = *reinterpret_cast<const uint32_t*>(cp + 0x14);
            const uint16_t cellFlags = *reinterpret_cast<const uint16_t*>(cp + 0x40);
            const uint8_t cellState = *reinterpret_cast<const uint8_t*>(cp + 0x44);

            if ((cellFlags & 1u) == 0u) continue;          // interior cells only
            if ((formFlags & 0x30u) != 0u) continue;       // skip TransitionCellA (0x10) and deleted (0x20)
            if (cellState != 4u && cellState != 5u) continue; // detached buffered only
            if (isRefLocked(cell)) continue;

            removeIntCell(snap.tes, cell);
            *outFormID = formID;
            return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void AddCancelKey(ActiveTarget& a, uint32_t key, int dx, int dy)
{
    for (uint8_t i = 0; i < a.cancelKeyCount; ++i) {
        if (a.cancelKeys[i] == key) return;
    }
    if (a.cancelKeyCount < 9u) {
        a.cancelKeys[a.cancelKeyCount] = key;
        a.queuedOffsets[a.cancelKeyCount][0] = static_cast<int8_t>(dx);
        a.queuedOffsets[a.cancelKeyCount][1] = static_cast<int8_t>(dy);
        ++a.cancelKeyCount;
    }
}

static bool HasQueuedOffset(const ActiveTarget& a, int dx, int dy)
{
    for (uint8_t i = 0; i < a.cancelKeyCount; ++i) {
        if (a.queuedOffsets[i][0] == dx && a.queuedOffsets[i][1] == dy) return true;
    }
    return false;
}

static void QueueWorldCell(const char* exe, void* tes, ActiveTarget& a, int dx, int dy)
{
    const int tx = a.cellX + dx;
    const int ty = a.cellY + dy;
    const uint32_t key = (static_cast<uint32_t>(tx) << 16) | static_cast<uint16_t>(ty);
    PreloadWorldSingleSafe(exe, tes, a.world, tx, ty);
    AddCancelKey(a, key, dx, dy);
}

static bool CheckInteriorReadySafe(const char* exe, void* tes, const void* cell, uint32_t* outFormID, uint8_t* outState)
{
    *outFormID = 0;
    *outState = 0;
    __try {
        if (!tes || !cell) return false;
        const char* c = static_cast<const char*>(cell);
        *outFormID = *reinterpret_cast<const uint32_t*>(c + 0x14);
        *outState = *reinterpret_cast<const uint8_t*>(c + 0x44);
        auto isIntBuf = reinterpret_cast<bool (__fastcall*)(void*, const void*)>(const_cast<char*>(exe + 0x100450));   // (one version: 1.10.163)
        return isIntBuf(tes, cell) || (*outState >= 4u && *outState <= 8u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void RunConsoleCmdSafe(const char* exe, const char* cmd)
{
    __try {
        if (!exe || !cmd || !cmd[0]) return;
        auto fn = reinterpret_cast<void (__fastcall*)(const char*)>(const_cast<char*>(exe + RVA(0x125b4a0)));
        fn(cmd);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static int CellCoordFromFloat(float v)
{
    float trunc = (float)(int)v;
    if (!(v - trunc >= 0.0f)) trunc -= 1.0f;
    return (int)trunc >> 12;
}

static float Dist3D(const float a[3], const float b[3])
{
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

static void ClearActive()
{
    for (int i = 0; i < 4; ++i) g_active[i] = ActiveTarget{};
    g_memSkipLoggedThisArea = false;
}

static void InitOnce()
{
    static bool done = false;
    if (done) return;
    done = true;
    const ramprof::Profile& p = ramprof::Get();
    const Config& c = Cfg();
    if (!Enabled()) {
        Log("doorpreload: off (F4RHI_DOORPRELOAD=0; profile=%s -> %u GB tier)", p.modeName, p.tier);
        return;
    }
    Log("doorpreload: active (F4RHI_DOORPRELOAD=1, profile=%s -> %u GB tier; dist=%.0f u / %.1f m, cancel=%.0f u, scan=%.0f ms, maxTargets=%u, ws<=%.1f GB, commit<=%.1f GB)",
        p.modeName, p.tier, c.enterDist, c.enterDist / 70.0f, c.cancelDist, c.scanMs, p.doorPreloadMaxTargets,
        p.doorPreloadWsMax / 1073741824.0, p.doorPreloadCommitMax / 1073741824.0);
}

// Executed from F4RHI_Frame (same thread as F4RHI_CONSOLE): startup log + deferred doortest player.moveto
static void Frame()
{
    if (OnMainThread()) InitOnce();
    if (g_testMovePending.exchange(false, std::memory_order_acq_rel)) {
        const uint32_t id = g_testDoorFormID.load(std::memory_order_relaxed);
        if (id) {
            char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
            char cmd[64];
            sprintf_s(cmd, "player.moveto %08X", id);
            RunConsoleCmdSafe(exe, cmd);
            Log("doortest: %s", cmd);
        }
    }
}

static void ServiceDoorTestSnap(const char* exe, const PlayerSnap& snap)
{
    const int mode = g_testSnapMode.exchange(0, std::memory_order_acq_rel);
    if (!mode) return;

    DoorList list;
    const float radius = (mode == 3) ? 12000.0f : 6000.0f;
    EnumDoorsSafe(exe, snap.loadedRefs, snap.pos, radius, &list);

    bool haveBest = false;
    DoorInfo bestInfo = {};
    bool bestPref = false;
    float bestDist = 1e30f;

    for (unsigned i = 0; i < list.count; ++i) {
        DoorInfo di;
        if (!InspectDoorSafe(exe, snap.tes, list.refs[i], &di)) continue;
        if (!di.doorFormID) continue;

        const bool isInt = (di.targetCell != nullptr) && ((di.targetCellFlags & 1u) != 0);
        if (mode == 1) {
            if (!isInt) continue;
            if (di.targetCell == snap.interiorCell) continue;
        } else if (mode == 3) {
            if (isInt || !di.targetWorld) continue;
        } else {
            if (isInt && di.targetCell == snap.interiorCell) continue;
        }

        const bool pref = (mode == 1)
            ? (!di.targetBuffered && di.targetCellState < 4u)
            : (mode == 3)
                ? (di.targetWorld != snap.worldSpace)
                : true;
        const float d = Dist3D(snap.pos, di.doorPos);

        // Deterministic selection: prefer cold interiors (mode 1) or cross-WorldSpace gates (mode 3), then closest bucket (32 u), then lowest FormID
        bool better = false;
        if (!haveBest) {
            better = true;
        } else if ((mode == 1 || mode == 3) && pref != bestPref) {
            better = pref;
        } else {
            const int bNew = (int)(d / 32.0f);
            const int bOld = (int)(bestDist / 32.0f);
            if (bNew != bOld) better = (bNew < bOld);
            else better = (di.doorFormID < bestInfo.doorFormID);
        }
        if (better) {
            haveBest = true;
            bestInfo = di;
            bestPref = pref;
            bestDist = d;
        }
    }

    if (haveBest) {
        g_testDoorFormID.store(bestInfo.doorFormID, std::memory_order_release);
        g_testMovePending.store(true, std::memory_order_release);
        const bool isInt = (bestInfo.targetCell != nullptr) && ((bestInfo.targetCellFlags & 1u) != 0);
        Log("doortest: snapped to door %08X (dist %.0f u) -> target %p (form %08X, interior=%d, pref=%d)",
            bestInfo.doorFormID, bestDist, isInt ? bestInfo.targetCell : bestInfo.targetWorld,
            isInt ? bestInfo.targetCellFormID : bestInfo.targetWorldFormID, isInt ? 1 : 0, bestPref ? 1 : 0);
    } else {
        g_testDoorFormID.store(0, std::memory_order_release);
        Log("doortest: no matching teleport door found within %.0f u (mode=%d, scanned=%u)", radius, mode, list.count);
    }
}

static void Console(const char* args)
{
    if (!args) return;
    if (!strcmp(args, "snap_int")) {
        g_testSnapMode.store(1, std::memory_order_release);
        Log("doortest: queued snap_int");
    } else if (!strcmp(args, "snap_any")) {
        g_testSnapMode.store(2, std::memory_order_release);
        Log("doortest: queued snap_any");
    } else if (!strcmp(args, "snap_world")) {
        g_testSnapMode.store(3, std::memory_order_release);
        Log("doortest: queued snap_world");
    } else if (!strcmp(args, "reclaim")) {
        g_testReclaimPending.store(true, std::memory_order_release);
        Log("doortest: queued reclaim");
    } else if (!strcmp(args, "enter")) {
        const uint32_t id = g_testDoorFormID.load(std::memory_order_acquire);
        if (!id) {
            Log("doortest: enter skipped (no snapped door)");
            return;
        }
        char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
        char cmd[64];
        sprintf_s(cmd, "prid %08X", id);
        RunConsoleCmdSafe(exe, cmd);
        RunConsoleCmdSafe(exe, "unlock");
        RunConsoleCmdSafe(exe, "activate player");
        Log("doortest: activated door %08X", id);
    }
}

static int Tick(void* player)
{
    if (GameNew()) return 0;
    char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
    PlayerSnap snap;
    const bool snapOk = ReadPlayerAndTesSafe(exe, player, &snap);
    if (snapOk && g_testSnapMode.load(std::memory_order_acquire) != 0) {
        ServiceDoorTestSnap(exe, snap);
    }
    if (snapOk && !snap.runningCellTests && !IsSaveLoadingSafe(exe) && g_testReclaimPending.exchange(false, std::memory_order_acq_rel)) {
        const size_t ba2Freed = ba2ahead::TrimIdleBuffers();
        uint32_t evictedId = 0;
        const bool evicted = EvictOneStaleInteriorSafe(exe, snap, nullptr, 0, &evictedId);
        ramprof::Snap m;
        ramprof::Read(&m);
        Log("doortest: reclaim trimmed %.1f MB BA2 spare, evicted interior=%d (%08X) (ws %.0f MB, commit %.0f MB, availCommit %.0f MB)",
            ba2Freed / 1048576.0, evicted ? 1 : 0, evictedId,
            m.workingSet / 1048576.0, m.commit / 1048576.0, m.availCommit / 1048576.0);
    }

    if (!Enabled()) return 0;

    const double now = NowMs();
    const Config& cfg = Cfg();
    if (now < g_cooldownUntilMs) return 1;
    if (now - g_lastScanMs < cfg.scanMs) return 1;
    g_lastScanMs = now;

    if (!snapOk || snap.runningCellTests || IsSaveLoadingSafe(exe)) return 1;

    // 1. Walk-away cancellation hysteresis for pending CellLoaderTasks (cancels all queued keys)
    bool hasPendingWaves = false;
    for (int i = 0; i < 4; ++i) {
        ActiveTarget& a = g_active[i];
        if (!a.used || a.canceled) continue;
        const float d = Dist3D(snap.pos, a.doorPos);
        if (d > cfg.cancelDist) {
            for (uint8_t m = 0; m < a.cancelKeyCount; ++m) {
                TryCancelTaskSafe(exe, snap.extLoader, a.cancelKeys[m]);
            }
            a.canceled = true;
            g_cancelsTotal.fetch_add(a.cancelKeyCount ? a.cancelKeyCount : 1u, std::memory_order_relaxed);
            Log("doorpreload: canceled %u pending task key(s) (primary %08X, walked %.1f m from door %08X)",
                (unsigned)a.cancelKeyCount, a.cancelKeyCount ? a.cancelKeys[0] : 0u, d / 70.0f, a.doorFormID);
        } else if (!a.isInterior && a.wave < 2u && d <= cfg.enterDist + 100.0f) {
            hasPendingWaves = true;
        }
    }

    // 2. Enumerate & score nearby teleport doors first (avoid RAM guard work/logs when no doors are nearby)
    DoorList list;
    EnumDoorsSafe(exe, snap.loadedRefs, snap.pos, cfg.enterDist, &list);

    const float fwdX = sinf(snap.rotZ);
    const float fwdY = cosf(snap.rotZ);
    Candidate cands[DoorList::kMax];
    unsigned candCount = 0;

    for (unsigned i = 0; i < list.count; ++i) {
        DoorInfo di;
        if (!InspectDoorSafe(exe, snap.tes, list.refs[i], &di)) continue;

        const float dx = di.doorPos[0] - snap.pos[0];
        const float dy = di.doorPos[1] - snap.pos[1];
        const float dz = di.doorPos[2] - snap.pos[2];
        const float dist = sqrtf(dx * dx + dy * dy + dz * dz);
        const float dist2d = sqrtf(dx * dx + dy * dy);
        const float dot = dist2d > 1.0f ? (dx * fwdX + dy * fwdY) / dist2d : 1.0f;

        if (dist > 260.0f && dot < -0.35f) continue;   // door is behind player while walking away

        const bool isInt = (di.targetCell != nullptr) && ((di.targetCellFlags & 1u) != 0);
        int cx = 0, cy = 0;

        if (isInt) {
            if (di.targetCell == snap.interiorCell) continue;
        } else {
            if (!di.targetWorld) continue;
            cx = CellCoordFromFloat(di.targetPos[0]);
            cy = CellCoordFromFloat(di.targetPos[1]);
            // Skip if already in active outdoor 5x5 grid
            if (!snap.interiorCell && di.targetWorld == snap.worldSpace
                && abs(cx - snap.curGridX) <= 2 && abs(cy - snap.curGridY) <= 2) {
                continue;
            }
            // CRITICAL: preserve Phase 3 extcache when returning to cached 5x5 exterior grid!
            if (snap.interiorCell && di.targetWorld == snap.worldSpace
                && snap.saveGridX != 0x7fffffff
                && abs(cx - snap.saveGridX) <= 1 && abs(cy - snap.saveGridY) <= 1
                && extcache::g_hasCached.load(std::memory_order_relaxed)) {
                continue;
            }
        }

        Candidate& c = cands[candCount++];
        c.info = di;
        c.isInterior = isInt;
        c.cellX = cx;
        c.cellY = cy;
        c.dist = dist;
        c.score = dist * (1.0f - 0.35f * dot);
    }

    if (candCount == 0 && !hasPendingWaves) return 1;

    // 3. RAM profile memory guard with safe LRU reclamation (BA2 spare trim + at most 1 stale detached interior)
    ramprof::Snap mem;
    ramprof::Read(&mem);
    const ramprof::Profile& prof = ramprof::Get();
    auto overCap = [&](const ramprof::Snap& s) -> bool {
        return s.commit == 0 || s.workingSet >= prof.doorPreloadWsMax
            || s.commit >= prof.doorPreloadCommitMax || s.availCommit < prof.doorPreloadAvailCommitMin;
    };

    if (overCap(mem)) {
        const size_t ba2Freed = ba2ahead::TrimIdleBuffers();
        if (ba2Freed > 0) ramprof::Read(&mem);
        if (overCap(mem) && now >= g_nextEvictMs && mem.workingSet < prof.doorPreloadWsMax + (1024ULL << 20)) {
            g_nextEvictMs = now + 2500.0;
            uint32_t evictedId = 0;
            if (EvictOneStaleInteriorSafe(exe, snap, cands, candCount, &evictedId)) {
                g_reclaimsTotal.fetch_add(1, std::memory_order_relaxed);
                ramprof::Read(&mem);
                Log("doorpreload: reclaimed stale interior %08X + %.1f MB BA2 spare -> ws %.0f MB, commit %.0f MB, availCommit %.0f MB",
                    evictedId, ba2Freed / 1048576.0,
                    mem.workingSet / 1048576.0, mem.commit / 1048576.0, mem.availCommit / 1048576.0);
            } else if (ba2Freed > 0 && !overCap(mem)) {
                Log("doorpreload: reclaimed %.1f MB BA2 spare -> ws %.0f MB, commit %.0f MB, availCommit %.0f MB",
                    ba2Freed / 1048576.0,
                    mem.workingSet / 1048576.0, mem.commit / 1048576.0, mem.availCommit / 1048576.0);
            }
        }
        if (overCap(mem)) {
            g_memSkipsTotal.fetch_add(1, std::memory_order_relaxed);
            if (!g_memSkipLoggedThisArea) {
                g_memSkipLoggedThisArea = true;
                Log("doorpreload: paused by RAM guard (ws %.0f MB, commit %.0f MB, availCommit %.0f MB)",
                    mem.workingSet / 1048576.0, mem.commit / 1048576.0, mem.availCommit / 1048576.0);
            }
            return 1;
        }
    }
    g_memSkipLoggedThisArea = false;

    // 4. Advance staggered cross-WorldSpace / exterior pre-warming waves (Wave 2: 3x3 kernel; Wave 3: outer 5x5 .csg)
    for (int i = 0; i < 4; ++i) {
        ActiveTarget& a = g_active[i];
        if (!a.used || a.canceled || a.isInterior || a.wave >= 2u) continue;
        if (Dist3D(snap.pos, a.doorPos) > cfg.enterDist + 100.0f) continue;

        if (a.wave == 0u) {
            const unsigned wantCells = (prof.tier >= 32 || mem.availCommit >= (4600ULL << 20)) ? 9u : 5u;
            for (unsigned k = a.cancelKeyCount; k < wantCells && k < 9u; ++k) {
                QueueWorldCell(exe, snap.tes, a, kKernel3x3[k][0], kKernel3x3[k][1]);
            }
            a.wave = 1u;
        } else if (a.wave == 1u) {
            if (a.targetFormID != 0 && (prof.tier >= 32 || mem.availCommit >= (3400ULL << 20))) {
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (HasQueuedOffset(a, dx, dy)) continue;
                        if (RequestCsgPreloadSafe(exe, a.targetFormID, a.cellX + dx, a.cellY + dy, a.world)) {
                            ++a.csgQueued;
                        }
                    }
                }
            }
            a.wave = 2u;
            Log("doorpreload: world %08X (%d,%d) waves complete (%u cells + %u outer .csg precombines queued)",
                a.targetFormID, a.cellX, a.cellY, (unsigned)a.cancelKeyCount, (unsigned)a.csgQueued);
        }
    }

    if (candCount == 0) return 1;

    // 5. Sort candidates by score ascending (best / closest-in-front first)
    for (unsigned i = 1; i < candCount; ++i) {
        Candidate key = cands[i];
        unsigned j = i;
        while (j > 0 && cands[j - 1].score > key.score) {
            cands[j] = cands[j - 1];
            --j;
        }
        cands[j] = key;
    }

    const unsigned maxTargets = prof.doorPreloadMaxTargets < 4u ? prof.doorPreloadMaxTargets : 4u;
    unsigned selected = 0;

    for (unsigned i = 0; i < candCount && selected < maxTargets; ++i) {
        const Candidate& c = cands[i];
        const uint32_t primaryKey = c.isInterior
            ? c.info.targetCellFormID
            : ((static_cast<uint32_t>(c.cellX) << 16) | static_cast<uint16_t>(c.cellY));

        // Deduplicate against already-active targets
        int slot = -1;
        bool alreadyActive = false;
        for (int k = 0; k < 4; ++k) {
            if (g_active[k].used && !g_active[k].canceled && g_active[k].isInterior == c.isInterior
                && ((c.isInterior && g_active[k].cell == c.info.targetCell)
                    || (!c.isInterior && g_active[k].world == c.info.targetWorld
                        && g_active[k].cellX == c.cellX && g_active[k].cellY == c.cellY))) {
                alreadyActive = true;
                g_active[k].doorPos[0] = c.info.doorPos[0];
                g_active[k].doorPos[1] = c.info.doorPos[1];
                g_active[k].doorPos[2] = c.info.doorPos[2];
                break;
            }
            if (slot < 0 && (!g_active[k].used || g_active[k].canceled)) slot = k;
        }
        ++selected;
        if (alreadyActive) continue;
        if (slot < 0) slot = 0;

        if (c.isInterior) {
            const bool alreadyWarm = c.info.targetBuffered || (c.info.targetCellState >= 4u && c.info.targetCellState <= 8u);
            PreloadInteriorSafe(exe, snap.tes, c.info.targetCell);

            ActiveTarget& a = g_active[slot];
            a = ActiveTarget{};
            a.used = true;
            a.isInterior = true;
            a.wave = 2u;
            a.cell = c.info.targetCell;
            AddCancelKey(a, primaryKey, 0, 0);
            a.doorFormID = c.info.doorFormID;
            a.targetFormID = c.info.targetCellFormID;
            a.doorPos[0] = c.info.doorPos[0];
            a.doorPos[1] = c.info.doorPos[1];
            a.doorPos[2] = c.info.doorPos[2];
            a.queuedAtMs = now;

            if (!alreadyWarm) {
                g_warmedTotal.fetch_add(1, std::memory_order_relaxed);
                Log("doorpreload: warming interior cell %p (form %08X) via door %08X at %.1f m (ws %.0f MB, commit %.0f MB, availCommit %.0f MB)",
                    c.info.targetCell, c.info.targetCellFormID, c.info.doorFormID, c.dist / 70.0f,
                    mem.workingSet / 1048576.0, mem.commit / 1048576.0, mem.availCommit / 1048576.0);
            }
        } else {
            ActiveTarget& a = g_active[slot];
            a = ActiveTarget{};
            a.used = true;
            a.isInterior = false;
            a.wave = 0u;
            a.world = c.info.targetWorld;
            a.doorFormID = c.info.doorFormID;
            a.targetFormID = c.info.targetWorldFormID;
            a.cellX = c.cellX;
            a.cellY = c.cellY;
            a.doorPos[0] = c.info.doorPos[0];
            a.doorPos[1] = c.info.doorPos[1];
            a.doorPos[2] = c.info.doorPos[2];
            a.queuedAtMs = now;

            const unsigned wave1Cells = (prof.tier >= 32 || mem.availCommit >= (3800ULL << 20)) ? 5u : 3u;
            for (unsigned k = 0; k < wave1Cells; ++k) {
                QueueWorldCell(exe, snap.tes, a, kKernel3x3[k][0], kKernel3x3[k][1]);
            }

            g_warmedTotal.fetch_add(1, std::memory_order_relaxed);
            Log("doorpreload: warming world %p (%08X) cell (%d,%d) wave 1 (%u cells) via door %08X at %.1f m (ws %.0f MB, commit %.0f MB, availCommit %.0f MB)",
                c.info.targetWorld, c.info.targetWorldFormID, c.cellX, c.cellY,
                (unsigned)a.cancelKeyCount, c.info.doorFormID, c.dist / 70.0f,
                mem.workingSet / 1048576.0, mem.commit / 1048576.0, mem.availCommit / 1048576.0);
        }
    }
    return 1;
}

static void OnEvent(int kind, void* arg)
{
    if (GameNew()) return;
    char* const exe = reinterpret_cast<char*>(GetModuleHandleA(nullptr));
    const double now = NowMs();

    if (kind == 1 && arg) {   // LoadInterior begin
        for (int i = 0; i < 4; ++i) {
            const ActiveTarget& a = g_active[i];
            if (a.used && a.isInterior && a.cell == arg) {
                void* tes = *reinterpret_cast<void* const*>(exe + RVA(0x5aa4288));
                uint32_t fid = a.targetFormID;
                uint8_t st = 0;
                const bool ready = CheckInteriorReadySafe(exe, tes, arg, &fid, &st);
                g_hitsTotal.fetch_add(1, std::memory_order_relaxed);
                Log("doorpreload: HIT! entering pre-warmed interior %p (form %08X; lead %.2f s, bufferedReady=%d, state=%u)",
                    arg, fid, (now - a.queuedAtMs) / 1000.0, ready ? 1 : 0, (unsigned)st);
                break;
            }
        }
        return;
    }
    if (kind == 2) {   // LeaveInterior begin
        for (int i = 0; i < 4; ++i) {
            const ActiveTarget& a = g_active[i];
            if (a.used && !a.isInterior) {
                g_hitsTotal.fetch_add(1, std::memory_order_relaxed);
                Log("doorpreload: HIT! leaving to pre-warmed world %p (%08X) cell (%d,%d) (cells=%u, outerCsg=%u, lead %.2f s)",
                    a.world, a.targetFormID, a.cellX, a.cellY, (unsigned)a.cancelKeyCount, (unsigned)a.csgQueued, (now - a.queuedAtMs) / 1000.0);
                break;
            }
        }
        return;
    }
    if (kind == 3 || kind == 4) {   // PurgeBufferedCells / SetWorldSpace
        ClearActive();
        return;
    }
    if (kind == 5 || kind == 6) {   // LoadInterior end / LeaveInterior end
        ClearActive();
        g_cooldownUntilMs = now + 1500.0;
    }
}

static void RemoveFromPreloadedExtArraySafe(const char* exe, void* cell)
{
    if (GameNew() || !exe || !cell) return;
    __try {
        void* arr = const_cast<char*>(exe + 0x58d0908);   // (one version: 1.10.163)
        auto removeFirst = reinterpret_cast<bool (__fastcall*)(void*, void* const*)>(const_cast<char*>(exe + 0x104a90));   // (one version: 1.10.163)
        void* item = cell;
        for (int k = 0; k < 64 && removeFirst(arr, &item); ++k) {}
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static bool IsCellInExtBufferOrLiveSafe(
    const char* exe,
    const void* tesIn,
    const void* cell,
    void** outTes,
    bool* outInExtBuf,
    bool* outIsLive,
    bool* outIsLocked,
    uint32_t* outFormID,
    uint8_t* outState)
{
    *outTes = nullptr;
    *outInExtBuf = false;
    *outIsLive = false;
    *outIsLocked = false;
    *outFormID = 0u;
    *outState = 0u;
    if (GameNew() || !exe || !cell) return false;
    __try {
        void* tes = tesIn ? const_cast<void*>(tesIn) : *reinterpret_cast<void* const*>(exe + RVA(0x5aa4288));
        *outTes = tes;
        const char* cp = static_cast<const char*>(cell);
        *outFormID = *reinterpret_cast<const uint32_t*>(cp + 0x14);
        const uint8_t state = *reinterpret_cast<const uint8_t*>(cp + 0x44);
        *outState = state;

        if (tes) {
            const char* tp = static_cast<const char*>(tes);
            void* const* extBuf = *reinterpret_cast<void* const* const*>(tp + 0x68);
            const uint32_t extCap = *reinterpret_cast<const uint32_t*>(exe + 0x36d4888);   // (one version: 1.10.163)
            if (extBuf && extCap > 0u && extCap <= 512u) {
                for (uint32_t i = 0u; i < extCap; ++i) {
                    if (extBuf[i] == cell) {
                        *outInExtBuf = true;
                        break;
                    }
                }
            }
            if (cell == *reinterpret_cast<void* const*>(tp + 0x58)) {
                *outIsLive = true;
            }
            const char* grid = *reinterpret_cast<const char* const*>(tp + 0x18);
            if (!*outIsLive && grid) {
                const uint32_t len = *reinterpret_cast<const uint32_t*>(grid + 0x10);
                void* const* gridCells = *reinterpret_cast<void* const* const*>(grid + 0x18);
                if (gridCells && len > 0u && len <= 16u) {
                    const uint32_t total = len * len;
                    for (uint32_t i = 0u; i < total; ++i) {
                        if (gridCells[i] == cell) {
                            *outIsLive = true;
                            break;
                        }
                    }
                }
            }
        }

        if (state >= 6u && state <= 8u) {
            *outIsLive = true;
        }
        if (!*outIsLive) {
            const char* player = *reinterpret_cast<const char* const*>(exe + RVA(0x5aa4388));
            if (player && *reinterpret_cast<void* const*>(player + 0xb8) == cell) {
                *outIsLive = true;
            }
        }

        auto isRefLocked = reinterpret_cast<bool (__fastcall*)(const void*)>(const_cast<char*>(exe + 0x3c1ff0));   // (one version: 1.10.163)
        *outIsLocked = isRefLocked(cell);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void CallAddExtBufSafe(void (*addExtBuf)(void*, void*), void* tes, void* cell)
{
    if (!addExtBuf || !tes || !cell) return;
    __try {
        addExtBuf(tes, cell);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Guards TES::AddToPreloadedExtCellBuffer (0x140100330): never insert a cell that is already
// buffered in TES::pExteriorBuffer or live/attached in the active grid / player parent cell.
static int OnAddPreloadedExt(void* tes, void* cell)
{
    if (GameNew()) return 1;
    if (!cell) return 0;
    const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
    void* resolvedTes = nullptr;
    bool inExtBuf = false, isLive = false, isLocked = false;
    uint32_t formID = 0u;
    uint8_t state = 0u;
    if (IsCellInExtBufferOrLiveSafe(exe, tes, cell, &resolvedTes, &inExtBuf, &isLive, &isLocked, &formID, &state)
        && (inExtBuf || isLive)) {
        RemoveFromPreloadedExtArraySafe(exe, cell);
        return 0;
    }
    return 1;
}

// Guards TES::AddToExteriorBuffer (0x1401007a0): strip any promoted exterior cell from
// PreloadedExtCellA so TES::FreeExteriorBuffer / ReloadGridCells never unload it later.
static void OnAddExtBuffer(void* tes, void* cell)
{
    (void)tes;
    if (GameNew() || !cell) return;
    const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
    RemoveFromPreloadedExtArraySafe(exe, cell);
}

// Guards TES::FreeExteriorBuffer (0x1401009ba) and TES::ReloadGridCells (0x1400ffafa) Loop 2:
// Bethesda unloads every entry of PreloadedExtCellA without checking cCellState, pExteriorBuffer,
// player->pParentCell, or IsRefListLocked. Block unloading live/buffered/locked cells and hand
// any untracked live/locked cell to TES::pExteriorBuffer so nothing leaks when PreloadedExtCellA clears.
static int CanUnloadPreloadedExt(void* cell, void (*addExtBuf)(void*, void*))
{
    if (GameNew()) return 1;
    if (!cell) return 0;
    const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
    void* tes = nullptr;
    bool inExtBuf = false, isLive = false, isLocked = false;
    uint32_t formID = 0u;
    uint8_t state = 0u;
    if (!IsCellInExtBufferOrLiveSafe(exe, nullptr, cell, &tes, &inExtBuf, &isLive, &isLocked, &formID, &state)) {
        return 0;
    }
    if (!inExtBuf && !isLive && !isLocked) {
        return 1;
    }
    if ((isLive || isLocked) && !inExtBuf && addExtBuf && tes) {
        CallAddExtBufSafe(addExtBuf, tes, cell);
    }
    const unsigned long long n = g_preloadedProtectedTotal.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 16) {
        Log("doorpreload: protected live/buffered cell %p (form %08X, state=%u, inExtBuf=%d, live=%d, locked=%d) from PreloadedExtCellA unload",
            cell, formID, (unsigned)state, inExtBuf ? 1 : 0, isLive ? 1 : 0, isLocked ? 1 : 0);
    }
    return 0;
}

}   // namespace doorpreload

extern "C" __declspec(dllexport) int __cdecl F4RHI_DoorPreloadTick(void* player) { return doorpreload::Tick(player); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_DoorPreloadEvent(int kind, void* arg) { doorpreload::OnEvent(kind, arg); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_DoorPreloadOnAddPreloadedExt(void* tes, void* cell) { return doorpreload::OnAddPreloadedExt(tes, cell); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_DoorPreloadOnAddExtBuffer(void* tes, void* cell) { doorpreload::OnAddExtBuffer(tes, cell); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_DoorPreloadCanUnloadPreloadedExt(void* cell, void (*addExtBuf)(void*, void*)) { return doorpreload::CanUnloadPreloadedExt(cell, addExtBuf); }
