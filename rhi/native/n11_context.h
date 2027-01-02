// Native mode: the device context. See n11_core.h.
//
// A context records into one Direct3D 12 command list at a time. Resource states are tracked per list: the first state a
// list needs a subresource in is remembered and resolved against the real state when the list is submitted (a small list
// of transitions runs in front of it), so lists recorded on deferred contexts need not know what ran before them.
#pragma once
#include "n11_objects.h"
#include "n11_dxil.h"
#include "n11_gpuprof.h"
#include "f4geo.h"
#include "../game.h"   // GameNew

namespace n11 {

enum Stage { kVS, kPS, kHS, kDS, kGS, kCS, kStages };
enum { kTuneSlot = 11 };   // no pixel shader of the game's declares b11: it holds the module's own constants for the replacement shaders
enum { kCbSlots = 14, kSrvSlots = ShaderInfo::kMaxSrv, kSamplerSlots = 16, kUavSlots = 8, kVbSlots = 16, kRtSlots = 8 };
// Constant-buffer registers of the vertex and pixel stages that are root descriptors, bound by address with no descriptor
// written: the ones the game's shaders use (b0-b2 per shader; b9-b13 bones, frame constants, instance transforms). They
// are root parameters 15-22 (vertex) and 23-30 (pixel). Registers b3-b8 of those two stages, and every register of the
// other stages, go through the stage's constant-buffer table. Root parameter 31 (kRootOmUav) is the table of the pixel
// shader's unordered-access views. In all 15 + 16 * 2 + 1 = 48 of the 64 words a root signature may have.
const UINT kRootCbMask = 0x3e07; enum { kRootCbBase = 15, kRootCbPerStage = 8, kTableCbFirst = 3, kTableCbCount = 6, kRootOmUav = kRootCbBase + 2 * kRootCbPerStage, kRootGraphicsParams };
// With replacement shaders that ask for them (n11_dxil.h: ShaderTable::kFlagExtra; Device::extras) three more root
// parameters follow, pixel stage, register space 1: t0 (an acceleration structure), t1 (a buffer), b0 (constants). 6 more words.
enum { kRootExtra = kRootGraphicsParams, kRootExtraCount = 3 };
// ... and, when the package has shaders that can be cut open (extra bit 3: b1 of space 1; docs\classic), one more: the cut's constants.
inline std::atomic<void (*)(unsigned, unsigned)> g_cutDirect{ nullptr };   // test ("classic objstat"): hears of draws into the world's picture that are not packets
enum { kRootCut = kRootExtra + kRootExtraCount, kRootTint = kRootCut + 1, kRootObj = kRootTint + 1 };   // kRootObj: b3 of space 1, one number: what the placed object does whose triangles are drawn (cut.hlsli, flag 256; Context::ObjPieces)
// kRootTint: b2 of space 1, the lit parts of a mesh (rhi\classic\tint.hlsli); set for the draws that have it, and read by no other
inline UINT RootCbSlot(UINT reg) { return reg < 3 ? reg : reg - 6; }   // b0-b2, b9-b13 -> 0-7
const D3D12_RESOURCE_STATES kUnknownState = (D3D12_RESOURCE_STATES)0x7fffffff;
const D3D12_RESOURCE_STATES kShaderRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

// A binding: a hold the caller does not see in the object's count (Child::Pin / Unpin, which are not virtual calls).
// (blend, depth-stencil, rasterizer and sampler states are bound without it: the device keeps every one of them in its table until it
// goes, and two interlocked operations for each change were 7 to 13% of what packets cost the calling thread in native_bench, where samplers change at nearly every one)
template <class T> inline void Assign(T*& slot, T* value) { if (slot == value) return; if (value) value->Pin(); if (slot) slot->Unpin(); slot = value; }

// ---- one command list being recorded -----------------------------------------------------------------------------------
inline std::atomic<UINT64> g_recordings{ 0 };
struct Recording {
    UINT64 id = ++g_recordings;         // never used twice: Res::recId names the recording its shortcut belongs to (a recording object used again takes a new one)
    ComPtr<ID3D12CommandAllocator> allocator; ComPtr<ID3D12GraphicsCommandList> list;
    struct Local { D3D12_RESOURCE_STATES nowAll = kUnknownState, firstAll = kUnknownState; bool uniform = false; std::vector<D3D12_RESOURCE_STATES> now, first; };
    std::unordered_map<Res*, Local> states;                                             // deferred contexts: by resource
    // The immediate context: entries in the order of first use, in pages it keeps from one recording to the next
    // (Res::recLocal points into them). A table here cost one allocation per resource per frame.
    struct Page { std::pair<Res*, Local> e[256]; };
    std::vector<std::unique_ptr<Page>> pages; UINT entries = 0;
    template <class F> void EachState(F&& f) { for (auto& e : states) f(e.first, e.second); for (UINT i = 0; i < entries; ++i) { auto& e = pages[i >> 8]->e[i & 255]; f(e.first, e.second); } }
    std::vector<UINT> blocks; UINT blockUsed = kBlockDescriptors;                        // shader-visible descriptor blocks taken
    std::vector<Chunk> retired;                                                         // upload chunks to hand back once this list has run
    std::vector<std::pair<Buffer*, Chunk>> renames;                                     // deferred contexts: buffers given new contents by this list
    std::vector<Query*> queries; std::vector<ResourceCore*> stagingWritten;
    std::vector<Query*> held;                                                           // deferred contexts: predicates this list names (kept until it has run)
    std::vector<std::unique_ptr<Recording>> before;                                     // deferred contexts: what runs ahead of this list, in order (the context executed command lists while recording: each one, and what was recorded before it, is a list of its own)
    UINT draws = 0; UINT samplerGen = 0;
};

// A recording that will never run (a command list released without being executed, a deferred context released while
// recording): what it holds goes back. Nothing in it reached the GPU, so its descriptor blocks are free at once.
inline void AbandonRecording(Device* dev, Recording& r)
{
    for (auto& b : r.before) AbandonRecording(dev, *b); r.before.clear();
    for (Query* q : r.held) q->Unpin(); r.held.clear();
    const UINT64 after = dev->fenceValue + 2;
    { std::lock_guard<std::mutex> hold(dev->visible.lock); for (UINT b : r.blocks) dev->visible.freeBlocks.push_back(b); } r.blocks.clear();
    dev->upload.Retire(r.retired, after);
    for (auto& rn : r.renames) { dev->upload.Retire(rn.second, after); rn.first->Unpin(); } r.renames.clear();   // the contents the list would have given the buffer
    for (Query* q : r.queries) { q->endFence = 0; q->Unpin(); } r.queries.clear();                                // (answers at once: what it measured never ran)
    r.stagingWritten.clear();
}

// A finished recording, as ID3D11CommandList.
struct CommandList final : Child<ID3D11CommandList> {
    std::unique_ptr<Recording> rec;
    using Child::Child;
    ~CommandList() override { if (rec) AbandonRecording(dev, *rec); }
    UINT STDMETHODCALLTYPE GetContextFlags() override { return 0; }
};

struct PipelineKey {
    UINT vs, ps, hs, ds, gs, layout, blend, depth, raster, sampleMask; UINT rtCount; DXGI_FORMAT rt[kRtSlots]; DXGI_FORMAT dsv; UINT samples; UINT topologyType; UINT stripCut; UINT depthOff;
};

struct Context final : ID3D11DeviceContext {
    Device* dev; bool deferred; std::atomic<ULONG> refs{ 1 }; PrivateData priv;
    std::unique_ptr<Recording> rec;
    struct Spare { UINT64 fence; ComPtr<ID3D12CommandAllocator> allocator; }; std::deque<Spare> spares, fixSpares; subq::ListPool spareLists, fixLists;
    std::unordered_map<Buffer*, Chunk> localChunk;   // deferred contexts: the contents this context gave a renamed buffer
    // deferred contexts that executed a command list while recording: the lists that run ahead of the one being recorded
    // (Recording::before of the command list this context will finish), and the buffer contents they leave behind
    std::vector<std::unique_ptr<Recording>> chain; std::unordered_map<Buffer*, Chunk> inherited;
    void EndSegment();   // deferred: closes the list being recorded and puts it on `chain`
    // Upload chunks by size class (up to 64 KB), taken from the pool many at a time: a Map(WRITE_DISCARD) of a constant
    // buffer, which the game does before nearly every draw, then takes no lock. retiredSpare: an emptied list of replaced
    // chunks, kept for its memory.
    enum { kCachedClasses = 8 }; std::vector<Chunk> chunkCache[kCachedClasses]; std::vector<Chunk> retiredSpare; std::vector<std::unique_ptr<Recording::Page>> sparePages;
    Chunk TakeChunk(UINT cls, UINT64 bytes)
    {
        if (cls >= kCachedClasses) return dev->upload.Alloc(bytes);
        std::vector<Chunk>& v = chunkCache[cls]; if (v.empty()) { dev->upload.Take(cls, cls < 4 ? 64u : 64u >> (cls - 3), v); if (v.empty()) return Chunk(); }
        Chunk c = v.back(); v.pop_back(); return c;
    }

