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
    void* cell = nullptr;
    void* world = nullptr;
    uint32_t cancelKey = 0;
    uint32_t doorFormID = 0;
    uint32_t targetFormID = 0;
    int cellX = 0, cellY = 0;
    float doorPos[3] = {};
    double queuedAtMs = 0.0;
};

static ActiveTarget g_active[4] = {};
static double g_lastScanMs = 0.0;
static double g_cooldownUntilMs = 0.0;
static bool g_memSkipLoggedThisArea = false;

static std::atomic<unsigned long long> g_warmedTotal{ 0 };
static std::atomic<unsigned long long> g_hitsTotal{ 0 };
static std::atomic<unsigned long long> g_cancelsTotal{ 0 };
static std::atomic<unsigned long long> g_memSkipsTotal{ 0 };

// Deterministic A/B benchmark helper state (doortest snap_int / snap_any / enter)
static std::atomic<int> g_testSnapMode{ 0 };         // 1 = snap_int (prefer cold interior), 2 = snap_any
static std::atomic<uint32_t> g_testDoorFormID{ 0 };
static std::atomic<bool> g_testMovePending{ false };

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
    EnumDoorsSafe(exe, snap.loadedRefs, snap.pos, 6000.0f, &list);

    bool haveBest = false;
    DoorInfo bestInfo = {};
    bool bestCold = false;
    float bestDist = 1e30f;

    for (unsigned i = 0; i < list.count; ++i) {
        DoorInfo di;
        if (!InspectDoorSafe(exe, snap.tes, list.refs[i], &di)) continue;
        if (!di.doorFormID) continue;

        const bool isInt = (di.targetCell != nullptr) && ((di.targetCellFlags & 1u) != 0);
        if (mode == 1) {
            if (!isInt) continue;
            if (di.targetCell == snap.interiorCell) continue;
        } else {
            if (isInt && di.targetCell == snap.interiorCell) continue;
        }

        const bool cold = isInt
            ? (!di.targetBuffered && di.targetCellState < 4u)
            : true;
        const float d = Dist3D(snap.pos, di.doorPos);

        // Deterministic selection: prefer cold doors when mode==1, then closest bucket (32 u), then lowest FormID
        bool better = false;
        if (!haveBest) {
            better = true;
        } else if (mode == 1 && cold != bestCold) {
            better = cold;
        } else {
            const int bNew = (int)(d / 32.0f);
            const int bOld = (int)(bestDist / 32.0f);
            if (bNew != bOld) better = (bNew < bOld);
            else better = (di.doorFormID < bestInfo.doorFormID);
        }
        if (better) {
            haveBest = true;
            bestInfo = di;
            bestCold = cold;
            bestDist = d;
        }
    }

    if (haveBest) {
        g_testDoorFormID.store(bestInfo.doorFormID, std::memory_order_release);
        g_testMovePending.store(true, std::memory_order_release);
        const bool isInt = (bestInfo.targetCell != nullptr) && ((bestInfo.targetCellFlags & 1u) != 0);
        Log("doortest: snapped to door %08X (dist %.0f u) -> target %p (form %08X, interior=%d, cold=%d)",
            bestInfo.doorFormID, bestDist, isInt ? bestInfo.targetCell : bestInfo.targetWorld,
            isInt ? bestInfo.targetCellFormID : bestInfo.targetWorldFormID, isInt ? 1 : 0, bestCold ? 1 : 0);
    } else {
        g_testDoorFormID.store(0, std::memory_order_release);
        Log("doortest: no matching teleport door found within 6000 u (mode=%d, scanned=%u)", mode, list.count);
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

    if (!Enabled()) return 0;

    const double now = NowMs();
    const Config& cfg = Cfg();
    if (now < g_cooldownUntilMs) return 1;
    if (now - g_lastScanMs < cfg.scanMs) return 1;
    g_lastScanMs = now;

    if (!snapOk || snap.runningCellTests || IsSaveLoadingSafe(exe)) return 1;

    // 1. Walk-away cancellation hysteresis for pending CellLoaderTasks
    for (int i = 0; i < 4; ++i) {
        ActiveTarget& a = g_active[i];
        if (!a.used || a.canceled) continue;
        const float d = Dist3D(snap.pos, a.doorPos);
        if (d > cfg.cancelDist) {
            TryCancelTaskSafe(exe, snap.extLoader, a.cancelKey);
            a.canceled = true;
            g_cancelsTotal.fetch_add(1, std::memory_order_relaxed);
            Log("doorpreload: canceled pending task key %08X (walked %.1f m from door %08X)",
                a.cancelKey, d / 70.0f, a.doorFormID);
        }
    }

    // 2. RAM profile memory guard
    ramprof::Snap mem;
    ramprof::Read(&mem);
    const ramprof::Profile& prof = ramprof::Get();
    if (mem.commit == 0 || mem.workingSet >= prof.doorPreloadWsMax
        || mem.commit >= prof.doorPreloadCommitMax || mem.availCommit < prof.doorPreloadAvailCommitMin) {
        g_memSkipsTotal.fetch_add(1, std::memory_order_relaxed);
        if (!g_memSkipLoggedThisArea) {
            g_memSkipLoggedThisArea = true;
            Log("doorpreload: paused by RAM guard (ws %.0f MB, commit %.0f MB, availCommit %.0f MB)",
                mem.workingSet / 1048576.0, mem.commit / 1048576.0, mem.availCommit / 1048576.0);
        }
        return 1;
    }

    // 3. Enumerate & score nearby teleport doors
    DoorList list;
    EnumDoorsSafe(exe, snap.loadedRefs, snap.pos, cfg.enterDist, &list);
    if (list.count == 0) return 1;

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

    if (candCount == 0) return 1;

    // Sort candidates by score ascending (best / closest-in-front first)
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
        const uint32_t cancelKey = c.isInterior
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
            a.cell = c.info.targetCell;
            a.cancelKey = cancelKey;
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
            PreloadWorldSingleSafe(exe, snap.tes, c.info.targetWorld, c.cellX, c.cellY);
            if (prof.tier >= 32) {
                PreloadWorldSingleSafe(exe, snap.tes, c.info.targetWorld, c.cellX + 1, c.cellY);
                PreloadWorldSingleSafe(exe, snap.tes, c.info.targetWorld, c.cellX - 1, c.cellY);
                PreloadWorldSingleSafe(exe, snap.tes, c.info.targetWorld, c.cellX, c.cellY + 1);
                PreloadWorldSingleSafe(exe, snap.tes, c.info.targetWorld, c.cellX, c.cellY - 1);
            }

            ActiveTarget& a = g_active[slot];
            a = ActiveTarget{};
            a.used = true;
            a.isInterior = false;
            a.world = c.info.targetWorld;
            a.cancelKey = cancelKey;
            a.doorFormID = c.info.doorFormID;
            a.targetFormID = c.info.targetWorldFormID;
            a.cellX = c.cellX;
            a.cellY = c.cellY;
            a.doorPos[0] = c.info.doorPos[0];
            a.doorPos[1] = c.info.doorPos[1];
            a.doorPos[2] = c.info.doorPos[2];
            a.queuedAtMs = now;

            g_warmedTotal.fetch_add(1, std::memory_order_relaxed);
            Log("doorpreload: warming world %p (%08X) cell (%d,%d)%s via door %08X at %.1f m (ws %.0f MB, commit %.0f MB, availCommit %.0f MB)",
                c.info.targetWorld, c.info.targetWorldFormID, c.cellX, c.cellY,
                prof.tier >= 32 ? " +4 neighbors" : "", c.info.doorFormID, c.dist / 70.0f,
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
                Log("doorpreload: HIT! leaving to pre-warmed world %p (%08X) cell (%d,%d) (lead %.2f s)",
                    a.world, a.targetFormID, a.cellX, a.cellY, (now - a.queuedAtMs) / 1000.0);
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

}   // namespace doorpreload

extern "C" __declspec(dllexport) int __cdecl F4RHI_DoorPreloadTick(void* player) { return doorpreload::Tick(player); }
extern "C" __declspec(dllexport) void __cdecl F4RHI_DoorPreloadEvent(int kind, void* arg) { doorpreload::OnEvent(kind, arg); }
