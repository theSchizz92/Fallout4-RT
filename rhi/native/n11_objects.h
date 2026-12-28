// Native mode: the device's shared services and the objects a device creates. See n11_core.h.
#pragma once
#include "n11_core.h"
#include "../options/options.h"   // f4opt::Env: F4RHI_RELEASEMS, F4RHI_PLACED, F4RHI_SMOOTH may come from f4rhi.ini
#include <unordered_map>   // hitch-s1b
#include <memory>
#include "../submit_thread.h"   // subq: F4RHI_SUBMITTHREAD
#include "n11_cache.h"
#include "n11_plan.h"
#include "n11_place.h"
#include "n11_pool.h"

struct F4GeoDraw;
#define F4OBJPART
struct N11ObjPart { unsigned first, count, state; };   // N11_SetObjects: a piece of a draw

namespace n11 {

struct Buffer; struct SamplerState;
struct PipelineKey;

// ---- the device's shared services (not a COM object; DeviceCom in n11_device.h wraps it) ----------------------------
struct ShaderCore;
struct Device {
    ComPtr<ID3D12Device> d12; ComPtr<ID3D12CommandQueue> queue; ComPtr<ID3D12Fence> fence; HANDLE fenceEvent = nullptr;
    std::mutex submitLock;                 // the queue, the fence value, the global resource states
    UINT64 fenceValue = 0;                 // last value signalled on the queue
    std::atomic<UINT64> completed{ 0 };
    // What deferred contexts record with: allocators and lists the immediate context has run and the GPU has finished. A
    // deferred context used to make both for every list, and both were destroyed after the one run.
    std::mutex recycleLock; std::vector<ComPtr<ID3D12CommandAllocator>> recycleAllocators; subq::ListPool recycleLists; UINT64 recycled = 0;
    DescriptorPool srvPool, rtvPool, dsvPool, samplerPool;
    VisibleBlocks visible; UploadPool upload; PlacedPool placed; HeapPool pool;   // (declared before the graveyard: they must outlive what is buried). placed: F4RHI_PLACED=1; pool: F4RHI_PLACED=2 (n11_pool.h)
    ComPtr<ID3D12RootSignature> rootGraphics, rootCompute;
    // shader-visible samplers: tables of 16, one per distinct combination
    ComPtr<ID3D12DescriptorHeap> samplerHeap; SIZE_T samplerCpu = 0; UINT64 samplerGpu = 0; UINT samplerStep = 0, samplerTables = 0; std::mutex samplerLock;
    std::unordered_map<UINT64, UINT> samplerTableOf; std::vector<ComPtr<ID3D12DescriptorHeap>> oldSamplerHeaps; UINT samplerGen = 0, samplerUsed = 0;   // a full heap is replaced by a new one (samplerGen counts them); old ones stay for lists that name them
    // occlusion queries: one heap, each query object owns a slot; results are resolved into CPU-readable memory
    ComPtr<ID3D12QueryHeap> occHeap; ComPtr<ID3D12Resource> occRead; const UINT64* occCpu = nullptr; std::vector<UINT> occFree; std::mutex occLock; bool occTried = false;
    int OcclusionSlot(); void OcclusionFree(int slot);
    // indirect draws and dispatches: one command signature per kind (draw, indexed draw, dispatch), made when first used
    ComPtr<ID3D12CommandSignature> indirect[3]; std::mutex indirectLock;
    ID3D12CommandSignature* Indirect(UINT kind);
    // deferred destruction: Direct3D 12 objects the GPU may still be using
    struct Dead { UINT64 fence; ComPtr<IUnknown> object; }; std::deque<Dead> graveyard; std::mutex graveLock;
    struct Limbo { UINT64 run, fence; void* object; void (*destroy)(void*); }; std::deque<Limbo> limbo; std::mutex limboLock; std::atomic<UINT64> runs{ 0 };   // runs: submits of the immediate context so far
    // pipelines
    std::mutex psoLock; std::unordered_map<UINT64, ComPtr<ID3D12PipelineState>> pso; long psoCreated = 0; double psoMs = 0;
    PipelineCache psoCache;                // pipeline states on disk, when a file was named (N11_SetPipelineCache); used with psoLock held
    // F4RHI_PSOASYNC (n11_draw.h, PsoAsync; docs/port/hitches.md): pipelines first seen at a draw are made by worker threads.
    // psoPending (psoLock): pipelines a worker is making and nothing stands in for (the draw is left out meanwhile);
    // psoStandIns: pipelines that stood in and were replaced, kept until the device goes (lists in flight name them);
    // psoGen: counts replacements, so that a context forgets the pointers it remembers.
    struct PsoJob; std::deque<PsoJob*> psoJobs; std::mutex psoJobLock; std::condition_variable psoJobWake; std::vector<std::thread> psoThreads; bool psoStop = false; int psoAsync = 0;
    std::unordered_map<UINT64, int> psoPending; std::vector<ComPtr<ID3D12PipelineState>> psoStandIns; std::atomic<UINT> psoGen{ 0 };
    long psoAsyncMade = 0, psoAsyncFailed = 0, psoStoodIn = 0, psoLeftOut = 0, psoSlowSaid = 0; double psoAsyncMs = 0, psoAsyncLateMs = 0;
    void PsoAsyncStart(); void PsoAsyncStop(); static void PsoWorker(Device* dev);
    // F4RHI_PSOSPEC with a pair list (n11_draw.h, PsoPairsKick): the bytecode of every shader the game has created, by
    // the hash of its original bytecode, kept so that pipelines of shaders no draw has used yet can be made ahead.
    struct PsoLive { std::vector<unsigned char> bytes; const unsigned char* dxil = nullptr; UINT dxilSize = 0; };
    std::mutex psoLiveLock; std::unordered_map<UINT64, PsoLive> psoLive; std::atomic<unsigned long long> psoLiveAt{ 0 }; bool psoPairsOn = false, psoPairsDone = false;
    void PsoLiveAdd(UINT64 key, const std::vector<unsigned char>& bytes, const unsigned char* dxilBytes, UINT dxilBytesSize)
    {
        if (!psoPairsOn && !psoPlan.on) return; std::lock_guard<std::mutex> hold(psoLiveLock); PsoLive& s = psoLive[key]; if (s.bytes.empty()) s.bytes = bytes; s.dxil = dxilBytes; s.dxilSize = dxilBytesSize; psoLiveAt = GetTickCount64();
    }
    void PsoPairsKick();
    // F4RHI_PSOPLAN (n11_plan.h): the pipelines of a plan made outside the game, compiled at the first launch and kept in
    // their compiled form for the draws that need them.
    PsoPlan psoPlan; void PsoPlanKick();
    // F4RHI_RELEASEMS (Collect): what one frame may spend on destroying released objects
    UINT64 releaseFrame = ~0ull; unsigned long long releaseTicks = 0; long long releasedTotal = 0, releaseHeldBack = 0;
    // F4RHI_RELEASETHREAD=1: the Direct3D 12 objects the GPU is through with are released by a thread of the device's
    // (a committed resource takes 0.1 to 0.2 ms to release; a cell's worth was a second of the frame thread's time)
    std::vector<ComPtr<IUnknown>> releaseQueue; std::mutex releaseLock; std::condition_variable releaseWake; std::thread releaseThread; bool releaseStop = false; std::atomic<int> releaseBusy{ 0 }; long long releasedByThread = 0;
    void ReleaseThreadStop();
    // replacement shaders (n11_dxil.h). dxil: a package is loaded and this device runs its shader model. Counts (psoLock):
    // pipelines given DXIL for every stage; pipelines left on the originals because a stage had no replacement while
    // another had; pipelines Direct3D 12 refused with DXIL and that were then made from the originals.
    bool dxil = false; long dxilPipelines = 0, dxilPartial = 0, dxilFallbacks = 0;
    // extras: the graphics root signature has the three space-1 parameters (kRootExtra) because the package has shaders that
    // declare them and the device traces rays inline. extra: what they are bound to, by GPU address (N11_SetExtra; 0: nothing,
    // the shader then finds no scene and zeros); extraGen counts the changes, from 1.
    bool extras = false; std::atomic<UINT64> extra[3] = {}; std::atomic<UINT> extraGen{ 1 };
    // cut: the root signature also has kRootCut (extras are on and the package has shaders with extra bit 3). cutAddress, cutDepth: the constants and
    // the depth target they are for (N11_SetCut); a draw into any other target gets zeros: nothing is cut there. cutPixel: the pixel shader depth-only draws get.
    bool cut = false; std::atomic<UINT64> cutAddress{ 0 }; UINT cutSkinned = 0; /* where the constants for people and creatures are, bytes after the others: every skinned shape's, and what personFor says hangs on one (N11_SetPersons) */ int (*personFor)(const F4GeoDraw* p, int depthAlone) = nullptr; std::atomic<bool> personsOn{ false }; std::atomic<const void*> cutDepth{ nullptr }, cutColour{ nullptr }; std::atomic<bool> cutStale{ false }, cutNoSky{ false }; void (*cutRefresh)() = nullptr; D3D12_GPU_VIRTUAL_ADDRESS (*tintFor)(const void* ib, UINT64 byte) = nullptr; std::atomic<bool> tintOn{ false }; int (*maskFor)(const void*, unsigned long long, const float*, const float*, unsigned*, float*) = nullptr; struct DepthStencilView* maskView = nullptr; std::atomic<bool> maskOn{ false }; /* N11_SetMask */ void (*onExposure)() = nullptr; /* N11_SetTint */   /* cutStale: the constants are older than the camera: the next draw into cutDepth asks for new ones (N11_SetCutRefresh) */ struct ShaderCore* cutPixel = nullptr;
    // objects: the root signature also has kRootObj (the package has shaders with extra bit 4). objFor (N11_SetObjects): what a draw into cutDepth is made of. p: its packet, null for a plain call; key, byte: its index buffer
    // and the first byte its indices count from, or, for a mesh whose vertex shader fetches indices and vertices itself, the view of its copies' transforms; b2: the draw's vertex constants; first, count: indices, counted from *from where that is not null (it and b2 may lie in upload memory, slow to read: only when a mesh has to be split).
    // Answers how many pieces (a piece's first counts from `first`; what is wholly gone is not among them, so a piece may have a count of 0), or 0: draw it whole, with *state.
    bool objects = false; std::atomic<bool> objOn{ false }; std::atomic<UINT> objBones[2][2][2] = {}; /* draws of shapes with bone numbers: by packets, by calls; without bones bound, with; asked, going (N11_ObjBones) */ unsigned (*objFor)(const struct F4GeoDraw* p, const void* key, UINT64 byte, const float* b2, const unsigned* from, unsigned first, unsigned count, const struct N11ObjPart** parts, unsigned* state) = nullptr; std::atomic<void (*)(const struct F4GeoDraw* p, const void* key, int why, unsigned draws, const unsigned* starts, const unsigned* counts)> objMiss{ nullptr };   /* N11_SetObjMiss */
    HRESULT MakeGraphicsRoot(bool withExtras, bool withCut = false, bool withObjects = false); void Extras(D3D12_GPU_VIRTUAL_ADDRESS out[3]) const; void SetExtras(ID3D12GraphicsCommandList* list, const D3D12_GPU_VIRTUAL_ADDRESS a[3]) const;
    // state objects by description (Direct3D 11 hands out the same object for the same description)
    struct State { ID3D11DeviceChild* object; void (*unpin)(ID3D11DeviceChild*); }; std::mutex stateLock; std::unordered_map<UINT64, State> states; std::atomic<UINT> nextId{ 1 };   // unpin: gives up the table's hold
    // null views by resource dimension (index: D3D12_SRV_DIMENSION), and a null constant buffer's memory
    D3D12_CPU_DESCRIPTOR_HANDLE nullSrv[12] = {}, nullUav = {}, nullRtv = {}; Chunk zeros, tune;   // tune: N11_SetTuning, 16 floats
    // uploads made outside any context (initial data), run before the next submitted list
    std::mutex initLock; ComPtr<ID3D12CommandAllocator> initAllocator; ComPtr<ID3D12GraphicsCommandList> initList; subq::ListPool initLists; bool initOpen = false; std::vector<Chunk> initChunks;
    struct InitSpare { UINT64 fence; ComPtr<ID3D12CommandAllocator> allocator; }; std::deque<InitSpare> initSpares;   // F4RHI_PLACED=2: the upload list's allocators are used again once the GPU has run them (else one is created per submit, inside a create call)
    Context* immediate = nullptr; IUnknown* com = nullptr; std::atomic<ULONG> comRefs{ 1 };
    // The device is destroyed when the caller holds nothing of it any more: comRefs (the device itself and every child the
    // caller holds) and holds (contexts the caller holds, swap chains) both zero. See DestroyDevice in n11_device.h.
    std::atomic<long> holds{ 0 }; std::atomic<bool> dying{ false }; std::atomic<bool> lossSaid{ false };
    // GenerateMips: its root signature, shaders and one pipeline per format
    struct MipKit { std::mutex lock; ComPtr<ID3D12RootSignature> root; ComPtr<ID3DBlob> vs, ps; std::unordered_map<UINT, ComPtr<ID3D12PipelineState>> pipelines; D3D12_CPU_DESCRIPTOR_HANDLE scratch = {}; bool failed = false; } mips;
    ~Device() { if (fenceEvent) CloseHandle(fenceEvent); }
    std::atomic<UINT64> frame{ 0 };
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0; UINT creationFlags = 0;