    // ---- the Direct3D 11 state ----
    struct StageState { ShaderCore* shader = nullptr; IUnknown* shaderObject = nullptr; void (*unpinShader)(IUnknown*) = nullptr; Buffer* cb[kCbSlots] = {}; ShaderResourceView* srv[kSrvSlots] = {}; SamplerState* sampler[kSamplerSlots] = {};
                        bool dirtyCb = true, dirtySrv = true, dirtySampler = true;   // dirtyCb: the command list has no constant buffers of this stage (a new list, a new root signature)
                        D3D12_GPU_VIRTUAL_ADDRESS cbAddr[kCbSlots] = {};             // the address the command list has for each register (~0: none)
                        UINT64 cbTableGpu = 0, samplerTableGpu = 0, srvTableGpu = 0; };               // the constant-buffer table and the sampler table last set for this stage (read when packets go to worker threads)
    StageState stage[kStages];
    UnorderedAccessView* csUav[kUavSlots] = {}; bool dirtyUav = true;
    UnorderedAccessView* omUav[kUavSlots] = {}; UINT omUavCount = 0; bool dirtyOmUav = true;   // the output merger's unordered-access views (slot = the pixel shader's u register)
    Query* predicate = nullptr; BOOL predicateValue = FALSE; bool predicationOn = false;         // predicationOn: the open list has it set
    InputLayout* layout = nullptr; Buffer* vb[kVbSlots] = {}; UINT vbStride[kVbSlots] = {}, vbOffset[kVbSlots] = {}; Buffer* ib = nullptr; DXGI_FORMAT ibFormat = DXGI_FORMAT_R16_UINT; UINT ibOffset = 0;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    RenderTargetView* rtv[kRtSlots] = {}; DepthStencilView* dsv = nullptr; UINT rtCount = 0;
    BlendState* blend = nullptr; float blendFactor[4] = { 1, 1, 1, 1 }; UINT sampleMask = 0xffffffffu;
    DepthStencilState* depth = nullptr; UINT stencilRef = 0; RasterizerState* raster = nullptr;
    D3D11_VIEWPORT viewports[4] = {}; UINT viewportCount = 0; D3D11_RECT scissors[4] = {}; UINT scissorCount = 0;
    // ---- what has to be sent again before the next draw ----
    bool dirtyTargets = true, dirtyPipeline = true, dirtyVb = true, dirtyIb = true, dirtyTopology = true, dirtyViewport = true, dirtyScissor = true, dirtyBlendFactor = true, dirtyStencilRef = true, dirtyStates = true;
    ID3D12PipelineState* currentPso = nullptr; bool computeRootSet = false, graphicsRootSet = false; UINT extraSeen = 0; D3D12_GPU_VIRTUAL_ADDRESS cutSeen = 0, cutCaptured = 0, tintHere = 0; UINT drawStart = 0; /* tintHere: kRootTint of the open draw, 0: none; drawStart: its first index */   // cutSeen: the address kRootCut has in the open list (0: not set). extraSeen: the value of Device::extraGen the open list's space-1 parameters were set from (0: not set)
    // What this context looked up lately, found again without the device's locks: pipelines by key hash, sampler tables by
    // the hash of their samplers (valid for one sampler heap, Device::samplerGen).
    struct PsoSlot { UINT64 hash; ID3D12PipelineState* pso; }; struct SamplerSlot { UINT64 hash, gpu; UINT gen; };
    enum { kPsoSlots = 8192, kSamplerSlots2 = 2048 }; PsoSlot psoRecent[kPsoSlots] = {}; UINT psoGenSeen = 0; bool psoSkip = false;   /* psoGenSeen: Device::psoGen when psoRecent was last emptied; psoSkip: the last Pipeline() answered null because a worker is still making it (F4RHI_PSOASYNC=2) */ SamplerSlot samplerRecent[kSamplerSlots2] = {};
    UINT vbEnd = 0;   // no vertex buffer is bound at this slot or above
    BlendState* defaultBlend = nullptr; DepthStencilState* defaultDepth = nullptr; RasterizerState* defaultRaster = nullptr; SamplerState* defaultSampler = nullptr;   // set by the device
    UINT64 statDraws = 0, statSubmits = 0, statBarriers = 0;
    // ---- draw packets (n11_geo.h): a run of draws the game hands over as records instead of Direct3D 11 calls ----
    // Inside a run the per-draw bindings (shader resources of the vertex and pixel stage, the constants of b2 / b9 / b10)
    // are kept here and go straight to the command list; GeoReconcile writes them into the Direct3D 11 state above.
    enum { kGeoVsB2, kGeoPsB2, kGeoVsB10, kGeoVsB9, kGeoConstants, kGeoSlabBytes = 65536, kGeoTables = 1024 };
    struct GeoState {
        bool active = false, indexed = false; UINT64 recId = 0; float blendFactor[4] = { 1, 1, 1, 1 };
        bool split = false, capturing = false; UINT count = 0, from = 0, runSlot = 0; UINT64 runKey = 0;   // worker threads (below). split: this run may go to them; capturing: packets are being written to a chunk; count: packets of the run so far; from: the packet count after which they go to chunks; runKey, runSlot: where the run's length is noted (geoRunLength)
        ShaderResourceView* srv[2][kSrvSlots] = {}; ShaderResourceView* raw[2][kSrvSlots] = {};   // [0] vertex, [1] pixel. raw: as the game named it; srv: what is bound (null where the resource is an output)
        UINT64 touched[2] = {}, srvMask[2] = {}, srvHash[2] = {};                                // touched: slots a packet set; srvHash: the table the list has (0: not known)
        Buffer* psCb = nullptr; bool psCbSet = false; Buffer* bonesPrevBuffer = nullptr;
        const unsigned char* last[kGeoConstants] = {}; UINT lastBytes[kGeoConstants] = {}; Buffer* target[kGeoConstants] = {};
        struct Pending { Buffer* buffer; const unsigned char* data; UINT bytes; } pending[24]; UINT pendingCount = 0;   // buffers that were a target earlier in the run, with the last bytes each was given (the caller's memory, which lasts the run)   // the latest bytes of each kind, and the buffer the Direct3D 11 calls would have written them to
        UINT cbMask[2] = {}, minBytes[kGeoConstants] = {}, psRows = 0;                          // minBytes: what the shader declares for each kind's register; psRows: the rows of the pixel shader's b2
        D3D12_VERTEX_BUFFER_VIEW vbv[2] = {}; D3D12_INDEX_BUFFER_VIEW ibv = {};                  // what the list has
    } geo;
    Chunk geoSlab; UINT geoSlabUsed = 0; std::vector<Chunk> geoRetired;                         // packet constants: upload memory handed out linearly; full slabs wait in geoRetired until the run is reconciled
    struct GeoTable { UINT64 hash, recId, gpu; }; GeoTable geoTables[kGeoTables] = {};          // resource-view tables written in the open list, by content
    UINT64 statGeoRuns = 0, statGeoPackets = 0, statGeoDraws = 0;
    bool GeoBegin(const F4GeoRun& run); void GeoDraw(const F4GeoDraw& packet); void GeoEnd();
    bool GeoSync(); void GeoReconcile(); void GeoBindSrvTable(UINT s);
    unsigned char* GeoConstants(const void* data, UINT bytes, UINT minBytes, D3D12_GPU_VIRTUAL_ADDRESS* gpu);
    unsigned char* GeoWrite(UINT kind, Buffer* target, const void* data, UINT bytes, D3D12_GPU_VIRTUAL_ADDRESS* gpu); void GeoDeferConstants(UINT kind); void GeoFlushConstants();
    bool GeoApplyState(const F4GeoDraw& packet, UINT& streams);
    // ---- draw packets recorded on worker threads (n11_geo.h; docs/port/native_threads.md, tier T1) ----
    // F4RHI_GEO_WORKERS=<n>, n > 0: from the packet of a run on at which it can pay (geoSplit) this thread only writes
    // what each packet needs into a chunk (GeoCapture): addresses of constants it copied, views, pipeline, sampler table,
    // buffer views, draws. Worker threads turn chunks into command lists of their own (GeoRecord). The resource states a
    // chunk needs are asked for here, in the list that is open while the chunk is captured; that list runs first, then
    // its chunks' lists in order (a segment). Whatever else wants to write to the open list while chunks belong to it
    // closes the segment first (Open -> GeoInterrupt), so the order the GPU sees is the order of the calls. Nothing is
    // executed before the next submit, which waits for the workers and runs every segment in one ExecuteCommandLists
    // with one fence value (GeoSubmit).
    struct GeoHead {   // everything a list needs before the first packet of a chunk
        ID3D12PipelineState* pso; ID3D12DescriptorHeap* samplerHeap; const ShaderCore* shader[2];
        D3D12_CPU_DESCRIPTOR_HANDLE rtv[kRtSlots], dsv; UINT rtCount; bool hasDsv, hasIb, scissorOn, indexed;
        D3D11_VIEWPORT viewports[4]; D3D11_RECT scissors[4]; UINT viewportCount, scissorCount, topology, stencilRef; float blendFactor[4];
        D3D12_GPU_VIRTUAL_ADDRESS cb[2][kRootCbPerStage]; UINT cbRoot[2]; UINT64 cbTable[2], samplerTable[2];
        D3D12_VERTEX_BUFFER_VIEW vbv[kVbSlots]; UINT vbCount; D3D12_INDEX_BUFFER_VIEW ibv;
        UINT srvCount[2]; ShaderResourceView* srv[2][kSrvSlots];
        D3D12_GPU_VIRTUAL_ADDRESS cut = 0;                  // Device::cut: what kRootCut had when the chunk was started
        D3D12_GPU_VIRTUAL_ADDRESS extra[kRootExtraCount];   // Device::extras: the space-1 parameters as they stood when the chunk was started
    };
    enum { kGeoChunkWords = 8192, kGeoMaxWorkers = 16 };
    struct GeoChunk {
        GeoHead head; std::unique_ptr<UINT64[]> words{ new UINT64[kGeoChunkWords] }; UINT used = 0, packets = 0;
        ComPtr<ID3D12CommandAllocator> allocator; ComPtr<ID3D12GraphicsCommandList> list; std::vector<UINT> blocks;   // blocks: descriptor blocks its recorder filled up while recording it
    };
    struct GeoSegment { std::unique_ptr<Recording> rec; std::vector<GeoChunk*> chunks; };   // a closed list of this context, then the lists of the chunks captured while it was open
    struct GeoRecorder {   // what one recording thread keeps: a descriptor block, and the view tables written in it by content
        UINT block = ~0u, blockUsed = kBlockDescriptors, round = 0; struct Table { UINT64 hash, gpu; UINT block, round; }; Table tables[kGeoTables] = {};   // round: counts the blocks taken. A block comes back from the free list with other contents, so a table is only known within the round it was written in
    };
    struct GeoPool {
        std::mutex lock; std::condition_variable wake; std::deque<GeoChunk*> queue; std::atomic<int> queued{ 0 }, outstanding{ 0 }, sleepers{ 0 }, spinning{ 0 }; std::atomic<UINT> active{ 0 }; bool stop = false;   // stop (under lock): the threads end
        std::vector<std::thread> threads; GeoRecorder recorders[kGeoMaxWorkers + 1];   // the last one: this context's own thread, which records what the workers have not taken when it has to wait for them
    };
    struct GeoCap { GeoChunk* chunk = nullptr; UINT64* w = nullptr; UINT64* end = nullptr; UINT packets = 0; UINT64 samplerTable[2] = {}; UINT samplerGen = 0, obj = 0; } cap;   // obj: what kRootObj has where the chunk is written now
    UINT geoWorkers = 0, geoSplit = 192, geoMinRun = 128, geoChunkPackets = 256; bool geoInit = false, geoOpen = false;   // geoOpen: segments or chunks wait for the next submit
    // How long the last run with the same shaders and targets was: a run expected to have geoMinRun packets or more goes to
    // the worker threads from its first packet, any other from packet geoSplit + 1 on (a list of its own costs more than
    // a few dozen packets recorded here).
    enum { kGeoRunSlots = 256 }; struct GeoRunLength { UINT64 key; UINT packets; }; GeoRunLength geoRunLength[kGeoRunSlots] = {};
    ComPtr<ID3D12CommandAllocator> geoAllocator; std::vector<std::unique_ptr<Recording>> geoSpareRecs;   // the allocator the lists of this context share until the next submit; recordings to use again
    std::unique_ptr<GeoPool> geoPool; std::vector<GeoSegment> geoPending; std::vector<GeoChunk*> geoChunks, geoFreeChunks;   // geoChunks: the chunks of the open list
    std::vector<ComPtr<ID3D12GraphicsCommandList>> geoFreeLists; std::deque<Spare> geoSpareAllocators; std::vector<Res*> geoParked; std::vector<ID3D12CommandList*> geoRun;
    UINT geoCarryBlock = ~0u, geoCarryUsed = 0; std::vector<ResourceCore*> geoCarryStaging;                             // from a closed segment's list to the list opened after it
    UINT64 statGeoCaptured = 0, statGeoChunks = 0, statGeoOwnChunks = 0, statGeoSegments = 0, statGeoInterrupts = 0, statGeoBatches = 0;
    void GeoSetup(); void GeoCapture(const F4GeoDraw& packet); bool GeoCaptureStart(bool restart); void GeoSnapshot(GeoHead& h); void GeoChunkNew(); void GeoChunkFlush();
    UINT64 GeoSamplerTable(Stage s); void GeoInterrupt(); void GeoCloseSegment(); void GeoJoin(); void GeoSubmit(bool wait); void GeoCarry();
    void GeoRecord(GeoChunk& c, GeoRecorder& r); void GeoWorker(UINT index); GeoChunk* GeoTake(); void GeoShutdown(); D3D12_GPU_VIRTUAL_ADDRESS GeoPadded(Buffer* b, UINT rows);
    void FixStates(Recording& r, std::vector<D3D12_RESOURCE_BARRIER>& fix);
    // ---- GPU time per pass (n11_gpuprof.h; F4RHI_GPUPROF). prof: null unless it is on (the immediate context only) ----
    GpuProf* prof = nullptr;
    void ProfSet(const GpuProf::Key& k, const ResourceCore* core, const ResourceCore* depthCore); void ProfDraw(UINT count); void ProfCompute(); void ProfTexture(UINT kind, const ResourceCore* core); void ProfListEnd(); void ProfListStart(); void ProfFrame();

