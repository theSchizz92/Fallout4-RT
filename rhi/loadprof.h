// loadprof.h: where a load's time goes, and the load-time switches of the DLL. Included by f4rhi.cpp after namespace prof
// (it uses Log, NowMs, g, OnMainThread and prof::Sample). See docs\port\CHANGES.md 3.12; dev notes load_time.md.
//
// F4RHI_LOADPROF=1: a thread of the DLL's looks at the game about 1,000 times a second and writes, for every second in
// which a load is going on, one "loadprof:" line, and totals when the load ends:
//   - presents of the loading-screen thread and of the main thread;
//   - the renderer lock (the CRITICAL_SECTION at exe+0x61e2e90, BSGraphics::Renderer +0x2590; FUN_141d0b390 enters it):
//     the share of the samples in which it was held, by whom (the loading-screen thread, the main thread, another), and
//     how many threads were waiting for it (from its LockCount), summed as thread-milliseconds of waiting;
//   - the present barrier (exe+0x609bfa0, set by the game around Present; its resource-creator thread polls it with
//     Sleep(1) before every device call): the share of the samples in which it was up;
//   - native mode: buffers, textures and views created, bytes and milliseconds inside the calls, by thread; buffer
//     copies on a context; time inside Present; upload memory; resources placed (F4RHI_PLACED);
//   - bytes read by the process and its CPU time;
//   - call stacks: four threads a millisecond in turn, every thread of the process. In the totals, for the busiest
//     threads: the share of samples spent waiting (the thread was in ntdll), the functions of the executable it
//     waited in, and the functions of the executable on its stacks otherwise (inclusive). Addresses are exe+offset,
//     named by devtools\addr2func.ps1.
// A load is: from the entry "loadprof NAME" of the F4RHI_CONSOLE list to the end of the next "settle" entry (or
// "loadprof end"); and, without such an entry, from the first present of the loading-screen thread until two seconds
// after its last (a load from the menu, a door).
//
// F4RHI_LOAD=<flags>, export F4RHI_LoadFlags (asked by the game where it is prepared for it, src: FUN_141d0b670):
//   bit 0 (1): the present barrier is not raised. Native mode only (the DLL answers 0 in the other modes). With an
//              executable that does not ask, the DLL itself lowers the barrier at the start of every Present.
namespace loadprof {

extern "C" int N11_LoadStats(unsigned long* threads, unsigned long long* counts, int max, unsigned long long* also);
extern "C" int N11_LoadStatCount();
extern "C" void N11_SetPresentBegin(void (*begin)());

// ---- the switches --------------------------------------------------------------------------------------------------
static unsigned LoadEnv() { char e[16]; return GetEnvironmentVariableA("F4RHI_LOAD", e, sizeof e) ? (unsigned)strtoul(e, nullptr, 0) & 1u : 0; }
static std::atomic<unsigned> g_loadFlags{ LoadEnv() };
static std::atomic<bool> g_nativeSeen{ false };   // set at the first F4RHI_Frame in native mode
static void LowerBarrier() { if (g_loadFlags.load(std::memory_order_relaxed) & 1) *reinterpret_cast<volatile unsigned*>(reinterpret_cast<char*>(GetModuleHandleA(nullptr)) + RVA(0x609bfa0)) = 0; }

// ---- the profiler ----------------------------------------------------------------------------------------------------
enum { kCounts = 13, kMaxThreads = 48 };   // kCounts: n11::kLsCount (checked at start)
static std::atomic<unsigned> g_presentsMain{ 0 }, g_presentsLoading{ 0 }; static std::atomic<DWORD> g_loadingThread{ 0 }, g_mainThread{ 0 };
static std::atomic<int> g_ask{ 0 }; static char g_askName[64]; static std::atomic<bool> g_running{ false }, g_byConsole{ false };

struct Row { unsigned long long v[kCounts]; };
struct ThreadStacks { unsigned total = 0, waiting = 0; std::unordered_map<uintptr_t, unsigned> in, waitIn; std::unordered_map<std::string, unsigned> leaf; };
struct Sums { double seconds = 0; unsigned long long samples = 0, heldLoading = 0, heldMain = 0, heldOther = 0, waiters = 0, waited = 0, barrier = 0, presentsMain = 0, presentsLoading = 0, readBytes = 0, readOps = 0; double cpuMs = 0; };

static double TicksMs(unsigned long long t) { static LARGE_INTEGER f; if (!f.QuadPart) QueryPerformanceFrequency(&f); return t * 1000.0 / f.QuadPart; }
static bool ReadLock(const char* exe, DWORD* owner, unsigned* waiters, unsigned* barrier)
{
    __try {
        const RTL_CRITICAL_SECTION* cs = reinterpret_cast<const RTL_CRITICAL_SECTION*>(exe + RVA(0x61e2e90));
        *owner = (DWORD)(uintptr_t)cs->OwningThread; const LONG lc = cs->LockCount; *waiters = (lc & 1) && !*owner ? 0 : ((unsigned)~lc) >> 2;   // LockCount: bit 0 set = free, bit 1 clear = a waiter was woken, the rest = not(waiters)
        *barrier = *reinterpret_cast<const volatile unsigned*>(exe + RVA(0x609bfa0)); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void TopOf(const char* head, std::unordered_map<uintptr_t, unsigned>& m, uintptr_t exeLo, uintptr_t dllLo, uintptr_t dllHi, unsigned total, int count, double least)
{
    std::vector<std::pair<unsigned, uintptr_t>> v; for (auto& e : m) v.push_back({ e.second, e.first }); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::string line;
    for (int i = 0; i < count && i < (int)v.size(); ++i) { const double share = 100.0 * v[i].first / total; if (share < least) break; const bool dll = v[i].second >= dllLo && v[i].second < dllHi; char s[64]; snprintf(s, sizeof s, " %.0f%% %s+0x%llx", share, dll ? "f4rhi" : "exe", (unsigned long long)(v[i].second - (dll ? dllLo : exeLo))); line += s; }
    if (!line.empty()) Log("loadprof:     %s:%s", head, line.c_str());
}
static DWORD WINAPI Run(void*)
{
    const char* exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr)); const uintptr_t exeLo = (uintptr_t)exe; HMODULE dllM = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)&Run, &dllM);
    auto sizeOf = [](uintptr_t m) { auto* dos = (IMAGE_DOS_HEADER*)m; auto* nt = (IMAGE_NT_HEADERS*)((char*)m + dos->e_lfanew); return (uintptr_t)nt->OptionalHeader.SizeOfImage; };
    const uintptr_t exeHi = exeLo + sizeOf(exeLo), dllLo = (uintptr_t)dllM, dllHi = dllLo + sizeOf(dllLo);
    const uintptr_t ntLo = (uintptr_t)GetModuleHandleA("ntdll.dll"), ntHi = ntLo + sizeOf(ntLo), w32Lo = (uintptr_t)GetModuleHandleA("win32u.dll"), w32Hi = w32Lo ? w32Lo + sizeOf(w32Lo) : 0;
    const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    struct Th { DWORD id; HANDLE h; }; std::vector<Th> threads; size_t turn = 0;
    std::unordered_map<DWORD, ThreadStacks> stacks; std::unordered_map<DWORD, Row> was, base;
    Sums sec, all; bool open = false, byConsole = false; char name[64] = ""; double openedAt = 0, lastLoadingAt = 0, secondAt = NowMs(); int second = 0;
    unsigned long long ioRead = 0, ioOps = 0; double cpuWas = 0; unsigned pmWas = 0, plWas = 0;
    auto cpuMs = [] { FILETIME c, e, k, u; GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u); return ((((UINT64)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((UINT64)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 10000.0; };
    auto io = [](unsigned long long* bytes, unsigned long long* ops) { IO_COUNTERS c = {}; GetProcessIoCounters(GetCurrentProcess(), &c); *bytes = c.ReadTransferCount; *ops = c.ReadOperationCount; };
    auto refresh = [&] {
        for (auto& t : threads) CloseHandle(t.h); threads.clear();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (snap == INVALID_HANDLE_VALUE) return; THREADENTRY32 te = { sizeof te };
        for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) { if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue; HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID); if (h) threads.push_back({ te.th32ThreadID, h }); }
        CloseHandle(snap);
    };
    auto layer = [&](std::unordered_map<DWORD, Row>& out, unsigned long long* also) {
        out.clear(); if (!g_nativeSeen.load()) return; static unsigned long ids[kMaxThreads]; static unsigned long long counts[kMaxThreads * kCounts];
        const int n = N11_LoadStats(ids, counts, kMaxThreads, also); for (int i = 0; i < n; ++i) { auto& a = out[ids[i]]; for (int k = 0; k < kCounts; ++k) a.v[k] = counts[i * kCounts + k]; }
    };
    auto role = [&](DWORD id) { return id == g_mainThread.load() ? " main" : id == g_loadingThread.load() ? " loading screen" : id == 0xffffffffu ? " (others)" : ""; };
    io(&ioRead, &ioOps); cpuWas = cpuMs();
    for (;;) {
        Sleep(1);
        // ---- one sample ----
        DWORD owner = 0; unsigned waiters = 0, barrier = 0;
        if (ReadLock(exe, &owner, &waiters, &barrier)) {
            ++sec.samples; if (owner) { if (owner == g_loadingThread.load(std::memory_order_relaxed)) ++sec.heldLoading; else if (owner == g_mainThread.load(std::memory_order_relaxed)) ++sec.heldMain; else ++sec.heldOther; }
            sec.waiters += waiters; if (waiters) ++sec.waited; if (barrier) ++sec.barrier;
        }
        if (open) for (int k = 0; k < 4 && !threads.empty(); ++k) {
            const Th& t = threads[turn++ % threads.size()]; uintptr_t frames[40]; int n = 0;
            if (!prof::Sample(frames, n, t.h)) continue;   // (the thread runs again before anything is allocated here)
            ThreadStacks& s = stacks[t.id]; ++s.total; const bool waitingNow = (frames[0] >= ntLo && frames[0] < ntHi) || (w32Lo && frames[0] >= w32Lo && frames[0] < w32Hi);
            uintptr_t seen[40]; int ns = 0; bool first = true;
            for (int i = 0; i < n; ++i) {
                const uintptr_t a = frames[i]; const bool inExe = a >= exeLo && a < exeHi, inDll = a >= dllLo && a < dllHi; if (!inExe && !inDll) continue;
                const uintptr_t fn = prof::FunctionOf(a); if (first) { first = false; if (waitingNow) ++s.waitIn[fn]; }
                if (waitingNow) continue; bool dup = false; for (int j = 0; j < ns; ++j) dup |= seen[j] == fn; if (dup) continue; seen[ns++] = fn; ++s.in[fn];
            }
            if (waitingNow) ++s.waiting;
            else if (!(frames[0] >= exeLo && frames[0] < exeHi) && !(frames[0] >= dllLo && frames[0] < dllHi)) { HMODULE m = nullptr; char mod[MAX_PATH] = "?"; if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)frames[0], &m) && m) GetModuleFileNameA(m, mod, sizeof mod); const char* b = strrchr(mod, '\\'); ++s.leaf[b ? b + 1 : mod]; }
        }
        // ---- once a second ----
        const double now = NowMs(); if (now - secondAt < 1000) continue;
        const double dt = (now - secondAt) / 1000; secondAt = now;
        const unsigned pm = g_presentsMain.load(), pl = g_presentsLoading.load(); sec.presentsMain = pm - pmWas; sec.presentsLoading = pl - plWas; pmWas = pm; plWas = pl; if (sec.presentsLoading) lastLoadingAt = now;
        unsigned long long r, o; io(&r, &o); sec.readBytes = r - ioRead; sec.readOps = o - ioOps; ioRead = r; ioOps = o; const double c = cpuMs(); sec.cpuMs = c - cpuWas; cpuWas = c; sec.seconds = dt;
        std::unordered_map<DWORD, Row> cur; unsigned long long also[4] = {}; layer(cur, also);
        const int ask = g_ask.exchange(0);
        const bool begin = ask == 1 || (!open && sec.presentsLoading > 0), end = open && (ask == 2 || (!byConsole && now - lastLoadingAt > 2000) || now - openedAt > 600000);
        if (begin && !(open && ask != 1)) {
            if (open) Log("loadprof [%s]: abandoned for a new one", name);
            open = true; byConsole = ask == 1; strncpy_s(name, ask == 1 ? g_askName : "auto", _TRUNCATE); openedAt = now - (ask == 1 ? 0 : dt * 1000); all = Sums(); stacks.clear(); base = was; second = 0; refresh(); g_byConsole = byConsole; g_running = true;
            Log("loadprof [%s]: begins (%s)%s", name, byConsole ? "console list" : "the loading-screen thread presented", g_nativeSeen.load() ? "" : "; not native mode: no creation counts");
        }
        if (open) {
            ++second; if (second % 4 == 0) refresh();
            if (second == 90 || (second > 90 && second % 240 == 0)) { Log("loadprof [%s]: %d s and not ended: the stack of every thread follows", name, second); prof::DumpAllStacks(); }   // a load that hangs never reaches the summary below
            const double n = sec.samples ? (double)sec.samples : 1;
            // what the layer did in this second, in all and by thread
            unsigned long long d[kCounts] = {}; std::string by;
            for (auto& e : cur) { auto it = was.find(e.first); unsigned long long t[kCounts]; for (int k = 0; k < kCounts; ++k) { t[k] = e.second.v[k] - (it == was.end() ? 0 : it->second.v[k]); d[k] += t[k]; }
                if (t[0] + t[3] + t[6] + t[7] >= 1 && by.size() < 600) { char s[160]; snprintf(s, sizeof s, " [%lu%s] %llub %llut %lluv %lluc %.1fms", e.first, role(e.first), t[0], t[3], t[6], t[7], TicksMs(t[2] + t[5])); by += s; } }
            Log("loadprof [%s] %3d s: presents %llu loading / %llu main; lock held %.0f%% (loading screen %.0f%%, main %.0f%%, other %.0f%%), waiting for it %.0f thread-ms in %.0f%% of the samples; barrier up %.0f%%; %llu samples; read %.1f MB in %llu ops; CPU %.1f cores",
                name, second, sec.presentsLoading, sec.presentsMain, 100 * (sec.heldLoading + sec.heldMain + sec.heldOther) / n, 100 * sec.heldLoading / n, 100 * sec.heldMain / n, 100 * sec.heldOther / n, sec.waiters / n * dt * 1000, 100 * sec.waited / n, 100 * sec.barrier / n, sec.samples, sec.readBytes / 1048576.0, sec.readOps, sec.cpuMs / (dt * 1000));
            if (g_nativeSeen.load()) Log("loadprof [%s] %3d s:   created %llu buffers (%.1f MB, %.1f ms), %llu textures (%.1f MB, %.1f ms), %llu views; %llu buffer copies (%.1f MB), %llu UpdateSubresource; Present %.0f ms in %llu calls; upload memory %.0f MB; placed %llu (%.0f MB in %llu heaps); by thread (b buffers, t textures, v views, c copies):%s",
                name, second, d[0], d[1] / 1048576.0, TicksMs(d[2]), d[3], d[4] / 1048576.0, TicksMs(d[5]), d[6], d[7], d[8] / 1048576.0, d[9], TicksMs(d[11]), d[10], also[0] / 1048576.0, also[1], also[2] / 16.0, also[3], by.empty() ? " none" : by.c_str());
            all.seconds += dt; all.samples += sec.samples; all.heldLoading += sec.heldLoading; all.heldMain += sec.heldMain; all.heldOther += sec.heldOther; all.waiters += sec.waiters; all.waited += sec.waited; all.barrier += sec.barrier;
            all.presentsMain += sec.presentsMain; all.presentsLoading += sec.presentsLoading; all.readBytes += sec.readBytes; all.readOps += sec.readOps; all.cpuMs += sec.cpuMs;
        }
        if (end && ask != 1) {
            open = false; g_running = false; const double n = all.samples ? (double)all.samples : 1, wall = (now - openedAt) / 1000;
            Log("loadprof [%s]: ended after %.1f s: presents %llu loading / %llu main; lock held %.0f%% of the time (loading screen %.0f%%, main %.0f%%, other %.0f%%); other threads waited for it %.1f thread-seconds (someone was waiting in %.0f%% of the samples); barrier up %.0f%% of the time; read %.0f MB in %llu ops; CPU %.1f cores on average",
                name, wall, all.presentsLoading, all.presentsMain, 100 * (all.heldLoading + all.heldMain + all.heldOther) / n, 100 * all.heldLoading / n, 100 * all.heldMain / n, 100 * all.heldOther / n, all.waiters / n * all.seconds, 100 * all.waited / n, 100 * all.barrier / n, all.readBytes / 1048576.0, all.readOps, all.seconds ? all.cpuMs / (all.seconds * 1000) : 0);
            unsigned long long d[kCounts] = {};
            for (auto& e : cur) { auto it = base.find(e.first); unsigned long long t[kCounts]; for (int k = 0; k < kCounts; ++k) { t[k] = e.second.v[k] - (it == base.end() ? 0 : it->second.v[k]); d[k] += t[k]; }
                if (t[0] + t[3] + t[6] + t[7] + t[10]) Log("loadprof [%s]:   thread %lu%s: %llu buffers (%.1f MB) in %.1f ms, %llu textures (%.1f MB) in %.1f ms, %llu views, %llu buffer copies (%.1f MB), %llu UpdateSubresource, %llu presents taking %.0f ms",
                    name, e.first, role(e.first), t[0], t[1] / 1048576.0, TicksMs(t[2]), t[3], t[4] / 1048576.0, TicksMs(t[5]), t[6], t[7], t[8] / 1048576.0, t[9], t[10], TicksMs(t[11])); }
            if (g_nativeSeen.load()) Log("loadprof [%s]:   layer in all: %llu buffers (%.1f MB) in %.1f ms, %llu textures (%.1f MB) in %.1f ms, %llu views, %llu buffer copies (%.1f MB), Present %.1f s in %llu calls (%.2f ms each), %llu resources placed",
                name, d[0], d[1] / 1048576.0, TicksMs(d[2]), d[3], d[4] / 1048576.0, TicksMs(d[5]), d[6], d[7], d[8] / 1048576.0, TicksMs(d[11]) / 1000, d[10], d[10] ? TicksMs(d[11]) / d[10] : 0, d[12]);
            // stacks: the threads that were not waiting most often first, then the ones that waited inside the executable
            std::vector<std::pair<unsigned, DWORD>> order; for (auto& e : stacks) if (e.second.total >= 20) order.push_back({ e.second.total - e.second.waiting + (unsigned)(e.second.waitIn.size() ? e.second.waiting / 8 : 0), e.first }); std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.first > b.first; });
            Log("loadprof [%s]: stacks of %zu threads; the 12 with most to show (exe at %p, f4rhi.dll at %p):", name, order.size(), exe, (void*)dllLo);
            for (size_t i = 0; i < order.size() && i < 12; ++i) {
                ThreadStacks& s = stacks[order[i].second]; Log("loadprof:   thread %lu%s: %u samples, %.0f%% waiting", order[i].second, role(order[i].second), s.total, 100.0 * s.waiting / s.total);
                TopOf("waits in (share of all its samples)", s.waitIn, exeLo, dllLo, dllHi, s.total, 6, 3); TopOf("running in (inclusive)", s.in, exeLo, dllLo, dllHi, s.total, 24, 2);
                { std::vector<std::pair<unsigned, std::string>> v; for (auto& e : s.leaf) v.push_back({ e.second, e.first }); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; }); std::string line; for (size_t k = 0; k < v.size() && k < 5; ++k) { char t[96]; snprintf(t, sizeof t, " %.0f%% %s", 100.0 * v[k].first / s.total, v[k].second.c_str()); line += t; } if (!line.empty()) Log("loadprof:     running in other modules:%s", line.c_str()); }
            }
            stacks.clear();
        }
        was = cur; sec = Sums();
    }
}
// Called from F4RHI_Frame (every present of the game, on the presenting thread, before the game raises the barrier).
static void OnFrame(bool native)
{
    static std::atomic<int> state{ 0 };   // 0 not looked yet, 1 off, 2 on
    const bool main = OnMainThread();
    if (native && !g_nativeSeen.exchange(true)) { N11_SetPresentBegin(LowerBarrier); if (g_loadFlags.load() & 1) Log("load: the present barrier is not raised (F4RHI_LOAD bit 0; native mode)"); }
    int s = state.load(std::memory_order_relaxed);
    if (!s) { int none = 0; s = EnvIs("F4RHI_LOADPROF", "1") ? 2 : 1; if (state.compare_exchange_strong(none, s) && s == 2) {
        if (N11_LoadStatCount() != kCounts) { Log("loadprof: the layer has %d counters, this file expects %d: off", N11_LoadStatCount(), (int)kCounts); state = 1; return; }
        CloseHandle(CreateThread(nullptr, 0, Run, nullptr, 0, nullptr)); Log("loadprof: on (renderer lock at exe+0x61e2e90, present barrier at exe+0x609bfa0)"); } }
    if (s != 2) return;
    if (main) { g_mainThread.store(GetCurrentThreadId(), std::memory_order_relaxed); g_presentsMain.fetch_add(1, std::memory_order_relaxed); }
    else { g_loadingThread.store(GetCurrentThreadId(), std::memory_order_relaxed); g_presentsLoading.fetch_add(1, std::memory_order_relaxed); }
}
// Console list: "loadprof NAME" begins a load under that name; "loadprof end", or the end of a "settle" entry, ends it.
static void Mark(const char* nameOrEnd) { if (!strcmp(nameOrEnd, "end")) { g_ask = 2; return; } strncpy_s(g_askName, nameOrEnd, _TRUNCATE); g_ask = 1; }
static void Settled() { if (g_running.load() && g_byConsole.load()) g_ask = 2; }

}   // namespace loadprof
// The game asks once per present where it is prepared for it (FUN_141d0b670). A plain read.
extern "C" __declspec(dllexport) unsigned int __cdecl F4RHI_LoadFlags(void) { return loadprof::g_nativeSeen.load(std::memory_order_relaxed) ? loadprof::g_loadFlags.load(std::memory_order_relaxed) : 0; }