    HRESULT Init(IDXGIAdapter* adapter);
    void Bury(IUnknown* object) { if (!object) return; hitch::Guard<std::mutex> hold(graveLock, hitch::kLockGrave); graveyard.push_back({ fenceValue + 2, object }); }
    void Collect(bool all = false);                  // frees what the GPU is done with (all: without the frame's budget of F4RHI_RELEASEMS)
    void Drain();                                    // waits for the GPU and destroys every released object (no list may be open on the immediate context)
    void WaitFor(UINT64 value, int why = hitch::kWaitSubmit);   // why: the bucket of rhi\hitch.h the wait is counted in
    ID3D12GraphicsCommandList* InitList();           // initLock held by the caller
    void SubmitInit();                               // submitLock held by the caller
    D3D12_GPU_DESCRIPTOR_HANDLE SamplerTable(SamplerState* const* samplers, UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* handles);
};
inline void DeviceAddRef(Device* d) { ++d->comRefs; }     // a child the caller holds shows in the device's count, as in Direct3D 11
void DeviceUnheld(Device* d);                             // a count reached zero: destroys the device if nothing of it is held any more (n11_device.h)
inline void DeviceRelease(Device* d) { if (!--d->comRefs) DeviceUnheld(d); }
inline std::atomic<unsigned long long> g_paddedCopies{ 0 }, g_paddedBytes{ 0 }, g_paddedHits{ 0 };   // constant buffers bound as a zero-padded copy (PaddedConstants, GeoPadded), for the 600-present line
inline void DeviceDefer(Device* d, void* object, void (*destroy)(void*)) { hitch::Guard<std::mutex> hold(d->limboLock, hitch::kLockGrave); d->limbo.push_back({ d->runs.load(), 0, object, destroy }); }
inline ID3D11Device* DeviceInterface(Device* d) { return reinterpret_cast<ID3D11Device*>(d->com); }

// Once, when the device is found lost: the reason and, if the caller switched them on before creating the device, what
// Direct3D recorded about the work in flight (which command was last finished on each list, and any page fault).
inline void ReportLoss(Device* dev, const char* where)
{
    if (dev->lossSaid.exchange(true)) return;
    Log("native: device lost, noticed at %s: reason 0x%08lx", where, dev->d12->GetDeviceRemovedReason());
    ComPtr<ID3D12DeviceRemovedExtendedData> dred; if (FAILED(dev->d12.As(&dred))) return;
    // hitch-s1d: every operation by name; the first stopped list (the one the GPU was in) whole, from command 0, with
    // the markers' names (f4rhi writes one a list and one after each pass's dispatch when N11_DRED=1); the others around their stop.
    static const char* ops[] = { "marker", "begin event", "end event", "draw", "draw indexed", "execute indirect", "dispatch", "copy buffer", "copy texture", "copy resource", "copy tiles", "resolve", "clear target", "clear uav", "clear depth", "barrier", "bundle", "present", "resolve query", "begin submission", "end submission",
        "decode frame", "process frames", "atomic copy uint", "atomic copy uint64", "resolve subresource region", "write buffer immediate", "decode frame 1", "set protected session", "decode frame 2", "process frames 1", "build acceleration structure", "emit structure postbuild info", "copy acceleration structure", "dispatch rays",
        "initialize meta command", "execute meta command", "estimate motion", "resolve motion vector heap", "set pipeline state 1", "initialize extension command", "execute extension command", "dispatch mesh", "encode frame", "resolve encoder output", "barrier (enhanced)", "begin command list" };
    const UINT kOps = (UINT)(sizeof ops / sizeof ops[0]);
    struct Shown { const void* list; UINT last, count; const D3D12_AUTO_BREADCRUMB_OP* history; const D3D12_DRED_BREADCRUMB_CONTEXT* names; UINT nameCount; };
    int lists = 0; bool any = false;
    auto show = [&](const Shown& s) {
        if (!s.count || s.last >= s.count) return;   // finished lists are not the culprit
        const bool whole = lists == 0; ++lists;
        Log("  list %p: %u of %u commands finished; %s:", s.list, s.last, s.count, whole ? "the whole list (the first stopped one)" : "around the stop");
        UINT from = s.last > 6 ? s.last - 6 : 0, to = s.last + 4 < s.count ? s.last + 4 : s.count;
        if (whole) { from = 0; to = s.count < 400 ? s.count : 400; if (s.last >= to) to = s.last + 4 < s.count ? s.last + 4 : s.count; }
        for (UINT i = from; i < to; ++i) {
            if (whole && to > 400 && i >= 396 && i + 10 < s.last) { i = s.last - 10; Log("       ..."); }
            const UINT op = (UINT)s.history[i]; const wchar_t* name = nullptr;
            for (UINT k = 0; k < s.nameCount && !name; ++k) if (s.names[k].BreadcrumbIndex == i) name = s.names[k].pContextString;
            if (name) Log("    %s%u: %s (%u) \"%ls\"", i == s.last ? "-> " : "   ", i, op < kOps ? ops[op] : "other", op, name);
            else Log("    %s%u: %s (%u)", i == s.last ? "-> " : "   ", i, op < kOps ? ops[op] : "other", op);
        }
    };
    ComPtr<ID3D12DeviceRemovedExtendedData1> dred1; D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 crumbs1 = {};
    if (SUCCEEDED(dred.As(&dred1)) && SUCCEEDED(dred1->GetAutoBreadcrumbsOutput1(&crumbs1))) {
        any = true;
        for (const D3D12_AUTO_BREADCRUMB_NODE1* n = crumbs1.pHeadAutoBreadcrumbNode; n && lists < 12; n = n->pNext)
            show({ n->pCommandList, n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0, n->BreadcrumbCount, n->pCommandHistory, n->pBreadcrumbContexts, n->BreadcrumbContextsCount });
    } else {
        D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT crumbs = {};
        if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&crumbs))) {
            any = true;
            for (const D3D12_AUTO_BREADCRUMB_NODE* n = crumbs.pHeadAutoBreadcrumbNode; n && lists < 12; n = n->pNext)
                show({ n->pCommandList, n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0, n->BreadcrumbCount, n->pCommandHistory, nullptr, 0 });
        }
    }
    if (!any) Log("  no command history (not switched on)"); else if (!lists) Log("  no unfinished command list recorded");
    D3D12_DRED_PAGE_FAULT_OUTPUT fault = {};
    if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&fault)) && fault.PageFaultVA) {
        Log("  page fault at GPU address 0x%llx", fault.PageFaultVA); int k = 0;
        for (const D3D12_DRED_ALLOCATION_NODE* a = fault.pHeadExistingAllocationNode; a && k < 8; a = a->pNext, ++k) Log("    live allocation there: type %d %ls", (int)a->AllocationType, a->ObjectNameW ? a->ObjectNameW : L"(unnamed)");
        for (const D3D12_DRED_ALLOCATION_NODE* a = fault.pHeadRecentFreedAllocationNode; a && k < 16; a = a->pNext, ++k) Log("    recently freed there: type %d %ls", (int)a->AllocationType, a->ObjectNameW ? a->ObjectNameW : L"(unnamed)");
    }
}
// For a result that may say the device is lost: reports the loss (once) and hands the result on.
inline HRESULT Seen(Device* dev, HRESULT hr, const char* where) { if (IsLoss(hr)) ReportLoss(dev, where); return hr; }
// Debug runs (F4RHI_D3D12_DEBUG=1): asks the device whether it is still alive at many points, so the log names the first
// place after which it was not.
inline std::atomic<bool> g_checks{ false };
inline void CheckAliveNow(Device* dev, const char* where);
__forceinline void CheckAlive(Device* dev, const char* where) { if (g_checks.load(std::memory_order_relaxed)) CheckAliveNow(dev, where); }
inline void CheckAliveNow(Device* dev, const char* where) { static thread_local const char* before = "(start)"; if (FAILED(dev->d12->GetDeviceRemovedReason())) { static std::atomic<bool> said{ false }; if (!said.exchange(true)) Log("native: the device was alive at \"%s\" and is lost at \"%s\" (this thread)", before, where); ReportLoss(dev, where); } before = where; }
inline int Device::OcclusionSlot()
{
    std::lock_guard<std::mutex> hold(occLock); const UINT kSlots = 8192;
    if (!occTried) {
        occTried = true; D3D12_QUERY_HEAP_DESC q = {}; q.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION; q.Count = kSlots;
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = kSlots * 8; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        void* cpu = nullptr;
        if (SUCCEEDED(d12->CreateQueryHeap(&q, IID_PPV_ARGS(&occHeap))) && SUCCEEDED(d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&occRead))) && SUCCEEDED(occRead->Map(0, nullptr, &cpu))) {
            occCpu = static_cast<const UINT64*>(cpu); for (UINT i = kSlots; i-- > 0;) occFree.push_back(i);
        } else { occHeap.Reset(); Log("native: occlusion queries could not be set up; they will answer \"visible\""); }
    }
    if (!occHeap || occFree.empty()) return -1;
    int s = (int)occFree.back(); occFree.pop_back(); return s;
}
inline void Device::OcclusionFree(int slot) { std::lock_guard<std::mutex> hold(occLock); occFree.push_back((UINT)slot); }
inline ID3D12CommandSignature* Device::Indirect(UINT kind)
{
    std::lock_guard<std::mutex> hold(indirectLock); if (indirect[kind]) return indirect[kind].Get();
    static const D3D12_INDIRECT_ARGUMENT_TYPE types[3] = { D3D12_INDIRECT_ARGUMENT_TYPE_DRAW, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED, D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH };
    static const UINT sizes[3] = { sizeof(D3D12_DRAW_ARGUMENTS), sizeof(D3D12_DRAW_INDEXED_ARGUMENTS), sizeof(D3D12_DISPATCH_ARGUMENTS) };
    D3D12_INDIRECT_ARGUMENT_DESC a = {}; a.Type = types[kind]; D3D12_COMMAND_SIGNATURE_DESC d = {}; d.ByteStride = sizes[kind]; d.NumArgumentDescs = 1; d.pArgumentDescs = &a;
    HRESULT hr = d12->CreateCommandSignature(&d, nullptr, IID_PPV_ARGS(&indirect[kind])); if (FAILED(hr)) Log("native: command signature %u -> 0x%08lx", kind, hr);
    return indirect[kind].Get();
}
inline void Device::WaitFor(UINT64 value, int why)
{
    UINT64 done = fence->GetCompletedValue();
    if (done < value) {   // (a lost device completes its fences; should one not, the wait ends when the loss is seen)
        hitch::Scope hs(why);
        subq::Rescue(); fence->SetEventOnCompletion(value, fenceEvent);
        while (WaitForSingleObject(fenceEvent, 2000) == WAIT_TIMEOUT) { if (fence->GetCompletedValue() >= value) break; if (FAILED(d12->GetDeviceRemovedReason())) { ReportLoss(this, "waiting for the GPU"); break; } }
        done = fence->GetCompletedValue();
    }
    completed = done;
}
inline void Device::Drain()
{
    for (;;) {
        { std::lock_guard<std::mutex> hold(submitLock); SubmitInit(); } WaitFor(fenceValue);
        std::deque<Limbo> go; { std::lock_guard<std::mutex> hold(limboLock); go.swap(limbo); }
        if (go.empty()) break;
        for (auto& l : go) l.destroy(l.object);   // a destructor may release more (a view its resource): hence the loop
    }
    Collect(true);
}
// F4RHI_RELEASEMS=<ms> (default 0: no limit, as before): what one frame may spend here on destroying released objects. A
// cell change lets go of thousands of buffers and textures whose fences pass together; destroying a committed resource
// takes 0.1 to 0.5 ms, and all of them went in the one Collect that found them due (a frame of 0.3 to 1.5 s). With a
// budget the queues are emptied oldest first until the frame's time is used; the rest waits for the next frame. The budget
// grows with the backlog (x2 at 2,048 waiting, x3 at 4,096, ...) so memory cannot pile up without end, and Drain
// (teardown, resize) takes everything. The Direct3D 12 objects are released outside graveLock, in batches.
inline double ReleaseBudgetMs() { static const double v = [] { char e[32]; double b = f4opt::Env("F4RHI_RELEASEMS", e, sizeof e) ? atof(e) : 0; return b > 0 && b < 1000 ? b : 0; }(); return v; }
inline bool ReleaseThreadOn() { static const bool v = [] { char e[8]; if (GetEnvironmentVariableA("F4RHI_RELEASETHREAD", e, sizeof e)) return e[0] == '1'; if (f4opt::Env("F4RHI_PLACED", e, sizeof e) && e[0] == '2') return true; return f4opt::Env("F4RHI_SMOOTH", e, sizeof e) && e[0] == '1'; }(); return v; }   // (with the heap pool, F4RHI_PLACED=2, unless F4RHI_RELEASETHREAD=0: nothing of Direct3D 12 is released on the frame thread)
inline void Device::ReleaseThreadStop()
{
    if (!releaseThread.joinable()) return;
    { std::lock_guard<std::mutex> hold(releaseLock); releaseStop = true; } releaseWake.notify_all(); releaseThread.join();
}
inline void Device::Collect(bool all)
{
    UINT64 done = fence->GetCompletedValue(); completed = done;
    hitch::Scope hs(hitch::kRelease, 0);
    if (ReleaseThreadOn()) {   // what the GPU is through with goes to the release thread; Drain (all) waits until it has let everything go
        size_t n = 0;
        { hitch::Guard<std::mutex> hold(graveLock, hitch::kLockGrave); std::lock_guard<std::mutex> q(releaseLock);
          while (!graveyard.empty() && graveyard.front().fence <= done) { releaseQueue.emplace_back(); releaseQueue.back().Swap(graveyard.front().object); graveyard.pop_front(); ++n; } }
        if (n) {
            if (!releaseThread.joinable()) releaseThread = std::thread([this] {
                std::vector<ComPtr<IUnknown>> mine;
                for (;;) { { std::unique_lock<std::mutex> l(releaseLock); releaseWake.wait(l, [this] { return releaseStop || !releaseQueue.empty(); }); if (releaseQueue.empty() && releaseStop) return; mine.swap(releaseQueue); releaseBusy = 1; }
                           releasedByThread += (long long)mine.size(); mine.clear(); releaseBusy = 0; } });
            releaseWake.notify_one(); hs.Add(n); releasedTotal += (long long)n;
        }
        if (all) for (;;) { { std::lock_guard<std::mutex> q(releaseLock); if (releaseQueue.empty() && !releaseBusy.load()) break; } Sleep(0); }
    }
    const double budgetMs = all ? 0 : ReleaseBudgetMs(); LARGE_INTEGER qf, q0, q1; unsigned long long allowed = ~0ull;
    if (budgetMs > 0) {
        QueryPerformanceFrequency(&qf); const UINT64 f = frame.load(); if (releaseFrame != f) { releaseFrame = f; releaseTicks = 0; }
        size_t waiting; { std::lock_guard<std::mutex> hold(graveLock); waiting = graveyard.size(); } { std::lock_guard<std::mutex> hold(limboLock); waiting += limbo.size(); }
        allowed = (unsigned long long)(budgetMs * (1 + waiting / 2048) * qf.QuadPart / 1000.0); QueryPerformanceCounter(&q0);
    }
    auto spent = [&] { if (budgetMs <= 0) return false; QueryPerformanceCounter(&q1); releaseTicks += (unsigned long long)(q1.QuadPart - q0.QuadPart); q0 = q1; return releaseTicks >= allowed; };
    if (budgetMs <= 0) {
        hitch::Guard<std::mutex> hold(graveLock, hitch::kLockGrave); size_t n = 0; while (!graveyard.empty() && graveyard.front().fence <= done) { graveyard.pop_front(); ++n; }
        hs.Add(n); releasedTotal += (long long)n;
    } else {
        ComPtr<IUnknown> batch[16]; bool over = releaseTicks >= allowed;
        while (!over) {
            int n = 0; { hitch::Guard<std::mutex> hold(graveLock, hitch::kLockGrave); while (n < 16 && !graveyard.empty() && graveyard.front().fence <= done) { batch[n++].Swap(graveyard.front().object); graveyard.pop_front(); } }
            if (!n) break; for (int i = 0; i < n; ++i) batch[i].Reset();
            hs.Add(n); releasedTotal += n; over = spent();
        }
        if (over) ++releaseHeldBack;
    }
    upload.Collect(done);
    for (bool first = true;; first = false) {
        std::vector<Limbo> go;
        { hitch::Guard<std::mutex> hold(limboLock, hitch::kLockGrave); UINT64 ran = runs.load();
          if (first) for (auto it = limbo.rbegin(); it != limbo.rend() && !it->fence; ++it) if (ran > it->run) it->fence = fenceValue;   // (entries are stamped in order: the unstamped ones are at the back)
          const size_t most = budgetMs > 0 ? (releaseTicks >= allowed ? 0 : 64) : ~(size_t)0;   // with a budget: 64 at a time, the clock read in between
          while (go.size() < most && !limbo.empty() && limbo.front().fence && limbo.front().fence <= done) { go.push_back(limbo.front()); limbo.pop_front(); } }
        for (auto& l : go) l.destroy(l.object);   // outside the lock: a destructor may release other objects
        hs.Add(go.size()); if (budgetMs <= 0 || go.empty() || spent()) break;
    }
    std::lock_guard<std::mutex> hold(visible.lock);
    while (!visible.busy.empty() && visible.busy.front().fence <= done) { visible.freeBlocks.push_back(visible.busy.front().block); visible.busy.pop_front(); }
}

