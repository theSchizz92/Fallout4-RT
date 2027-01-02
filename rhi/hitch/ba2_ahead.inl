// ba2_ahead.inl: multi-threaded BA2 (GNRL) prefetch/decompression + .csg fast inflate (Phase 2).
// Part of f4rhi.cpp (included right after hitch/tex_ahead.inl).
//
// F4RHI_BA2_THREADS=<count>   0: off (game's own single-threaded zlib 1.2.7). 1 to 12 helper threads (play default: 6).
//
// Memory-guarded for 16 GB RAM:
//   - kAheadMost = 256 MB held across prefetched/open buffers, kKeep = 64 MB reusable VirtualAlloc spare pool.
//   - Ahead-of-time prefetch is skipped when process PrivateUsage exceeds 12.0 GB (synchronous fast-open still runs
//     up to 12.6 GB, falling back cleanly to the game's original ReaderStream::DoOpen beyond that).
//   - Worker threads NEVER touch engine TLS, ScrapHeap, or BSResource::Stream methods: archive handles are resolved on
//     the calling game thread and opened privately with FILE_FLAG_OVERLAPPED.
#include "fast_inflate.h"
#include <memory>
#include <deque>
#include <vector>
#include <unordered_map>
#include <string>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <algorithm>
#include <stddef.h>
#include <cwctype>

namespace ba2ahead {

static inline size_t AheadMost() { return ramprof::Get().ba2AheadMost; }
static inline size_t KeepBytes() { return ramprof::Get().ba2Keep; }
static inline unsigned long long CommitCapAhead() { return ramprof::Get().ba2CommitAheadMax; }
static inline unsigned long long CommitCapSync()  { return ramprof::Get().ba2CommitSyncMax; }
static inline unsigned long long AvailCommitMin() { return ramprof::Get().ba2AvailCommitMin; }

struct Ba2ReaderView {
    void* vtable;                  // +0x00 (0x142e135b8)
    uint32_t totalSize;            // +0x08
    volatile long streamFlags;     // +0x0c
    void* spSource;                // +0x10 (BSResource::LooseFileStream*)
    void* pStandardCtx;            // +0x18 (nullptr when served by ba2_ahead)
    uint64_t startOffset;          // +0x20
    void* nameData;                // +0x28 (BSFixedString)
    uint32_t currentRelOffset;     // +0x30
    uint32_t compressedSize;       // +0x34
    uint32_t uncompressedSize;     // +0x38
    uint32_t flags;                // +0x3c (0x100 = zlib, 0x200 = platform, 0x2000 = embedded name)
};
static_assert(sizeof(Ba2ReaderView) == 0x40, "ReaderStream size");

struct GameZStream {
    const unsigned char* next_in;   // +0x00
    unsigned int avail_in;          // +0x08
    unsigned long total_in;         // +0x0c (4 bytes on Win64 LLP64)
    unsigned char* next_out;        // +0x10
    unsigned int avail_out;         // +0x18
    unsigned long total_out;        // +0x1c (4 bytes on Win64 LLP64)
};
static_assert(offsetof(GameZStream, next_out) == 0x10 && offsetof(GameZStream, avail_out) == 0x18 && offsetof(GameZStream, total_out) == 0x1c, "GameZStream layout");

struct ArchiveFile {
    std::wstring normPath;
    HANDLE hFile = INVALID_HANDLE_VALUE;
};

struct Job {
    uint64_t key = 0;
    HANDLE hFile = INVALID_HANDLE_VALUE;
    uint64_t offset = 0;
    uint32_t packed = 0;
    uint32_t size = 0;
    unsigned char* own = nullptr;
    size_t room = 0;
    double queuedMs = 0.0;
    bool started = false;
    bool running = false;
    bool failed = false;
};
using JobPtr = std::shared_ptr<Job>;

struct OpenStream {
    JobPtr job;
    uint32_t pos = 0;
    uint32_t size = 0;
};

struct State {
    SRWLOCK archLock = SRWLOCK_INIT;
    std::vector<std::pair<const void*, uint32_t>> bySource;   // spSource -> 1-based index into archives
    std::vector<ArchiveFile> archives;

