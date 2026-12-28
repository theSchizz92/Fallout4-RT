// hitch.h: where a long frame of the game's main thread went (F4RHI_HITCH=<ms>; docs\port\CHANGES.md 3.12; dev notes hitches.md).
//
// Included by f4rhi.cpp and by the native layer (rhi\native). A Scope names a bucket; while it lives, the time of the
// main thread goes to that bucket, less the time of the scopes opened inside it (so the buckets of a frame add up to
// the time spent inside the DLL, and the frame's wall time less that sum is the game's own code). Only the main thread
// is measured: a scope on any other thread, or with the switch off, is one load and one compare.
// Time is read with rdtsc (about 7 ns a read; a scope is two reads) and turned into milliseconds by the report
// (rhi\hitch\hitch_report.inl), which also owns the switch, the log line and the summary.
#pragma once
#include <windows.h>
#include <intrin.h>

namespace hitch {

enum Bucket {
    kDraw,          // recording draws: Draw*/Dispatch preparation and draw packets (state, tables, the draw itself)
    kPsoCold,       // pipeline states created at a draw from the game's own shaders, nothing stored (count)
    kPsoDxil,       // the same from replacement (DXIL) shaders (count)
    kPsoBlob,       // pipeline states created at a draw from the cache file's stored form (count)
    kPsoOther,      // compute, GenerateMips and the DLL's own pipelines (count)
    kBufCreate,     // CreateBuffer (count, bytes of initial data)
    kTexCreate,     // CreateTexture1D/2D/3D (count, bytes of initial data)
    kBufWrite,      // UpdateSubresource / Map / Unmap / copies with CPU work on buffers (count, bytes)
    kTexWrite,      // the same on textures (count, bytes)
    kUploadPage,    // a new page of upload memory: CreateCommittedResource + Map (count, bytes)
    kRelease,       // Device::Collect: destructors run and Direct3D 12 objects released (count)
    kSubmit,        // closing and executing command lists (count)
    kPresent,       // the swap chain's own Present
    kWaitStaging,   // waits for the GPU: Map of a staging resource, staging copies
    kWaitReadBack,  // waits for the GPU: a GPU buffer read back at once (ReadBackNow)
    kWaitSubmit,    // waits for the GPU: a submit that waits (resize, teardown), Drain, descriptor blocks exhausted
    kWaitRtList,    // waits for the GPU: the DLL's own Direct3D 12 list of the previous pass (WaitForD3D12)
    kLockPso,       // lock waits: the layer's pipeline lock
    kLockUpload,    // lock waits: the upload pool's lock (a loader thread making a page holds it)
    kLockInit,      // lock waits: the list of initial-data copies
    kLockSubmit,    // lock waits: the submit lock
    kLockGrave,     // lock waits: the deferred-release queues
    kLockScene,     // lock waits: the ray tracing scene's locks (scene.lock, skinLock)
    kRtRegister,    // F4RHI_Geometry on the main thread: registrations, first-sight mesh copies (count)
    kRtFlatten,     // F4RHI_MergeShape on the main thread: merge-instanced shapes flattened (count, triangles in `bytes`)
    kRtReadback,    // mesh read-backs (count)
    kRtFeed,        // the caster feed's scan and the registrations applied
    kRtGather,      // instance table walked, kept or dropped
    kRtBlas,        // bottom-level structures recorded: prebuild info, copies, attributes (count, bytes of structure)
    kRtFree,        // structures freed, the sweep (count, bytes)
    kRtPoolChunk,   // a new 64 MB chunk of the structure pool (count)
    kRtInstances,   // instance records written
    kRtSkinned,     // skinned structures rebuilt or refitted (count)
    kRtTlas,        // the top-level structure
    kRtPass,        // the rest of the DLL's ray tracing passes on the CPU (shadow mask, lights, ambient, GI, views)
    kDlss,          // DLSS evaluate
    kFg,            // frame generation's present
    kCutMap,        // the classic mode: the map of floors and ceilings round the player, the heights (classic\world.inl)
    kCutThings,     // the classic mode: which placed object a triangle belongs to (classic\cutobj.inl), what hangs on people
    kCutPlan,       // the classic mode: what goes and what stays (classic\objects.inl), the constants for the shaders (cutaway.inl)
    kClassic,       // the classic mode: the rest (the arrow, speech, colours, outlines)
    kDllOther,      // the rest of F4RHI_Frame
    kCount
};
static const char* const kNames[kCount] = {
    "draws", "pso-cold", "pso-dxil", "pso-blob", "pso-other", "buf-create", "tex-create", "buf-write", "tex-write", "upload-page",
    "release", "submit", "present", "wait-staging", "wait-readback", "wait-submit", "wait-rtlist",
    "lock-pso", "lock-upload", "lock-init", "lock-submit", "lock-grave", "lock-scene",
    "rt-register", "rt-flatten", "rt-readback", "rt-feed", "rt-gather", "rt-blas", "rt-free", "rt-poolchunk", "rt-instances", "rt-skinned", "rt-tlas", "rt-pass",
    "dlss", "fg", "cut-map", "cut-things", "cut-plan", "classic", "dll-other"
};

struct Cell { unsigned long long ticks, count, bytes; };
struct Scope;
struct State {
    volatile bool on;            // F4RHI_HITCH set and the main thread known
    DWORD mainThread;
    Scope* cur;                  // main thread only: the innermost open scope
    Cell c[kCount];              // main thread only: this frame's buckets
    // what the world was doing, counted on any thread (plain increments under the callers' own locks, or interlocked)
    volatile long long geometryBorn, geometryGone;   // BSGeometry made / destroyed (F4RHI_GeometryLife)
    volatile long long otherPso, otherTex, otherBuf, otherTexBytes;   // pipelines, textures, buffers created on other threads than the main one
};
inline State g_state = {};

inline bool Mine() { return g_state.on && GetCurrentThreadId() == g_state.mainThread; }

struct Scope {
    Scope* parent; unsigned long long t0, child; int b; bool live;
    explicit Scope(int bucket, unsigned long long count = 1, unsigned long long bytes = 0)
    {
        live = Mine(); if (!live) return;
        b = bucket; child = 0; parent = g_state.cur; g_state.cur = this; g_state.c[b].count += count; g_state.c[b].bytes += bytes; t0 = __rdtsc();
    }
    ~Scope() { if (live) Close(); }
    void Close()
    {
        const unsigned long long dt = __rdtsc() - t0; g_state.c[b].ticks += dt > child ? dt - child : 0;
        if (parent) parent->child += dt; g_state.cur = parent; live = false;
    }
    // The scope goes on under another bucket (the sections of one function, one after the other).
    void To(int bucket, unsigned long long count = 0)
    {
        if (!live) return;
        const unsigned long long now = __rdtsc(), dt = now - t0; g_state.c[b].ticks += dt > child ? dt - child : 0;
        if (parent) parent->child += dt; b = bucket; child = 0; t0 = now; g_state.c[b].count += count;
    }
    void Add(unsigned long long count, unsigned long long bytes = 0) { if (live) { g_state.c[b].count += count; g_state.c[b].bytes += bytes; } }
    Scope(const Scope&) = delete; Scope& operator=(const Scope&) = delete;
};
// Counts without time (something inside another scope).
inline void Count(int bucket, unsigned long long count, unsigned long long bytes = 0) { if (Mine()) { g_state.c[bucket].count += count; g_state.c[bucket].bytes += bytes; } }

// std::lock_guard with the wait measured: the lock is tried first, so an uncontended lock costs what it always did.
template <class L> struct Guard {
    L& l;
    Guard(L& lock, int bucket) : l(lock) { if (!l.try_lock()) { Scope w(bucket); l.lock(); } }
    ~Guard() { l.unlock(); }
    Guard(const Guard&) = delete; Guard& operator=(const Guard&) = delete;
};

}   // namespace hitch