// ---- what every resource has ----------------------------------------------------------------------------------------
struct ResourceCore {
    Res r; D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN; DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    UINT width = 0, height = 1, depth = 1, mips = 1, array = 1, samples = 1; D3D11_USAGE usage = D3D11_USAGE_DEFAULT; UINT bind = 0, cpuAccess = 0, misc = 0;
    // staging textures and dynamic textures: CPU memory laid out by these footprints (one per subresource)
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints; std::vector<UINT> rows; std::vector<UINT64> rowBytes; UINT64 totalBytes = 0;
    unsigned char* stagingCpu = nullptr;         // staging: the mapped CPU-readable buffer that is the resource
    UINT64 lastWriteFence = 0;                   // staging: the submit that last wrote it on the GPU (a Map for reading waits for it)
    UINT planes = 1;
    int acSort = -1; long long acBytes = 0;      // what this resource counts for in the layer's account of what it holds (n11_createstat.h); given back by the owner's destructor
    void Account(int sort, long long bytes) { acSort = sort; acBytes = bytes; AccountAdd(sort, bytes); }
    void Unaccount() { if (acSort >= 0) AccountAdd(acSort, -acBytes, -1); acSort = -1; }
    Chunk mapChunk; UINT mapSub = 0;             // dynamic textures: the memory handed out by Map, copied in at Unmap
    void (*hold)(ID3D11Resource*, bool) = nullptr;   // a view takes (true) or gives up (false) its hold on the object this is part of
    UINT Sub(UINT mip, UINT slice, UINT plane = 0) const { return mip + slice * mips + plane * mips * array; }
};
ResourceCore* CoreOf(ID3D11Resource* r);   // null for a null pointer
// HDR output (n11_hdr.h): the float texture the caller draws into as its back buffer while HDR is on, else null. The
// caller believes it has the format it asked the swap chain for; a copy between it and a texture of another format
// (which Direct3D 12 does not define) is left out and said once in the log.
inline std::atomic<ResourceCore*> g_hdrBack{ nullptr };
inline bool HdrCopyRefused(const ResourceCore* dst, const ResourceCore* src)
{
    const ResourceCore* hb = g_hdrBack.load(std::memory_order_relaxed);
    if (!hb || (dst != hb && src != hb) || dst->format == src->format) return false;
    static std::atomic<int> said{ 0 }; if (said++ < 4) Log("native: HDR output: a copy between the back buffer (format %d) and a texture of format %d was left out (%s the back buffer)", (int)hb->format, (int)(dst == hb ? src->format : dst->format), dst == hb ? "into" : "out of");
    return true;
}