    SRWLOCK openLock = SRWLOCK_INIT;
    std::unordered_map<const void*, OpenStream> openStreams;

    std::mutex lock;
    std::condition_variable work, done;
    std::deque<JobPtr> queue;
    std::deque<JobPtr> ahead;
    std::vector<std::pair<unsigned char*, size_t>> spare;
    size_t held = 0, kept = 0;

    // Telemetry (protected by lock except CSG atomics)
    unsigned long long files = 0, bytes = 0, early = 0, ready = 0, evicted = 0, notTaken = 0, failed = 0, memSkipped = 0;
    double unpackMs = 0.0, waitMs = 0.0, since = 0.0;
    std::atomic<unsigned long long> csgPages{ 0 }, csgBytes{ 0 }, csgFallback{ 0 };

    // Cached process commit & OS avail commit (refreshed every 250 ms)
    std::atomic<unsigned long long> commitBytes{ 0 };
    std::atomic<unsigned long long> availCommitBytes{ ~0ULL };
    std::atomic<double> commitAt{ 0.0 };
};

static State& S() { static State* s = new State; return *s; }   // (never freed: helper threads outlive shutdown)

static void RefreshMemCached(unsigned long long* outCommit, unsigned long long* outAvailCommit)
{
    State& s = S();
    const double now = NowMs();
    const double prev = s.commitAt.load(std::memory_order_relaxed);
    if (now - prev >= 250.0) {
        s.commitAt.store(now, std::memory_order_relaxed);
        ramprof::Snap m;
        ramprof::Read(&m);
        if (m.commit) s.commitBytes.store(m.commit, std::memory_order_relaxed);
        if (m.availCommit) s.availCommitBytes.store(m.availCommit, std::memory_order_relaxed);
    }
    *outCommit = s.commitBytes.load(std::memory_order_relaxed);
    *outAvailCommit = s.availCommitBytes.load(std::memory_order_relaxed);
}

static bool Eligible(const Ba2ReaderView* r)
{
    return r != nullptr
        && (r->flags & 0x2300u) == 0x100u
        && r->compressedSize >= 6u && r->compressedSize <= (16u << 20)
        && r->uncompressedSize > 0u && r->uncompressedSize <= (32u << 20)
        && r->spSource != nullptr;
}

static void AppendPathSeg(char* outPath, size_t outCap, size_t& pos, const char* seg, bool addSep)
{
    if (!seg || !seg[0]) return;
    if (addSep && pos > 0 && outPath[pos - 1] != '\\' && outPath[pos - 1] != '/' && seg[0] != '\\' && seg[0] != '/') {
        if (pos + 1 < outCap) outPath[pos++] = '\\';
    }
    for (size_t i = 0; seg[i] && pos + 1 < outCap; ++i) outPath[pos++] = seg[i];
    outPath[pos] = '\0';
}

// Plain C-style SEH helper with no C++ unwinding objects (avoids MSVC C2712 under /EHsc).
static bool ProbeLooseSource(const char* exe, const void* spSource, HANDLE* outHandle, char* outPath, size_t outCap)
{
    *outHandle = INVALID_HANDLE_VALUE;
    outPath[0] = '\0';
    if (GameNew()) return false;
    __try {
        if (!spSource) return false;
        const uint32_t sflags = *reinterpret_cast<const uint32_t*>(static_cast<const char*>(spSource) + 0x0c);
        if (sflags & 1u) return false;   // writable or unusable
        if (*reinterpret_cast<void* const*>(spSource) != reinterpret_cast<const void*>(exe + 0x2e13bf8)) return false;   // (one version: 1.10.163)
        *outHandle = *reinterpret_cast<HANDLE const*>(static_cast<const char*>(spSource) + 0x30);
        auto cstr = reinterpret_cast<const char* (__fastcall*)(const void*)>(const_cast<char*>(exe + 0x1b41fe0));   // (one version: 1.10.163)
        const char* p0 = cstr(static_cast<const char*>(spSource) + 0x10);
        const char* p1 = cstr(static_cast<const char*>(spSource) + 0x18);
        const char* p2 = cstr(static_cast<const char*>(spSource) + 0x20);
        size_t pos = 0;
        AppendPathSeg(outPath, outCap, pos, p0, false);
        AppendPathSeg(outPath, outCap, pos, p1, pos > 0);
        AppendPathSeg(outPath, outCap, pos, p2, pos > 0);
        return (*outHandle && *outHandle != INVALID_HANDLE_VALUE) || pos > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool ResolveArchive(const void* spSource, uint32_t* outArchiveIdx, HANDLE* outHandle)
{
    State& s = S();
    AcquireSRWLockShared(&s.archLock);
    for (const auto& kv : s.bySource) {
        if (kv.first == spSource) {
            const uint32_t idx = kv.second;
            const HANDLE h = idx > 0 ? s.archives[idx - 1].hFile : INVALID_HANDLE_VALUE;
            ReleaseSRWLockShared(&s.archLock);
            if (idx == 0 || h == INVALID_HANDLE_VALUE) return false;
            *outArchiveIdx = idx;
            *outHandle = h;
            return true;
        }
    }
    ReleaseSRWLockShared(&s.archLock);

    static const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
    HANDLE gameHandle = INVALID_HANDLE_VALUE;
    char ansiPath[MAX_PATH * 2];
    if (!ProbeLooseSource(exe, spSource, &gameHandle, ansiPath, sizeof ansiPath)) return false;

    wchar_t wpath[MAX_PATH * 2] = {};
    DWORD wlen = 0;
    if (gameHandle && gameHandle != INVALID_HANDLE_VALUE) {
        wlen = GetFinalPathNameByHandleW(gameHandle, wpath, (DWORD)(sizeof wpath / sizeof wpath[0]), 0);
        if (wlen >= (DWORD)(sizeof wpath / sizeof wpath[0])) wlen = 0;
    }
    if (wlen == 0 && ansiPath[0]) {
        wchar_t tmp[MAX_PATH * 2] = {};
        if (MultiByteToWideChar(CP_ACP, 0, ansiPath, -1, tmp, (int)(sizeof tmp / sizeof tmp[0])) > 0) {
            wlen = GetFullPathNameW(tmp, (DWORD)(sizeof wpath / sizeof wpath[0]), wpath, nullptr);
            if (wlen >= (DWORD)(sizeof wpath / sizeof wpath[0])) wlen = 0;
        }
    }
    if (wlen == 0) return false;

    std::wstring norm(wpath);
    for (wchar_t& ch : norm) ch = (wchar_t)towlower(ch);

    AcquireSRWLockExclusive(&s.archLock);
    for (const auto& kv : s.bySource) {
        if (kv.first == spSource) {
            const uint32_t idx = kv.second;
            const HANDLE h = idx > 0 ? s.archives[idx - 1].hFile : INVALID_HANDLE_VALUE;
            ReleaseSRWLockExclusive(&s.archLock);
            if (idx == 0 || h == INVALID_HANDLE_VALUE) return false;
            *outArchiveIdx = idx;
            *outHandle = h;
            return true;
        }
    }
    for (size_t i = 0; i < s.archives.size(); ++i) {
        if (s.archives[i].normPath == norm) {
            const uint32_t idx = (uint32_t)(i + 1);
            s.bySource.emplace_back(spSource, idx);
            const HANDLE h = s.archives[i].hFile;
            ReleaseSRWLockExclusive(&s.archLock);
            *outArchiveIdx = idx;
            *outHandle = h;
            return true;
        }
    }
    HANDLE hNew = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (hNew == INVALID_HANDLE_VALUE) {
        s.bySource.emplace_back(spSource, 0u);
        ReleaseSRWLockExclusive(&s.archLock);
        return false;
    }
    ArchiveFile af;
    af.normPath = std::move(norm);
    af.hFile = hNew;
    s.archives.push_back(std::move(af));
    const uint32_t idx = (uint32_t)s.archives.size();
    s.bySource.emplace_back(spSource, idx);
    ReleaseSRWLockExclusive(&s.archLock);
    *outArchiveIdx = idx;
    *outHandle = hNew;
    return true;
}

static bool ReadAndUnpack(HANDLE hFile, uint64_t offset, uint32_t packed, unsigned char* out, uint32_t size,
                          HANDLE hEvent, std::vector<unsigned char>& compBuf)
{
    if (compBuf.size() < packed) compBuf.resize(packed);
    OVERLAPPED ov = {};
    ov.Offset = (DWORD)(offset & 0xffffffffu);
    ov.OffsetHigh = (DWORD)(offset >> 32);
    ov.hEvent = hEvent;
    ResetEvent(hEvent);
    DWORD got = 0;
    BOOL okRead = ReadFile(hFile, compBuf.data(), packed, &got, &ov);
    if (!okRead && GetLastError() == ERROR_IO_PENDING)
        okRead = GetOverlappedResult(hFile, &ov, &got, TRUE);
    const bool ok = okRead && got == packed && finflate::Unpack(compBuf.data(), packed, out, size);
    if (compBuf.capacity() > (2u << 20) && packed <= (1u << 20))
        std::vector<unsigned char>().swap(compBuf);
    return ok;
}

struct SyncScratch {
    HANDLE hEvent = nullptr;
    std::vector<unsigned char> compBuf;
    SyncScratch() { hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
    ~SyncScratch() { if (hEvent) CloseHandle(hEvent); }
};

static SyncScratch& ThreadScratch()
{
    static thread_local SyncScratch sc;
    return sc;
}

static void GiveBackLocked(State& s, Job& j)
{
    if (!j.own) return;
    s.held -= j.room;
    if (s.kept + j.room <= KeepBytes()) {
        s.kept += j.room;
        s.spare.emplace_back(j.own, j.room);
    } else {
        VirtualFree(j.own, 0, MEM_RELEASE);
    }
    j.own = nullptr;
    j.room = 0;
}

static unsigned char* AllocBufLocked(State& s, size_t need, size_t* outRoom)
{
    size_t best = s.spare.size();
    for (size_t i = 0; i < s.spare.size(); ++i) {
        if (s.spare[i].second >= need && s.spare[i].second <= need * 4 &&
            (best == s.spare.size() || s.spare[i].second < s.spare[best].second))
            best = i;
    }
    if (best < s.spare.size()) {
        unsigned char* p = s.spare[best].first;
        *outRoom = s.spare[best].second;
        s.kept -= *outRoom;
        s.spare[best] = s.spare.back();
        s.spare.pop_back();
        s.held += *outRoom;
        return p;
    }
    if (!s.spare.empty() && s.kept + need > KeepBytes()) {
        s.kept -= s.spare[0].second;
        VirtualFree(s.spare[0].first, 0, MEM_RELEASE);
        s.spare[0] = s.spare.back();
        s.spare.pop_back();
    }
    unsigned char* p = static_cast<unsigned char*>(VirtualAlloc(nullptr, need, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!p) return nullptr;
    *outRoom = need;
    s.held += need;
    return p;
}

static void EvictLocked(State& s, size_t need, double now)
{
    const size_t aheadCap = AheadMost();
    for (auto it = s.ahead.begin(); it != s.ahead.end(); ) {
        JobPtr& j = *it;
        const double age = now - j->queuedMs;
        const bool tooOld = age > 15000.0;
        const bool needSpace = (s.held + need > aheadCap) && (s.ahead.size() > 64 && age > 2000.0);
        if (!j->running && (tooOld || needSpace)) {
            j->started = true;
            j->failed = true;
            GiveBackLocked(s, *j);
            ++s.evicted;
            it = s.ahead.erase(it);
        } else {
            ++it;
        }
    }
}

static JobPtr TakeLocked(State& s, uint64_t key)
{
    for (auto it = s.ahead.begin(); it != s.ahead.end(); ++it) {
        if ((*it)->key == key) {
            JobPtr j = std::move(*it);
            s.ahead.erase(it);
            return j;
        }
    }
    return nullptr;
}

static void Helper()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HANDLE hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::vector<unsigned char> compBuf;
    compBuf.reserve(256u << 10);
    State& s = S();
    std::unique_lock<std::mutex> l(s.lock);
    for (;;) {
        while (s.queue.empty()) s.work.wait(l);
        JobPtr j = std::move(s.queue.front());
        s.queue.pop_front();
        if (j->started) continue;
        j->started = true;
        j->running = true;
        const HANDLE hFile = j->hFile;
        const uint64_t offset = j->offset;
        const uint32_t packed = j->packed;
        const uint32_t size = j->size;
        unsigned char* out = j->own;
        l.unlock();

        const double t0 = NowMs();
        const bool ok = hEvent && out && ReadAndUnpack(hFile, offset, packed, out, size, hEvent, compBuf);
        const double ms = NowMs() - t0;

        l.lock();
        s.unpackMs += ms;
        if (!ok) j->failed = true;
        j->running = false;
        s.done.notify_all();
    }
}

static int Threads()
{
    static const int n = [] {
        char e[16];
        int v = f4opt::Env("F4RHI_BA2_THREADS", e, sizeof e) ? atoi(e) : 0;
        v = v < 0 ? 0 : v > 12 ? 12 : v;
        for (int i = 0; i < v; ++i) std::thread(Helper).detach();
        if (v) Log("ba2: unpacked on %d helper threads (F4RHI_BA2_THREADS)", v);
        return v;
    }();
    return n;
}

static void LogLocked(State& s, double now, bool force)
{
    if (!s.since) { s.since = now; return; }
    if (!force && now - s.since < 5000.0) return;
    const unsigned long long csgP = s.csgPages.exchange(0, std::memory_order_relaxed);
    const unsigned long long csgB = s.csgBytes.exchange(0, std::memory_order_relaxed);
    const unsigned long long csgF = s.csgFallback.exchange(0, std::memory_order_relaxed);
    if (s.files == 0 && csgP == 0 && csgF == 0) { s.since = now; return; }
    Log("ba2: %llu unpacked in %.1f s (%.0f MB, %.0f ms thread time); %llu prefetched, %llu ready when opened (waited %.0f ms); %llu evicted, %llu past limit, %llu mem-skipped, %llu fallback; csg: %llu pages (%.0f MB, %llu fallback)",
        s.files, (now - s.since) / 1000.0, s.bytes / 1048576.0, s.unpackMs,
        s.early, s.ready, s.waitMs, s.evicted, s.notTaken, s.memSkipped, s.failed,
        csgP, csgB / 1048576.0, csgF);
    s.files = s.bytes = s.early = s.ready = s.evicted = s.notTaken = s.memSkipped = s.failed = 0;
    s.unpackMs = s.waitMs = 0.0;
    s.since = now;
}

static void FlushLogIfDue(bool force = false)
{
    if (!Threads()) return;
    State& s = S();
    std::lock_guard<std::mutex> l(s.lock);
    LogLocked(s, NowMs(), force);
}

static size_t TrimIdleBuffers()
{
    State& s = S();
    std::lock_guard<std::mutex> l(s.lock);
    if (s.spare.empty() && s.ahead.empty()) return 0;

    size_t freed = 0;
    for (const auto& kv : s.spare) {
        if (kv.first) {
            VirtualFree(kv.first, 0, MEM_RELEASE);
            freed += kv.second;
        }
    }
    s.spare.clear();
    s.kept = 0;

    const double now = NowMs();
    for (auto it = s.ahead.begin(); it != s.ahead.end(); ) {
        JobPtr& j = *it;
        if (!j->running && (now - j->queuedMs > 1500.0)) {
            j->started = true;
            j->failed = true;
            if (j->own) {
                s.held -= j->room;
                freed += j->room;
                VirtualFree(j->own, 0, MEM_RELEASE);
                j->own = nullptr;
                j->room = 0;
            }
            ++s.evicted;
            it = s.ahead.erase(it);
        } else {
            ++it;
        }
    }

    if (freed > 0)
        s.commitAt.store(0.0, std::memory_order_relaxed);
    return freed;
}

static int Close(void* stream, int clearFlags)
{
    if (!stream) return 0;
    State& s = S();
    JobPtr job;
    AcquireSRWLockExclusive(&s.openLock);
    auto it = s.openStreams.find(stream);
    if (it != s.openStreams.end()) {
        job = std::move(it->second.job);
        s.openStreams.erase(it);
    }
    ReleaseSRWLockExclusive(&s.openLock);
    if (!job) return 0;
    {
        std::lock_guard<std::mutex> l(s.lock);
        GiveBackLocked(s, *job);
    }
    if (clearFlags)
        static_cast<Ba2ReaderView*>(stream)->flags &= ~0x300u;
    return 1;
}

static int Prefetch(void* stream)
{
    if (!Threads()) return 0;
    const auto* r = static_cast<const Ba2ReaderView*>(stream);
    if (!Eligible(r)) return 0;
    unsigned long long curCommit = 0, curAvailCommit = ~0ULL;
    RefreshMemCached(&curCommit, &curAvailCommit);
    if (curCommit >= CommitCapAhead() || curAvailCommit < AvailCommitMin()) {
        State& s = S();
        std::lock_guard<std::mutex> l(s.lock);
        ++s.memSkipped;
        return 0;
    }
    uint32_t archIdx = 0;
    HANDLE hFile = INVALID_HANDLE_VALUE;
    if (!ResolveArchive(r->spSource, &archIdx, &hFile)) return 0;

    const uint64_t key = ((uint64_t)archIdx << 52) | (r->startOffset & 0x000fffffffffffffULL);
    const size_t need = ((size_t)r->uncompressedSize + 0xffffu) & ~(size_t)0xffffu;
    const double now = NowMs();

    State& s = S();
    std::unique_lock<std::mutex> l(s.lock);
    for (const auto& x : s.ahead) if (x->key == key) return 1;
    EvictLocked(s, need, now);
    if (s.held + need > AheadMost()) {
        ++s.notTaken;
        return 0;
    }
    size_t room = 0;
    unsigned char* buf = AllocBufLocked(s, need, &room);
    if (!buf) {
        ++s.notTaken;
        return 0;
    }
    JobPtr j = std::make_shared<Job>();
    j->key = key;
    j->hFile = hFile;
    j->offset = r->startOffset;
    j->packed = r->compressedSize;
    j->size = r->uncompressedSize;
    j->own = buf;
    j->room = room;
    j->queuedMs = now;
    s.ahead.push_back(j);
    s.queue.push_back(j);
    l.unlock();
    s.work.notify_one();
    return 1;
}

static int Open(void* stream)
{
    if (!Threads()) return 0;
    Close(stream, 0);   // drop any stale entry if address was reused without dtor
    auto* r = static_cast<Ba2ReaderView*>(stream);
    if (!Eligible(r)) return 0;

    uint32_t archIdx = 0;
    HANDLE hFile = INVALID_HANDLE_VALUE;
    if (!ResolveArchive(r->spSource, &archIdx, &hFile)) return 0;

    const uint64_t key = ((uint64_t)archIdx << 52) | (r->startOffset & 0x000fffffffffffffULL);
    const size_t need = ((size_t)r->uncompressedSize + 0xffffu) & ~(size_t)0xffffu;
    const double now = NowMs();

    State& s = S();
    std::unique_lock<std::mutex> l(s.lock);
    JobPtr j = TakeLocked(s, key);
    const bool fromAhead = (j != nullptr);

    if (j) {
        if (!j->started) {
            j->started = true;
            j->running = true;
            unsigned char* out = j->own;
            const uint32_t packed = j->packed, size = j->size;
            const uint64_t offset = j->offset;
            l.unlock();

            SyncScratch& sc = ThreadScratch();
            const double t0 = NowMs();
            const bool ok = sc.hEvent && out && ReadAndUnpack(hFile, offset, packed, out, size, sc.hEvent, sc.compBuf);
            const double ms = NowMs() - t0;

            l.lock();
            s.unpackMs += ms;
            if (!ok) j->failed = true;
            j->running = false;
            s.done.notify_all();
        } else if (j->running) {
            const double t0 = NowMs();
            while (j->running) s.done.wait(l);
            s.waitMs += NowMs() - t0;
        } else {
            ++s.ready;
        }
    } else {
        unsigned long long curCommit = 0, curAvailCommit = ~0ULL;
        RefreshMemCached(&curCommit, &curAvailCommit);
        if (curCommit >= CommitCapSync() || curAvailCommit < AvailCommitMin()) {
            ++s.memSkipped;
            return 0;
        }
        EvictLocked(s, need, now);
        if (s.held + need > AheadMost() + (64u << 20)) {
            ++s.notTaken;
            return 0;
        }
        size_t room = 0;
        unsigned char* out = AllocBufLocked(s, need, &room);
        if (!out) {
            ++s.notTaken;
            return 0;
        }
        j = std::make_shared<Job>();
        j->key = key;
        j->hFile = hFile;
        j->offset = r->startOffset;
        j->packed = r->compressedSize;
        j->size = r->uncompressedSize;
        j->own = out;
        j->room = room;
        j->started = true;
        j->running = true;
        l.unlock();

        SyncScratch& sc = ThreadScratch();
        const double t0 = NowMs();
        const bool ok = sc.hEvent && ReadAndUnpack(hFile, r->startOffset, r->compressedSize, out, r->uncompressedSize, sc.hEvent, sc.compBuf);
        const double ms = NowMs() - t0;

        l.lock();
        s.unpackMs += ms;
        if (!ok) j->failed = true;
        j->running = false;
    }

    if (j->failed || !j->own) {
        GiveBackLocked(s, *j);
        ++s.failed;
        return 0;
    }

    ++s.files;
    s.bytes += r->uncompressedSize;
    if (fromAhead) ++s.early;
    LogLocked(s, NowMs(), false);
    l.unlock();

    r->currentRelOffset = 0;
    r->pStandardCtx = nullptr;
    AcquireSRWLockExclusive(&s.openLock);
    s.openStreams[stream] = OpenStream{ std::move(j), 0u, r->uncompressedSize };
    ReleaseSRWLockExclusive(&s.openLock);
    return 1;
}

static int Read(void* stream, void* buf, unsigned long long bytes, unsigned long long* outRead)
{
    const auto* r = static_cast<const Ba2ReaderView*>(stream);
    if (!r || !(r->flags & 0x100u) || r->pStandardCtx != nullptr) return 0;

    State& s = S();
    JobPtr job;
    uint32_t pos = 0;
    uint64_t take = 0;
    AcquireSRWLockExclusive(&s.openLock);
    auto it = s.openStreams.find(stream);
    if (it != s.openStreams.end()) {
        OpenStream& os = it->second;
        job = os.job;
        pos = os.pos;
        const uint64_t avail = pos < os.size ? (uint64_t)(os.size - pos) : 0ull;
        take = bytes < avail ? bytes : avail;
        os.pos = (uint32_t)(pos + take);
    }
    ReleaseSRWLockExclusive(&s.openLock);

    if (!job) {
        if (outRead) *outRead = 0;
        return -1;   // never let o_Ba2ReaderRead dereference null pStandardCtx
    }
    if (take > 0 && buf)
        memcpy(buf, job->own + pos, (size_t)take);
    const_cast<Ba2ReaderView*>(r)->currentRelOffset = (uint32_t)(pos + take);
    if (outRead) *outRead = take;
    return 1;
}

static int Seek(void* stream, long long offset, int whence, unsigned long long* outPos, unsigned int* outErr)
{
    const auto* r = static_cast<const Ba2ReaderView*>(stream);
    if (!r || !(r->flags & 0x100u) || r->pStandardCtx != nullptr) return 0;

    if (whence != 1 || offset < 0) {
        *outErr = 8u;   // kErrorUnsupported: exact stock compressed-stream contract (0x141b70840)
        return 1;
    }

    State& s = S();
    bool found = false;
    uint32_t newPos = 0;
    AcquireSRWLockExclusive(&s.openLock);
    auto it = s.openStreams.find(stream);
    if (it != s.openStreams.end()) {
        OpenStream& os = it->second;
        const uint64_t target = (uint64_t)os.pos + (uint64_t)offset;
        os.pos = target > os.size ? os.size : (uint32_t)target;
        newPos = os.pos;
        found = true;
    }
    ReleaseSRWLockExclusive(&s.openLock);

    if (!found) {
        *outErr = 3u;
        return 1;
    }
    const_cast<Ba2ReaderView*>(r)->currentRelOffset = newPos;
    if (outPos) *outPos = newPos;
    *outErr = 0u;
    return 1;
}

static int CsgInflate(void* zstream, int flush)
{
    (void)flush;
    if (!Threads() || !zstream) return 0;
    auto* zs = static_cast<GameZStream*>(zstream);
    if (!zs->next_in || !zs->next_out || zs->avail_in < 6u || zs->avail_out == 0u || zs->avail_out > (1u << 20))
        return 0;
    if (!finflate::Unpack(zs->next_in, zs->avail_in, zs->next_out, zs->avail_out)) {
        S().csgFallback.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    const unsigned inBytes = zs->avail_in, outBytes = zs->avail_out;
    zs->next_in += inBytes;
    zs->avail_in = 0;
    zs->total_in += inBytes;
    zs->next_out += outBytes;
    zs->avail_out = 0;
    zs->total_out += outBytes;
    State& s = S();
    s.csgPages.fetch_add(1, std::memory_order_relaxed);
    s.csgBytes.fetch_add(outBytes, std::memory_order_relaxed);
    return 1;
}

}   // namespace ba2ahead

extern "C" __declspec(dllexport) int __cdecl F4RHI_Ba2Prefetch(void* stream) { return ba2ahead::Prefetch(stream); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_Ba2Open(void* stream) { return ba2ahead::Open(stream); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_Ba2Read(void* stream, void* buf, unsigned long long bytes, unsigned long long* outRead) { return ba2ahead::Read(stream, buf, bytes, outRead); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_Ba2Seek(void* stream, long long offset, int whence, unsigned long long* outPos, unsigned int* outErr) { return ba2ahead::Seek(stream, offset, whence, outPos, outErr); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_Ba2Close(void* stream, int clearFlags) { return ba2ahead::Close(stream, clearFlags); }
extern "C" __declspec(dllexport) int __cdecl F4RHI_CsgInflate(void* zstream, int flush) { return ba2ahead::CsgInflate(zstream, flush); }
