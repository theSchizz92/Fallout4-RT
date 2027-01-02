// hitch_report.inl: the report side of rhi\hitch.h. Part of f4rhi.cpp (included before F4RHI_Frame; uses Log, NowMs,
// OnMainThread, prof::Sample, prof::FunctionOf and the scene). docs\port\CHANGES.md 3.12; dev notes hitches.md says how to read the lines.
//
// F4RHI_HITCH=<ms> (1: 25 ms; unset or 0: off, and then nothing here or in the scopes does more than test a flag):
//   - every frame of the main thread at least that long gets one "hitch:" line: the frame's wall time split into the
//     buckets of hitch.h (each timed where it happens, exclusive of the buckets inside it), "game" being the remainder,
//     that is everything the main thread did outside this DLL and the native layer; then what the world was doing in
//     that frame (geometries made and destroyed, bytes the process read, what other threads created in the layer);
//   - while a frame is over the threshold, a thread samples the main thread's stack once a millisecond: the line that
//     follows names where the long frame's time was by function of the executable (exe+offset, innermost on the stack;
//     devtools\addr2func.ps1 names them), by module when it was outside the executable, how much of it was a wait, and
//     in how many of the waiting samples another thread held the renderer lock (exe+0x61e2e90);
//   - every 600 frames: how many frames were over the threshold, by their largest bucket, and each bucket's mean.
// A frame in which the loading-screen thread presented is a load, not a hitch: it gets a shorter "hitch: load" line.
namespace hitchrep {

static int g_state = 0;   // 0 not looked yet, 1 off, 2 on
static double g_msPerTick = 0, g_total[hitch::kCount + 1] = {}, g_totalFrames = 0;   // ms by bucket (the last: the game) over the frames since they were cleared (F4RHI_HitchTest)
static double g_threshold = 25, g_ms0 = 0, g_lastMs = 0; static unsigned long long g_tsc0 = 0; static DWORD g_mainId = 0; static HANDLE g_mainHandle = nullptr;
static std::atomic<long long> g_frameStartUs{ 0 }; static std::atomic<long> g_otherPresents{ 0 };
static bool g_isGame = false; static uintptr_t g_exeLo = 0, g_exeHi = 0, g_dllLo = 0, g_dllHi = 0, g_ntLo = 0, g_ntHi = 0, g_w32Lo = 0, g_w32Hi = 0;
// The other threads, looked at while the main thread waits (every 4th such sample): key = thread id, state (0 running,
// 1 waiting under this DLL, 2 waiting under the game), innermost function of the DLL or else of the game, the raw
// address of that frame, the next function of the game above it.
struct OtherKey { DWORD id; int state; uintptr_t fn, at, outer; bool operator<(const OtherKey& o) const { return std::tie(id, state, fn, outer) < std::tie(o.id, o.state, o.fn, o.outer); } };
struct Samples { unsigned total = 0, waiting = 0, lockHeld = 0, inDll = 0, otherRounds = 0; std::unordered_map<uintptr_t, unsigned> fn; std::unordered_map<std::string, unsigned> module; std::map<OtherKey, unsigned> other; void Clear() { total = waiting = lockHeld = inDll = otherRounds = 0; fn.clear(); module.clear(); other.clear(); } };
static SRWLOCK g_sampleLock = SRWLOCK_INIT; static Samples g_samples;
struct OtherThread { DWORD id; HANDLE h; char name[40]; };
static std::vector<OtherThread> g_others; static double g_othersAt = -1e9;   // the sampler's own; names are read by Frame under g_sampleLock
static void OthersRefresh()
{
    AcquireSRWLockExclusive(&g_sampleLock);
    for (auto& o : g_others) CloseHandle(o.h); g_others.clear();
    const DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId(); HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te = { sizeof te };
        if (Thread32First(snap, &te)) do {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == me || te.th32ThreadID == g_mainId || g_others.size() >= 160) continue;
            HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID); if (!h) continue;
            OtherThread o = { te.th32ThreadID, h, "" }; PWSTR w = nullptr;
            if (SUCCEEDED(GetThreadDescription(h, &w)) && w) { WideCharToMultiByte(CP_UTF8, 0, w, -1, o.name, sizeof o.name - 1, nullptr, nullptr); LocalFree(w); }
            g_others.push_back(o);
        } while (Thread32Next(snap, &te));
        CloseHandle(snap);
    }
    ReleaseSRWLockExclusive(&g_sampleLock);
}
static void OthersSample()
{
    if (NowMs() - g_othersAt > 2000) { OthersRefresh(); g_othersAt = NowMs(); }
    static std::vector<OtherKey> got; got.clear(); got.reserve(g_others.size());
    for (auto& o : g_others) {
        uintptr_t frames[40]; int n = 0; if (!prof::Sample(frames, n, o.h)) continue;
        const uintptr_t leaf = frames[0]; const bool waiting = (leaf >= g_ntLo && leaf < g_ntHi) || (g_w32Lo && leaf >= g_w32Lo && leaf < g_w32Hi);
        int d = 0; while (d < n && !(frames[d] >= g_dllLo && frames[d] < g_dllHi)) ++d;   // innermost frame of this DLL
        int x = 0; while (x < n && !(frames[x] >= g_exeLo && frames[x] < g_exeHi)) ++x;   // innermost frame of the game
        if (d >= n && x >= n) continue;   // neither: a system or driver thread
        OtherKey k = {}; k.id = o.id;
        if (d < n) { k.state = waiting ? 1 : 0; k.fn = prof::FunctionOf(frames[d]); k.at = frames[d]; int y = d; while (y < n && !(frames[y] >= g_exeLo && frames[y] < g_exeHi)) ++y; k.outer = y < n ? prof::FunctionOf(frames[y]) : 0; }
        else { k.state = waiting ? 2 : 0; k.fn = prof::FunctionOf(frames[x]); k.at = frames[x]; int y = x + 1; while (y < n && !(frames[y] >= g_exeLo && frames[y] < g_exeHi)) ++y; k.outer = y < n ? prof::FunctionOf(frames[y]) : 0; }
        if (!k.fn) k.fn = k.at;
        got.push_back(k);
    }
    AcquireSRWLockExclusive(&g_sampleLock); ++g_samples.otherRounds; if (g_samples.other.size() < 4000) for (auto& k : got) ++g_samples.other[k]; ReleaseSRWLockExclusive(&g_sampleLock);
}