inline D3D12_HEAP_PROPERTIES HeapProps(D3D12_HEAP_TYPE t) { D3D12_HEAP_PROPERTIES h = {}; h.Type = t; return h; }
inline D3D12_RESOURCE_DESC BufferDesc12(UINT64 size, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
{
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = flags; return d;
}

// ---- buffers -----------------------------------------------------------------------------------------------------------
// kRenamed: the contents live in an upload chunk that is swapped for a fresh one at every whole-buffer write (dynamic
// buffers, and constant buffers of any usage). kGpu: a buffer in GPU memory, written by copies. kStaging: CPU readable.
// hitch-s1b: every buffer and shader-resource view alive (from its constructor until its memory is freed), so that a pointer of unknown standing
// can be asked about (N11_ObjectHold in n11.cpp). The lock is held for an insert, an erase or one lookup.
// Kinds: 0 a buffer, 1 a shader-resource view (the two the scene takes out of the game's objects).
struct AliveRegistry { struct Entry { std::atomic<UINT64>* count; int kind; }; SRWLOCK lock = SRWLOCK_INIT; std::unordered_map<const void*, Entry> alive; };
inline AliveRegistry g_alive;
struct Alive {   // a member of the object: in the table from construction until the object's members are destroyed
    const void* p;
    Alive(const void* object, std::atomic<UINT64>* count, int kind) : p(object) { AcquireSRWLockExclusive(&g_alive.lock); g_alive.alive[p] = { count, kind }; ReleaseSRWLockExclusive(&g_alive.lock); }
    ~Alive() { AcquireSRWLockExclusive(&g_alive.lock); g_alive.alive.erase(p); ReleaseSRWLockExclusive(&g_alive.lock); }
    Alive(const Alive&) = delete; Alive& operator=(const Alive&) = delete;
};
struct Buffer final : Child<ID3D11Buffer> {
    enum Kind { kRenamed, kGpu, kStaging } kind = kGpu;
    // As a constant buffer: how many 16-byte rows a shader may read of it as it is. A root constant-buffer view carries
    // no size, and Direct3D 11 reads zeros past the end of a buffer smaller than the shader declares. kGpu: 4096 (all a
    // shader can declare): the resource is made 64 KB long, zeros after the contents. kRenamed: the rows the buffer has;
    // a shader that declares more is given a copy padded with zeros (Context::PaddedConstants).
    UINT cbRows = 4096; UINT padRows = 0, padClass = 0;   // padRows: a shader was seen to declare this many rows, more than the buffer has: from then on the immediate context gives a renamed buffer memory of that length, zeros after the contents (Context::Rename), and no copy is made at the draws
    D3D11_BUFFER_DESC desc = {}; ResourceCore core; Chunk chunk; UINT64 version = 0;   // version: counts renames, so cached bindings notice
    std::vector<unsigned char> shadow;   // a dynamic buffer in GPU memory (one that shaders read through a view): what Map hands out; the whole of it is copied in at Unmap, so a write that keeps the rest (NO_OVERWRITE) does
    UINT sizeClass = ~0u; D3D12_GPU_VIRTUAL_ADDRESS gpuVa = 0;                          // kRenamed: the upload pool's size class of its chunks (found at the first rename); kGpu: where the resource is (0: not asked yet; set to 0 again by whatever replaces the resource)
    D3D12_GPU_VIRTUAL_ADDRESS Gpu() { if (!gpuVa) gpuVa = core.r.res->GetGPUVirtualAddress(); return gpuVa; }
    explicit Buffer(Device* d) : Child(d) { core.hold = [](ID3D11Resource* r, bool on) { Buffer* b = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(r)); if (on) b->Pin(); else b->Unpin(); }; }
    Alive alive{ static_cast<ID3D11Buffer*>(this), &count, 0 };   // hitch-s1b
    ~Buffer() override { core.Unaccount(); if (!shadow.empty()) AccountAdd(kAcShadow, -(long long)shadow.size(), -1); if (chunk) dev->upload.Retire(chunk, dev->fenceValue + 2); if (core.r.placed) dev->Bury(core.r.placed.Get()); else if (core.r.res) dev->Bury(core.r.res.Get()); }
    bool Answers(REFIID riid) override { return riid == __uuidof(ID3D11Resource) || riid == IID_Native11; }
    void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* t) override { *t = D3D11_RESOURCE_DIMENSION_BUFFER; }
    void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {}
    UINT STDMETHODCALLTYPE GetEvictionPriority() override { return 0; }
    void STDMETHODCALLTYPE GetDesc(D3D11_BUFFER_DESC* d) override { *d = desc; }
    D3D12_GPU_VIRTUAL_ADDRESS Address() const { return kind == kRenamed ? chunk.gpu : core.r.res->GetGPUVirtualAddress(); }
};