    Context(Device* d, bool isDeferred) : dev(d), deferred(isDeferred) { if (deferred) ++dev->holds; }   // a deferred context exists only while the caller holds it; the immediate one counts while the caller holds it (AddRef)
    ~Context()
    {
        ClearState();
        delete prof; prof = nullptr;
        GeoShutdown();   // the threads that record draw packets end here; lists that waited for a submit are given back
        for (Query* q : openQueries) { q->open = false; q->cur = -1; q->Unpin(); } openQueries.clear();
        for (auto& r : chain) AbandonRecording(dev, *r); chain.clear();
        if (rec) { if (rec->list) rec->list->Close(); for (auto& e : localChunk) rec->retired.push_back(e.second); AbandonRecording(dev, *rec); rec.reset(); }   // (the immediate context was submitted before this)
        else for (auto& e : localChunk) dev->upload.Retire(e.second, dev->fenceValue + 2);
        localChunk.clear();
        for (auto& v : chunkCache) dev->upload.Retire(v, 0); if (geoSlab) dev->upload.Retire(geoSlab, dev->fenceValue + 2); dev->upload.Retire(geoRetired, dev->fenceValue + 2);
        if (defaultBlend) defaultBlend->Unpin(); if (defaultDepth) defaultDepth->Unpin(); if (defaultRaster) defaultRaster->Unpin(); if (defaultSampler) defaultSampler->Unpin();
    }