// F4RHI_HITCH_WHOLE=1 (with F4RHI_HITCH and a recorded walk): the main thread's stack once a millisecond in EVERY frame of the walk. At its
// end one table: for each function of the game, how long a frame it was on the stack in slow frames, in frames in which the game made more
// than 20 geometries (loading) and in the rest. It is what the slow frames have more of that counts, not what is large in all.
struct Whole { int on = -1; bool walking = false; SRWLOCK lock = SRWLOCK_INIT; std::vector<uintptr_t> now; std::vector<unsigned> marks; std::unordered_map<uintptr_t, unsigned> fn[3]; unsigned long long samples[3] = {}, frames[3] = {}; double ms[3] = {}; };
static Whole g_whole; enum : uintptr_t { kWait = 1, kInDll = 2, kOutside = 3, kWaitAt = 1ull << 62, kSelf = 1ull << 61, kOwn = 1ull << 60, kKind = 7ull << 60 };   // kWaitAt | a place in the game that waits, kSelf | the innermost function of the game while it works, kOwn | the innermost function of the DLL
static void WholeSample(const uintptr_t* f, int n, bool waiting)
{
    uintptr_t seen[56]; int m = 0; bool dll = false; auto add = [&](uintptr_t v) { for (int i = 0; i < m; ++i) if (seen[i] == v) return; if (m < 56) seen[m++] = v; };
    for (int i = 0; i < n && !dll; ++i) { if (f[i] >= g_dllLo && f[i] < g_dllHi) dll = true; if (f[i] >= g_exeLo && f[i] < g_exeHi) break; }
    if (waiting) add(kWait); if (dll) add(kInDll);
    for (int i = 0; i < n; ++i) if (f[i] >= g_exeLo && f[i] < g_exeHi) { const uintptr_t fn = prof::FunctionOf(f[i]); if (fn) add(fn); }
    int e = 0, d = 0; while (e < n && !(f[e] >= g_exeLo && f[e] < g_exeHi)) ++e; while (d < e && !(f[d] >= g_dllLo && f[d] < g_dllHi)) ++d;
    if (d < e) add(kOwn | prof::FunctionOf(f[d])); else if (e < n) add(waiting ? kWaitAt | f[e] : kSelf | prof::FunctionOf(f[e]));
    AcquireSRWLockExclusive(&g_whole.lock); g_whole.marks.push_back((unsigned)g_whole.now.size()); g_whole.now.insert(g_whole.now.end(), seen, seen + m); ReleaseSRWLockExclusive(&g_whole.lock);
}
static void WholeFrame(double wall, bool slow, bool loading)   // the frame that has just ended
{
    if (g_whole.on != 1) return; const int k = slow ? 0 : loading ? 1 : 2;
    AcquireSRWLockExclusive(&g_whole.lock);
    if (g_whole.walking) { g_whole.samples[k] += g_whole.marks.size(); ++g_whole.frames[k]; g_whole.ms[k] += wall; for (uintptr_t v : g_whole.now) ++g_whole.fn[k][v]; }
    g_whole.now.clear(); g_whole.marks.clear(); ReleaseSRWLockExclusive(&g_whole.lock);
}
static void WholeWalk(bool playing)   // camera\path.inl: the walk starts, or is over
{
    if (g_whole.on != 1) return; g_whole.walking = playing; if (playing) return;
    double mean[3]; for (int k = 0; k < 3; ++k) mean[k] = g_whole.frames[k] ? g_whole.ms[k] / g_whole.frames[k] : 0;
    Log("hitch whole: slow frames %llu (mean %.2f ms, %llu samples), loading %llu (%.2f, %llu), the rest %llu (%.2f, %llu)", g_whole.frames[0], mean[0], g_whole.samples[0], g_whole.frames[1], mean[1], g_whole.samples[1], g_whole.frames[2], mean[2], g_whole.samples[2]);
    std::unordered_map<uintptr_t, std::array<double, 3>> all; for (int k = 0; k < 3; ++k) if (g_whole.samples[k]) for (auto& e : g_whole.fn[k]) all[e.first][k] = e.second * mean[k] / g_whole.samples[k];
    std::vector<std::pair<uintptr_t, std::array<double, 3>>> v(all.begin(), all.end()); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second[0] - a.second[2] > b.second[0] - b.second[2]; });
    const struct { uintptr_t kind; const char* what; int most; } part[4] = { { 0, "on the stack", 70 }, { kWaitAt, "waits at", 25 }, { kSelf, "works in", 40 }, { kOwn, "our DLL in", 25 } };
    for (const auto& p : part) { int n = 0;
        for (size_t i = 0; i < v.size() && n < p.most; ++i) { const uintptr_t at = v[i].first & ~kKind; if ((v[i].first & kKind) != p.kind) continue; ++n; char name[40];
            if (at <= 3) snprintf(name, sizeof name, at == kWait ? "(waiting)" : "(in our DLL)"); else if (p.kind == kOwn) snprintf(name, sizeof name, "f4rhi+0x%llx", (unsigned long long)(at - g_dllLo)); else snprintf(name, sizeof name, "exe+0x%llx", (unsigned long long)(at - g_exeLo));
            Log("hitch whole: %s %-16s slow %.2f loading %.2f rest %.2f ms a frame", p.what, name, v[i].second[0], v[i].second[1], v[i].second[2]); } }
}