// ---- textures ----------------------------------------------------------------------------------------------------------
template <class I, class Desc, D3D11_RESOURCE_DIMENSION Dim> struct TextureT final : Child<I> {
    Desc desc = {}; ResourceCore core; bool external = false;   // external: the Direct3D 12 resource belongs to someone else (a swap chain)
    explicit TextureT(Device* d) : Child<I>(d) { core.hold = [](ID3D11Resource* r, bool on) { TextureT* t = static_cast<TextureT*>(static_cast<I*>(r)); if (on) t->Pin(); else t->Unpin(); }; }
    ~TextureT() override { core.Unaccount(); if (core.r.placed) this->dev->Bury(core.r.placed.Get()); else if (core.r.res && !external) this->dev->Bury(core.r.res.Get()); }
    bool Answers(REFIID riid) override { return riid == __uuidof(ID3D11Resource) || riid == IID_Native11; }
    void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* t) override { *t = Dim; }
    void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {}
    UINT STDMETHODCALLTYPE GetEvictionPriority() override { return 0; }
    void STDMETHODCALLTYPE GetDesc(Desc* d) override { *d = desc; }
};
using Texture1D = TextureT<ID3D11Texture1D, D3D11_TEXTURE1D_DESC, D3D11_RESOURCE_DIMENSION_TEXTURE1D>;
using Texture2D = TextureT<ID3D11Texture2D, D3D11_TEXTURE2D_DESC, D3D11_RESOURCE_DIMENSION_TEXTURE2D>;
using Texture3D = TextureT<ID3D11Texture3D, D3D11_TEXTURE3D_DESC, D3D11_RESOURCE_DIMENSION_TEXTURE3D>;

