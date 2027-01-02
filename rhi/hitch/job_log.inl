// job_log.inl: F4RHI_GAME_JOBLOG=1, a probe of the game's frame jobs, off by default. Part of f4rhi.cpp (included after namespace prof).
// The game's JobListManager keeps its jobs in tables of (function, name) at exe+0x3788d80, copied into the job lists at start-up
// (FUN_140cbc250). Before that, at the DLL's load, each function is replaced by one that writes down when it began and ended and on which
// thread: f4rhi_jobs.bin, a record of double start, double end (milliseconds, the clock of f4rhi_prof.bin), u64 present, u32 job, u32 thread; names in
// f4rhi_jobs.txt. With F4RHI_PROFILE_RAW=1 the job that is running is also sampled each time the main thread is (f4rhi_prof_job.bin: the
// format of f4rhi_prof.bin with the job's number in the upper half of the present index), which says what the main thread waits for.
// Nothing else changes; the jobs that are added to a list while the game runs (CellAttachJobList, DynamicJobList) are not in the tables. docs\port\hitches.md 11.6.
namespace joblog {
struct Entry { void* fn; const char* name; };
typedef void* (__fastcall* Fn)(void*, void*, void*, void*);
static const int kMax = 80; static Fn real[kMax]; static std::atomic<DWORD> runs[kMax]; static int rows = 0;
static FILE* out = nullptr, * samples = nullptr; static SRWLOCK lock = SRWLOCK_INIT;
static void* Around(int i, void* a, void* b, void* c, void* d)
{
    struct { double t0, t1; UINT64 present; UINT job, thread; } r; r.t0 = NowMs(); r.present = g_presentIndex; r.job = (UINT)i; r.thread = GetCurrentThreadId();
    runs[i].store(r.thread); void* v = real[i](a, b, c, d); runs[i].store(0); r.t1 = NowMs();
    AcquireSRWLockExclusive(&lock); if (out) fwrite(&r, sizeof r, 1, out); ReleaseSRWLockExclusive(&lock); return v;
}
struct FrameMark { double t0; FrameMark() : t0(out ? NowMs() : 0) {} ~FrameMark() { if (!out) return; struct { double t0, t1; UINT64 present; UINT job, thread; } r = { t0, NowMs(), g_presentIndex, 999, GetCurrentThreadId() }; AcquireSRWLockExclusive(&lock); fwrite(&r, sizeof r, 1, out); ReleaseSRWLockExclusive(&lock); } };   // job 999: F4RHI_Frame, just before the present
template <int I> static void* __fastcall One(void* a, void* b, void* c, void* d) { return Around(I, a, b, c, d); }
template <int... I> static void Fill(Fn* to, std::integer_sequence<int, I...>) { Fn all[] = { &One<I>... }; memcpy(to, all, sizeof all); }
// On the profiler's thread, after each sample of the main thread: the job that began last in the frame's order and still runs.
static void Tick()
{
    static std::unordered_map<DWORD, HANDLE> threads; static double flushed = 0;
    for (int i = rows - 1; i >= 0; --i) { const DWORD id = runs[i].load(); if (!id) continue;
        HANDLE& h = threads[id]; if (!h) h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
        uintptr_t frames[40]; int n = 0; if (h && prof::Sample(frames, n, h) && samples) prof::RawSample(frames, n, samples, (UINT64)i << 32); break; }
    const double now = NowMs(); if (now - flushed > 2000) { flushed = now; if (samples) fflush(samples); AcquireSRWLockExclusive(&lock); if (out) fflush(out); ReleaseSRWLockExclusive(&lock); }
}
static void Install()   // DllMain
{
    if (GameNew() || !EnvIs("F4RHI_GAME_JOBLOG", "1")) return;   // (its places are those of 1.10.163)
    char* const exe = (char*)GetModuleHandleA(nullptr); Entry* const t = (Entry*)(exe + 0x3788d80); bool good = false;
    __try { good = !strcmp(t[0].name, "Signal render ok.") && t[0].fn == exe + 0xcbd640; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (!good) { Log("joblog: the game's job tables were not found"); return; }
    static Fn stubs[kMax]; Fill(stubs, std::make_integer_sequence<int, kMax>{});
    fopen_s(&out, "f4rhi_jobs.bin", "wb"); FILE* names = nullptr; fopen_s(&names, "f4rhi_jobs.txt", "w");
    auto take = [&](Entry* e) { char* f = (char*)e->fn; if (rows >= kMax || f < exe + 0xcb0000 || f >= exe + 0xcd0000 || f == exe + 0xcbf140 || f == exe + 0xcbf150 || f == exe + 0xcc06a0) return;   // the last three are marks, not jobs
        real[rows] = (Fn)f; if (names) fprintf(names, "%d %llx %s\n", rows, (unsigned long long)(f - exe), e->name); e->fn = (void*)stubs[rows]; ++rows; };
    for (Entry* e = t; e < (Entry*)(exe + 0x37891f0); ++e) take(e);
    for (Entry* e = (Entry*)(exe + 0x3789268); e < (Entry*)(exe + 0x37892a8); ++e) take(e);
    if (names) fclose(names); if (EnvIs("F4RHI_PROFILE_RAW", "1")) fopen_s(&samples, "f4rhi_prof_job.bin", "wb");
    prof::second = Tick; Log("joblog: %d of the game's frame jobs are timed", rows);
}
}   // namespace joblog