    // ---- recording -----------------------------------------------------------------------------------------------------
    HRESULT Open() { if (geo.capturing) GeoInterrupt(); return rec && rec->list ? S_OK : OpenList(); }   // makes sure `rec` has an open list, for something that is not a draw packet
    HRESULT OpenRaw() { return rec && rec->list ? S_OK : OpenList(); }                                    // the same for what adds no command to the list (a list of chunks to hand back)
    HRESULT OpenList();
    ID3D12GraphicsCommandList* L() { if (!rec || !rec->list) Open(); return rec->list.Get(); }
    void Submit(bool wait = false);                    // immediate context: closes and runs what was recorded
    void Run(Recording& r);                            // dev->submitLock held: fix-up transitions, execute, signal
    // with F4RHI_D3D12_DEBUG=1: what this context recorded since its last submit, logged if that submit loses the device
    std::vector<std::pair<const char*, UINT64>> trail; bool tracing = false;
    void Note(const char* what, UINT64 a = 0) { if (tracing) trail.push_back({ what, a }); }
    void MarkAllDirty();
    std::vector<Query*> openQueries; bool rebind = false;   // openQueries: occlusion queries begun and not ended (a query cannot span two lists)
    void Park()   // before a list is closed
    {
        rec->EachState([&](Res* r, Recording::Local&) { if (r->parked) RequireAll(r, D3D12_RESOURCE_STATE_COMMON); });
        EndParts();
    }
    void EndParts()   // before a list is closed: the occlusion queries that are open
    {
        if (!maskItems.empty()) MaskReplay();
        if (prof) ProfListEnd();
        for (Query* q : openQueries) {   // the next list counts on in another slot (Open)
            if (q->pred.res && !q->predParts.res) {   // a predicate open across a submit: from now on each part's answer is also kept in GPU memory
                D3D12_HEAP_PROPERTIES hp = HeapProps(D3D12_HEAP_TYPE_DEFAULT); D3D12_RESOURCE_DESC b = BufferDesc12(8 * 258);
                if (FAILED(Seen(dev, dev->d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&q->predParts.res)), "a predicate's buffer"))) q->predParts.res.Reset();
            }
            EndPart(q);
        }
    }
    static D3D12_QUERY_TYPE OcclusionType(const Query* q) { return q->desc.Query == D3D11_QUERY_OCCLUSION ? D3D12_QUERY_TYPE_OCCLUSION : D3D12_QUERY_TYPE_BINARY_OCCLUSION; }
    // Ends the part of an occlusion query that the open list counted: the answer goes to CPU-readable memory and, for a
    // predicate that spans lists, to its place in predParts (the first list's part first).
    void EndPart(Query* q)
    {
        if (q->cur < 0) return; ID3D12GraphicsCommandList* l = rec->list.Get();
        l->EndQuery(dev->occHeap.Get(), OcclusionType(q), (UINT)q->cur); l->ResolveQueryData(dev->occHeap.Get(), OcclusionType(q), (UINT)q->cur, 1, dev->occRead.Get(), (UINT64)q->cur * 8);
        if (q->predParts.res) { RequireAll(&q->predParts, D3D12_RESOURCE_STATE_COPY_DEST); l->ResolveQueryData(dev->occHeap.Get(), OcclusionType(q), (UINT)q->cur, 1, q->predParts.res.Get(), 8ull * (q->cur == q->slot ? 0 : q->parts.size())); }
    }
    void CombinePredicate(Query* q);
    void ApplyPredication();
    // For the layer's own copies while the caller's predicate is set: Direct3D 11 does not predicate Map / Unmap and the like.
    struct Unpredicated { Context* c; bool was; explicit Unpredicated(Context* x) : c(x), was(x->predicationOn) { if (was) { c->predicationOn = false; c->rec->list->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO); } } ~Unpredicated() { if (was) c->ApplyPredication(); } };
    void Require(Res* r, const ViewRange& range, const ResourceCore* core, D3D12_RESOURCE_STATES state);
    void RequireAll(Res* r, D3D12_RESOURCE_STATES state) { ViewRange all; Require(r, all, nullptr, state); }
    void Barrier(ID3D12Resource* res, UINT sub, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
    {
        if (from == to) return;
        D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = res; b.Transition.Subresource = sub; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
        rec->list->ResourceBarrier(1, &b); ++statBarriers; dirtyStates = true;
    }
    void AllocVisible(UINT count, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu);
    __forceinline const Chunk& ChunkOf(Buffer* b) { return deferred ? LocalChunkOf(b) : b->chunk; }
    const Chunk& LocalChunkOf(Buffer* b) { auto it = localChunk.find(b); if (it != localChunk.end()) return it->second; if (!inherited.empty()) { it = inherited.find(b); if (it != inherited.end()) return it->second; } return b->chunk; }
    struct PadEntry { UINT64 src = 0, recId = 0; UINT rows = 0; D3D12_GPU_VIRTUAL_ADDRESS gpu = 0; }; PadEntry padCache[16];   // padded copies made in the open list, by the address of the contents they were made from (new contents of a renamed buffer have a new address)
    UINT RowsOf(const Buffer* b) const { return deferred && b->kind == Buffer::kRenamed ? b->desc.ByteWidth / 16 : b->cbRows; }   // rows of 16 bytes a shader may read of the buffer as this context has it
    D3D12_GPU_VIRTUAL_ADDRESS PaddedConstants(Buffer* b, UINT rows);   // a copy of a constant buffer with zeros after it, for a shader that declares more rows than the buffer has
    bool ReadBackNow(Res* src, D3D12_RESOURCE_STATES readState, UINT64 offset, UINT64 bytes, unsigned char* out);   // bytes of a GPU buffer, now (the immediate context only: waits for the GPU)
    __forceinline D3D12_GPU_VIRTUAL_ADDRESS AddressOf(Buffer* b) { return b->kind == Buffer::kRenamed ? ChunkOf(b).gpu : b->Gpu(); }
    unsigned char* Rename(Buffer* b);                  // new contents for a renamed buffer; returns the memory
    void BufferChanged(Buffer* b);
    // ---- draws ---------------------------------------------------------------------------------------------------------
    // What is cut open by placed objects (N11_SetObjects): a mesh is drawn in pieces, each a stretch of triangles whose objects do the same. objSeen: what kRootObj
    // has in the open list. objPieces: of the packet or call at hand; first: indices from the draw's own first one.
    struct ObjPiece { UINT draw, first, count, state; }; std::vector<ObjPiece> objPieces; UINT objSeen = 0;
    bool ObjOn() const { return dev->objOn.load(std::memory_order_relaxed) && !deferred && CutHere(); }
    void ObjState(UINT state, ID3D12GraphicsCommandList* list) { if (state != objSeen) { list->SetGraphicsRoot32BitConstant(kRootObj, state, 0); objSeen = state; } }
    bool ObjPieces(const F4GeoDraw* p, bool indexed, UINT draws, const UINT* starts, const UINT* counts, const void* b2, UINT b2Bytes, UINT* state); bool ObjDirect(bool indexed, UINT count, UINT start, INT base);
    D3D12_GPU_VIRTUAL_ADDRESS ObjConstants(const void* b2, UINT bytes, UINT first);
    bool TintDraw(UINT start, ID3D12GraphicsCommandList* list); void TintPacket(const F4GeoDraw& p, ID3D12GraphicsCommandList* list);
    // N11_SetMask: the draw just made, once more into Device::maskView if it is a mesh of somebody who gets an outline. Kept (MaskDraw) and made
    // together when the targets of the world's g-buffer are left or the list ends (MaskReplay): a change of targets round each of them cost 0.01 ms.
    struct MaskItem { ID3D12PipelineState* pso; D3D12_GPU_VIRTUAL_ADDRESS cb[2][kRootCbPerStage]; UINT cbRoot[2]; UINT64 cbTable[2], srvTable[2], samplerTable[2]; D3D12_VERTEX_BUFFER_VIEW vb[kVbSlots]; UINT vbCount, topology, count, start, ref, samplerGen; INT base; D3D12_INDEX_BUFFER_VIEW ib; D3D12_VIEWPORT place; };
    std::vector<MaskItem> maskItems; UINT64 maskRec = 0; void MaskDraw(UINT count, UINT start, INT base, const void* bones, const void* world); void MaskReplay();
    bool PrepareDraw(bool indexed, bool packets = false);   // packets: for a run of draw packets (n11_geo.h), which finds its own pipelines and counts its own draws
    void EmitVertexBuffers(ID3D12GraphicsCommandList* list); void EmitDynamicState(ID3D12GraphicsCommandList* list);
    void BindTargets();
    ID3D12PipelineState* Pipeline(bool mask = false); ID3D12PipelineState* MakePipeline(bool mask);
    void BindStage(Stage s, UINT rootBase);
    void BindCbTable(Stage s, UINT rootBase);
    void BindTables(Stage s, UINT rootBase);
    bool HazardWithOutputs(const ShaderResourceView* v) const; bool WrittenByDispatch(const ShaderResourceView* v) const;
    bool person = false;   // the mesh of the draw being prepared has no bones and hangs on somebody (N11_SetPersons)
    UINT personState = 0; UINT PersonOf(const F4GeoDraw* p, bool* is);   // of somebody: known, and how much of them is gone (cut.hlsli, F4OBJ_STATE); 0: the map of heights answers
    void Person(const F4GeoDraw* p);
    D3D12_GPU_VIRTUAL_ADDRESS CutAddress() const { return CutHere() ? dev->cutAddress.load(std::memory_order_relaxed) + (person || (stage[kVS].shader && stage[kVS].shader->skinned) ? dev->cutSkinned : 0) : dev->zeros.gpu; }   // what kRootCut has to be for the next draw
    bool CutHere() const { return dsv && dev->cutAddress.load(std::memory_order_relaxed) && dsv->core == dev->cutDepth.load(std::memory_order_relaxed); }   // the open draw is part of the picture something is cut open in
    void PrepareCompute();
    void OutputUavStates(); void BindOutputUavs();     // the pixel shader's unordered-access views
    bool Promote(Buffer* b);                           // a constant buffer kept in upload memory becomes a buffer in GPU memory, so that the GPU can write it
    // ---- copies --------------------------------------------------------------------------------------------------------
    void CopyTexel(ResourceCore* dst, UINT dstSub, UINT dx, UINT dy, UINT dz, ResourceCore* src, UINT srcSub, const D3D11_BOX* box);
    void WriteSubresource(ResourceCore* dst, UINT sub, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT depthPitch);
    void WriteDepth(ResourceCore* dst, UINT sub, const D3D11_BOX* box, const void* data, UINT rowPitch);
    void WaitForStaging(ResourceCore* core); bool StagingReady(ResourceCore* core, UINT flags);

    // ---- IUnknown / ID3D11DeviceChild ------------------------------------------------------------------------------------
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D11DeviceChild) || riid == __uuidof(ID3D11DeviceContext) || riid == IID_Native11) { *out = this; AddRef(); return S_OK; }
        { static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: context asked for interface %08lx-%04x-%04x (not provided)", riid.Data1, riid.Data2, riid.Data3); }
        *out = nullptr; return E_NOINTERFACE;
    }
    // The immediate context: one reference is the device's own; while the caller holds more, the device stays.
    ULONG STDMETHODCALLTYPE AddRef() override { ULONG r = ++refs; if (!deferred && r == 2) ++dev->holds; return r; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        Device* d = dev; ULONG r = --refs;
        if (deferred) { if (!r) { delete this; if (!--d->holds) DeviceUnheld(d); } }
        else if (r == 1 && !--d->holds) DeviceUnheld(d);
        return r;
    }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** out) override { *out = DeviceInterface(dev); (*out)->AddRef(); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, UINT* size, void* data) override { return priv.Get(g, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, UINT size, const void* data) override { return priv.Set(g, size, data, nullptr, false); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID g, const IUnknown* u) override { return priv.Set(g, 0, nullptr, const_cast<IUnknown*>(u), true); }

    // ---- bindings ----------------------------------------------------------------------------------------------------------
    void SetCbs(Stage s, UINT start, UINT n, ID3D11Buffer* const* b) { for (UINT i = 0; i < n && start + i < kCbSlots; ++i) { Buffer* v = b ? static_cast<Buffer*>(b[i]) : nullptr; if (stage[s].cb[start + i] != v) Assign(stage[s].cb[start + i], v); } }   // a draw compares addresses: nothing to mark
    // Stand-ins (N11_StandIns): while set, a view named `was` is taken as `now` wherever it is bound or cleared, and what is bound already is exchanged. For a stretch of
    // the frame in which the game's own calls must meet another texture than the one they name (F4RHI_DLSS_HDR: its two 11-bit colour targets, 16 bits deep). Views only:
    // copies between resources are as they are named.
    struct StandIn { IUnknown *was, *now; } standIn[8] = {}; UINT standIns = 0;
    template <class V> V* Stand(V* v) const { if (standIns && v) for (UINT i = 0; i < standIns; ++i) if (static_cast<IUnknown*>(v) == standIn[i].was) return static_cast<V*>(standIn[i].now); return v; }
    void StandExchange(bool back)   // the bound views: each `was` for its `now`, or the other way round
    {
        const auto to = [&](IUnknown* v) -> IUnknown* { if (v) for (UINT i = 0; i < standIns; ++i) if (v == (back ? standIn[i].now : standIn[i].was)) return back ? standIn[i].was : standIn[i].now; return nullptr; };
        for (auto& st : stage) for (auto& x : st.srv) if (IUnknown* n = to(x)) { Assign(x, static_cast<ShaderResourceView*>(n)); st.dirtySrv = true; }
        for (auto& x : rtv) if (IUnknown* n = to(x)) { Assign(x, static_cast<RenderTargetView*>(n)); dirtyTargets = dirtyPipeline = true; }
        for (auto& x : csUav) if (IUnknown* n = to(x)) { Assign(x, static_cast<UnorderedAccessView*>(n)); dirtyUav = true; }
        for (auto& x : omUav) if (IUnknown* n = to(x)) { Assign(x, static_cast<UnorderedAccessView*>(n)); dirtyOmUav = true; }
    }
    void SetStandIns(UINT n, IUnknown* const* was, IUnknown* const* now)   // each pair of one kind of view; n 0: none. The caller keeps them alive
    {
        if (geo.capturing) GeoInterrupt(); if (standIns) { StandExchange(true); standIns = 0; }
        for (UINT i = 0; i < n && standIns < 8; ++i) if (was[i] && now[i]) standIn[standIns++] = { was[i], now[i] };
        if (standIns) StandExchange(false);
    }
    void SetSrvs(Stage s, UINT start, UINT n, ID3D11ShaderResourceView* const* v) { for (UINT i = 0; i < n && start + i < kSrvSlots; ++i) { auto* x = v ? Stand(static_cast<ShaderResourceView*>(v[i])) : nullptr; if (x && s != kCS && HazardWithOutputs(x)) x = nullptr;   /* Direct3D 11 binds nothing when the resource is a bound output */ if (stage[s].srv[start + i] != x) { Assign(stage[s].srv[start + i], x); stage[s].dirtySrv = true; } } }
    void SetSamplers(Stage s, UINT start, UINT n, ID3D11SamplerState* const* v) { for (UINT i = 0; i < n && start + i < kSamplerSlots; ++i) { auto* x = v ? static_cast<SamplerState*>(v[i]) : nullptr; if (stage[s].sampler[start + i] != x) { stage[s].sampler[start + i] = x; stage[s].dirtySampler = true; } } }
    static void DropShader(StageState& st) { if (st.shaderObject) st.unpinShader(st.shaderObject); st.shaderObject = nullptr; st.unpinShader = nullptr; }
    // (constant buffers need no mark here: a draw compares, for each register the new shader uses, the address the list has)
    template <class S> void SetShader(Stage s, S* shader) { IUnknown* u = shader; if (stage[s].shaderObject == u) return; if (shader) shader->Pin(); DropShader(stage[s]); stage[s].shaderObject = u; if (shader) stage[s].unpinShader = [](IUnknown* p) { static_cast<S*>(p)->Unpin(); }; stage[s].shader = shader ? &shader->s : nullptr; stage[s].dirtySrv = stage[s].dirtySampler = true; dirtyPipeline = true; if (s == kCS) dirtyUav = true; if (s == kPS) dirtyOmUav = true; }
    void GetCbs(Stage s, UINT start, UINT n, ID3D11Buffer** out) { for (UINT i = 0; i < n; ++i) { out[i] = start + i < kCbSlots ? stage[s].cb[start + i] : nullptr; if (out[i]) out[i]->AddRef(); } }
    void GetSrvs(Stage s, UINT start, UINT n, ID3D11ShaderResourceView** out) { for (UINT i = 0; i < n; ++i) { out[i] = start + i < kSrvSlots ? stage[s].srv[start + i] : nullptr; if (out[i]) out[i]->AddRef(); } }
    void GetSamplers(Stage s, UINT start, UINT n, ID3D11SamplerState** out) { for (UINT i = 0; i < n; ++i) { out[i] = start + i < kSamplerSlots ? stage[s].sampler[start + i] : nullptr; if (out[i]) out[i]->AddRef(); } }
    template <class I> void GetShader(Stage s, I** out, ID3D11ClassInstance**, UINT* count) { if (count) *count = 0; if (out) { *out = static_cast<I*>(stage[s].shaderObject); if (*out) (*out)->AddRef(); } }

    void STDMETHODCALLTYPE VSSetConstantBuffers(UINT a, UINT n, ID3D11Buffer* const* b) override { SetCbs(kVS, a, n, b); }
    void STDMETHODCALLTYPE PSSetConstantBuffers(UINT a, UINT n, ID3D11Buffer* const* b) override { SetCbs(kPS, a, n, b); }
    void STDMETHODCALLTYPE HSSetConstantBuffers(UINT a, UINT n, ID3D11Buffer* const* b) override { SetCbs(kHS, a, n, b); }
    void STDMETHODCALLTYPE DSSetConstantBuffers(UINT a, UINT n, ID3D11Buffer* const* b) override { SetCbs(kDS, a, n, b); }
    void STDMETHODCALLTYPE GSSetConstantBuffers(UINT a, UINT n, ID3D11Buffer* const* b) override { SetCbs(kGS, a, n, b); }
    void STDMETHODCALLTYPE CSSetConstantBuffers(UINT a, UINT n, ID3D11Buffer* const* b) override { SetCbs(kCS, a, n, b); }
    void STDMETHODCALLTYPE VSSetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView* const* v) override { SetSrvs(kVS, a, n, v); }
    void STDMETHODCALLTYPE PSSetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView* const* v) override { SetSrvs(kPS, a, n, v); }
    void STDMETHODCALLTYPE HSSetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView* const* v) override { SetSrvs(kHS, a, n, v); }
    void STDMETHODCALLTYPE DSSetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView* const* v) override { SetSrvs(kDS, a, n, v); }
    void STDMETHODCALLTYPE GSSetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView* const* v) override { SetSrvs(kGS, a, n, v); }
    void STDMETHODCALLTYPE CSSetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView* const* v) override { SetSrvs(kCS, a, n, v); }
    void STDMETHODCALLTYPE VSSetSamplers(UINT a, UINT n, ID3D11SamplerState* const* v) override { SetSamplers(kVS, a, n, v); }
    void STDMETHODCALLTYPE PSSetSamplers(UINT a, UINT n, ID3D11SamplerState* const* v) override { SetSamplers(kPS, a, n, v); }
    void STDMETHODCALLTYPE HSSetSamplers(UINT a, UINT n, ID3D11SamplerState* const* v) override { SetSamplers(kHS, a, n, v); }
    void STDMETHODCALLTYPE DSSetSamplers(UINT a, UINT n, ID3D11SamplerState* const* v) override { SetSamplers(kDS, a, n, v); }
    void STDMETHODCALLTYPE GSSetSamplers(UINT a, UINT n, ID3D11SamplerState* const* v) override { SetSamplers(kGS, a, n, v); }
    void STDMETHODCALLTYPE CSSetSamplers(UINT a, UINT n, ID3D11SamplerState* const* v) override { SetSamplers(kCS, a, n, v); }
    void STDMETHODCALLTYPE VSSetShader(ID3D11VertexShader* s, ID3D11ClassInstance* const*, UINT) override { SetShader(kVS, static_cast<VertexShader*>(s)); }
    void STDMETHODCALLTYPE PSSetShader(ID3D11PixelShader* s, ID3D11ClassInstance* const*, UINT) override { SetShader(kPS, static_cast<PixelShader*>(s)); }
    void STDMETHODCALLTYPE HSSetShader(ID3D11HullShader* s, ID3D11ClassInstance* const*, UINT) override { SetShader(kHS, static_cast<HullShader*>(s)); }
    void STDMETHODCALLTYPE DSSetShader(ID3D11DomainShader* s, ID3D11ClassInstance* const*, UINT) override { SetShader(kDS, static_cast<DomainShader*>(s)); }
    void STDMETHODCALLTYPE GSSetShader(ID3D11GeometryShader* s, ID3D11ClassInstance* const*, UINT) override { SetShader(kGS, static_cast<GeometryShader*>(s)); }
    void STDMETHODCALLTYPE CSSetShader(ID3D11ComputeShader* s, ID3D11ClassInstance* const*, UINT) override { SetShader(kCS, static_cast<ComputeShader*>(s)); }
    void STDMETHODCALLTYPE VSGetConstantBuffers(UINT a, UINT n, ID3D11Buffer** o) override { GetCbs(kVS, a, n, o); }
    void STDMETHODCALLTYPE PSGetConstantBuffers(UINT a, UINT n, ID3D11Buffer** o) override { GetCbs(kPS, a, n, o); }
    void STDMETHODCALLTYPE HSGetConstantBuffers(UINT a, UINT n, ID3D11Buffer** o) override { GetCbs(kHS, a, n, o); }
    void STDMETHODCALLTYPE DSGetConstantBuffers(UINT a, UINT n, ID3D11Buffer** o) override { GetCbs(kDS, a, n, o); }
    void STDMETHODCALLTYPE GSGetConstantBuffers(UINT a, UINT n, ID3D11Buffer** o) override { GetCbs(kGS, a, n, o); }
    void STDMETHODCALLTYPE CSGetConstantBuffers(UINT a, UINT n, ID3D11Buffer** o) override { GetCbs(kCS, a, n, o); }
    void STDMETHODCALLTYPE VSGetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView** o) override { GetSrvs(kVS, a, n, o); }
    void STDMETHODCALLTYPE PSGetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView** o) override { GetSrvs(kPS, a, n, o); }
    void STDMETHODCALLTYPE HSGetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView** o) override { GetSrvs(kHS, a, n, o); }
    void STDMETHODCALLTYPE DSGetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView** o) override { GetSrvs(kDS, a, n, o); }
    void STDMETHODCALLTYPE GSGetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView** o) override { GetSrvs(kGS, a, n, o); }
    void STDMETHODCALLTYPE CSGetShaderResources(UINT a, UINT n, ID3D11ShaderResourceView** o) override { GetSrvs(kCS, a, n, o); }
    void STDMETHODCALLTYPE VSGetSamplers(UINT a, UINT n, ID3D11SamplerState** o) override { GetSamplers(kVS, a, n, o); }
    void STDMETHODCALLTYPE PSGetSamplers(UINT a, UINT n, ID3D11SamplerState** o) override { GetSamplers(kPS, a, n, o); }
    void STDMETHODCALLTYPE HSGetSamplers(UINT a, UINT n, ID3D11SamplerState** o) override { GetSamplers(kHS, a, n, o); }
    void STDMETHODCALLTYPE DSGetSamplers(UINT a, UINT n, ID3D11SamplerState** o) override { GetSamplers(kDS, a, n, o); }
    void STDMETHODCALLTYPE GSGetSamplers(UINT a, UINT n, ID3D11SamplerState** o) override { GetSamplers(kGS, a, n, o); }
    void STDMETHODCALLTYPE CSGetSamplers(UINT a, UINT n, ID3D11SamplerState** o) override { GetSamplers(kCS, a, n, o); }
    void STDMETHODCALLTYPE VSGetShader(ID3D11VertexShader** o, ID3D11ClassInstance** c, UINT* n) override { GetShader(kVS, o, c, n); }
    void STDMETHODCALLTYPE PSGetShader(ID3D11PixelShader** o, ID3D11ClassInstance** c, UINT* n) override { GetShader(kPS, o, c, n); }
    void STDMETHODCALLTYPE HSGetShader(ID3D11HullShader** o, ID3D11ClassInstance** c, UINT* n) override { GetShader(kHS, o, c, n); }
    void STDMETHODCALLTYPE DSGetShader(ID3D11DomainShader** o, ID3D11ClassInstance** c, UINT* n) override { GetShader(kDS, o, c, n); }
    void STDMETHODCALLTYPE GSGetShader(ID3D11GeometryShader** o, ID3D11ClassInstance** c, UINT* n) override { GetShader(kGS, o, c, n); }
    void STDMETHODCALLTYPE CSGetShader(ID3D11ComputeShader** o, ID3D11ClassInstance** c, UINT* n) override { GetShader(kCS, o, c, n); }

    void SetCounter(UnorderedAccessView* u, UINT value);   // the hidden count of an append / consume / counter view
    void STDMETHODCALLTYPE CSSetUnorderedAccessViews(UINT start, UINT n, ID3D11UnorderedAccessView* const* v, const UINT* counts) override
    { for (UINT i = 0; i < n && start + i < kUavSlots; ++i) { auto* x = v ? Stand(static_cast<UnorderedAccessView*>(v[i])) : nullptr; if (csUav[start + i] != x) { Assign(csUav[start + i], x); dirtyUav = true; } if (x && counts && counts[i] != ~0u) SetCounter(x, counts[i]); } }
    void STDMETHODCALLTYPE CSGetUnorderedAccessViews(UINT start, UINT n, ID3D11UnorderedAccessView** o) override { for (UINT i = 0; i < n; ++i) { o[i] = start + i < kUavSlots ? csUav[start + i] : nullptr; if (o[i]) o[i]->AddRef(); } }

    void STDMETHODCALLTYPE IASetInputLayout(ID3D11InputLayout* l) override { auto* x = static_cast<InputLayout*>(l); if (layout != x) { Assign(layout, x); dirtyPipeline = true; } }
    void STDMETHODCALLTYPE IAGetInputLayout(ID3D11InputLayout** o) override { *o = layout; if (layout) layout->AddRef(); }
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT start, UINT n, ID3D11Buffer* const* b, const UINT* strides, const UINT* offsets) override
    { for (UINT i = 0; i < n && start + i < kVbSlots; ++i) { Assign(vb[start + i], b ? static_cast<Buffer*>(b[i]) : nullptr); vbStride[start + i] = strides ? strides[i] : 0; vbOffset[start + i] = offsets ? offsets[i] : 0; if (start + i >= vbEnd) vbEnd = start + i + 1; } dirtyVb = true; }
    void STDMETHODCALLTYPE IAGetVertexBuffers(UINT start, UINT n, ID3D11Buffer** b, UINT* strides, UINT* offsets) override
    { for (UINT i = 0; i < n; ++i) { UINT k = start + i; if (b) { b[i] = k < kVbSlots ? vb[k] : nullptr; if (b[i]) b[i]->AddRef(); } if (strides) strides[i] = k < kVbSlots ? vbStride[k] : 0; if (offsets) offsets[i] = k < kVbSlots ? vbOffset[k] : 0; } }
    void STDMETHODCALLTYPE IASetIndexBuffer(ID3D11Buffer* b, DXGI_FORMAT f, UINT offset) override { Assign(ib, static_cast<Buffer*>(b)); if (ibFormat != f) dirtyPipeline = true; ibFormat = f; ibOffset = offset; dirtyIb = true; }
    void STDMETHODCALLTYPE IAGetIndexBuffer(ID3D11Buffer** b, DXGI_FORMAT* f, UINT* offset) override { if (b) { *b = ib; if (ib) ib->AddRef(); } if (f) *f = ibFormat; if (offset) *offset = ibOffset; }
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY t) override { if (topology != t) { topology = t; dirtyTopology = true; dirtyPipeline = true; } }
    void STDMETHODCALLTYPE IAGetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY* t) override { *t = topology; }

    void STDMETHODCALLTYPE OMSetRenderTargets(UINT n, ID3D11RenderTargetView* const* v, ID3D11DepthStencilView* d) override
    {
        if (omUavCount) { for (auto& u : omUav) Assign(u, (UnorderedAccessView*)nullptr); omUavCount = 0; dirtyOmUav = true; }   // Direct3D 11: this call leaves no unordered-access view bound
        SetTargets(n, v, d);
    }
    void SetTargets(UINT n, ID3D11RenderTargetView* const* v, ID3D11DepthStencilView* d)
    {
        for (UINT i = 0; i < kRtSlots; ++i) Assign(rtv[i], i < n && v ? Stand(static_cast<RenderTargetView*>(v[i])) : nullptr);
        rtCount = n > kRtSlots ? kRtSlots : n; while (rtCount && !rtv[rtCount - 1]) --rtCount;
        Assign(dsv, static_cast<DepthStencilView*>(d)); dirtyTargets = dirtyPipeline = true;
        // Direct3D 11 takes a resource out of every shader-resource slot when it becomes an output, and it stays out
        for (int s = 0; s < kStages; ++s) if (s != kCS) for (auto& x : stage[s].srv) if (x && HazardWithOutputs(x)) { Assign(x, (ShaderResourceView*)nullptr); stage[s].dirtySrv = true; }
    }
    void STDMETHODCALLTYPE OMSetRenderTargetsAndUnorderedAccessViews(UINT n, ID3D11RenderTargetView* const* v, ID3D11DepthStencilView* d, UINT start, UINT uavs, ID3D11UnorderedAccessView* const* u, const UINT* counts) override
    {
        if (uavs != D3D11_KEEP_UNORDERED_ACCESS_VIEWS) {   // the call names every bound view: slots outside start .. start + uavs are emptied
            omUavCount = 0;
            for (UINT i = 0; i < kUavSlots; ++i) {
                const bool named = u && i >= start && i - start < uavs; auto* x = named ? Stand(static_cast<UnorderedAccessView*>(u[i - start])) : nullptr;
                Assign(omUav[i], x); if (x) { ++omUavCount; if (counts && counts[i - start] != ~0u) SetCounter(x, counts[i - start]); }
            }
            dirtyOmUav = dirtyStates = true;
            if (omUavCount) for (int s = 0; s < kStages; ++s) if (s != kCS) for (auto& x : stage[s].srv) if (x && HazardWithOutputs(x)) { Assign(x, (ShaderResourceView*)nullptr); stage[s].dirtySrv = true; }
        }
        if (n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) SetTargets(n, v, d);
    }
    void STDMETHODCALLTYPE OMGetRenderTargets(UINT n, ID3D11RenderTargetView** v, ID3D11DepthStencilView** d) override
    { if (v) for (UINT i = 0; i < n; ++i) { v[i] = i < kRtSlots ? rtv[i] : nullptr; if (v[i]) v[i]->AddRef(); } if (d) { *d = dsv; if (dsv) dsv->AddRef(); } }
    void STDMETHODCALLTYPE OMGetRenderTargetsAndUnorderedAccessViews(UINT n, ID3D11RenderTargetView** v, ID3D11DepthStencilView** d, UINT start, UINT uavs, ID3D11UnorderedAccessView** u) override
    { OMGetRenderTargets(n, v, d); if (u) for (UINT i = 0; i < uavs; ++i) { u[i] = start + i < kUavSlots ? omUav[start + i] : nullptr; if (u[i]) u[i]->AddRef(); } }
    void STDMETHODCALLTYPE OMSetBlendState(ID3D11BlendState* s, const FLOAT f[4], UINT mask) override
    {
        auto* x = static_cast<BlendState*>(s); if (blend != x) { blend = x; dirtyPipeline = true; }   // (not pinned: state objects live as long as the device, n11_objects.h)
        static const float one[4] = { 1, 1, 1, 1 }; if (!f) f = one; if (memcmp(blendFactor, f, sizeof blendFactor)) { memcpy(blendFactor, f, sizeof blendFactor); dirtyBlendFactor = true; }
        if (sampleMask != mask) { sampleMask = mask; dirtyPipeline = true; }
    }
    void STDMETHODCALLTYPE OMGetBlendState(ID3D11BlendState** s, FLOAT f[4], UINT* mask) override { if (s) { *s = blend; if (blend) blend->AddRef(); } if (f) memcpy(f, blendFactor, sizeof blendFactor); if (mask) *mask = sampleMask; }
    void STDMETHODCALLTYPE OMSetDepthStencilState(ID3D11DepthStencilState* s, UINT ref) override { auto* x = static_cast<DepthStencilState*>(s); if (depth != x) { depth = x; dirtyPipeline = true; } if (stencilRef != ref) { stencilRef = ref; dirtyStencilRef = true; } }
    void STDMETHODCALLTYPE OMGetDepthStencilState(ID3D11DepthStencilState** s, UINT* ref) override { if (s) { *s = depth; if (depth) depth->AddRef(); } if (ref) *ref = stencilRef; }
    void STDMETHODCALLTYPE RSSetState(ID3D11RasterizerState* s) override { auto* x = static_cast<RasterizerState*>(s); if (raster != x) { raster = x; dirtyPipeline = true; dirtyScissor = true; } }
    void STDMETHODCALLTYPE RSGetState(ID3D11RasterizerState** s) override { *s = raster; if (raster) raster->AddRef(); }
    void STDMETHODCALLTYPE RSSetViewports(UINT n, const D3D11_VIEWPORT* v) override { viewportCount = n > 4 ? 4 : n; if (v) memcpy(viewports, v, viewportCount * sizeof *v); dirtyViewport = true; for (UINT i = 0; GameNew() && i < viewportCount; ++i) WholeView(viewports[i]); }
    // 1.11.240 draws the world at 2559 x 1439 where it means 2560 x 1440 (its ratio is 0.00001 short of it, see Drawn in game.h): everything one pixel too small, the last column and row empty, a line at the picture's edge.
    static void WholeView(D3D11_VIEWPORT& v) { const float w = g_drawnSize[0] - v.Width, h = g_drawnSize[1] - v.Height; if (w >= 0 && w <= 1 && h >= 0 && h <= 1) { v.Width = g_drawnSize[0]; v.Height = g_drawnSize[1]; } }
    void STDMETHODCALLTYPE RSGetViewports(UINT* n, D3D11_VIEWPORT* v) override { if (!v) { *n = viewportCount; return; } if (*n > viewportCount) *n = viewportCount; memcpy(v, viewports, (size_t)*n * sizeof *v); }
    void STDMETHODCALLTYPE RSSetScissorRects(UINT n, const D3D11_RECT* r) override { scissorCount = n > 4 ? 4 : n; if (r) memcpy(scissors, r, scissorCount * sizeof *r); dirtyScissor = true; }
    void STDMETHODCALLTYPE RSGetScissorRects(UINT* n, D3D11_RECT* r) override { if (!r) { *n = scissorCount; return; } if (*n > scissorCount) *n = scissorCount; memcpy(r, scissors, (size_t)*n * sizeof *r); }
    void STDMETHODCALLTYPE SOSetTargets(UINT n, ID3D11Buffer* const*, const UINT*) override { if (n) N11_TODO("SOSetTargets"); }
    void STDMETHODCALLTYPE SOGetTargets(UINT n, ID3D11Buffer** b) override { for (UINT i = 0; i < n; ++i) b[i] = nullptr; }
    void STDMETHODCALLTYPE SetPredication(ID3D11Predicate* p, BOOL value) override
    {
        if (geo.capturing) GeoInterrupt();   // (packets go to worker threads only while no predicate is set: GeoDraw)
        Assign(predicate, static_cast<Query*>(p)); predicateValue = p ? value : FALSE; if (rec && rec->list) ApplyPredication();   // (a deferred context: the list reads the predicate's answer when it runs)
    }
    void STDMETHODCALLTYPE GetPredication(ID3D11Predicate** p, BOOL* v) override { if (p) { *p = predicate; if (predicate) predicate->AddRef(); } if (v) *v = predicateValue; }
    void STDMETHODCALLTYPE SetResourceMinLOD(ID3D11Resource*, FLOAT) override {}
    FLOAT STDMETHODCALLTYPE GetResourceMinLOD(ID3D11Resource*) override { return 0; }

    // ---- draws -------------------------------------------------------------------------------------------------------------
    void STDMETHODCALLTYPE Draw(UINT count, UINT start) override { if (prof) ProfDraw(count); if (PrepareDraw(false) && !(dev->objects && ObjDirect(false, count, start, 0))) rec->list->DrawInstanced(count, 1, start, 0); }
    void STDMETHODCALLTYPE DrawIndexed(UINT count, UINT start, INT base) override { if (prof) ProfDraw(count); drawStart = start; if (PrepareDraw(true)) { if (!(dev->objects && ObjDirect(true, count, start, base))) rec->list->DrawIndexedInstanced(count, 1, start, base, 0); if (const auto f = g_cutDirect.load(std::memory_order_relaxed)) if (CutHere()) f(count, start); if (dev->maskOn.load(std::memory_order_relaxed)) MaskDraw(count, start, base, nullptr, nullptr); } }
    void STDMETHODCALLTYPE DrawInstanced(UINT count, UINT instances, UINT start, UINT startInstance) override { if (prof) ProfDraw(count); if (PrepareDraw(false)) { ObjState(0, rec->list.Get()); rec->list->DrawInstanced(count, instances, start, startInstance); } }
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT count, UINT instances, UINT start, INT base, UINT startInstance) override { if (prof) ProfDraw(count); drawStart = start; if (PrepareDraw(true)) { ObjState(0, rec->list.Get()); if (const auto f = dev->objMiss.load(std::memory_order_relaxed)) if (ObjOn()) { const UINT all = count * instances; f(nullptr, static_cast<ID3D11Buffer*>(ib), 5, 1, &start, &all); } rec->list->DrawIndexedInstanced(count, instances, start, base, startInstance); } }
    void STDMETHODCALLTYPE DrawAuto() override { N11_TODO("DrawAuto"); }
    void Indirect(UINT kind, ID3D11Buffer* args, UINT offset);   // kind: 0 draw, 1 indexed draw, 2 dispatch
    void STDMETHODCALLTYPE DrawIndexedInstancedIndirect(ID3D11Buffer* b, UINT offset) override { Indirect(1, b, offset); }
    void STDMETHODCALLTYPE DrawInstancedIndirect(ID3D11Buffer* b, UINT offset) override { Indirect(0, b, offset); }
    void STDMETHODCALLTYPE Dispatch(UINT x, UINT y, UINT z) override { if (prof) ProfCompute(); PrepareCompute(); if (stage[kCS].shader) rec->list->Dispatch(x, y, z); dirtyStates = true; }
    void STDMETHODCALLTYPE DispatchIndirect(ID3D11Buffer* b, UINT offset) override { Indirect(2, b, offset); }

    // ---- clears, copies, maps (n11_context.cpp part below) ---------------------------------------------------------------
    void STDMETHODCALLTYPE ClearRenderTargetView(ID3D11RenderTargetView* v, const FLOAT c[4]) override;
    void STDMETHODCALLTYPE ClearDepthStencilView(ID3D11DepthStencilView* v, UINT flags, FLOAT d, UINT8 s) override;
    void ClearUav(ID3D11UnorderedAccessView* v, const UINT* asUint, const FLOAT* asFloat);
    void STDMETHODCALLTYPE ClearUnorderedAccessViewUint(ID3D11UnorderedAccessView* v, const UINT c[4]) override { ClearUav(v, c, nullptr); }
    void STDMETHODCALLTYPE ClearUnorderedAccessViewFloat(ID3D11UnorderedAccessView* v, const FLOAT c[4]) override { ClearUav(v, nullptr, c); }
    HRESULT STDMETHODCALLTYPE Map(ID3D11Resource* r, UINT sub, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* out) override;
    void STDMETHODCALLTYPE Unmap(ID3D11Resource* r, UINT sub) override;
    void STDMETHODCALLTYPE CopySubresourceRegion(ID3D11Resource* dst, UINT dstSub, UINT x, UINT y, UINT z, ID3D11Resource* src, UINT srcSub, const D3D11_BOX* box) override;
    void STDMETHODCALLTYPE CopyResource(ID3D11Resource* dst, ID3D11Resource* src) override;
    void STDMETHODCALLTYPE UpdateSubresource(ID3D11Resource* dst, UINT sub, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT depthPitch) override;
    void STDMETHODCALLTYPE CopyStructureCount(ID3D11Buffer* dst, UINT offset, ID3D11UnorderedAccessView* v) override;
    void STDMETHODCALLTYPE GenerateMips(ID3D11ShaderResourceView* v) override;
    void STDMETHODCALLTYPE ResolveSubresource(ID3D11Resource* dst, UINT dstSub, ID3D11Resource* src, UINT srcSub, DXGI_FORMAT f) override;
    void STDMETHODCALLTYPE Begin(ID3D11Asynchronous* a) override
    {
        if (!a) return; Query* q = static_cast<Query*>(static_cast<ID3D11Query*>(a)); if (q->slot < 0 || FAILED(Open())) return;
        if (q->open) { if (q->cur >= 0) rec->list->EndQuery(dev->occHeap.Get(), OcclusionType(q), (UINT)q->cur); }   // begun twice: starts again
        else { q->open = true; q->Pin(); openQueries.push_back(q); }                                           // the context holds an open query
        for (int p : q->parts) dev->OcclusionFree(p); q->parts.clear(); q->cur = q->slot; q->ended = false;
        rec->list->BeginQuery(dev->occHeap.Get(), OcclusionType(q), (UINT)q->cur);
    }
    void STDMETHODCALLTYPE End(ID3D11Asynchronous* a) override
    {
        if (!a) return; Query* q = static_cast<Query*>(static_cast<ID3D11Query*>(a)); if (FAILED(Open())) return;
        const bool wasOpen = q->open; bool combined = false;
        if (wasOpen) {
            EndPart(q);
            // a predicate's answer also goes where SetPredication can name it: straight from the query when one list counted it all, else combined from the parts
            if (q->pred.res && q->parts.empty() && q->cur >= 0) { RequireAll(&q->pred, D3D12_RESOURCE_STATE_COPY_DEST); rec->list->ResolveQueryData(dev->occHeap.Get(), OcclusionType(q), (UINT)q->cur, 1, q->pred.res.Get(), 0); }
            else if (q->pred.res && q->predParts.res && !q->parts.empty()) { CombinePredicate(q); combined = true; }
            q->open = false; q->cur = -1; openQueries.erase(std::remove(openQueries.begin(), openQueries.end(), q), openQueries.end());
        }
        if (q->desc.Query == D3D11_QUERY_TIMESTAMP) { LARGE_INTEGER t; QueryPerformanceCounter(&t); q->stamp = (UINT64)t.QuadPart; }
        q->ended = true; q->endFence = ~0ull; q->Pin(); rec->queries.push_back(q);
        if (wasOpen) { if (predicate == q || combined) ApplyPredication(); q->Unpin(); }
    }
    HRESULT STDMETHODCALLTYPE GetData(ID3D11Asynchronous* a, void* data, UINT size, UINT flags) override; bool WaitsForNothing(const Query* q);
    const void* asked = nullptr; UINT64 askedRun = ~0ull; LONGLONG askedAt = 0;   // the query a poll without a flush left unanswered first since the last submit, and when
    UINT64 Samples(const Query* q) const { UINT64 n = dev->occCpu[q->slot]; for (int p : q->parts) n += dev->occCpu[p]; return n; }
    void STDMETHODCALLTYPE ExecuteCommandList(ID3D11CommandList* list, BOOL restore) override;
    HRESULT STDMETHODCALLTYPE FinishCommandList(BOOL restore, ID3D11CommandList** out) override;
    void STDMETHODCALLTYPE ClearState() override;
    void STDMETHODCALLTYPE Flush() override { if (!deferred) Submit(); }
    D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE GetType() override { return deferred ? D3D11_DEVICE_CONTEXT_DEFERRED : D3D11_DEVICE_CONTEXT_IMMEDIATE; }
    UINT STDMETHODCALLTYPE GetContextFlags() override { return 0; }
};