inline ResourceCore* CoreOf(ID3D11Resource* r)
{
    if (!r) return nullptr;
    D3D11_RESOURCE_DIMENSION t; r->GetType(&t);
    switch (t) {
    case D3D11_RESOURCE_DIMENSION_BUFFER: return &static_cast<Buffer*>(static_cast<ID3D11Buffer*>(r))->core;
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: return &static_cast<Texture1D*>(static_cast<ID3D11Texture1D*>(r))->core;
    case D3D11_RESOURCE_DIMENSION_TEXTURE2D: return &static_cast<Texture2D*>(static_cast<ID3D11Texture2D*>(r))->core;
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D: return &static_cast<Texture3D*>(static_cast<ID3D11Texture3D*>(r))->core;
    default: return nullptr;
    }
}

// ---- views -------------------------------------------------------------------------------------------------------------
// The subresources a view covers, for state transitions. all: every subresource of the resource.
struct ViewRange { UINT mip0 = 0, mipCount = 1, slice0 = 0, sliceCount = 1, plane0 = 0, planeCount = 1; bool all = true; };
template <class I, class Desc> struct ViewT : Child<I> {
    Desc desc = {}; ID3D11Resource* resource = nullptr; ResourceCore* core = nullptr; D3D12_CPU_DESCRIPTOR_HANDLE handle = {}; ViewRange range; UINT id = 0;
    explicit ViewT(Device* d) : Child<I>(d), id(d->nextId++) {}
    ~ViewT() override { if (core) core->hold(resource, false); }
    void Of(ID3D11Resource* r, ResourceCore* c) { resource = r; core = c; c->hold(r, true); }   // the view keeps its resource alive without adding to the count the caller sees
    bool Answers(REFIID riid) override { return riid == __uuidof(ID3D11View) || riid == IID_Native11; }
    void STDMETHODCALLTYPE GetResource(ID3D11Resource** out) override { *out = resource; if (*out) (*out)->AddRef(); }
    void STDMETHODCALLTYPE GetDesc(Desc* d) override { *d = desc; }
};
struct ShaderResourceView final : ViewT<ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC> {
    Buffer* buffer = nullptr; bool stencil = false;   // buffer: a view of a buffer (the buffer is `resource`); stencil: reads the stencil plane
    Alive alive{ static_cast<ID3D11ShaderResourceView*>(this), &count, 1 };   // hitch-s1b
    using ViewT::ViewT; ~ShaderResourceView() override { dev->srvPool.Free(handle); }
};
struct RenderTargetView final : ViewT<ID3D11RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC> {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; UINT width = 0, height = 0;
    using ViewT::ViewT; ~RenderTargetView() override { dev->rtvPool.Free(handle); }
};
struct DepthStencilView final : ViewT<ID3D11DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC> {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; UINT width = 0, height = 0; bool readOnlyDepth = false, readOnlyStencil = false; D3D12_CPU_DESCRIPTOR_HANDLE writeHandle = {};   // writeHandle: the same view without read-only flags, for clears
    using ViewT::ViewT; ~DepthStencilView() override { dev->dsvPool.Free(handle); dev->dsvPool.Free(writeHandle); }
};
struct UnorderedAccessView final : ViewT<ID3D11UnorderedAccessView, D3D11_UNORDERED_ACCESS_VIEW_DESC> {
    Buffer* buffer = nullptr;
    Res counter;                                   // append / consume / counter views: a buffer of its own that holds the hidden count
    D3D12_CPU_DESCRIPTOR_HANDLE clearHandle = {};  // structured and raw buffer views: the same bytes as 32-bit integers, which is what a clear writes
    using ViewT::ViewT; ~UnorderedAccessView() override { dev->srvPool.Free(handle); dev->srvPool.Free(clearHandle); if (counter.res) dev->Bury(counter.res.Get()); }
};

// ---- state objects -----------------------------------------------------------------------------------------------------
// Shared by description: the device keeps one reference in its table, so these live as long as the device.
struct BlendState final : Child<ID3D11BlendState> {
    D3D11_BLEND_DESC desc = {}; D3D12_BLEND_DESC d12 = {}; UINT id = 0;
    using Child::Child; void STDMETHODCALLTYPE GetDesc(D3D11_BLEND_DESC* d) override { *d = desc; }
};
struct DepthStencilState final : Child<ID3D11DepthStencilState> {
    D3D11_DEPTH_STENCIL_DESC desc = {}; D3D12_DEPTH_STENCIL_DESC d12 = {}; UINT id = 0;
    using Child::Child; void STDMETHODCALLTYPE GetDesc(D3D11_DEPTH_STENCIL_DESC* d) override { *d = desc; }
};
struct RasterizerState final : Child<ID3D11RasterizerState> {
    D3D11_RASTERIZER_DESC desc = {}; D3D12_RASTERIZER_DESC d12 = {}; UINT id = 0;
    using Child::Child; void STDMETHODCALLTYPE GetDesc(D3D11_RASTERIZER_DESC* d) override { *d = desc; }
};
struct SamplerState final : Child<ID3D11SamplerState> {
    D3D11_SAMPLER_DESC desc = {}; D3D12_CPU_DESCRIPTOR_HANDLE handle = {}; UINT id = 0;
    using Child::Child; void STDMETHODCALLTYPE GetDesc(D3D11_SAMPLER_DESC* d) override { *d = desc; }
};
struct InputLayout final : Child<ID3D11InputLayout> {
    std::vector<D3D12_INPUT_ELEMENT_DESC> elements; std::vector<std::string> names; UINT id = 0;
    using Child::Child;
};

