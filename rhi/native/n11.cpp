// Native mode: Direct3D 11 interfaces implemented on Direct3D 12. One translation unit; see n11_core.h.
#include "n11_device.h"
#include "n11_geo.h"

extern "C" HRESULT N11_Create(IDXGIAdapter* adapter, UINT flags, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
{
    return n11::Create(adapter, flags, desc, swapChain, device, level, context);
}
extern "C" void N11_SetLog(void (*log)(const char*)) { n11::g_log = log; }
// Names the file pipeline states are kept in between runs (see n11_cache.h); null or empty: none. To be called before
// N11_Create, which reads the file; called later, the file is read then.
extern "C" void N11_SetPipelineCache(const wchar_t* path) { n11::SetPipelineCache(path); }
// Names the file of replacement shaders (n11_dxil.h); null or empty: none. To be called before N11_Create.
extern "C" void N11_SetShaderPackage(const wchar_t* path) { n11::SetShaderPackage(path); }
extern "C" unsigned long long N11_Draws() { return n11::g_device && n11::g_device->immediate ? n11::g_device->immediate->statDraws : 0; }
// hitch: what the layer still has to do: [0] pipelines its workers have not made yet (F4RHI_PSOASYNC) and pipelines of the cache file its threads have not created yet, [1] objects waiting to be released
extern "C" void N11_HitchPending(unsigned long long* out)
{
    out[0] = out[1] = 0; if (!n11::g_device) return; n11::Device& d = n11::g_device->core;
    static const bool specToo = [] { char e[8]; return GetEnvironmentVariableA("F4RHI_PSOSPEC_HOLD", e, sizeof e) && e[0] == '1'; }();   // the loading screen also waits for the speculative pipelines (F4RHI_LOADHOLD is the limit)
    { std::lock_guard<std::mutex> hold(d.psoLock); const long spec = specToo ? d.psoCache.specLeft.load() : 0; out[0] = d.psoPending.size() + (unsigned long long)d.psoCache.AheadLeft() + (unsigned long long)(spec > 0 ? spec : 0); }
    { std::lock_guard<std::mutex> hold(d.graveLock); out[1] = d.graveyard.size() + d.limbo.size(); }
}
// hitch: the pipeline counts of the run so far: [0] created in a draw, [1] of those from a stored form of the cache file, [2] taken ready from the cache's threads, [3] made on speculation, [4] of those used, [5] pipelines neither the file nor a speculation had, [6] speculative ones not yet looked at, [7] the file's not yet looked at
extern "C" void N11_PsoStats(unsigned long long* out)
{
    for (int i = 0; i < 8; ++i) out[i] = 0; if (!n11::g_device) return; n11::Device& d = n11::g_device->core; std::lock_guard<std::mutex> hold(d.psoLock); n11::PipelineCache& c = d.psoCache;
    out[0] = (unsigned long long)d.psoCreated; out[1] = (unsigned long long)c.loaded; out[7] = (unsigned long long)c.AheadLeft(); out[6] = (unsigned long long)(c.specLeft.load() > 0 ? c.specLeft.load() : 0);
    std::lock_guard<std::mutex> a(c.aheadLock); out[2] = (unsigned long long)c.aheadUsed; out[3] = (unsigned long long)c.specMade; out[4] = (unsigned long long)c.specUsed; out[5] = (unsigned long long)c.specMissed;
}
// F4RHI_PSOPLAN (n11_plan.h): the shader `bytes` was created in place of the game's shader `original`; the plan, which names the game's
// shaders, then means this one. Both are given as bytecode, not as a hash: the plan's hash is this layer's own (HashBytes), whose start value
// is not the one the tables of the lighting and HDR hooks are written with. (With their hashes no replaced shader was ever found in the plan:
// the first start compiled the game's lamps, and ours, 20 to 50 ms each, were made in the middle of play.)
extern "C" void N11_PsoAlias(const void* original, size_t originalSize, const void* bytes, size_t size)
{
    if (!n11::g_device || !original || !originalSize || !bytes || !size) return; n11::PsoPlan& plan = n11::g_device->core.psoPlan;
    const UINT64 from = n11::HashBytes(original, originalSize), to = n11::HashBytes(bytes, size); std::lock_guard<std::mutex> hold(plan.aliasLock); plan.alias[from] = to;
}
// [0] 1 while the plan's pipelines are being compiled, [1] entries looked at, [2] entries, [3] compiled this run, [4] draws served from the store, [5] draws' pipelines neither file had, [6] runs of the plan started, [7] entries the store or the cache file already had
extern "C" void N11_PsoPlanStats(unsigned long long* out)
{
    for (int i = 0; i < 8; ++i) out[i] = 0; if (!n11::g_device) return; n11::Device& d = n11::g_device->core; n11::PsoPlan& p = d.psoPlan; if (!p.on) return; out[6] = (unsigned long long)p.runs.load(); out[7] = (unsigned long long)p.had.load();
    out[0] = p.state.load() == n11::PsoPlan::kRunning; out[1] = (unsigned long long)p.examined.load(); out[2] = (unsigned long long)p.total.load(); out[3] = (unsigned long long)p.made.load();
    std::lock_guard<std::mutex> hold(d.psoLock); out[4] = (unsigned long long)p.hits; for (long m : p.miss) out[5] += (unsigned long long)m;
}
// hitch-s1b: a reference to an object for a caller that cannot know whether the pointer still means one (the ray tracing
// scene reads the game's buffer and texture-view pointers out of objects the game may be tearing down). kind: 0 a
// buffer, 1 a shader-resource view. 1, with one reference added: `p` is such an object of this layer and its owner
// still holds it. 0, nothing touched: any other pointer, an object already freed, or one whose owner has let go of it
// (its last Release has queued it for deletion: an AddRef then would hand out an object that is deleted a few frames
// later, and whatever was then recorded with it names a Direct3D 12 resource that is gone). The count is only ever
// raised from a value above zero, under the lock the object's destruction takes.
extern "C" int N11_ObjectHold(void* p, int kind)
{
    if (!p) return 0; int held = 0;
    AcquireSRWLockShared(&n11::g_alive.lock);
    auto it = n11::g_alive.alive.find(p);
    if (it != n11::g_alive.alive.end() && it->second.kind == kind) {
        std::atomic<UINT64>& count = *it->second.count;
        for (UINT64 c = count.load();;) { if (!(ULONG)c) break; if (count.compare_exchange_weak(c, c + 1)) { held = 1; break; } }
    }
    ReleaseSRWLockShared(&n11::g_alive.lock);
    return held;
}
extern "C" void N11_Trace(int on) { if (n11::g_device && n11::g_device->immediate) n11::g_device->immediate->tracing = on != 0; n11::g_checks = on != 0; }
// For the ray-traced passes, which use Direct3D 12 directly beside the game's Direct3D 11 calls: the device and queue under
// the layer, and the Direct3D 12 resource under one of its textures or buffers (no reference added).
extern "C" ID3D12Device* N11_Device12() { return n11::g_device ? n11::g_device->core.d12.Get() : nullptr; }
extern "C" ID3D12CommandQueue* N11_Queue12() { return n11::g_device ? n11::g_device->core.queue.Get() : nullptr; }
extern "C" ID3D12Resource* N11_Resource12(ID3D11Resource* r) { n11::ResourceCore* c = n11::CoreOf(r); return c ? c->r.res.Get() : nullptr; }
// Marks a texture as used by Direct3D 12 code outside the layer: from now on it is in the common state whenever the layer has closed a list.
// Frame generation (rhi\fg): the real swap chain under the layer's, whether it allows tearing, and the hooks of n11_device.h.
extern "C" IDXGISwapChain3* N11_SwapChain12(IDXGISwapChain* layer) { return layer ? static_cast<n11::SwapChain*>(layer)->real.Get() : nullptr; }
extern "C" void N11_SetMipBias(float bias) { if (n11::g_device) n11::g_device->core.SetBias(n11::MipBias(), bias); else n11::MipBias() = bias; }
extern "C" void N11_SetTextureBias(float bias) { if (n11::g_device) n11::g_device->core.SetBias(n11::TextureBias(), bias); }
extern "C" unsigned N11_AnisotropicSamplers(unsigned* most)   // how many there are, and the largest number of samples one of them takes
{
    unsigned n = 0; *most = 0; if (!n11::g_device) return 0; n11::Device& d = n11::g_device->core; std::lock_guard<std::mutex> hold(d.stateLock);
    for (n11::SamplerState* s : d.samplerStates) if (s->desc.Filter == D3D11_FILTER_ANISOTROPIC) { ++n; if (s->desc.MaxAnisotropy > *most) *most = s->desc.MaxAnisotropy; } return n;
}
// Other views in the place of these, wherever they are bound or cleared from now on and where they are bound already (n11_context.h, SetStandIns). n 0: none any more.
extern "C" void N11_StandIns(ID3D11DeviceContext* context, unsigned n, IUnknown* const* was, IUnknown* const* now) { if (context) static_cast<n11::Context*>(context)->SetStandIns(n, was, now); }
// This view of a texture reads 1 in its fourth channel, as the view of a format without one does.
extern "C" void N11_ViewOpaque(ID3D11ShaderResourceView* view)
{
    n11::ShaderResourceView* v = static_cast<n11::ShaderResourceView*>(view); if (!v || !v->core || v->desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || !n11::g_device) return;
    D3D12_SHADER_RESOURCE_VIEW_DESC d = {}; d.Format = v->desc.Format; d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; d.Texture2D.MostDetailedMip = v->desc.Texture2D.MostDetailedMip; d.Texture2D.MipLevels = v->desc.Texture2D.MipLevels;
    d.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 1, 2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1); n11::g_device->core.d12->CreateShaderResourceView(v->core->r.res.Get(), &d, v->handle);
}
// HDR output (n11_hdr.h). N11_SetHdr before N11_Create; N11_HdrInfo: what the swap chain became and what the display reported (returns the mode).
extern "C" void N11_SetHdr(int want, void (*encode)(ID3D11Texture2D*, ID3D11Texture2D*)) { n11::g_hdrWant = want; n11::g_presentEncode = encode; }
extern "C" int N11_HdrInfo(IDXGISwapChain* layer, N11HdrInfo* out) { if (!layer) return 0; n11::SwapChain* s = static_cast<n11::SwapChain*>(layer); if (out) { *out = s->hdrInfo; if (!s->hdrInfo.format) { DXGI_SWAP_CHAIN_DESC1 d; if (s->real && SUCCEEDED(s->real->GetDesc1(&d))) out->format = (unsigned)d.Format; } } return s->hdr; }
extern "C" int N11_Tearing(IDXGISwapChain* layer) { return layer && static_cast<n11::SwapChain*>(layer)->tearing ? 1 : 0; }
extern "C" void N11_SetPresentHook(HRESULT (*present)(ID3D12Resource*, UINT), void (*resize)(int, UINT, UINT)) { n11::g_presentHook = present; n11::g_resizeHook = resize; }
// Replacement shaders with bindings in register space 1 (n11_dxil.h, docs/port/rt_forward.md): what those are bound to,
// by GPU address. slot 0: t0, a top-level acceleration structure. slot 1: t1, a structured buffer. slot 2: b0, constants
// (256-byte aligned, at least as long as the shaders declare). 0: nothing; while slot 0 is 0 the shaders are given zeros
// for constants whatever slot 2 holds (Device::Extras). The caller keeps the memory alive and
// unchanged for as long as a frame drawn with it may be on the GPU, and its buffers in a state a pixel shader may read.
// To be called on the thread that draws through the immediate context, outside a run of draw packets; draws from the
// next call on see the new value. N11_Extras: 1 when the device has those bindings at all (else N11_SetExtra does nothing
// that shows).
extern "C" int N11_Extras() { return n11::g_device && n11::g_device->core.extras ? 1 : 0; }
extern "C" void N11_SetExtra(unsigned slot, unsigned long long address)
{
    if (!n11::g_device || slot >= 3) return; n11::Device& d = n11::g_device->core;
    if (d.extra[slot].exchange(address, std::memory_order_relaxed) != address) d.extraGen.fetch_add(1, std::memory_order_relaxed);
}
// What is cut open (rhi\classic\cutaway.inl): the constants of cut.hlsli and the depth target of the world's picture; 0: nothing is cut.
// From the thread that draws, outside a run of packets. N11_Cut: 1 when the package has the shaders for it. N11_SetCutShader: DXIL, kept.
extern "C" void N11_CutDirect(void (*f)(unsigned, unsigned)) { n11::g_cutDirect = f; }
extern "C" int N11_Cut() { return n11::g_device && n11::g_device->core.cut ? 1 : 0; }
extern "C" void N11_SetCut(unsigned long long address, ID3D11Resource* depth)
{
    if (!n11::g_device) return; n11::Device& d = n11::g_device->core; n11::ResourceCore* c = depth ? n11::CoreOf(depth) : nullptr;
    d.cutDepth.store(c, std::memory_order_relaxed); d.cutAddress.store(c ? address : 0, std::memory_order_relaxed);
}
// A gun in a hand, a hat, a flash at the muzzle: a mesh without bones that hangs on a person or a creature gets the constants of people, as what has bones does. personFor is asked at every draw of such a mesh
// into the picture something is cut open in, whatever the pass, on the thread that draws: p: its packet, null for a plain call (then it is this thread's own draw); depthAlone: no colour is written. 0: nobody's.
extern "C" void N11_SetPersons(int (*personFor)(const F4GeoDraw* p, int depthAlone)) { if (n11::g_device) n11::g_device->core.personFor = personFor; }
extern "C" void N11_PersonsOn(int on) { if (n11::g_device) n11::g_device->core.personsOn.store(on && n11::g_device->core.cut && n11::g_device->core.personFor, std::memory_order_relaxed); }
extern "C" void N11_SetCutSkinned(unsigned bytes) { if (n11::g_device) n11::g_device->core.cutSkinned = bytes; }
extern "C" void N11_SetCutNoSky(int on) { if (n11::g_device) n11::g_device->core.cutNoSky.store(on != 0, std::memory_order_relaxed); }   // 1: the game's sky is left out of that target (reflections have theirs)
extern "C" void N11_SetCutColour(ID3D11Resource* t) { if (n11::g_device) n11::g_device->core.cutColour.store(t ? n11::CoreOf(t) : nullptr, std::memory_order_relaxed); }   // the target that is cleared to black instead of the sky's colour
extern "C" void N11_SetCutRefresh(void (*refresh)()) { if (n11::g_device) n11::g_device->core.cutRefresh = refresh; }
// Parts of a mesh lit in the g-buffer (rhi\classic\tint.inl). tintFor: a draw's index buffer and first byte in it -> the constants of tint.hlsli, 0: an ordinary draw. exposure: called at the draw that maps the picture to the screen's range, with its textures and constants bound.
extern "C" void N11_SetTint(unsigned long long (*tintFor)(const void* ib, unsigned long long byte), void (*exposure)()) { if (n11::g_device) { n11::g_device->core.tintFor = tintFor; n11::g_device->core.onExposure = exposure; } }
extern "C" void N11_TintOn(int on) { if (n11::g_device) n11::g_device->core.tintOn.store(on != 0, std::memory_order_relaxed); }
// The outline (rhi\classic\outline.inl): draws of some meshes into the world's g-buffer are repeated into `view`. maskFor: whose mesh it is (the stencil value) and where the view's picture stands (x, y, width, height), from the draw's index buffer, first byte, bones and world matrix; 0: nobody's.
extern "C" void N11_SetMask(int (*maskFor)(const void*, unsigned long long, const float*, const float*, unsigned*, float*), ID3D11DepthStencilView* view) { if (n11::g_device) { n11::g_device->core.maskFor = maskFor; n11::g_device->core.maskView = static_cast<n11::DepthStencilView*>(view); } }
extern "C" void N11_MaskOn(int on) { if (n11::g_device) n11::g_device->core.maskOn.store(on && n11::g_device->core.maskFor && n11::g_device->core.maskView, std::memory_order_relaxed); }
extern "C" void N11_MarkExposure(ID3D11PixelShader* s) { if (s) static_cast<n11::PixelShader*>(s)->s.exposes = true; }
// What is cut open by placed objects (rhi\classic\objects_gpu.inl; Device::objFor). N11_Objects: 1 when the package has the shaders for it. On: from the next draw outside a run of packets.
extern "C" int N11_Objects() { return n11::g_device && n11::g_device->core.objects ? 1 : 0; }
extern "C" void N11_SetObjects(unsigned (*of)(const F4GeoDraw* p, const void* key, unsigned long long byte, const float* b2, const unsigned* from, unsigned first, unsigned count, const N11ObjPart** parts, unsigned* state)) { if (n11::g_device) n11::g_device->core.objFor = of; }
// For one picture ("classic objcheck"): every draw into it that objFor is not asked about, or whose answer is not used. why: 1 its pixel shader knows no objects, 2 a geometry shader or no list of triangles, 3 no buffer to know it by, 4 too many pieces, 5 many copies in one call.
extern "C" void N11_SetObjMiss(void (*miss)(const F4GeoDraw* p, const void* key, int why, unsigned draws, const unsigned* starts, const unsigned* counts)) { if (n11::g_device) n11::g_device->core.objMiss = miss; }
extern "C" void N11_ObjBones(unsigned* out) { for (int i = 0; i < 8; ++i) out[i] = n11::g_device ? n11::g_device->core.objBones[i >> 2][i >> 1 & 1][i & 1].exchange(0) : 0; }   // since the last call
extern "C" void N11_ObjectsOn(int on) { if (n11::g_device) n11::g_device->core.objOn.store(on && n11::g_device->core.objects && n11::g_device->core.objFor, std::memory_order_relaxed); }
extern "C" void N11_CutStale() { if (n11::g_device) n11::g_device->core.cutStale.store(true, std::memory_order_relaxed); }
extern "C" void N11_SetCutShader(const void* dxil, unsigned size)
{
    if (!n11::g_device) return; n11::Device& d = n11::g_device->core; const unsigned char* p = static_cast<const unsigned char*>(dxil);
    static std::vector<unsigned char> kept; static n11::ShaderCore core; if (core.dxil) return; kept.assign(p, p + size); core.dxil = kept.data(); core.dxilSize = size; core.key = 0x435554ull; d.cutPixel = &core;
}
extern "C" void N11_Park(ID3D11Resource* r)
{
    n11::ResourceCore* c = n11::CoreOf(r); n11::Context* im = n11::g_device ? n11::g_device->immediate : nullptr; if (!c || !im) return;
    c->r.parked = true; im->L(); im->RequireAll(&c->r, D3D12_RESOURCE_STATE_COMMON);
}
// Draw packets (f4geo.h): a run of draws on the immediate context, one run at a time. Begin answers 0 when the context is
// not this layer's immediate context or the state is one the packet path does not cover.
static std::atomic<n11::Context*> g_geoContext{ nullptr };
extern "C" int N11_GeoBegin(const F4GeoRun* run)
{
    n11::Context* c = n11::g_device ? n11::g_device->immediate : nullptr; if (!run || !c || run->context != static_cast<ID3D11DeviceContext*>(c)) return 0;
    n11::Context* none = nullptr; if (!g_geoContext.compare_exchange_strong(none, c)) return 0;
    if (c->GeoBegin(*run)) return 1;
    g_geoContext = nullptr; return 0;
}
extern "C" void N11_GeoDraw(const F4GeoDraw* draw) { if (n11::Context* c = g_geoContext.load(std::memory_order_relaxed)) c->GeoDraw(*draw); }
extern "C" void N11_GeoEnd() { if (n11::Context* c = g_geoContext.load(std::memory_order_relaxed)) { c->GeoEnd(); g_geoContext = nullptr; } }
// out[0..3]: runs, packets, draws that came through packets, all draws (the immediate context, since the start)
extern "C" void N11_GeoStats(unsigned long long* out)
{
    n11::Context* c = n11::g_device ? n11::g_device->immediate : nullptr;
    out[0] = c ? c->statGeoRuns : 0; out[1] = c ? c->statGeoPackets : 0; out[2] = c ? c->statGeoDraws : 0; out[3] = c ? c->statDraws : 0;
}
// Draw packets on worker threads (F4RHI_GEO_WORKERS). N11_GeoWorkers sets, outside a run, how many threads record
// (0: none), from which packet on a run not known to be long goes to them, how many packets go into one list, and how
// many packets the last run with the same shaders and targets must have had for a run to go to them from its first
// packet; a negative value leaves the setting.
// out[0..6]: packets that went to chunks, chunks, chunks the calling thread recorded itself while it waited, segments
// (lists closed for chunks), interruptions (something else used the list inside a run), submits that carried chunks,
// worker threads.
extern "C" void N11_GeoWorkers(int workers, int split, int chunk, int minRun)
{
    n11::Context* c = n11::g_device ? n11::g_device->immediate : nullptr; if (!c || c->geo.active) return;
    if (!c->geoInit) c->GeoSetup();
    if (workers >= 0) c->geoWorkers = workers > n11::Context::kGeoMaxWorkers ? (UINT)n11::Context::kGeoMaxWorkers : (UINT)workers;
    if (split >= 0) c->geoSplit = (UINT)split;
    if (chunk > 0) c->geoChunkPackets = chunk > 4096 ? 4096u : (UINT)chunk;
    if (minRun >= 0) c->geoMinRun = (UINT)minRun;
}
extern "C" void N11_GeoWorkerStats(unsigned long long* out)
{
    n11::Context* c = n11::g_device ? n11::g_device->immediate : nullptr; if (!c) { for (int i = 0; i < 7; ++i) out[i] = 0; return; }
    out[0] = c->statGeoCaptured; out[1] = c->statGeoChunks; out[2] = c->statGeoOwnChunks; out[3] = c->statGeoSegments; out[4] = c->statGeoInterrupts; out[5] = c->statGeoBatches; out[6] = c->geoWorkers;
}
// The load profiler of the host (rhi\loadprof.h). N11_LoadStats: switches the counting on at its first call and copies,
// for up to `max` threads, the thread id and the kLsCount counters of n11_loadstat.h (buffers, their bytes, ticks of the
// performance counter in CreateBuffer; the same for textures; views; buffer copies on a context and their bytes;
// UpdateSubresource calls; presents and ticks in Present; resources placed in the layer's heaps). Returns the number
// of threads. also[0..3]: upload memory in bytes, resources placed now, 64 KB units they take, heaps made for them.
// N11_SetPresentBegin: a call made first thing in every Present, on the presenting thread.
extern "C" int N11_LoadStats(unsigned long* threads, unsigned long long* counts, int max, unsigned long long* also)
{
    n11::g_loadStatsOn = true; int n = 0;
    for (int i = 0; i < n11::kLoadSlots && n < max; ++i) { const DWORD id = n11::g_loadSlots[i].thread.load(); if (!id) continue; threads[n] = id; for (int k = 0; k < n11::kLsCount; ++k) counts[n * n11::kLsCount + k] = n11::g_loadSlots[i].v[k].load(std::memory_order_relaxed); ++n; }
    if (also) { n11::Device* d = n11::g_device ? &n11::g_device->core : nullptr; also[0] = d ? d->upload.bytes : 0; const bool pool = d && d->pool.On(); also[1] = !d ? 0 : pool ? d->pool.placedNow.load() : d->placed.placedNow.load(); also[2] = !d ? 0 : pool ? d->pool.unitsNow.load() : d->placed.unitsNow.load(); also[3] = !d ? 0 : pool ? d->pool.heapsNow.load() : d->placed.heapsMade.load(); }
    return n;
}
// What creating resources costs, by step and caller (n11_createstat.h; the hitch report, docs\port\resource_creation.md).
// The first call switches the timing on. out: for each of the 3 callers (main thread, other threads of the game, the
// layer's worker) and each of the steps, 4 values: count, bytes, ticks of the performance counter (all since the start)
// and the longest single time since the last call with `reset`. Returns the number of steps (callers * steps * 4 values
// are written; the caller's array must hold 3 * 16 * 4). pool[0..11]: heap pool on (0/1), heaps now, their bytes, bytes
// in use, resources placed now, heaps made, of which on a calling thread, heaps released, upload memory in bytes, upload
// pages made on a calling thread while pages are made ahead, resources over the pool's limit, zero-filled resources.
extern "C" int N11_CreateStats(unsigned long long* out, int reset, unsigned long long* pool)
{
    n11::CreateStatsRead(out, reset != 0);
    if (pool) { n11::Device* d = n11::g_device ? &n11::g_device->core : nullptr; for (int i = 0; i < 12; ++i) pool[i] = 0;
        if (d) { n11::HeapPool& p = d->pool; pool[0] = p.level == 2; pool[1] = p.heapsNow.load(); pool[2] = p.heapBytes.load(); pool[3] = p.unitsNow.load() * n11::HeapPool::kUnit; pool[4] = p.placedNow.load(); pool[5] = p.heapsMade.load(); pool[6] = p.heapsInline.load(); pool[7] = p.heapsReleased.load();
                 pool[8] = d->upload.bytes; pool[9] = d->upload.pagesInline.load(); pool[10] = p.overBudget.load(); pool[11] = p.zeroFilled.load(); } }
    return n11::kCsCount;
}
// Video memory of the process, told by the renderer every few frames (VramTick): what is in use, the ceiling, whether it is near.
// out[0..2]: bytes of heaps, bytes of them in use, heaps refused at the ceiling. Returns 1 when the pool is on.
extern "C" int N11_VideoMemory(unsigned long long usage, unsigned long long ceiling, int nearIt, unsigned long long* out)
{
    out[0] = out[1] = out[2] = 0; n11::Device* d = n11::g_device ? &n11::g_device->core : nullptr; if (!d || d->pool.level != 2) return 0;
    n11::HeapPool& p = d->pool; if (ceiling) p.Outside(usage, ceiling, nearIt != 0);
    out[0] = p.heapBytes.load(); out[1] = p.unitsNow.load() * n11::HeapPool::kUnit; out[2] = p.overCeiling.load(); return 1;
}
extern "C" int N11_VideoCeilingMb(double cardMb) { return n11::HeapPool::CeilingMb(cardMb); }
extern "C" const char* N11_CreateStepName(int step) { return step >= 0 && step < n11::kCsCount ? n11::kCreateStepNames[step] : ""; }
// GPU time per pass (n11_gpuprof.h; F4RHI_GPUPROF). N11_GpuProf: 1 when it is on. N11_GpuProfStage: the name the passes
// recorded from now on are listed under (a string that stays valid; the thread that draws). N11_GpuProfLabel: the name a
// texture is listed by ("RT26"); any thread.
extern "C" int N11_GpuProf() { return n11::g_device && n11::g_device->immediate && n11::g_device->immediate->prof ? 1 : 0; }
extern "C" void N11_GpuProfStage(const char* name) { n11::Context* c = n11::g_device ? n11::g_device->immediate : nullptr; if (c && c->prof && name) c->prof->stage = c->prof->Stage(name); }
extern "C" void N11_GpuProfLabel(ID3D11Resource* r, const char* name) { n11::Context* c = n11::g_device ? n11::g_device->immediate : nullptr; n11::ResourceCore* core = c && c->prof && r && name ? n11::CoreOf(r) : nullptr; if (core) c->prof->SetLabel(core, name); }
extern "C" void N11_SetConstantsHook(unsigned bytes, void (*hook)(void*)) { n11::g_cbHookBytes = bytes; n11::g_cbHook = hook; }
extern "C" void N11_SetClearHook(bool (*hook)(const float*)) { n11::g_clearHook = hook; }   // asked with the colour of every clear of a colour target; true: it is cleared to black (F4RHI_FOGLIGHT)
// Constants of the module's own for its replacement shaders (pixel shader register b11): 16 floats, all 0 at the start. A new
// value is in the shaders' next read, which may be a frame already recorded.
extern "C" void N11_SetTuning(int index, float value) { n11::Device* d = n11::g_device ? &n11::g_device->core : nullptr; if (d && d->tune.cpu && index >= 0 && index < 16) static_cast<volatile float*>(static_cast<void*>(d->tune.cpu))[index] = value; }
extern "C" int N11_LoadStatCount() { return n11::kLsCount; }
extern "C" void N11_SetPresentBegin(void (*begin)()) { n11::g_presentBegin = begin; }