static bool RendererLockOwner(DWORD* owner)
{
    if (!g_isGame) return false;
    __try { *owner = (DWORD)(uintptr_t)reinterpret_cast<const RTL_CRITICAL_SECTION*>(g_exeLo + RVA(0x61e2e90))->OwningThread; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static DWORD WINAPI Sampler(void*)
{
    for (;;) {
        Sleep(1);
        const long long start = g_frameStartUs.load(std::memory_order_relaxed); if (!start) continue;
        const bool late = NowMs() - start / 1000.0 >= g_threshold; if (!late && !g_whole.walking) continue;
        uintptr_t frames[40]; int n = 0; if (!prof::Sample(frames, n, g_mainHandle)) continue;
        const uintptr_t leaf = frames[0]; const bool waiting = (leaf >= g_ntLo && leaf < g_ntHi) || (g_w32Lo && leaf >= g_w32Lo && leaf < g_w32Hi);
        if (g_whole.walking) WholeSample(frames, n, waiting); if (!late) continue;
        int k = 0; while (k < n && !(frames[k] >= g_exeLo && frames[k] < g_exeHi) && !(frames[k] >= g_dllLo && frames[k] < g_dllHi)) ++k;   // the innermost frame that is the game's or this DLL's
        const bool viaDll = k < n && frames[k] >= g_dllLo && frames[k] < g_dllHi; const uintptr_t fn = k < n ? prof::FunctionOf(frames[k]) : 0;
        char mod[MAX_PATH] = ""; if (k > 0 && !waiting) { HMODULE m = nullptr; if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)leaf, &m) && m) GetModuleFileNameA(m, mod, sizeof mod); }
        DWORD owner = 0; const bool held = waiting && RendererLockOwner(&owner) && owner && owner != g_mainId;
        AcquireSRWLockExclusive(&g_sampleLock);
        if (g_samples.total < 60000) { ++g_samples.total; if (waiting) ++g_samples.waiting; if (held) ++g_samples.lockHeld; if (viaDll) ++g_samples.inDll; if (fn) ++g_samples.fn[fn]; if (mod[0]) { const char* b = strrchr(mod, '\\'); ++g_samples.module[b ? b + 1 : mod]; } }
        ReleaseSRWLockExclusive(&g_sampleLock);
        { static unsigned waits = 0; static const bool others = !EnvIs("F4RHI_HITCH_THREADS", "0"); if (waiting && others && (waits++ & 3) == 0) OthersSample(); }
    }
}
static void Start()
{
    char e[32]; const double v = GetEnvironmentVariableA("F4RHI_HITCH", e, sizeof e) ? atof(e) : 0;
    if (!(v > 0)) { g_state = 1; return; }
    g_threshold = v < 2 ? 25 : v; g_state = 2; g_whole.on = EnvIs("F4RHI_HITCH_WHOLE", "1") ? 1 : 0; g_mainId = GetCurrentThreadId();
    auto sizeOf = [](uintptr_t m) { if (!m) return (uintptr_t)0; auto* dos = (IMAGE_DOS_HEADER*)m; auto* nt = (IMAGE_NT_HEADERS*)((char*)m + dos->e_lfanew); return (uintptr_t)nt->OptionalHeader.SizeOfImage; };
    HMODULE dll = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)&Sampler, &dll);
    g_exeLo = (uintptr_t)GetModuleHandleA(nullptr); g_exeHi = g_exeLo + sizeOf(g_exeLo); g_dllLo = (uintptr_t)dll; g_dllHi = g_dllLo + sizeOf(g_dllLo);
    g_ntLo = (uintptr_t)GetModuleHandleA("ntdll.dll"); g_ntHi = g_ntLo + sizeOf(g_ntLo); g_w32Lo = (uintptr_t)GetModuleHandleA("win32u.dll"); g_w32Hi = g_w32Lo + sizeOf(g_w32Lo);
    g_isGame = GameKnown();   // (not the game: the test programs load the DLL too)
    if (!prof::exeLo) { prof::exeLo = g_exeLo; prof::exeHi = g_exeHi; prof::dllLo = g_dllLo; prof::dllHi = g_dllHi; prof::FindMoved(); }   // (F4RHI_PROFILE=1 has done this already)
    g_mainHandle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, g_mainId);
    g_ms0 = g_lastMs = NowMs(); g_tsc0 = __rdtsc();
    hitch::g_state.mainThread = g_mainId; hitch::g_state.on = true;
    if (g_mainHandle) CloseHandle(CreateThread(nullptr, 0, Sampler, nullptr, 0, nullptr));
    Log("hitch: on (F4RHI_HITCH): every frame of the main thread of %.0f ms or more is split into buckets%s; a summary every 600 frames", g_threshold, g_mainHandle ? ", and its stack is sampled once a millisecond from that point on" : "");
}
size_t ScenePending();   // defined by f4rhi.cpp after this file: meshes waiting for their bottom-level structure