// ---- shaders -----------------------------------------------------------------------------------------------------------
// What a shader's bytecode declares (the code chunk's declarations): which registers it uses.
struct ShaderInfo {
    enum { kMaxSrv = 64 };
    UINT cbMask = 0; UINT cbRows[14] = {}; UINT samplerMask = 0; UINT64 srvMask = 0; unsigned char srvDim[kMaxSrv] = {}; UINT uavMask = 0;
    UINT cbCount = 0, srvCount = 0, samplerCount = 0, uavCount = 0;   // highest register used + 1
    bool parsed = false;
};
inline D3D12_SRV_DIMENSION SrvDimensionOf(UINT sbDim)   // D3D10_SB_RESOURCE_DIMENSION -> D3D12_SRV_DIMENSION
{
    switch (sbDim) {
    case 1: return D3D12_SRV_DIMENSION_BUFFER; case 2: return D3D12_SRV_DIMENSION_TEXTURE1D; case 3: return D3D12_SRV_DIMENSION_TEXTURE2D; case 4: return D3D12_SRV_DIMENSION_TEXTURE2DMS;
    case 5: return D3D12_SRV_DIMENSION_TEXTURE3D; case 6: return D3D12_SRV_DIMENSION_TEXTURECUBE; case 7: return D3D12_SRV_DIMENSION_TEXTURE1DARRAY; case 8: return D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    case 9: return D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY; case 10: return D3D12_SRV_DIMENSION_TEXTURECUBEARRAY; default: return D3D12_SRV_DIMENSION_TEXTURE2D;
    }
}
inline ShaderInfo ParseShader(const void* bytecode, SIZE_T size)
{
    ShaderInfo o; const unsigned char* b = static_cast<const unsigned char*>(bytecode);
    if (size < 32 || memcmp(b, "DXBC", 4) != 0) return o;
    UINT chunks; memcpy(&chunks, b + 28, 4);
    for (UINT c = 0; c < chunks && 32 + (c + 1) * 4 <= size; ++c) {
        UINT off; memcpy(&off, b + 32 + c * 4, 4); if ((SIZE_T)off + 8 > size) continue;
        if (memcmp(b + off, "SHEX", 4) != 0 && memcmp(b + off, "SHDR", 4) != 0) continue;
        UINT bytes; memcpy(&bytes, b + off + 4, 4); if ((SIZE_T)off + 8 + bytes > size || bytes < 8) continue;
        const UINT* t = reinterpret_cast<const UINT*>(b + off + 8); UINT total = t[1]; if (total > bytes / 4) total = bytes / 4;
        for (UINT i = 2; i < total;) {
            UINT tok = t[i], op = tok & 0x7ff, len = (tok >> 24) & 0x7f;
            if (op == 53) len = i + 1 < total ? t[i + 1] : 0;   // custom data: its length is the next token
            if (!len) break;
            bool resource = op == 88 || op == 161 || op == 162, uav = op == 156 || op == 157 || op == 158;
            if ((resource || uav || op == 89 || op == 90) && i + 2 < total) {
                UINT p = i + 1; UINT operand = t[p++]; while ((operand & 0x80000000u) && p < total) operand = t[p++];   // skip extended operand tokens
                UINT reg = p < total ? t[p] : 0;
                if (op == 89) { if (reg < 14) { o.cbMask |= 1u << reg; o.cbRows[reg] = p + 1 < total ? t[p + 1] : 0; if (reg + 1 > o.cbCount) o.cbCount = reg + 1; } }
                else if (op == 90) { if (reg < 16) { o.samplerMask |= 1u << reg; if (reg + 1 > o.samplerCount) o.samplerCount = reg + 1; } }
                else if (resource) { if (reg < ShaderInfo::kMaxSrv) { o.srvMask |= 1ull << reg; o.srvDim[reg] = (unsigned char)(op == 88 ? SrvDimensionOf((tok >> 11) & 31) : D3D12_SRV_DIMENSION_BUFFER); if (reg + 1 > o.srvCount) o.srvCount = reg + 1; } }
                else if (uav) { if (reg < 8) { o.uavMask |= 1u << reg; if (reg + 1 > o.uavCount) o.uavCount = reg + 1; } }
            }
            i += len;
        }
        o.parsed = true;
    }
    return o;
}
// bytes, info: the bytecode the caller gave and what it declares. key: HashBytes of it (the hash `id` stands for).
// dxil: the same shader as DXIL when the shader package has it (n11_dxil.h; points into the package, which outlives the shader); never parsed.
static const UINT64 kTint = 0xc2b2ae3d27d4eb4full;   // the same, TINT: parts of the mesh are lit
static const UINT64 kTops = 0x9e3779b97f4a7c15ull;   // devtools/shaders/cut.py TOPS: a shader's second replacement is in the package under its key xor this
struct ShaderCore { std::vector<unsigned char> bytes; ShaderInfo info; UINT id = 0; UINT64 key = 0; const unsigned char* dxil = nullptr; UINT dxilSize = 0; bool skinned = false; /* it takes bones: people, creatures */ int pullRow = -1, pullSlot = 8; /* a vertex shader that gets nothing but SV_VertexID: the row of b2 whose third number is the first index of the draw, and where the transforms of the copies are (merge-instanced meshes, exe+0x28444a0) */ bool asks = false; /* its replacement reads what the object of the drawn piece does (kRootObj) */ bool exposes = false; /* the game's tone map: its t2 and b2 hold the exposure */ std::unique_ptr<ShaderCore> tint; std::unique_ptr<ShaderCore> tops; /* pixel shaders of the g-buffer, in a package that can be cut open: the one that draws the backs of walls as their solid tops */ };
// One input, SV_VertexID, and constants whose row `pullRow` is (bytes a vertex, triangles a block, first index, -): the 42 vertex shaders of the game for merge-instanced meshes, by how many rows they have.
inline void FindPull(ShaderCore& s)
{
    const unsigned char* b = s.bytes.data(); const size_t n = s.bytes.size(); if (n < 36 || memcmp(b, "DXBC", 4)) return; auto u = [&](size_t at) { UINT v = 0; if (at + 4 <= n) memcpy(&v, b + at, 4); return v; }; const UINT chunks = u(28);
    for (UINT i = 0; i < chunks && i < 16; ++i) { const size_t c = u(32 + i * 4); if (c + 40 > n || memcmp(b + c, "ISGN", 4)) continue; const size_t name = c + 8 + u(c + 16); if (u(c + 8) != 1 || name + 12 > n || memcmp(b + name, "SV_VertexID", 12)) return;
        const UINT rows = s.info.cbRows[2]; s.pullRow = rows == 12 ? 8 : rows == 6 || rows == 7 || rows == 8 || rows == 10 || rows == 13 || rows == 26 ? (int)rows - 1 : -1; s.pullSlot = rows == 26 ? 11 : rows == 6 || rows == 7 ? 7 : 8; return; }
}
template <class I> struct ShaderT final : Child<I> {
    ShaderCore s;
    ShaderT(Device* d, const void* code, SIZE_T size) : Child<I>(d) { s.bytes.assign((const unsigned char*)code, (const unsigned char*)code + size); s.info = ParseShader(code, size); s.id = d->nextId++; { static const char bones[] = "BLENDINDICES"; s.skinned = std::search(s.bytes.begin(), s.bytes.end(), bones, bones + 12) != s.bytes.end(); } FindPull(s);
        if (!s.info.parsed) { s.info.cbMask = 0x3fff; s.info.cbCount = 14; s.info.samplerMask = 0xffff; s.info.samplerCount = 16; s.info.srvMask = 0xffff; s.info.srvCount = 16; for (auto& x : s.info.srvDim) x = D3D12_SRV_DIMENSION_TEXTURE2D; } }
};
using VertexShader = ShaderT<ID3D11VertexShader>; using PixelShader = ShaderT<ID3D11PixelShader>; using HullShader = ShaderT<ID3D11HullShader>;
using DomainShader = ShaderT<ID3D11DomainShader>; using GeometryShader = ShaderT<ID3D11GeometryShader>; using ComputeShader = ShaderT<ID3D11ComputeShader>;