// =====================================================================================================================
// recording
// =====================================================================================================================
inline void Context::MarkAllDirty()
{
    for (auto& s : stage) s.dirtyCb = s.dirtySrv = s.dirtySampler = true;
    dirtyUav = dirtyOmUav = dirtyTargets = dirtyPipeline = dirtyVb = dirtyIb = dirtyTopology = dirtyViewport = dirtyScissor = dirtyBlendFactor = dirtyStencilRef = dirtyStates = true;
    currentPso = nullptr; computeRootSet = graphicsRootSet = false;
}
inline HRESULT Context::OpenList()
{
    if (rec && rec->list) return S_OK;
    if (!rec) { if (geoSpareRecs.empty()) rec = std::make_unique<Recording>(); else { rec = std::move(geoSpareRecs.back()); geoSpareRecs.pop_back(); } rec->retired.swap(retiredSpare); }
    subq::Lap lap(!deferred); UINT64 done = geoAllocator ? 0 : dev->fence->GetCompletedValue();
    if (geoAllocator) rec->allocator = geoAllocator;   // (one list at a time is recorded with it)
    else if (!spares.empty() && spares.front().fence <= done) { rec->allocator = spares.front().allocator; spares.pop_front(); rec->allocator->Reset(); }
    else if (deferred && [&] { std::lock_guard<std::mutex> hold(dev->recycleLock); if (dev->recycleAllocators.empty()) return false; rec->allocator = std::move(dev->recycleAllocators.back()); dev->recycleAllocators.pop_back(); ++dev->recycled; return true; }()) rec->allocator->Reset();
    else { HRESULT hr = Seen(dev, dev->d12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&rec->allocator)), "opening a command list"); if (FAILED(hr)) { static std::atomic<int> said{ 0 }; if (said++ < 4) Log("native: command allocator -> 0x%08lx", hr); return hr; } }
    lap(subq::kStOpenAlloc); ComPtr<ID3D12GraphicsCommandList> spare = spareLists.Take(); if (!spare && deferred) { std::lock_guard<std::mutex> hold(dev->recycleLock); spare = dev->recycleLists.Take(); }
    if (spare) { rec->list = std::move(spare); rec->list->Reset(rec->allocator.Get(), nullptr); }
    else if (!geoFreeLists.empty()) { rec->list = std::move(geoFreeLists.back()); geoFreeLists.pop_back(); rec->list->Reset(rec->allocator.Get(), nullptr); }
    else { HRESULT hr = Seen(dev, dev->d12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, rec->allocator.Get(), nullptr, IID_PPV_ARGS(&rec->list)), "opening a command list"); if (FAILED(hr)) { static std::atomic<int> said{ 0 }; if (said++ < 4) Log("native: command list -> 0x%08lx", hr); return hr; } }
    lap(subq::kStOpenList); ID3D12DescriptorHeap* heaps[2] = { dev->visible.heap.Get(), dev->samplerHeap.Get() }; rec->list->SetDescriptorHeaps(2, heaps); rec->samplerGen = dev->samplerGen;
    for (Query* q : openQueries) {   // a query cannot span two lists: each list counts in a slot of its own
        q->cur = q->parts.size() < 256 ? dev->OcclusionSlot() : -1;
        if (q->cur >= 0) { q->parts.push_back(q->cur); rec->list->BeginQuery(dev->occHeap.Get(), OcclusionType(q), (UINT)q->cur); }
        else { static bool said = false; if (!said) { said = true; Log("native: an occlusion query open across very many submits (or no query slot left): it stops counting"); } }
    }
    CheckAlive(dev, "opening a command list");
    if (geoOpen) GeoCarry();
    if (prof) ProfListStart();
    MarkAllDirty(); predicationOn = false; if (predicate) ApplyPredication();    return S_OK;
}
inline void Context::AllocVisible(UINT count, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu)
{
    if (rec->blockUsed + count > kBlockDescriptors) {
        UINT block = ~0u;
        for (int tries = 0; block == ~0u; ++tries) {
            { std::lock_guard<std::mutex> hold(dev->visible.lock); if (dev->visible.freeBlocks.size() > 1) { block = dev->visible.freeBlocks.back(); dev->visible.freeBlocks.pop_back(); } }
            if (block != ~0u) break;
            dev->Collect();
            UINT64 oldest = 0; { std::lock_guard<std::mutex> hold(dev->visible.lock); if (!dev->visible.busy.empty()) oldest = dev->visible.busy.front().fence; }
            if (oldest) dev->WaitFor(oldest, hitch::kWaitSubmit); else if (tries > 2) { Log("native: out of shader-visible descriptors"); block = 0; }
        }
        rec->blocks.push_back(block); rec->blockUsed = 0;
    }
    UINT at = rec->blocks.back() * kBlockDescriptors + rec->blockUsed; rec->blockUsed += count;
    cpu->ptr = dev->visible.cpuBase + (SIZE_T)at * dev->visible.step; gpu->ptr = dev->visible.gpuBase + (UINT64)at * dev->visible.step;
}
inline void Context::Require(Res* r, const ViewRange& range, const ResourceCore* core, D3D12_RESOURCE_STATES state)
{
    if (!r || !r->tracked || !r->res) return;
    // the immediate context keeps, in the resource, where its entry in this recording is: no table lookup per use
    Recording::Local* entry;
    if (deferred) entry = &rec->states[r];
    else if (r->recId == rec->id) entry = static_cast<Recording::Local*>(r->recLocal);
    else {
        if ((rec->entries >> 8) == rec->pages.size()) { if (sparePages.empty()) rec->pages.push_back(std::make_unique<Recording::Page>()); else { rec->pages.push_back(std::move(sparePages.back())); sparePages.pop_back(); } }
        auto& e = rec->pages[rec->entries >> 8]->e[rec->entries & 255]; ++rec->entries; e.first = r; entry = &e.second; r->recId = rec->id; r->recLocal = entry;
    }
    Recording::Local& l = *entry;
    bool whole = range.all || r->subresources == 1;
    if (whole) {
        if (l.uniform) { if (l.nowAll != state) { Barrier(r->res.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, l.nowAll, state); l.nowAll = state; } return; }
        if (l.now.empty()) { l.uniform = true; l.firstAll = l.nowAll = state; dirtyStates = true; return; }   // first use in this list
        for (UINT i = 0; i < r->subresources; ++i) {
            if (l.now[i] == kUnknownState) l.first[i] = state; else Barrier(r->res.Get(), i, l.now[i], state);
            l.now[i] = state;
        }
        return;
    }
    if (l.now.empty()) {   // from here on this resource is tracked per subresource in this list
        l.now.assign(r->subresources, l.uniform ? l.nowAll : kUnknownState); l.first.assign(r->subresources, kUnknownState);
        if (l.uniform) { /* firstAll stays the list's requirement for every subresource */ }
        l.uniform = false;
    }
    UINT mips = core ? core->mips : 1, slices = core ? core->array : 1;
    for (UINT p = range.plane0; p < range.plane0 + range.planeCount; ++p)
        for (UINT s = range.slice0; s < range.slice0 + range.sliceCount; ++s)
            for (UINT m = range.mip0; m < range.mip0 + range.mipCount; ++m) {
                UINT i = m + s * mips + p * mips * slices; if (i >= r->subresources) continue;
                if (l.now[i] == kUnknownState) { l.first[i] = state; dirtyStates = true; } else Barrier(r->res.Get(), i, l.now[i], state);
                l.now[i] = state;
            }
}
// F4RHI_ALLOCSPARES=<n> (default 48): command allocators of finished lists the immediate context keeps to use again.
inline size_t SpareLimit() { static const size_t v = [] { char e[16]; const int n = f4opt::Env("F4RHI_ALLOCSPARES", e, sizeof e) ? atoi(e) : 48; return (size_t)(n < 2 ? 2 : n > 256 ? 256 : n); }(); return v; }
// dev->submitLock held. Brings every resource the recording uses from its real state into the state the recording first
// needs it in (a list of transitions run ahead of it), runs the recording, and notes the states it leaves behind.
inline void Context::Run(Recording& r)
{
    hitch::Scope hs(hitch::kSubmit); subq::Lap lap;
    CheckAlive(dev, "before a submit"); dev->SubmitInit(); CheckAlive(dev, "after the upload list of a submit"); lap(subq::kStInit);
    std::vector<D3D12_RESOURCE_BARRIER> fix; FixStates(r, fix); lap(subq::kStStates);
    ID3D12CommandList* lists[2]; UINT n = 0; ComPtr<ID3D12CommandAllocator> fixAllocator;
    if (!fix.empty()) {
        UINT64 done = dev->fence->GetCompletedValue();
        if (!fixSpares.empty() && fixSpares.front().fence <= done) { fixAllocator = fixSpares.front().allocator; fixSpares.pop_front(); fixAllocator->Reset(); }
        else dev->d12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&fixAllocator));
        lap(subq::kStAllocator); ComPtr<ID3D12GraphicsCommandList> fixList = fixLists.Take(); if (fixList) fixList->Reset(fixAllocator.Get(), nullptr); else dev->d12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, fixAllocator.Get(), nullptr, IID_PPV_ARGS(&fixList));
        fixList->ResourceBarrier((UINT)fix.size(), fix.data()); fixList->Close(); lists[n++] = fixList.Get(); fixLists.Give(fixList); lap(subq::kStRecord);
    }
    lists[n++] = r.list.Get();
    subq::Execute(dev->queue.Get(), n, lists);
    lap(subq::kStHand); CheckAlive(dev, "after a submit");
    if (tracing) {
        static bool lost = false; HRESULT state = dev->d12->GetDeviceRemovedReason();
        if (FAILED(state) && !lost) {
            lost = true; ReportLoss(dev, "a submit"); Log("native: the device was lost (0x%08lx) by submit %llu: %zu transitions ahead of it, %zu operations in it:", state, statSubmits, fix.size(), trail.size());
            for (auto& b : fix) Log("  transition %p sub %u: 0x%x -> 0x%x", b.Transition.pResource, b.Transition.Subresource, b.Transition.StateBefore, b.Transition.StateAfter);
            size_t from = trail.size() > 300 ? trail.size() - 300 : 0; for (size_t i = from; i < trail.size(); ++i) Log("  %s %llx", trail[i].first, trail[i].second);
        }
        trail.clear();
    }
    UINT64 value = ++dev->fenceValue; if (FAILED(subq::Signal(dev->queue.Get(), dev->fence.Get(), value)) || dev->fence->GetCompletedValue() == ~0ull) { if (FAILED(dev->d12->GetDeviceRemovedReason())) ReportLoss(dev, "a submit"); }   // (a lost device completes every fence)
    if (fixAllocator) fixSpares.push_back({ value, fixAllocator });   // (a queue of their own: these stay small)
    spares.push_back({ value, r.allocator });
    // A list recorded on a deferred context brings an allocator of that context's making, and this context keeps it:
    // one more spare every such list. Without a limit the queue of spares grew by one allocator a frame (each soon as
    // large as a whole frame's list: about 2 MB a frame of process memory with one deferred list a frame). Spares
    // beyond SpareLimit() whose lists the GPU has finished are released. The limit was 8, with two dozen in flight every
    // frame: each allocator was destroyed as soon as the GPU was through with it and made anew for the next list, 1.2 ms
    // of the frame's thread in the Cambridge city view (docs/port/CHANGES.md; F4RHI_ALLOCSPARES).
    if (spares.size() > SpareLimit()) { UINT64 done = dev->fence->GetCompletedValue(); while (spares.size() > SpareLimit() && spares.front().fence <= done) { { std::lock_guard<std::mutex> hold(dev->recycleLock); if (dev->recycleAllocators.size() < 32) dev->recycleAllocators.push_back(std::move(spares.front().allocator)); } spares.pop_front(); } }
    if (fixSpares.size() > 64) { UINT64 done = dev->fence->GetCompletedValue(); while (fixSpares.size() > 64 && fixSpares.front().fence <= done) fixSpares.pop_front(); }
    { std::lock_guard<std::mutex> hold(dev->visible.lock); for (UINT b : r.blocks) dev->visible.busy.push_back({ value, b }); }
    dev->upload.Retire(r.retired, value); if (&r == rec.get()) retiredSpare.swap(r.retired);
    for (auto& rn : r.renames) { dev->upload.Retire(rn.first->chunk, value); rn.first->chunk = rn.second; rn.first->cbRows = rn.first->desc.ByteWidth / 16; ++rn.first->version; rn.first->Unpin(); }   // (memory a deferred context gave it: the buffer's own length)
    for (Query* q : r.queries) { q->endFence = value; q->Unpin(); }
    for (Query* q : r.held) q->Unpin(); r.held.clear();
    for (ResourceCore* c : r.stagingWritten) c->lastWriteFence = value;
    ++statSubmits; if (!deferred) ++dev->runs; lap(subq::kStRest);
}
// The transitions that bring every resource a recording uses from its real state into the state the recording first needs
// it in; the real states become what the recording leaves behind. dev->submitLock held.
inline void Context::FixStates(Recording& r, std::vector<D3D12_RESOURCE_BARRIER>& fix)
{
    auto add = [&](ID3D12Resource* res, UINT sub, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        if (from == to) return; D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = res; b.Transition.Subresource = sub; b.Transition.StateBefore = from; b.Transition.StateAfter = to; fix.push_back(b); };
    r.EachState([&](Res* res, Recording::Local& l) {
        bool firstWhole = l.firstAll != kUnknownState;   // the list's first need was for the whole resource
        if (firstWhole) {
            if (res->per.empty()) add(res->res.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, res->state, l.firstAll);
            else for (UINT i = 0; i < res->subresources; ++i) add(res->res.Get(), i, res->per[i], l.firstAll);
        } else {
            for (UINT i = 0; i < res->subresources && i < l.first.size(); ++i) if (l.first[i] != kUnknownState) add(res->res.Get(), i, res->per.empty() ? res->state : res->per[i], l.first[i]);
        }
        if (l.uniform) { res->state = l.nowAll; res->per.clear(); }
        else {
            if (res->per.empty()) res->per.assign(res->subresources, firstWhole ? l.firstAll : res->state);
            for (UINT i = 0; i < res->subresources && i < l.now.size(); ++i) if (l.now[i] != kUnknownState) res->per[i] = l.now[i];
            bool same = true; for (UINT i = 1; i < res->subresources; ++i) if (res->per[i] != res->per[0]) { same = false; break; }
            if (same) { res->state = res->per[0]; res->per.clear(); }
        }
    });
    if (r.entries) {   // the pages go back to the context, their entries as new
        for (UINT i = 0; i < r.entries; ++i) { Recording::Local& l = r.pages[i >> 8]->e[i & 255].second; l.nowAll = l.firstAll = kUnknownState; l.uniform = false; l.now.clear(); l.first.clear(); }
        for (auto& p : r.pages) sparePages.push_back(std::move(p)); r.pages.clear(); r.entries = 0;
    }
}
inline void Context::Submit(bool wait)
{
    if (deferred) return;
    if (geoOpen) { GeoSubmit(wait); return; }   // lists recorded on worker threads wait to be run (n11_geo.h)
    UINT64 value;
    {
        hitch::Guard<std::mutex> hold(dev->submitLock, hitch::kLockSubmit);
        if (rec && rec->list) {
            subq::Lap lap; { Park(); HRESULT closed = rec->list->Close(); if (FAILED(closed)) { static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: a command list did not close: 0x%08lx after %llu draws (device state 0x%08lx)", closed, statDraws, dev->d12->GetDeviceRemovedReason()); } } lap(subq::kStClose); Run(*rec);
            spareLists.Give(rec->list); rec.reset();
        } else dev->SubmitInit();
        value = dev->fenceValue;
    }
    if (wait) dev->WaitFor(value);
    if ((statSubmits & 7) == 0) dev->Collect();   // also when nothing is presented for a long time (loading)
}
// Deferred contexts: closes the list being recorded. The contents it gave renamed buffers go with it (they become the
// buffers' contents when it runs) and are what the lists recorded after it start from.
inline void Context::EndSegment()
{
    if (rec->list) { Park(); HRESULT closed = rec->list->Close(); if (FAILED(closed)) { static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: a command list did not close: 0x%08lx after %llu draws (device state 0x%08lx)", closed, statDraws, dev->d12->GetDeviceRemovedReason()); } }
    for (auto& e : localChunk) { e.first->Pin(); rec->renames.push_back({ e.first, e.second }); inherited[e.first] = e.second; }
    localChunk.clear();
}
inline HRESULT STDMETHODCALLTYPE Context::FinishCommandList(BOOL restore, ID3D11CommandList** out)
{
    if (!deferred) return DXGI_ERROR_INVALID_CALL;
    Open(); EndSegment(); inherited.clear();
    CommandList* cl = new CommandList(dev); cl->rec = std::move(rec); cl->rec->before = std::move(chain); chain.clear();
    if (out) *out = cl; else cl->Release();
    if (!restore) ClearState();
    return S_OK;
}
inline void STDMETHODCALLTYPE Context::ExecuteCommandList(ID3D11CommandList* list, BOOL restore)
{
    if (!list) return;
    CommandList* cl = static_cast<CommandList*>(list); if (!cl->rec) return;
    if (deferred) {
        // Recorded, not run: Direct3D 12 has no list inside a list. The list being recorded ends here, the executed
        // list's recordings follow it, and what this context records next is a new list; FinishCommandList hands them
        // on in that order (Recording::before).
        if (rec) { EndSegment(); if (rec->list) chain.push_back(std::move(rec)); else { AbandonRecording(dev, *rec); rec.reset(); } }
        for (auto& b : cl->rec->before) { for (auto& rn : b->renames) inherited[rn.first] = rn.second; chain.push_back(std::move(b)); }
        cl->rec->before.clear(); for (auto& rn : cl->rec->renames) inherited[rn.first] = rn.second;
        chain.push_back(std::move(cl->rec));   // a list is executed once
        if (!restore) ClearState();
        MarkAllDirty(); return;
    }
    if (geoOpen) Submit();   // lists of draw packets wait to be run: they come first
    {
        std::lock_guard<std::mutex> hold(dev->submitLock);
        if (rec && rec->list) { { Park(); HRESULT closed = rec->list->Close(); if (FAILED(closed)) { static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: a command list did not close: 0x%08lx after %llu draws (device state 0x%08lx)", closed, statDraws, dev->d12->GetDeviceRemovedReason()); } } Run(*rec); spareLists.Give(rec->list); rec.reset(); }
        auto keep = [this](Recording& r) { std::lock_guard<std::mutex> hold(dev->recycleLock); if (dev->recycleLists.lists.size() < 32) dev->recycleLists.Give(r.list); };   // (closed; reset by the next deferred context to open a list, once the queue has it)
        for (auto& b : cl->rec->before) if (b->list) { Run(*b); keep(*b); }
        if (cl->rec->list) { Run(*cl->rec); keep(*cl->rec); }
    }
    cl->rec.reset();   // a list is executed once
    if (!restore) ClearState();
    MarkAllDirty();
}
inline void STDMETHODCALLTYPE Context::ClearState()
{
    if (geo.capturing) GeoInterrupt();
    for (auto& s : stage) { DropShader(s); s.shader = nullptr; for (auto& b : s.cb) Assign(b, (Buffer*)nullptr); for (auto& v : s.srv) Assign(v, (ShaderResourceView*)nullptr); for (auto& x : s.sampler) x = nullptr; }
    for (auto& u : csUav) Assign(u, (UnorderedAccessView*)nullptr); for (auto& u : omUav) Assign(u, (UnorderedAccessView*)nullptr); omUavCount = 0;
    if (predicate) { Assign(predicate, (Query*)nullptr); predicateValue = FALSE; if (rec && rec->list) ApplyPredication(); }
    Assign(layout, (InputLayout*)nullptr); for (auto& b : vb) Assign(b, (Buffer*)nullptr); Assign(ib, (Buffer*)nullptr);
    for (auto& v : rtv) Assign(v, (RenderTargetView*)nullptr); Assign(dsv, (DepthStencilView*)nullptr); rtCount = 0;
    blend = nullptr; depth = nullptr; raster = nullptr;
    blendFactor[0] = blendFactor[1] = blendFactor[2] = blendFactor[3] = 1; sampleMask = 0xffffffffu; stencilRef = 0; viewportCount = scissorCount = 0; topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    MarkAllDirty();
}
// The game polls without a flush, once a frame, and the next Present hands the work over. When a save is loaded it polls in a loop instead until the buffers of
// every torn limb are through (BGSSaveLoadManager::EndLoadGame); in 1.11.240 the loading screen is over by then, nothing presents, and the loop never ended. The
// same query asked about again, a millisecond later and with no submit between, means that somebody waits for a list that is still open.
inline bool Context::WaitsForNothing(const Query* q)
{
    LARGE_INTEGER t, f; QueryPerformanceCounter(&t); const UINT64 run = dev->runs.load();
    if (askedRun != run) { askedRun = run; asked = q; askedAt = t.QuadPart; return false; }
    QueryPerformanceFrequency(&f); if (asked != q || (t.QuadPart - askedAt) * 1000 < f.QuadPart) return false;
    static bool said = false; if (!said) { said = true; Log("native: the game waits for the card with the work still in an open list (GetData without a flush): the list is handed over (said once)"); }
    return true;
}
inline HRESULT STDMETHODCALLTYPE Context::GetData(ID3D11Asynchronous* a, void* data, UINT size, UINT flags)
{
    if (!a) return E_INVALIDARG;
    Query* q = static_cast<Query*>(static_cast<ID3D11Query*>(a));
    if (!q->ended) return S_FALSE;
    if (q->endFence == ~0ull) { if ((flags & D3D11_ASYNC_GETDATA_DONOTFLUSH) && !WaitsForNothing(q)) return S_FALSE; if (deferred) return S_FALSE; Submit(); }
    if (dev->fence->GetCompletedValue() < q->endFence) return S_FALSE;
    if (data) {
        if (q->desc.Query == D3D11_QUERY_EVENT && size >= sizeof(BOOL)) { BOOL t = TRUE; memcpy(data, &t, sizeof t); }
        else if (q->desc.Query == D3D11_QUERY_OCCLUSION_PREDICATE && size >= sizeof(BOOL)) { BOOL t = q->slot < 0 || Samples(q) != 0; memcpy(data, &t, sizeof t); }
        else if (q->desc.Query == D3D11_QUERY_TIMESTAMP_DISJOINT && size >= sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT)) { D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d = {}; LARGE_INTEGER f; QueryPerformanceFrequency(&f); d.Frequency = (UINT64)f.QuadPart; d.Disjoint = FALSE; memcpy(data, &d, sizeof d); }
        else if (size >= sizeof(UINT64)) { UINT64 v = q->desc.Query == D3D11_QUERY_OCCLUSION ? (q->slot < 0 ? 1000000ull : Samples(q)) : q->desc.Query == D3D11_QUERY_TIMESTAMP ? q->stamp : 0ull; memcpy(data, &v, sizeof v); }   // occlusion without a slot: answered "visible"
        else memset(data, 0, size);
    }
    return S_OK;
}
}   // namespace n11