// What the layer's create calls cost in this frame and over the window, by caller and step (rhi\native\n11_createstat.h,
// docs\port\resource_creation.md): "texture" and "buffer" are whole create calls, the others the steps inside them
// (and, for the worker, what it did ahead). Per entry: count (MB) total ms, and the longest single one.
extern "C" int N11_CreateStats(unsigned long long* out, int reset, unsigned long long* pool); extern "C" const char* N11_CreateStepName(int step);
struct CreateRep {
    enum { kWho = 3, kSteps = 16 }; unsigned long long now[kWho * kSteps * 4] = {}, was[kWho * kSteps * 4] = {}, pool[12] = {}; int steps = 0; double msPerTick = 0;
    double winMs[kWho][kSteps] = {}, winWorst[kWho][kSteps] = {}; unsigned long long winCount[kWho][kSteps] = {}, winBytes[kWho][kSteps] = {};
    static const char* Who(int w) { static const char* const who[kWho] = { "main thread", "other threads", "the layer's worker" }; return who[w]; }
    // Reads the counters (every frame of the main thread); `line` gets this frame's share when there is any.
    void Frame(char* line, size_t size)
    {
        line[0] = 0; if (g.mode != 3) return;
        if (!msPerTick) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); msPerTick = 1000.0 / (double)f.QuadPart; }
        memcpy(was, now, sizeof now); steps = N11_CreateStats(now, 1, pool); if (steps > kSteps) steps = kSteps; size_t at = 0;
        for (int w = 0; w < kWho; ++w) { bool first = true;
            for (int s = 0; s < steps; ++s) {
                const unsigned long long* a = now + ((size_t)w * steps + s) * 4; const unsigned long long* b = was + ((size_t)w * steps + s) * 4; const unsigned long long n = a[0] - b[0]; if (!n) continue;
                const double ms = (a[2] - b[2]) * msPerTick, worst = a[3] * msPerTick, mb = (a[1] - b[1]) / 1048576.0;
                winCount[w][s] += n; winBytes[w][s] += a[1] - b[1]; winMs[w][s] += ms; if (worst > winWorst[w][s]) winWorst[w][s] = worst;
                if (at > size - 160) continue;
                if (first) at += snprintf(line + at, size - at, "%s%s: ", at ? "; " : "", Who(w)); else at += snprintf(line + at, size - at, ", ");
                first = false; at += snprintf(line + at, size - at, "%llu %s", n, N11_CreateStepName(s)); if (mb >= 0.05) at += snprintf(line + at, size - at, " (%.1f MB)", mb);
                at += snprintf(line + at, size - at, " %.2f ms", ms); if (n > 1) at += snprintf(line + at, size - at, " (longest %.2f)", worst);
            } }
    }
    void Window(char* line, size_t size)
    {
        size_t at = 0; line[0] = 0;
        for (int w = 0; w < kWho; ++w) { bool first = true;
            for (int s = 0; s < steps; ++s) { if (!winCount[w][s] || at > size - 160) continue;
                if (first) at += snprintf(line + at, size - at, "%s%s: ", at ? "; " : "", Who(w)); else at += snprintf(line + at, size - at, ", ");
                first = false; at += snprintf(line + at, size - at, "%llu %s (%.0f MB) %.1f ms, longest %.2f", winCount[w][s], N11_CreateStepName(s), winBytes[w][s] / 1048576.0, winMs[w][s], winWorst[w][s]); } }
        memset(winMs, 0, sizeof winMs); memset(winWorst, 0, sizeof winWorst); memset(winCount, 0, sizeof winCount); memset(winBytes, 0, sizeof winBytes);
    }
    // The commit the system has left (a committed resource is charged to it; resource_creation.md), the heap pool, upload memory
    void State(char* line, size_t size)
    {
        size_t at = 0; line[0] = 0; PERFORMANCE_INFORMATION p = {}; p.cb = sizeof p;
        if (K32GetPerformanceInfo(&p, sizeof p)) at += snprintf(line + at, size - at, "system commit %.1f of %.1f GB (%.0f MB left); ", (double)p.CommitTotal * p.PageSize / 1073741824.0, (double)p.CommitLimit * p.PageSize / 1073741824.0, ((double)p.CommitLimit - (double)p.CommitTotal) * p.PageSize / 1048576.0);
        if (pool[0]) at += snprintf(line + at, size - at, "heap pool: %llu heaps, %llu MB (%llu MB in use), %llu placed, heaps made %llu (%llu on a calling thread), released %llu, %llu zero-filled, %llu over the limit; ", pool[1], pool[2] >> 20, pool[3] >> 20, pool[4], pool[5], pool[6], pool[7], pool[11], pool[10]);
        snprintf(line + at, size - at, "upload memory %llu MB (%llu pages made on a calling thread)", pool[8] >> 20, pool[9]);
    }
};static CreateRep g_createRep;