// ---- queries -----------------------------------------------------------------------------------------------------------
// Event queries answer once the GPU has passed the point they were ended at. Occlusion queries own a slot of the device's
// query heap (without one they answer "visible"). A Direct3D 12 query cannot span command lists, so a query that is open
// across a submit counts in one more slot per list (`parts`) and answers with their sum.
struct Query final : Child<ID3D11Predicate> {
    D3D11_QUERY_DESC desc = {}; UINT64 endFence = 0; bool ended = false; int slot = -1; bool open = false; UINT64 stamp = 0;   // slot: occlusion queries
    std::vector<int> parts; int cur = -1;   // cur: the slot the open part counts in
    bool predicate = false; Res pred;       // made by CreatePredicate: the result also goes to a buffer of its own in GPU memory, the one SetPredication names
    Res predParts;                          // a predicate open across a submit: the answer of each list's part (8 bytes each, the first list's first), which End combines into `pred` on the GPU
    using Child::Child;
    ~Query() override { if (slot >= 0) dev->OcclusionFree(slot); for (int p : parts) dev->OcclusionFree(p); if (pred.res) dev->Bury(pred.res.Get()); if (predParts.res) dev->Bury(predParts.res.Get()); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override { if (riid == __uuidof(ID3D11Predicate) && !predicate) { if (out) *out = nullptr; return out ? E_NOINTERFACE : E_POINTER; } return Child::QueryInterface(riid, out); }
    bool Answers(REFIID riid) override { return riid == __uuidof(ID3D11Asynchronous) || riid == __uuidof(ID3D11Query); }
    UINT STDMETHODCALLTYPE GetDataSize() override { return desc.Query == D3D11_QUERY_EVENT || desc.Query == D3D11_QUERY_OCCLUSION_PREDICATE ? sizeof(BOOL) : desc.Query == D3D11_QUERY_TIMESTAMP_DISJOINT ? sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT) : sizeof(UINT64); }
    void STDMETHODCALLTYPE GetDesc(D3D11_QUERY_DESC* d) override { *d = desc; }
};

// ---- conversions of state descriptions ----------------------------------------------------------------------------------
inline D3D12_BLEND_DESC ToD3D12(const D3D11_BLEND_DESC& s)
{
    D3D12_BLEND_DESC d = {}; d.AlphaToCoverageEnable = s.AlphaToCoverageEnable; d.IndependentBlendEnable = s.IndependentBlendEnable;
    for (int i = 0; i < 8; ++i) {
        const auto& a = s.RenderTarget[i]; auto& b = d.RenderTarget[i];
        b.BlendEnable = a.BlendEnable; b.SrcBlend = (D3D12_BLEND)a.SrcBlend; b.DestBlend = (D3D12_BLEND)a.DestBlend; b.BlendOp = (D3D12_BLEND_OP)a.BlendOp;
        b.SrcBlendAlpha = (D3D12_BLEND)a.SrcBlendAlpha; b.DestBlendAlpha = (D3D12_BLEND)a.DestBlendAlpha; b.BlendOpAlpha = (D3D12_BLEND_OP)a.BlendOpAlpha;
        b.RenderTargetWriteMask = a.RenderTargetWriteMask; b.LogicOp = D3D12_LOGIC_OP_NOOP;
        if (!b.BlendEnable) { b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD; }
    }
    return d;
}
inline D3D12_DEPTH_STENCIL_DESC ToD3D12(const D3D11_DEPTH_STENCIL_DESC& s)
{
    D3D12_DEPTH_STENCIL_DESC d = {}; d.DepthEnable = s.DepthEnable; d.DepthWriteMask = (D3D12_DEPTH_WRITE_MASK)s.DepthWriteMask; d.DepthFunc = (D3D12_COMPARISON_FUNC)s.DepthFunc;
    d.StencilEnable = s.StencilEnable; d.StencilReadMask = s.StencilReadMask; d.StencilWriteMask = s.StencilWriteMask;
    auto face = [](const D3D11_DEPTH_STENCILOP_DESC& a) { D3D12_DEPTH_STENCILOP_DESC b; b.StencilFailOp = (D3D12_STENCIL_OP)a.StencilFailOp; b.StencilDepthFailOp = (D3D12_STENCIL_OP)a.StencilDepthFailOp;
        b.StencilPassOp = (D3D12_STENCIL_OP)a.StencilPassOp; b.StencilFunc = (D3D12_COMPARISON_FUNC)a.StencilFunc; return b; };
    d.FrontFace = face(s.FrontFace); d.BackFace = face(s.BackFace);
    if (!d.DepthEnable) { d.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS; d.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO; }
    if (!d.StencilEnable) { D3D12_DEPTH_STENCILOP_DESC k = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS }; d.FrontFace = d.BackFace = k; }
    return d;
}
inline D3D12_RASTERIZER_DESC ToD3D12(const D3D11_RASTERIZER_DESC& s)
{
    D3D12_RASTERIZER_DESC d = {}; d.FillMode = (D3D12_FILL_MODE)s.FillMode; d.CullMode = (D3D12_CULL_MODE)s.CullMode; d.FrontCounterClockwise = s.FrontCounterClockwise;
    d.DepthBias = s.DepthBias; d.DepthBiasClamp = s.DepthBiasClamp; d.SlopeScaledDepthBias = s.SlopeScaledDepthBias; d.DepthClipEnable = s.DepthClipEnable;
    d.MultisampleEnable = s.MultisampleEnable; d.AntialiasedLineEnable = s.AntialiasedLineEnable; return d;
}
inline D3D12_SAMPLER_DESC ToD3D12(const D3D11_SAMPLER_DESC& s)
{
    D3D12_SAMPLER_DESC d = {}; d.Filter = (D3D12_FILTER)s.Filter; d.AddressU = (D3D12_TEXTURE_ADDRESS_MODE)s.AddressU; d.AddressV = (D3D12_TEXTURE_ADDRESS_MODE)s.AddressV; d.AddressW = (D3D12_TEXTURE_ADDRESS_MODE)s.AddressW;
    d.MipLODBias = s.MipLODBias; d.MaxAnisotropy = s.MaxAnisotropy; d.ComparisonFunc = (D3D12_COMPARISON_FUNC)(s.ComparisonFunc ? s.ComparisonFunc : D3D11_COMPARISON_NEVER);
    memcpy(d.BorderColor, s.BorderColor, sizeof d.BorderColor); d.MinLOD = s.MinLOD; d.MaxLOD = s.MaxLOD; return d;
}
// Added to the mip bias of every sampler made from now on that is not a comparison sampler and may read mips (N11_SetMipBias;
// 0 unless an upscaler renders below the output size: textures are then sampled as for the output size).
inline float& MipBias() { static float bias = 0; return bias; }
}   // namespace n11