// Called first thing in F4RHI_Frame (every present of the game, on the presenting thread).
static void Frame()
{
    if (g_state == 1) return;
    if (!g_state) { if (!OnMainThread()) return; Start(); if (g_state != 2) return; }
    if (GetCurrentThreadId() != g_mainId) { ++g_otherPresents; return; }
    using namespace hitch;
    const double now = NowMs(), wall = now - g_lastMs; const unsigned long long tsc = __rdtsc(); g_lastMs = now;
    const double msPerTick = tsc > g_tsc0 && now > g_ms0 + 50 ? (now - g_ms0) / (double)(tsc - g_tsc0) : 0;   // (the first frames: no rate yet, nothing reported)
    g_msPerTick = msPerTick;
    static IO_COUNTERS ioWas; IO_COUNTERS io = {}; GetProcessIoCounters(GetCurrentProcess(), &io); const double readMb = (io.ReadTransferCount - ioWas.ReadTransferCount) / 1048576.0; ioWas = io;
    static long long bornWas, goneWas, psoWas, texWas, bufWas, texBytesWas;
    const long long born = hitch::g_state.geometryBorn, gone = hitch::g_state.geometryGone, pso = hitch::g_state.otherPso, tex = hitch::g_state.otherTex, buf = hitch::g_state.otherBuf, texBytes = hitch::g_state.otherTexBytes;
    const long long dBorn = born - bornWas, dGone = gone - goneWas, dPso = pso - psoWas, dTex = tex - texWas, dBuf = buf - bufWas, dTexBytes = texBytes - texBytesWas;
    bornWas = born; goneWas = gone; psoWas = pso; texWas = tex; bufWas = buf; texBytesWas = texBytes;
    const long others = g_otherPresents.exchange(0);
    char createLine[1500]; g_createRep.Frame(createLine, sizeof createLine);
    // the window's sums
    static struct { int frames = 0, hitches = 0, loads = 0; double ms[kCount + 1] = {}, hitchMs = 0, worst = 0, wall = 0; int byBucket[kCount + 1] = {}; double byBucketMs[kCount + 1] = {}; long long born = 0, gone = 0; } win;
    double ms[kCount + 1], inside = 0; for (int i = 0; i < kCount; ++i) { ms[i] = hitch::g_state.c[i].ticks * msPerTick; inside += ms[i]; }
    ms[kCount] = wall > inside ? wall - inside : 0;   // the game: everything outside the DLL and the layer
    const bool load = others > 0 && wall > 250;
    if (msPerTick > 0 && !load) { for (int i = 0; i <= kCount; ++i) g_total[i] += ms[i]; ++g_totalFrames; ++win.frames; win.wall += wall; for (int i = 0; i <= kCount; ++i) win.ms[i] += ms[i]; win.born += dBorn; win.gone += dGone; }
    WholeFrame(wall, wall >= g_threshold, dBorn > 20);
    Samples taken; { AcquireSRWLockExclusive(&g_sampleLock); if (g_samples.total) { taken = std::move(g_samples); g_samples.Clear(); } ReleaseSRWLockExclusive(&g_sampleLock); }
    if (msPerTick > 0 && wall >= g_threshold) {
        if (load) { ++win.loads; Log("hitch: load: the main thread presented again after %.0f ms (%ld presents by another thread meanwhile; %.0f ms of it inside the DLL and the layer); not counted as a hitch", wall, others, inside); }
        else {
            int order[kCount + 1]; for (int i = 0; i <= kCount; ++i) order[i] = i;
            std::sort(order, order + kCount + 1, [&](int a, int b) { return ms[a] > ms[b]; });
            ++win.hitches; win.hitchMs += wall; if (wall > win.worst) win.worst = wall; ++win.byBucket[order[0]]; win.byBucketMs[order[0]] += wall;
            char line[1600]; size_t at = 0; double little = 0;
            for (int n = 0; n <= kCount; ++n) {
                const int i = order[n]; const char* name = i == kCount ? "game" : kNames[i];
                if (ms[i] < 0.3 && ms[i] < wall * 0.01) { little += ms[i]; continue; }
                at += snprintf(line + at, sizeof line - at, "%s%s %.1f", at ? " | " : "", name, ms[i]);
                if (i < kCount) { const Cell& c = hitch::g_state.c[i];
                    if (i == kRtFlatten && c.count) at += snprintf(line + at, sizeof line - at, " (%llu shapes, %llu triangles)", c.count, c.bytes);
                    else if (c.bytes) at += snprintf(line + at, sizeof line - at, " (%llu; %.1f MB)", c.count, c.bytes / 1048576.0);
                    else if (c.count > 1 || (i >= kPsoCold && i <= kPsoOther) || i == kRelease || i == kRtBlas || i == kRtFree) at += snprintf(line + at, sizeof line - at, " (%llu)", c.count); }
                if (at > sizeof line - 120) break;
            }
            Log("hitch: frame %llu took %.1f ms: %s | the rest %.1f. World: %lld geometries made, %lld destroyed; %.1f MB read; other threads created %lld textures (%.1f MB), %lld buffers, %lld pipelines in the layer; %zu meshes wait for their structure",
                (unsigned long long)g_presentIndex, wall, line, little, dBorn, dGone, readMb, dTex, dTexBytes / 1048576.0, dBuf, dPso, ScenePending());
            { char state[700]; g_createRep.State(state, sizeof state); Log("hitch:   creates in the layer this frame: %s. %s", createLine[0] ? createLine : "none", state); }
            if (taken.total >= 3) {
                std::vector<std::pair<unsigned, uintptr_t>> v; for (auto& f : taken.fn) v.push_back({ f.second, f.first }); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
                std::vector<std::pair<unsigned, std::string>> m; for (auto& f : taken.module) m.push_back({ f.second, f.first }); std::sort(m.begin(), m.end(), [](auto& a, auto& b) { return a.first > b.first; });
                char fns[700] = ""; size_t fa = 0; for (size_t i = 0; i < v.size() && i < 6 && fa < sizeof fns - 60; ++i) { const bool dll = v[i].second >= g_dllLo && v[i].second < g_dllHi; fa += snprintf(fns + fa, sizeof fns - fa, " %.0f%% %s+0x%llx", 100.0 * v[i].first / taken.total, dll ? "f4rhi" : "exe", (unsigned long long)(v[i].second - (dll ? g_dllLo : g_exeLo))); }
                char mods[400] = ""; size_t ma = 0; for (size_t i = 0; i < m.size() && i < 4 && ma < sizeof mods - 80; ++i) ma += snprintf(mods + ma, sizeof mods - ma, " %.0f%% %.40s", 100.0 * m[i].first / taken.total, m[i].second.c_str());
                Log("hitch:   %u samples after the first %.0f ms: %.0f%% in a wait (another thread held the renderer lock in %.0f%% of all samples), %.0f%% under this DLL; innermost function of the game or the DLL:%s; running in other modules:%s",
                    taken.total, g_threshold, 100.0 * taken.waiting / taken.total, 100.0 * taken.lockHeld / taken.total, 100.0 * taken.inDll / taken.total, fns[0] ? fns : " none", mods[0] ? mods : " none");
                if (taken.otherRounds) {   // what the other threads were doing while the main thread waited: running ones and ones waiting under this DLL first
                    std::vector<std::pair<OtherKey, unsigned>> o(taken.other.begin(), taken.other.end());
                    std::sort(o.begin(), o.end(), [](auto& a, auto& b) { const int ra = a.first.state == 2 ? 1 : 0, rb = b.first.state == 2 ? 1 : 0; return ra != rb ? ra < rb : a.second > b.second; });
                    char line2[1800] = ""; size_t la = 0; int shown = 0, idle = 0;
                    for (auto& e : o) {
                        const OtherKey& k = e.first; if (k.state == 2 && ++idle > 5) continue; if (shown >= 16 || la > sizeof line2 - 200) break; ++shown;
                        const bool dll = k.fn >= g_dllLo && k.fn < g_dllHi; char name[48] = "";
                        AcquireSRWLockShared(&g_sampleLock); for (auto& t : g_others) if (t.id == k.id && t.name[0]) snprintf(name, sizeof name, " '%s'", t.name); ReleaseSRWLockShared(&g_sampleLock);
                        la += snprintf(line2 + la, sizeof line2 - la, "; thread %lu%s %.0f%% %s %s+0x%llx", k.id, name, 100.0 * e.second / taken.otherRounds, k.state == 0 ? "running in" : k.state == 1 ? "WAITING under" : "waiting in",
                            dll ? "f4rhi" : "exe", (unsigned long long)(k.fn - (dll ? g_dllLo : g_exeLo)));
                        if (dll) la += snprintf(line2 + la, sizeof line2 - la, " (at f4rhi+0x%llx", (unsigned long long)(k.at - g_dllLo));
                        if (k.outer) la += snprintf(line2 + la, sizeof line2 - la, "%s exe+0x%llx", dll ? ", called from" : " (under", (unsigned long long)(k.outer - g_exeLo));
                        if (dll || k.outer) la += snprintf(line2 + la, sizeof line2 - la, ")");
                    }
                    Log("hitch:   other threads in %u looks while the main thread waited (share of the looks, by thread and place)%s", taken.otherRounds, line2[0] ? line2 : ": none under the game or this DLL");
                }
            }
        }
    }
    if (win.frames >= 600) {
        char by[900] = ""; size_t at = 0;
        for (int i = 0; i <= kCount; ++i) if (win.byBucket[i] && at < sizeof by - 60) at += snprintf(by + at, sizeof by - at, " %s %d (%.0f ms)", i == kCount ? "game" : kNames[i], win.byBucket[i], win.byBucketMs[i]);
        Log("hitch: last %d frames (%.1f s): %d of %.0f ms or more taking %.0f ms in all, the longest %.1f ms; %d loads left out; by largest bucket:%s; geometries made %lld, destroyed %lld", win.frames, win.wall / 1000, win.hitches, g_threshold, win.hitchMs, win.worst, win.loads, by[0] ? by : " none", win.born, win.gone);
        int order[kCount + 1]; for (int i = 0; i <= kCount; ++i) order[i] = i; std::sort(order, order + kCount + 1, [&](int a, int b) { return win.ms[a] > win.ms[b]; });
        char mean[900] = ""; at = 0; for (int n = 0; n <= kCount && at < sizeof mean - 40; ++n) { const int i = order[n]; if (win.ms[i] / win.frames < 0.02) break; at += snprintf(mean + at, sizeof mean - at, " %s %.2f", i == kCount ? "game" : kNames[i], win.ms[i] / win.frames); }
        Log("hitch: main thread, ms a frame over those frames:%s (frame %.2f)", mean, win.wall / win.frames);
        { char w[1500], state[700]; g_createRep.Window(w, sizeof w); g_createRep.State(state, sizeof state); Log("hitch: creates in the layer over those frames: %s. %s", w[0] ? w : "none", state); }
        win = {};
    }
    memset(hitch::g_state.c, 0, sizeof hitch::g_state.c);
    g_frameStartUs.store((long long)(now * 1000), std::memory_order_relaxed);
}

}   // namespace hitchrep
