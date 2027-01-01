// Native mode: what a draw needs done first (states, targets, pipeline, tables), and the copy / map / clear operations.
#pragma once
#include "n11_context.h"

namespace n11 {

inline bool DepthResource(const ResourceCore* c) { return c && (c->bind & D3D11_BIND_DEPTH_STENCIL) != 0; }
// One state for every way a buffer is read: the game keeps vertices and indices in the same buffers and also reads them as
// shader resources, and separate states would mean a transition on nearly every draw.
const D3D12_RESOURCE_STATES kBufferRead = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER | kShaderRead | D3D12_RESOURCE_STATE_COPY_SOURCE;
inline D3D12_RESOURCE_STATES ReadStateOf(const ResourceCore* c) { return c->dim == D3D11_RESOURCE_DIMENSION_BUFFER ? kBufferRead : DepthResource(c) ? (kShaderRead | D3D12_RESOURCE_STATE_DEPTH_READ) : kShaderRead; }
inline bool Overlap(const ViewRange& a, const ViewRange& b)
{
    if (a.all || b.all) return true;
    return a.mip0 < b.mip0 + b.mipCount && b.mip0 < a.mip0 + a.mipCount && a.slice0 < b.slice0 + b.sliceCount && b.slice0 < a.slice0 + a.sliceCount;
}
// Direct3D 11 never lets a subresource be read by a shader while it is bound for output: such a view reads as unbound.
inline bool Context::HazardWithOutputs(const ShaderResourceView* v) const
{
    for (UINT i = 0; i < rtCount; ++i) if (rtv[i] && rtv[i]->core == v->core && Overlap(rtv[i]->range, v->range)) return true;
    if (dsv && dsv->core == v->core) { bool stencilPlane = v->stencil; if (stencilPlane ? !dsv->readOnlyStencil : !dsv->readOnlyDepth) return true; }
    if (omUavCount) for (const UnorderedAccessView* u : omUav) if (u && u->core == v->core && Overlap(u->range, v->range)) return true;
    return false;
}
// The same for a dispatch, whose outputs are the compute stage's unordered-access views. By subresource, as Direct3D 11 does it: the game's
// ambient obscurance (SAOMipsZCS) reads one level of its depth pyramid while it writes the next two, all of one texture. Taken by the whole
// texture, that level read as nothing, the coarse levels became 0 ("at the eye"), and everything near the camera went black: the Pip-Boy's glass.
inline bool Context::WrittenByDispatch(const ShaderResourceView* v) const
{
    for (const UnorderedAccessView* u : csUav) if (u && u->core == v->core && Overlap(u->range, v->range)) return true;
    return false;
}
inline unsigned char* Context::Rename(Buffer* b)
{
    if (b->sizeClass == ~0u) b->sizeClass = UploadPool::ClassFor(b->desc.ByteWidth ? b->desc.ByteWidth : 1);
    const UINT own = b->desc.ByteWidth ? b->desc.ByteWidth : 1; const bool longer = !deferred && b->padRows * 16 > own;   // (a deferred context keeps to the buffer's own length: what it renames is not the buffer's memory until its list runs)
    Chunk c = longer ? TakeChunk(b->padClass, b->padRows * 16) : TakeChunk(b->sizeClass, own);
    if (longer && c) memset(c.cpu + own, 0, b->padRows * 16 - own);
    if (!deferred) b->cbRows = longer && c ? b->padRows : b->desc.ByteWidth / 16;
    OpenRaw();
    if (deferred) { auto it = localChunk.find(b); if (it != localChunk.end()) { rec->retired.push_back(it->second); it->second = c; } else localChunk[b] = c; }
    else { rec->retired.push_back(b->chunk); b->chunk = c; ++b->version; }
    BufferChanged(b); return c.cpu;
}
inline void Context::BufferChanged(Buffer* b)
{
    if (b->desc.BindFlags == D3D11_BIND_CONSTANT_BUFFER) return;   // constant buffers: a draw compares the address each register was last given
    for (UINT i = 0; i < vbEnd && i < kVbSlots; ++i) if (vb[i] == b) { dirtyVb = true; break; }
    if (ib == b) dirtyIb = true;
}

inline void Context::BindTargets()
{
    D3D12_CPU_DESCRIPTOR_HANDLE h[kRtSlots];
    for (UINT i = 0; i < rtCount; ++i) h[i] = rtv[i] ? rtv[i]->handle : dev->nullRtv;
    rec->list->OMSetRenderTargets(rtCount, rtCount ? h : nullptr, FALSE, dsv ? &dsv->handle : nullptr);
    for (auto& s : stage) s.dirtySrv = true;   // which views collide with the outputs has changed
}

static_assert(sizeof(PipelineKey) % 8 == 0, "PipelineKey is hashed in 8-byte words");
inline UINT64 HashKey(const PipelineKey& k) { return HashWords(&k, sizeof k); }

// ---- F4RHI_PSOASYNC: pipelines first seen at a draw are made by worker threads (docs/port/hitches.md) -----------------
// A pipeline no earlier run stored is compiled by the driver when it is created: 5 to 100 ms each from the game's own
// shaders, and far more from the replacement (DXIL) shaders, and a new place brings dozens in one frame (measured in the
// game: 30 pipelines, 2.1 s, in the frame the log calls the worst of its window). Direct3D 11 did that work when the
// shader was created, on the loader's thread, or in the driver's background; here it is in the draw.
//   0 (default)  as before: created in the draw.
//   1            a pipeline that would use replacement shaders is created by a worker; the frame's draw, and every draw
//                until the worker is done, uses the same pipeline made from the game's own bytecode (created in the draw,
//                as the original engine would have it). Nothing is ever left out; the surface lacks what the replacement
//                adds (a ray-traced term) for as long as the compile takes.
//   2            also: a pipeline with a depth-stencil target bound (geometry) that has nothing to stand in for it is
//                created by a worker and its draws are left out until it is there. Pipelines without a depth target
//                (full-screen passes) are still created in the draw. Experimental: an object is missing for the frames
//                its compile takes.
// What a worker makes goes to the cache file like any other, so a second run creates it ahead of the first frame.
struct Device::PsoJob {
    UINT64 hash = 0; D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {}; std::vector<D3D12_INPUT_ELEMENT_DESC> elements; std::vector<std::string> names;
    std::vector<unsigned char> orig[5]; D3D12_SHADER_BYTECODE dxil[5] = {}; UINT64 keys[5] = {}; bool useDxil = false, leftOut = false; LARGE_INTEGER queued = {};
};
inline void Device::PsoAsyncStart()
{
    char e[8]; psoAsync = GetEnvironmentVariableA("F4RHI_PSOASYNC", e, sizeof e) ? atoi(e) : 0; if (psoAsync < 0 || psoAsync > 2) psoAsync = 0;
    { char s[16]; psoPairsOn = GetEnvironmentVariableA("F4RHI_PSOSPEC", s, sizeof s) && atoi(s) > 0; }
    if (!psoAsync) return;
    SYSTEM_INFO si; GetSystemInfo(&si); UINT n = si.dwNumberOfProcessors / 4; if (n < 1) n = 1; if (n > 4) n = 4;
    for (UINT i = 0; i < n; ++i) psoThreads.emplace_back(PsoWorker, this);
    Log("native: pipelines first seen at a draw are made by %u worker threads (F4RHI_PSOASYNC=%d: %s)", n, psoAsync, psoAsync == 1 ? "replacement-shader pipelines; the game's own shaders stand in meanwhile" : "also geometry pipelines without a stand-in, whose draws are left out meanwhile");
}
// F4RHI_PSOSPEC, the pair list. A text file (F4RHI_PSOPAIRS, or f4rhi_pso_pairs.txt beside the executable; made by
// devtools\pso_pairs.py from the game's shader package): a line for each pair of shaders the game's technique numbers
// can select together, as the hashes of their original bytecode in hexadecimal: vertex pixel [hull domain]; 0 for none.
// Once the game has created no shader for two seconds, every pair whose shaders are live and which the cache file has
// never seen together is planned with the layouts and states of its family (PipelineCache::SpeculatePairs).
inline void Device::PsoPairsKick()
{
    if (!psoPairsOn || psoPairsDone) return;
    if (psoLiveAt.load(std::memory_order_relaxed) == 0 || GetTickCount64() - psoLiveAt.load(std::memory_order_relaxed) < 2000) return;
    psoPairsDone = true;
    wchar_t path[MAX_PATH + 32]; if (!GetEnvironmentVariableW(L"F4RHI_PSOPAIRS", path, MAX_PATH)) { DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH); if (n >= MAX_PATH) n = 0; while (n && path[n - 1] != L'\\') --n; wcscpy(path + n, L"f4rhi_pso_pairs.txt"); }
    FILE* f = _wfopen(path, L"rb"); if (!f) { Log("native: pipeline cache: no pair list (%ls): only shaders the file has seen together are speculated on", path); return; }
    std::vector<PipelineCache::LivePair> pairs; long lines = 0, notLive = 0; char line[256];
    {
        std::lock_guard<std::mutex> live(psoLiveLock);
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            unsigned long long k[4] = {}; if (sscanf(line, "%llx %llx %llx %llx", &k[0], &k[1], &k[2], &k[3]) < 2 || !k[0]) continue;   // (a line that does not read is left out)
            ++lines; const PsoLive* s[4] = {}; bool all = true, allDxil = dxil;
            for (int i = 0; i < 4; ++i) if (k[i]) { auto it = psoLive.find(k[i]); if (it == psoLive.end()) { all = false; break; } s[i] = &it->second; if (!s[i]->dxil) allDxil = false; }
            if (!all) { ++notLive; continue; }
            for (int form = 0; form < (allDxil ? 2 : 1); ++form) {   // as the game's own bytecode, and as the replacements when every stage has one
                PipelineCache::LivePair p = {};
                for (int i = 0; i < 4; ++i) if (s[i]) { D3D12_SHADER_BYTECODE c; c.pShaderBytecode = form ? s[i]->dxil : s[i]->bytes.data(); c.BytecodeLength = form ? s[i]->dxilSize : s[i]->bytes.size(); ShaderKeyOf(c, p.s[i].key); p.s[i].bytes = (const unsigned char*)c.pShaderBytecode; p.s[i].size = (UINT32)c.BytecodeLength; }
                pairs.push_back(p);
            }
        }
    }
    fclose(f);
    Log("native: pipeline cache: pair list %ls: %ld pairs, %ld with a shader the game has not created; %zu to look at (%zu shaders live)", path, lines, notLive, pairs.size(), psoLive.size());
    std::lock_guard<std::mutex> hold(psoLock); psoCache.SpeculatePairs(pairs);
}
// F4RHI_PSOPLAN (n11_plan.h): at a present. The plan is run once the game has created no shader for two seconds, and
// again when shaders came later and entries had been left for want of them.
inline void Device::PsoPlanKick()
{
    PsoPlan& plan = psoPlan; if (!plan.on) return; const int state = plan.state.load(std::memory_order_relaxed); if (state == PsoPlan::kRunning) return;
    const unsigned long long at = psoLiveAt.load(std::memory_order_relaxed); if (!at || GetTickCount64() - at < 2000) return;
    if (state == PsoPlan::kDone && (at == plan.liveAtKick || !plan.notLive.load())) return;
    std::unordered_map<UINT64, PsoPlan::Live> now;
    { std::lock_guard<std::mutex> hold(psoLiveLock); now.reserve(psoLive.size()); for (auto& e : psoLive) now[e.first] = { e.second.bytes.data(), (UINT32)e.second.bytes.size(), e.second.dxil, e.second.dxilSize }; }   // (the bytes stay: an entry of psoLive is never taken out or given other bytes)
    plan.Run(std::move(now), at);
}
inline void Device::PsoAsyncStop()
{
    { std::lock_guard<std::mutex> hold(psoJobLock); psoStop = true; } psoJobWake.notify_all();
    for (auto& t : psoThreads) if (t.joinable()) t.join(); psoThreads.clear();
    for (PsoJob* j : psoJobs) delete j; psoJobs.clear(); psoStop = false;
}
inline void Device::PsoWorker(Device* dev)
{
    for (;;) {
        PsoJob* job;
        { std::unique_lock<std::mutex> l(dev->psoJobLock); dev->psoJobWake.wait(l, [&] { return dev->psoStop || !dev->psoJobs.empty(); }); if (dev->psoStop) return; job = dev->psoJobs.front(); dev->psoJobs.pop_front(); }
        std::unique_ptr<PsoJob> j(job); D3D12_GRAPHICS_PIPELINE_STATE_DESC& p = j->p; D3D12_SHADER_BYTECODE* to[5] = { &p.VS, &p.PS, &p.HS, &p.DS, &p.GS };
        ComPtr<ID3D12PipelineState> made; HRESULT hr = E_FAIL; bool onDxil = false; LARGE_INTEGER t0, t1, f; QueryPerformanceCounter(&t0); QueryPerformanceFrequency(&f);
        for (int originals = j->useDxil ? 0 : 1; originals < 2; ++originals) {
            for (int i = 0; i < 5; ++i) { if (originals) { to[i]->pShaderBytecode = j->orig[i].empty() ? nullptr : j->orig[i].data(); to[i]->BytecodeLength = j->orig[i].size(); } else *to[i] = j->dxil[i]; }
            hr = dev->d12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&made));
            if (SUCCEEDED(hr)) { onDxil = !originals; break; }
            if (IsLoss(hr) || !j->leftOut) break;   // (with a stand-in in place: it stays, as when Direct3D 12 refuses the replacements in the draw)
        }
        QueryPerformanceCounter(&t1); const double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, late = (t1.QuadPart - j->queued.QuadPart) * 1000.0 / f.QuadPart;
        std::lock_guard<std::mutex> hold(dev->psoLock);
        dev->psoPending.erase(j->hash); dev->psoAsyncMs += ms; if (late > dev->psoAsyncLateMs) dev->psoAsyncLateMs = late;
        if (made) {
            ComPtr<ID3D12PipelineState>& slot = dev->pso[j->hash]; if (slot) dev->psoStandIns.push_back(slot); slot = made; ++dev->psoAsyncMade; if (onDxil) ++dev->dxilPipelines;
            if (dev->psoCache.active) { UINT64 stable[2]; StableKey(p, stable); dev->psoCache.Add(stable, made.Get(), &p, nullptr); }
            dev->psoGen.fetch_add(1);
        } else {
            ++dev->psoAsyncFailed; if (j->useDxil) ++dev->dxilFallbacks; if (j->leftOut) dev->pso[j->hash] = nullptr;   // (as a failed creation in the draw: kept, the draws stay out)
            if (dev->psoAsyncFailed <= 16) Log("native: a worker's pipeline state -> 0x%08lx (replacement shaders %d; keys vs %016llx ps %016llx)%s", hr, (int)j->useDxil, j->keys[0], j->keys[1], j->leftOut ? "" : "; the pipeline made from the game's own shaders stays");
        }
        if (ms > 100 && dev->psoSlowSaid++ < 48) Log("native: a worker took %.0f ms to make a pipeline (%s shaders; keys vs %016llx ps %016llx hs %016llx ds %016llx gs %016llx); ready %.0f ms after the draw that asked", ms, onDxil ? "replacement" : "the game's own", j->keys[0], j->keys[1], j->keys[2], j->keys[3], j->keys[4], late);
    }
}
// mask, and a mesh with lit parts (tintHere): a pipeline nobody has made yet comes from a worker thread. Until it is there the mask goes without that
// mesh, and the lit mesh is drawn as if it were not lit: a fight does not begin with a dozen pipelines of 30 ms.
inline ID3D12PipelineState* Context::Pipeline(bool mask)
{
    ID3D12PipelineState* p = MakePipeline(mask); if (!p && !mask && tintHere) { const auto lit = tintHere; tintHere = 0; p = MakePipeline(false); tintHere = lit; } return p;
}
inline ID3D12PipelineState* Context::MakePipeline(bool mask)
{
    psoSkip = false;
    if (dev->psoAsync) { const UINT gen = dev->psoGen.load(std::memory_order_relaxed); if (gen != psoGenSeen) { psoGenSeen = gen; memset(psoRecent, 0, sizeof psoRecent); } }   // a worker replaced a stand-in: the remembered pointers go
    PipelineKey k; memset(&k, 0, sizeof k);
    BlendState* b = blend ? blend : defaultBlend; DepthStencilState* d = depth ? depth : defaultDepth; RasterizerState* r = raster ? raster : defaultRaster;
    k.vs = stage[kVS].shader->id; k.ps = stage[kPS].shader ? stage[kPS].shader->id : 0; k.hs = stage[kHS].shader ? stage[kHS].shader->id : 0; k.ds = stage[kDS].shader ? stage[kDS].shader->id : 0; k.gs = stage[kGS].shader ? stage[kGS].shader->id : 0;
    k.layout = layout ? layout->id : 0; k.blend = b->id; k.depth = d->id; k.raster = r->id; k.sampleMask = sampleMask; k.rtCount = rtCount;
    const ResourceCore* any = nullptr;
    for (UINT i = 0; i < rtCount; ++i) if (rtv[i]) { k.rt[i] = rtv[i]->format; any = rtv[i]->core; }
    if (dsv) { k.dsv = dsv->format; if (!any) any = dsv->core; k.depthOff = (dsv->readOnlyDepth ? 2u : 0u) | (dsv->readOnlyStencil ? 4u : 0u); } else k.depthOff = 1;
    k.samples = any ? any->samples : 1;
    k.topologyType = topology >= D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH : topology == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT :
                     (topology == D3D11_PRIMITIVE_TOPOLOGY_LINELIST || topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP || topology == D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ || topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ) ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    bool strip = topology == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP || topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP || topology == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ || topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ;
    // Depth alone, into the world's depth while something is cut open: with a pixel shader that only drops what is cut
    const bool cutDepthOnly = dev->cut && !stage[kPS].shader && !stage[kGS].shader && dev->cutPixel && CutHere() && d->d12.DepthEnable && d->d12.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL; if (cutDepthOnly) k.depthOff |= 8u;
    if (dev->cutNoSky.load(std::memory_order_relaxed) && stage[kPS].shader && rtCount && rtv[0] && rtv[0]->core == dev->cutColour.load(std::memory_order_relaxed)) switch (stage[kPS].shader->key) {   // Sky_ps_0 to _8: indoors, with the roof open, the sky's dome would stand all round the building
        case 0xf84d0ea20dbfb88aull: case 0xfc060cebf10b2453ull: case 0x79421d577e17d603ull: case 0x204ec7e9e7d05244ull: case 0xa9fd6176460884abull: case 0x01016b38fb66827full: case 0xa5a0e783a7e96cc6ull: case 0x8dc6f0b502c31ae5ull: case 0x04d172f0797885eeull: psoSkip = true; return nullptr; }
    // The g-buffer of a picture that is cut open: the backs of walls are drawn too, as the solid tops of what is hollow in the game (devtools\shaders\cut.py)
    const bool tint = tintHere && stage[kPS].shader && stage[kPS].shader->tint; if (tint) k.depthOff |= 32u;   // parts of this mesh are lit (rhi\classic\tint.hlsli)
    const bool tops = !tint && stage[kPS].shader && stage[kPS].shader->tops && r->d12.CullMode == D3D12_CULL_MODE_BACK && !stage[kVS].shader->skinned && !person && stage[kVS].shader->dxil && !stage[kHS].shader && !stage[kGS].shader && CutHere(); if (tops) k.depthOff |= 16u;
    k.stripCut = strip ? (ibFormat == DXGI_FORMAT_R32_UINT ? 2u : 1u) : 0u;
    if (mask) { k.blend = k.depth = 0; k.rtCount = 0; memset(k.rt, 0, sizeof k.rt); k.dsv = DXGI_FORMAT_D24_UNORM_S8_UINT; k.samples = 1; k.depthOff = 64u; }   // MaskDraw: the game's own shaders, depth and a number only
    UINT64 hash = HashKey(k);
    { static const bool tell = GetEnvironmentVariableA("F4RHI_CUT_LOG", nullptr, 0) > 0; if (tell && dev->cut && CutHere() && d->d12.DepthEnable && d->d12.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL && !(k.depthOff & 2)) { static std::mutex m; static std::unordered_map<UINT64, int> seen; std::lock_guard<std::mutex> l(m); if (seen.size() < 4000 && !seen[hash]++)
        Log("cut log: %s: vs %016llx ps %016llx (replaced %d %d) hs %016llx, %u targets, depth function %d, blend %d", cutDepthOnly ? "depth alone, cut" : !stage[kPS].shader ? "depth alone, NOT CUT" : stage[kPS].shader->dxil ? "colour, replaced" : "colour, NOT REPLACED", stage[kVS].shader->key, stage[kPS].shader ? stage[kPS].shader->key : 0ull, stage[kVS].shader->dxil ? 1 : 0, stage[kPS].shader && stage[kPS].shader->dxil ? 1 : 0, stage[kHS].shader ? stage[kHS].shader->key : 0ull, rtCount, (int)d->d12.DepthFunc, (int)b->d12.RenderTarget[0].BlendEnable); } }   // F4RHI_CUT_LOG=1 (diagnostic): every kind of draw that writes the depth something is cut out of
    { static const bool tell = GetEnvironmentVariableA("F4RHI_CUT_LOG", nullptr, 0) > 0; if (tell && dev->cut && stage[kPS].shader && rtCount) for (UINT i = 0; i < rtCount; ++i) if (rtv[i] && rtv[i]->core == dev->cutColour.load(std::memory_order_relaxed)) { static std::mutex m; static std::unordered_map<UINT64, int> seen; std::lock_guard<std::mutex> l(m); if (seen.size() < 4000 && !seen[hash]++)
        Log("cut log: world colour (slot %u of %u): ps %016llx vs %016llx, blend %d %d %d, depth test %d func %d write %d, stencil %d, topology %d", i, rtCount, stage[kPS].shader->key, stage[kVS].shader->key, (int)b->d12.RenderTarget[i].BlendEnable, (int)b->d12.RenderTarget[i].SrcBlend, (int)b->d12.RenderTarget[i].DestBlend, (int)d->d12.DepthEnable, (int)d->d12.DepthFunc, (int)d->d12.DepthWriteMask, (int)d->d12.StencilEnable, (int)topology); } }   // ... and of draw into the world's picture
    PsoSlot& recent = psoRecent[hash & (kPsoSlots - 1)]; if (recent.hash == hash && recent.pso) return recent.pso;
    hitch::Guard<std::mutex> hold(dev->psoLock, hitch::kLockPso);
    auto it = dev->pso.find(hash); if (it != dev->pso.end()) { recent.hash = hash; recent.pso = it->second.Get(); return recent.pso; }
    if (!dev->psoPending.empty() && dev->psoPending.count(hash)) { psoSkip = true; ++dev->psoLeftOut; return nullptr; }   // F4RHI_PSOASYNC=2: a worker is making it
    if (!hitch::Mine() && hitch::g_state.on) InterlockedIncrement64(&hitch::g_state.otherPso);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {}; p.pRootSignature = dev->rootGraphics.Get();
    // The shaders. Replacement shaders (n11_dxil.h) are used for every stage or for none: Direct3D 12 refuses a pipeline
    // with a DXBC stage and a DXIL stage. `shaders(true)` puts the replacements into the description, `shaders(false)`
    // the bytecode the game gave.
    ShaderCore* const bound[5] = { stage[kVS].shader, cutDepthOnly ? dev->cutPixel : mask ? stage[kPS].shader : tint ? stage[kPS].shader->tint.get() : tops ? stage[kPS].shader->tops.get() : stage[kPS].shader, stage[kHS].shader, stage[kDS].shader, stage[kGS].shader };
    auto shaders = [&](bool dxil) {
        D3D12_SHADER_BYTECODE* to[5] = { &p.VS, &p.PS, &p.HS, &p.DS, &p.GS };
        for (int i = 0; i < 5; ++i) { *to[i] = {}; if (ShaderCore* s = bound[i]) { to[i]->pShaderBytecode = dxil ? s->dxil : s->bytes.data(); to[i]->BytecodeLength = dxil ? s->dxilSize : s->bytes.size(); } }
    };
    // With the GGX lighting replacement on as well (F4RHI_GGX, rhi\lighting\ggx_hook): its pixel and compute shaders are
    // other bytecode than the game's, so the package (keyed by the game's bytecode) has no entry for them, and a pipeline
    // that uses one counts as "a stage has no replacement": it is made from DXBC for every stage. GGX therefore wins for
    // the pipelines it changes, DXIL takes the rest, and no pipeline mixes the two kinds.
    bool useDxil = false;
    if (dev->dxil && !mask) { UINT have = 0, miss = 0; for (ShaderCore* s : bound) if (s) { if (s->dxil) ++have; else ++miss; } useDxil = have && !miss; if (have && miss) { ++dev->dxilPartial; if (g_shaders.log) Log("native: pipeline stays on the original shaders: %u of its stages have no replacement (keys vs %016llx ps %016llx hs %016llx ds %016llx gs %016llx; * marks the missing ones:%s%s%s%s%s)", miss, bound[0] ? bound[0]->key : 0ull, bound[1] ? bound[1]->key : 0ull, bound[2] ? bound[2]->key : 0ull, bound[3] ? bound[3]->key : 0ull, bound[4] ? bound[4]->key : 0ull, bound[0] && !bound[0]->dxil ? " *vs" : "", bound[1] && !bound[1]->dxil ? " *ps" : "", bound[2] && !bound[2]->dxil ? " *hs" : "", bound[3] && !bound[3]->dxil ? " *ds" : "", bound[4] && !bound[4]->dxil ? " *gs" : ""); } }
    shaders(false);
    p.BlendState = b->d12; p.SampleMask = sampleMask; p.RasterizerState = r->d12; p.DepthStencilState = d->d12; if (tops && !mask) p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    if (!dsv) { p.DepthStencilState.DepthEnable = FALSE; p.DepthStencilState.StencilEnable = FALSE; }
    else { if (dsv->readOnlyDepth) p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO; if (!HasStencil(dsv->format)) p.DepthStencilState.StencilEnable = FALSE; else if (dsv->readOnlyStencil) p.DepthStencilState.StencilWriteMask = 0; }
    if (layout) { p.InputLayout.pInputElementDescs = layout->elements.data(); p.InputLayout.NumElements = (UINT)layout->elements.size(); }
    p.IBStripCutValue = k.stripCut == 2 ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF : k.stripCut == 1 ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF : D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
    p.PrimitiveTopologyType = (D3D12_PRIMITIVE_TOPOLOGY_TYPE)k.topologyType; p.NumRenderTargets = rtCount; for (UINT i = 0; i < rtCount; ++i) p.RTVFormats[i] = k.rt[i];
    p.DSVFormat = k.dsv; p.SampleDesc.Count = k.samples ? k.samples : 1;
    if (mask) {
        p.NumRenderTargets = 0; memset(p.RTVFormats, 0, sizeof p.RTVFormats); p.DSVFormat = k.dsv; p.SampleDesc.Count = 1; p.BlendState = defaultBlend->d12; D3D12_DEPTH_STENCIL_DESC& z = p.DepthStencilState; z = {}; z.DepthEnable = TRUE; z.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL; z.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL; z.StencilEnable = TRUE; z.StencilReadMask = z.StencilWriteMask = 0xff;
        z.FrontFace.StencilFailOp = z.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP; z.FrontFace.StencilPassOp = D3D12_STENCIL_OP_REPLACE; z.FrontFace.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS; z.BackFace = z.FrontFace;
    }
    // with a cache file: the driver's stored form of this pipeline, if an earlier run made it
    PipelineCache& cache = dev->psoCache; UINT64 stable[2] = {}; bool stored = false;
    if (useDxil && g_shaders.psoFilter) { StableKey(p, stable); useDxil = g_shaders.PipelineAllowed(stable[0]); }   // F4RHI_DXIL_PSO: by the key of the pipeline as made of the original shaders
    ComPtr<ID3D12PipelineState> made; HRESULT hr = S_OK;
    bool standIn = false;
    if (mask || tint || dev->psoAsync && (useDxil || (dev->psoAsync >= 2 && dsv))) {   // F4RHI_PSOASYNC (above): to a worker, unless the cache file has it (then it is quick, and made here)
        shaders(useDxil); bool known = false;
        if (cache.active) { StableKey(p, stable); auto e = cache.index.find(stable[0]); known = (e != cache.index.end() && e->second.check == stable[1]) || cache.SpecReady(stable) || dev->psoPlan.Has(stable); }   // (F4RHI_PSOSPEC: or one made on speculation; F4RHI_PSOPLAN: or one the plan's store has)
        if (!known) {
            cache.SpecMiss(p, stable); { const UINT64 names[5] = { bound[0]->key, bound[1] ? bound[1]->key : 0ull, bound[2] ? bound[2]->key : 0ull, bound[3] ? bound[3]->key : 0ull, bound[4] ? bound[4]->key : 0ull }; dev->psoPlan.Miss(p, names, stable); }
            const bool leftOut = mask || tint || (dev->psoAsync >= 2 && dsv != nullptr);
            if (dev->psoThreads.empty()) for (int i = 0; i < 2; ++i) dev->psoThreads.emplace_back(Device::PsoWorker, dev);   // F4RHI_PSOASYNC is off: these two only for mask and lit parts
            Device::PsoJob* j = new Device::PsoJob; j->hash = hash; j->p = p; j->useDxil = useDxil; j->leftOut = leftOut; QueryPerformanceCounter(&j->queued);
            if (layout) { j->elements = layout->elements; j->names.reserve(j->elements.size()); for (auto& el : j->elements) { j->names.emplace_back(el.SemanticName ? el.SemanticName : ""); } for (size_t i = 0; i < j->elements.size(); ++i) j->elements[i].SemanticName = j->names[i].c_str(); j->p.InputLayout.pInputElementDescs = j->elements.data(); }
            for (int i = 0; i < 5; ++i) if (ShaderCore* s = bound[i]) { j->keys[i] = s->key; if (useDxil) { j->dxil[i].pShaderBytecode = s->dxil; j->dxil[i].BytecodeLength = s->dxilSize; } if (!useDxil || leftOut) j->orig[i] = s->bytes; }
            j->p.CachedPSO = {};
            if (leftOut) dev->psoPending[hash] = 1; else { standIn = true; ++dev->psoStoodIn; }
            { std::lock_guard<std::mutex> q(dev->psoJobLock); dev->psoJobs.push_back(j); } dev->psoJobWake.notify_one();
            if (leftOut) { psoSkip = true; ++dev->psoLeftOut; return nullptr; }
            useDxil = false;   // this draw, and the ones until the worker is done: from the game's own shaders
        }
    }
    std::vector<unsigned char> planBlob; bool planned = false;
    for (int originals = useDxil ? 0 : 1; originals < 2; ++originals) {   // with the replacements first; if Direct3D 12 refuses that, with the originals
        shaders(!originals); if (originals) p.RasterizerState = r->d12; p.CachedPSO = {}; stored = false; planned = false;
        if (cache.active) {
            StableKey(p, stable);   // (of the bytes in the description: a pipeline on DXIL and the same one on the originals are two records)
            if (ComPtr<ID3D12PipelineState> ahead = cache.TakeAhead(stable)) { if (!originals) ++dev->dxilPipelines; dev->pso[hash] = ahead; recent.hash = hash; recent.pso = ahead.Get(); return recent.pso; }   // created by the cache's threads after the file was read
            if (ComPtr<ID3D12PipelineState> guessed = cache.TakeSpec(stable)) { cache.Add(stable, guessed.Get(), &p, nullptr); if (!originals) ++dev->dxilPipelines; dev->pso[hash] = guessed; recent.hash = hash; recent.pso = guessed.Get(); return recent.pso; }   // hitch: F4RHI_PSOSPEC, created on speculation; now it goes to the file
            if (ComPtr<ID3D12PipelineState> kept = dev->psoPlan.TakeReady(stable)) { cache.Add(stable, kept.Get(), &p, nullptr); if (!originals) ++dev->dxilPipelines; dev->pso[hash] = kept; recent.hash = hash; recent.pso = kept.Get(); return recent.pso; }   // F4RHI_PSOPLAN: one of those the driver is slow with, held since the plan ran
            stored = cache.Find(stable, &p.CachedPSO);
            if (!stored && (planned = dev->psoPlan.Take(stable, planBlob)) == true) { p.CachedPSO.pCachedBlob = planBlob.data(); p.CachedPSO.CachedBlobSizeInBytes = planBlob.size(); }   // F4RHI_PSOPLAN: compiled from the plan, kept in its stored form
            if (!stored && !planned && !standIn) { cache.SpecMiss(p, stable); const UINT64 names[5] = { bound[0]->key, bound[1] ? bound[1]->key : 0ull, bound[2] ? bound[2]->key : 0ull, bound[3] ? bound[3]->key : 0ull, bound[4] ? bound[4]->key : 0ull }; dev->psoPlan.Miss(p, names, stable); }
        }
        LARGE_INTEGER t0, t1, f; QueryPerformanceCounter(&t0);
        { hitch::Scope hs(stored || planned ? hitch::kPsoBlob : originals ? hitch::kPsoCold : hitch::kPsoDxil);
        hr = dev->d12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&made));
        if (stored && FAILED(hr) && !IsLoss(hr) /* hitch-s1d: a lost device is not a bad file */) { cache.Reject(hr); stored = false; p.CachedPSO = {}; hr = dev->d12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&made)); }
        else if (planned && FAILED(hr) && !IsLoss(hr)) { dev->psoPlan.Refused(hr); planned = false; p.CachedPSO = {}; hr = dev->d12->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&made)); } }
        QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f); const double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart; dev->psoMs += ms; ++dev->psoCreated;
        if (planned) { ++dev->psoPlan.hits; dev->psoPlan.hitMs += ms; }
        if (ms > (stored || planned ? 5 : 20) && dev->psoSlowSaid++ < 48) Log("native: a pipeline took %.0f ms to create in a draw (%s%s; keys vs %016llx ps %016llx hs %016llx ds %016llx gs %016llx; %u targets format %d, depth format %d)", ms, originals ? "the game's own shaders" : "replacement shaders", stored ? ", from the cache file's stored form" : planned ? ", from the plan's stored form" : standIn ? ", standing in while a worker makes the replacement pipeline" : "", bound[0]->key, bound[1] ? bound[1]->key : 0ull, bound[2] ? bound[2]->key : 0ull, bound[3] ? bound[3]->key : 0ull, bound[4] ? bound[4]->key : 0ull, rtCount, (int)k.rt[0], (int)k.dsv);
        if (stored) { ++cache.loaded; cache.loadedMs += ms; } else if (cache.active && SUCCEEDED(hr) && !standIn) cache.Add(stable, made.Get(), &p, nullptr);   // (a stand-in is not stored: the file is to hold the pipeline the worker makes)
        if (SUCCEEDED(hr) && !originals) ++dev->dxilPipelines;
        if (SUCCEEDED(hr) || originals || IsLoss(hr)) break;
        ++dev->dxilFallbacks; --dev->psoCreated;   // (once per pipeline: the result, whichever it is, is kept under `hash`)
        if (dev->dxilFallbacks <= 32) Log("native: pipeline state with replacement shaders -> 0x%08lx; made from the original shaders instead (keys vs %016llx ps %016llx hs %016llx ds %016llx gs %016llx, layout %u, %u targets format %d, depth format %d)", hr, bound[0]->key, bound[1] ? bound[1]->key : 0ull, bound[2] ? bound[2]->key : 0ull, bound[3] ? bound[3]->key : 0ull, bound[4] ? bound[4]->key : 0ull, k.layout, rtCount, (int)k.rt[0], (int)k.dsv);
    }
    if (IsLoss(hr)) ReportLoss(dev, "pipeline creation");
    if (FAILED(hr)) { static int said = 0; if (said++ < 4) Log("native: pipeline state -> 0x%08lx (vs %u ps %u hs %u ds %u layout %u, %u targets format %d, depth format %d, samples %u, topology type %u)", hr, k.vs, k.ps, k.hs, k.ds, k.layout, rtCount, (int)k.rt[0], (int)k.dsv, k.samples, k.topologyType); }
    if (standIn) { auto done = dev->pso.find(hash); if (done != dev->pso.end() && done->second) { recent.hash = hash; recent.pso = done->second.Get(); return recent.pso; } }   // (never: the worker publishes under this lock; kept for the case the lock ever moves)
    dev->pso[hash] = made; recent.hash = hash; recent.pso = made.Get(); return made.Get();
}

// One shader stage's constant buffers, resource views and samplers. rootBase: the stage's first root parameter (its three
// tables). This part runs for every draw and is kept small; the tables are written by the two functions after it.
inline void Context::BindStage(Stage s, UINT rootBase)
{
    StageState& st = stage[s]; if (!st.shader) return;
    const ShaderInfo& in = st.shader->info; ID3D12GraphicsCommandList* list = rec->list.Get();
    // Constant buffers. Each register the shader uses is given its buffer's address again when that is not the address
    // the list has: after a new binding, and after new contents (a renamed buffer's memory moves at every
    // Map(WRITE_DISCARD), which the game does before nearly every draw). Root registers (kRootCbMask) cost one call
    // each; a change to any other register writes the stage's table again.
    if (st.dirtyCb) { for (auto& a : st.cbAddr) a = ~0ull; st.dirtyCb = false; }
    const UINT rootMask = (s == kVS || s == kPS) ? kRootCbMask : 0u; bool table = false;
    for (UINT m = in.cbMask; m; m &= m - 1) {
        unsigned long i; _BitScanForward(&i, m); Buffer* b = st.cb[i]; const D3D12_GPU_VIRTUAL_ADDRESS a = b ? AddressOf(b) : i == kTuneSlot && s == kPS ? dev->tune.gpu : dev->zeros.gpu;   // nothing bound: zeros (b11 of a pixel shader: the module's own constants, N11_SetTuning)
        if (b && b->kind == Buffer::kGpu) RequireAll(&b->core.r, kBufferRead);
        if (b && in.cbRows[i] > RowsOf(b)) {   // the buffer is smaller than the shader declares: Direct3D 11 reads zeros past its end, and an address alone would read whatever follows it
            if (rootMask >> i & 1) { const D3D12_GPU_VIRTUAL_ADDRESS padded = PaddedConstants(b, in.cbRows[i]); st.cbAddr[i] = padded; list->SetGraphicsRootConstantBufferView(kRootCbBase + (s == kPS ? kRootCbPerStage : 0) + RootCbSlot(i), padded); }   // (cbAddr: what the list has; this branch never compares it, and a chunk of draw packets starts from it: GeoSnapshot)
            else table = true;
            continue;
        }
        if (a == st.cbAddr[i]) continue;
        if (rootMask >> i & 1) { st.cbAddr[i] = a; list->SetGraphicsRootConstantBufferView(kRootCbBase + (s == kPS ? kRootCbPerStage : 0) + RootCbSlot(i), a); }
        else table = true;
    }
    if (table) BindCbTable(s, rootBase);
    if (st.dirtySrv || st.dirtySampler) BindTables(s, rootBase);
}
// The stage's constant-buffer table: the registers that are not root descriptors, up to the highest one the shader uses.
__declspec(noinline) inline void Context::BindCbTable(Stage s, UINT rootBase)
{
    StageState& st = stage[s]; const ShaderInfo& in = st.shader->info; ID3D12GraphicsCommandList* list = rec->list.Get();
    D3D12_CPU_DESCRIPTOR_HANDLE cpu; D3D12_GPU_DESCRIPTOR_HANDLE gpu; const UINT step = dev->visible.step, rootMask = (s == kVS || s == kPS) ? kRootCbMask : 0u;
    const UINT first = rootMask ? kTableCbFirst : 0, end = rootMask ? kTableCbFirst + kTableCbCount : kCbSlots; unsigned long top; _BitScanReverse(&top, in.cbMask & ~rootMask); const UINT count = top + 1 - first;
    AllocVisible(count, &cpu, &gpu);
    for (UINT k = 0; k < count; ++k) {
        const UINT i = first + k; D3D12_CONSTANT_BUFFER_VIEW_DESC d; Buffer* b = st.cb[i];
        const UINT rows = in.cbRows[i] > 4096 ? 4096 : in.cbRows[i]; bool padded = false;
        if (b && (in.cbMask >> i & 1)) {
            if (rows > RowsOf(b)) { d.BufferLocation = PaddedConstants(b, rows); d.SizeInBytes = (UINT)AlignUp(rows * 16, 256); padded = true; }   // (see BindStage)
            else { d.BufferLocation = AddressOf(b); d.SizeInBytes = (UINT)AlignUp(b->kind == Buffer::kGpu && rows * 16 > b->desc.ByteWidth ? rows * 16 : b->desc.ByteWidth, 256); }   // kGpu: the resource has zeros after the contents, up to 64 KB
        }
        else { d.BufferLocation = dev->zeros.gpu; d.SizeInBytes = 65536; }
        st.cbAddr[i] = padded ? ~0ull : d.BufferLocation; D3D12_CPU_DESCRIPTOR_HANDLE at = { cpu.ptr + (SIZE_T)k * step }; dev->d12->CreateConstantBufferView(&d, at);
    }
    st.cbTableGpu = gpu.ptr;
    for (UINT i = first + count; i < end; ++i) st.cbAddr[i] = ~0ull;   // not in this table
    if (s == kCS) list->SetComputeRootDescriptorTable(rootBase, gpu); else list->SetGraphicsRootDescriptorTable(rootBase, gpu);
}
// The stage's resource-view table and sampler table, each when its bindings (or the shader, or the targets) changed.
__declspec(noinline) inline void Context::BindTables(Stage s, UINT rootBase)
{
    StageState& st = stage[s]; const ShaderInfo& in = st.shader->info; ID3D12GraphicsCommandList* list = rec->list.Get(); const bool compute = s == kCS;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu; D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    if (st.dirtySrv && in.srvCount) {
        AllocVisible(in.srvCount, &cpu, &gpu);
        D3D12_CPU_DESCRIPTOR_HANDLE src[kSrvSlots];
        for (UINT i = 0; i < in.srvCount; ++i) {
            ShaderResourceView* v = (in.srvMask >> i & 1) ? st.srv[i] : nullptr; bool use = v != nullptr;
            if (use && !compute && HazardWithOutputs(v)) use = false;
            if (use && compute && WrittenByDispatch(v)) use = false;
            src[i] = use ? v->handle : dev->nullSrv[in.srvDim[i] < 12 ? in.srvDim[i] : D3D12_SRV_DIMENSION_TEXTURE2D];
        }
        dev->d12->CopyDescriptors(1, &cpu, &in.srvCount, in.srvCount, src, nullptr, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        if (compute) list->SetComputeRootDescriptorTable(rootBase + 1, gpu); else list->SetGraphicsRootDescriptorTable(rootBase + 1, gpu);
        st.srvTableGpu = gpu.ptr;
    }
    st.dirtySrv = false;
    if (st.dirtySampler && in.samplerCount) {
        D3D12_CPU_DESCRIPTOR_HANDLE h[kSamplerSlots]; SamplerState* which[kSamplerSlots];
        UINT64 key = in.samplerCount;
        for (UINT i = 0; i < in.samplerCount; ++i) { which[i] = st.sampler[i] ? st.sampler[i] : defaultSampler; h[i] = which[i]->handle; key = (key ^ which[i]->id) * 0xff51afd7ed558ccdull; key ^= key >> 32; }
        SamplerSlot& recent = samplerRecent[key & (kSamplerSlots2 - 1)]; D3D12_GPU_DESCRIPTOR_HANDLE g;
        if (recent.hash == key && recent.gpu && recent.gen == dev->samplerGen) g.ptr = recent.gpu;
        else { const UINT gen = dev->samplerGen; g = dev->SamplerTable(which, in.samplerCount, h); recent.hash = key; recent.gpu = g.ptr; recent.gen = gen; }   // gen read first: if the heap changes meanwhile the entry is just not found again
        if (dev->samplerGen != rec->samplerGen) {   // the sampler heap filled up and a new one was started: every table has to be set again
            rec->samplerGen = dev->samplerGen; ID3D12DescriptorHeap* heaps[2] = { dev->visible.heap.Get(), dev->samplerHeap.Get() }; list->SetDescriptorHeaps(2, heaps);
            for (auto& x : stage) x.dirtyCb = x.dirtySrv = x.dirtySampler = true; dirtyUav = dirtyOmUav = true; rebind = true; return;
        }
        if (compute) list->SetComputeRootDescriptorTable(rootBase + (compute ? 3 : 2), g); else list->SetGraphicsRootDescriptorTable(rootBase + 2, g);
        st.samplerTableGpu = g.ptr;
    }
    st.dirtySampler = false;
}

// A constant buffer smaller than the shader's declaration (rows of 16 bytes): its contents with zeros after them, in
// upload memory of the open list. Made again for every draw that binds it so (the buffer's contents may have changed);
// the game is not known to do this, and the log says so once if it does.
__declspec(noinline) inline D3D12_GPU_VIRTUAL_ADDRESS Context::PaddedConstants(Buffer* b, UINT rows)
{
    { static std::atomic<bool> said{ false }; if (!said.exchange(true)) Log("native: a constant buffer of %u bytes is bound where the shader declares %u: a copy with zeros after it is bound instead, made at every such draw (said once)", b->desc.ByteWidth, rows * 16); }
    if (rows > 4096) rows = 4096; const UINT bytes = rows * 16, have = b->desc.ByteWidth < bytes ? b->desc.ByteWidth : bytes;
    // The same contents padded to the same length earlier in this list: that copy (a renamed buffer, the usual kind, gets
    // new memory with every Map(WRITE_DISCARD), so the same address means the same contents).
    const Chunk& from = ChunkOf(b); PadEntry* e = b->kind == Buffer::kRenamed && from.gpu ? &padCache[(from.gpu >> 6 ^ rows) & 15] : nullptr;
    if (e && e->src == from.gpu && e->rows == rows && e->recId == rec->id) { g_paddedHits.fetch_add(1, std::memory_order_relaxed); return e->gpu; }
    g_paddedCopies.fetch_add(1, std::memory_order_relaxed); g_paddedBytes.fetch_add(bytes, std::memory_order_relaxed); Chunk c = TakeChunk(UploadPool::ClassFor(bytes), bytes); if (!c) return dev->zeros.gpu;
    memcpy(c.cpu, from.cpu, have); memset(c.cpu + have, 0, bytes - have); rec->retired.push_back(c);
    if (b->kind == Buffer::kRenamed && rows > b->padRows) { b->padRows = rows; b->padClass = UploadPool::ClassFor(bytes); }   // its next Map(WRITE_DISCARD) on the immediate context gets memory this long: this copy reads the contents back from upload memory, which is slow (0.45 ms a frame for 57 such draws in the game)
    if (e) { e->src = from.gpu; e->rows = rows; e->recId = rec->id; e->gpu = c.gpu; }
    return c.gpu;
}

// The vertex buffer views, from the Direct3D 11 state.
inline void Context::EmitVertexBuffers(ID3D12GraphicsCommandList* list)
{
    if (vbEnd > kVbSlots) vbEnd = kVbSlots; while (vbEnd && !vb[vbEnd - 1]) --vbEnd;
    D3D12_VERTEX_BUFFER_VIEW v[kVbSlots]; const UINT n = vbEnd;
    for (UINT i = 0; i < n; ++i) {
        if (vb[i]) { v[i].BufferLocation = AddressOf(vb[i]) + vbOffset[i]; v[i].SizeInBytes = vb[i]->desc.ByteWidth > vbOffset[i] ? vb[i]->desc.ByteWidth - vbOffset[i] : 0; v[i].StrideInBytes = vbStride[i]; }
        else { v[i].BufferLocation = 0; v[i].SizeInBytes = 0; v[i].StrideInBytes = 0; }
    }
    if (n) list->IASetVertexBuffers(0, n, v);
    dirtyVb = false;
}
// Topology, viewports, scissor rectangles, blend factor and stencil reference, each when it changed.
inline void Context::EmitDynamicState(ID3D12GraphicsCommandList* list)
{
    if (dirtyTopology) { list->IASetPrimitiveTopology((D3D12_PRIMITIVE_TOPOLOGY)topology); dirtyTopology = false; }
    if (dirtyViewport) { if (viewportCount) list->RSSetViewports(viewportCount, reinterpret_cast<const D3D12_VIEWPORT*>(viewports)); dirtyViewport = false; dirtyScissor = true; }
    if (dirtyScissor) {
        RasterizerState* r = raster ? raster : defaultRaster; D3D12_RECT rc[4]; UINT n = viewportCount ? viewportCount : 1;
        for (UINT i = 0; i < n; ++i) { if (r->desc.ScissorEnable && i < scissorCount) rc[i] = scissors[i]; else { rc[i].left = rc[i].top = 0; rc[i].right = rc[i].bottom = 16384; } }
        list->RSSetScissorRects(n, rc); dirtyScissor = false;
    }
    if (dirtyBlendFactor) { list->OMSetBlendFactor(blendFactor); dirtyBlendFactor = false; }
    if (dirtyStencilRef) { list->OMSetStencilRef(stencilRef); dirtyStencilRef = false; }
}
// Whether the draw that comes hangs on somebody. Another answer than the last draw's: other constants, and the backs of walls as solid tops are not for them, so the pipeline is looked up again.
inline void Context::Person(const F4GeoDraw* p)
{
    const ShaderCore* v = stage[kVS].shader; const int who = v && !v->skinned && !deferred && dev->personsOn.load(std::memory_order_relaxed) && CutHere() ? dev->personFor(p, stage[kPS].shader ? 0 : 1) : 0; const bool now = who != 0; personState = (UINT)who >> 1;
    if (now != person) { person = now; dirtyPipeline = true; }
}
// The state of the person this draw belongs to, whether it has bones or hangs on them (is: it belongs to one)
inline UINT Context::PersonOf(const F4GeoDraw* p, bool* is)
{
    const ShaderCore* v = stage[kVS].shader; if (person || !v || !v->skinned || deferred || !dev->personsOn.load(std::memory_order_relaxed)) { *is = person; return person ? personState : 0; }
    const int who = dev->personFor(p, stage[kPS].shader ? 0 : 1); *is = who != 0; return (UINT)who >> 1;
}
inline bool Context::PrepareDraw(bool indexed, bool packets)
{
    Note("draw", statDraws); CheckAlive(dev, "start of a draw"); hitch::Scope hs(hitch::kDraw);
    if (!stage[kVS].shader || topology == D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED) return false;
    if (FAILED(Open())) return false;
    if (!maskItems.empty() && dirtyTargets && !CutHere()) MaskReplay();   // the world's g-buffer is left
    ID3D12GraphicsCommandList* list = rec->list.Get();
    if (!graphicsRootSet) { list->SetGraphicsRootSignature(dev->rootGraphics.Get()); graphicsRootSet = true; extraSeen = 0; cutSeen = 0; objSeen = 0; if (dev->objects) list->SetGraphicsRoot32BitConstant(kRootObj, 0, 0); for (auto& s : stage) s.dirtyCb = s.dirtySrv = s.dirtySampler = true; }
    if (dev->cut && dev->cutRefresh && !deferred && dev->cutStale.load(std::memory_order_relaxed) && CutHere()) { dev->cutStale.store(false, std::memory_order_relaxed); dev->cutRefresh(); }   // (first: it may give the space-1 parameters too)
    if (dev->extras) { const UINT gen = dev->extraGen.load(std::memory_order_relaxed); if (extraSeen != gen) { extraSeen = gen; D3D12_GPU_VIRTUAL_ADDRESS a[3]; dev->Extras(a); dev->SetExtras(list, a); } }   // the space-1 parameters (N11_SetExtra): on every list, and again when they change
    if (dev->cut) {
        if (!packets) Person(nullptr);
        const D3D12_GPU_VIRTUAL_ADDRESS a = CutAddress(); if (a != cutSeen) { cutSeen = a; list->SetGraphicsRootConstantBufferView(kRootCut, a); dirtyPipeline = true; } }   // what is cut open: only in the world's own picture (another pipeline for depth-only draws, so that one is looked up again)
    if (dev->tintOn.load(std::memory_order_relaxed) || tintHere) {
        const D3D12_GPU_VIRTUAL_ADDRESS a = indexed && !packets && ib && dev->tintFor && dev->tintOn.load(std::memory_order_relaxed) && stage[kPS].shader && stage[kPS].shader->tint && CutHere() ? dev->tintFor(static_cast<ID3D11Buffer*>(ib), ibOffset + (UINT64)drawStart * (ibFormat == DXGI_FORMAT_R32_UINT ? 4 : 2)) : 0;
        if (!a != !tintHere) dirtyPipeline = true; tintHere = a; if (a) list->SetGraphicsRootConstantBufferView(kRootTint, a);
    }
    if (stage[kPS].shader && stage[kPS].shader->exposes && dev->onExposure && !deferred) dev->onExposure();
    static const Stage order[5] = { kVS, kPS, kHS, kDS, kGS };
    {
        // Every resource this draw touches, in the state it needs. All of them when a resource has changed state since
        // the last draw (dirtyStates: it may be one bound here); otherwise only those whose binding changed.
        const bool all = dirtyStates;
        if (all || dirtyTargets) {
            for (UINT i = 0; i < rtCount; ++i) if (rtv[i]) Require(&rtv[i]->core->r, rtv[i]->range, rtv[i]->core, D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (dsv) {
                ViewRange p = dsv->range; p.all = dsv->range.all && dsv->core->planes == 1; p.plane0 = 0; p.planeCount = 1;
                Require(&dsv->core->r, p, dsv->core, dsv->readOnlyDepth ? ReadStateOf(dsv->core) : D3D12_RESOURCE_STATE_DEPTH_WRITE);
                if (dsv->core->planes > 1) { p.plane0 = 1; Require(&dsv->core->r, p, dsv->core, dsv->readOnlyStencil ? ReadStateOf(dsv->core) : D3D12_RESOURCE_STATE_DEPTH_WRITE); }
            }
        }
        for (Stage s : order) {
            StageState& st = stage[s]; if (!st.shader) continue;
            if (all || dirtyTargets || st.dirtySrv) {   // new targets: which views collide with them has changed
                UINT64 m = st.shader->info.srvMask;
                for (UINT i = 0; m; ++i, m >>= 1) if ((m & 1) && st.srv[i] && !HazardWithOutputs(st.srv[i])) Require(&st.srv[i]->core->r, st.srv[i]->range, st.srv[i]->core, ReadStateOf(st.srv[i]->core));
            }

        }
        if (all || dirtyVb) for (UINT i = 0; i < vbEnd && i < kVbSlots; ++i) if (vb[i] && vb[i]->kind == Buffer::kGpu) RequireAll(&vb[i]->core.r, kBufferRead);
        if ((all || dirtyIb) && ib && ib->kind == Buffer::kGpu) RequireAll(&ib->core.r, kBufferRead);
        dirtyStates = false;
    }
    if (omUavCount) OutputUavStates();
    if (dirtyTargets) { BindTargets(); dirtyTargets = false; }
    if (!packets) {   // (a run of packets finds its pipeline at each packet: the layout and states the run starts from need not go together)
        if (dirtyPipeline || !currentPso) {
            ID3D12PipelineState* p = Pipeline(); dirtyPipeline = false;
            if (p != currentPso) { currentPso = p; if (p) list->SetPipelineState(p); }
        }
        if (!currentPso) return false;
    }
    BindStage(kVS, 0); if (stage[kPS].shader) BindStage(kPS, 3); if (stage[kHS].shader) BindStage(kHS, 6); if (stage[kDS].shader) BindStage(kDS, 9); if (stage[kGS].shader) BindStage(kGS, 12);
    if (rebind) { rebind = false; BindStage(kVS, 0); BindStage(kPS, 3); BindStage(kHS, 6); BindStage(kDS, 9); BindStage(kGS, 12); }
    if (dirtyOmUav) BindOutputUavs();
    if (dirtyVb) EmitVertexBuffers(list);
    if (indexed && dirtyIb) {
        if (!ib) return false;
        D3D12_INDEX_BUFFER_VIEW v; v.BufferLocation = AddressOf(ib) + ibOffset; v.SizeInBytes = ib->desc.ByteWidth > ibOffset ? ib->desc.ByteWidth - ibOffset : 0; v.Format = ibFormat; list->IASetIndexBuffer(&v);
        dirtyIb = false;
    }
    if (indexed && !ib) return false;
    EmitDynamicState(list);
    if (!packets) { ++rec->draws; ++statDraws; }
    CheckAlive(dev, "end of draw preparation");
    return true;
}

// What a draw (or the draws of a packet) into the world's picture is made of when what is cut open goes by placed objects: false: draw as ever, with *state; true: in the pieces of
// objPieces instead. People and creatures never go: for what has bones and stays, the map of heights answers as before; what has bones and is a thing (a flag, a machine) goes with what it hangs on.
inline bool Context::ObjPieces(const F4GeoDraw* p, bool indexed, UINT draws, const UINT* starts, const UINT* counts, const void* b2, UINT b2Bytes, UINT* state)
{
    *state = 0; objPieces.clear(); const ShaderCore* v = stage[kVS].shader; const ShaderCore* pixel = stage[kPS].shader; const D3D12_DEPTH_STENCIL_DESC& ds = (depth ? depth : defaultDepth)->d12;
    { bool somebody; const UINT s = PersonOf(p, &somebody); if (somebody) { *state = s; return false; } }   // a body, and what hangs on it, is nobody's object: whole, or not in the picture (persons.inl)
    const auto miss = [&](const void* k, int why) { if (const auto f = dev->objMiss.load(std::memory_order_relaxed)) f(p, k, why, draws, starts, counts); return false; };
    if (pixel ? !pixel->asks : !ds.DepthEnable || ds.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ALL) return pixel ? miss(nullptr, 1) : false;   // the lights are drawn with this depth bound too: the sun is nobody's object
    if (!dev->objFor) return false; if (stage[kGS].shader || topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return miss(nullptr, 2);
    const void* key = nullptr; UINT64 byte = 0; const UINT* at = nullptr;
    if (indexed) { if (!ib) return miss(nullptr, 3); key = static_cast<ID3D11Buffer*>(ib); byte = ibOffset; }
    else {
        if (v->pullRow < 0 || !b2 || b2Bytes < (UINT)(v->pullRow + 1) * 16) return miss(nullptr, 3); at = static_cast<const UINT*>(b2) + v->pullRow * 4 + 2; void* view = nullptr; bool named = false;
        if (p) { for (UINT i = 0; i < p->resCount; ++i) if (p->res[i].stage == 0 && p->res[i].slot == (UINT)v->pullSlot) { view = p->res[i].srv; named = true; } if (!named) view = static_cast<ID3D11ShaderResourceView*>(geo.raw[0][v->pullSlot]); } else view = static_cast<ID3D11ShaderResourceView*>(stage[kVS].srv[v->pullSlot]);
        key = view; if (!key) return miss(nullptr, 3);
    }
    bool split = false; UINT first = 0; bool any = false; const auto known = [v](UINT s) { return v->skinned && !(s & 255) ? 0u : s; };   // the lowest eight bits: how much of it is gone
    for (UINT i = 0; i < draws; ++i) {
        if (!counts[i]) continue; const N11ObjPart* q = nullptr; UINT s = 0; const UINT start = starts ? starts[i] : 0, n = dev->objFor(p, key, byte, static_cast<const float*>(b2), at, indexed ? start : 0, counts[i], &q, &s); s = known(s);
        if (v->skinned) { auto& c = dev->objBones[p ? 0 : 1][v->info.cbMask >> 10 & 1]; c[0].fetch_add(1, std::memory_order_relaxed); if (n || (s & 255)) c[1].fetch_add(1, std::memory_order_relaxed); }
        if (!n) { if (any && s != first) split = true; if (!any) first = s; any = true; objPieces.push_back({ i, 0, counts[i], s }); }
        else { split = true; any = true; for (UINT k = 0; k < n; ++k) if (q[k].count) objPieces.push_back({ i, q[k].first, q[k].count, known(q[k].state) }); }
    }
    if (split && objPieces.size() > 1500) { split = false; first = 0; miss(key, 4); }   // (more than a chunk of packets holds: such a mesh is left to the map)
    *state = split ? 0 : first; return split;
}
// The vertex constants of a draw once more, with another first index: a piece of a mesh whose vertex shader fetches its indices itself.
inline D3D12_GPU_VIRTUAL_ADDRESS Context::ObjConstants(const void* b2, UINT bytes, UINT first)
{
    D3D12_GPU_VIRTUAL_ADDRESS a = 0; const ShaderCore* v = stage[kVS].shader; unsigned char* c = GeoConstants(b2, bytes, v->info.cbRows[2] * 16, &a); if (c) reinterpret_cast<UINT*>(c)[v->pullRow * 4 + 2] = static_cast<const UINT*>(b2)[v->pullRow * 4 + 2] + first; return c ? a : 0;
}
// Out of write-combined memory: a line at a time (SSE 4.1), a tenth of what plain reads take
inline void FromUpload(void* to, const void* from, UINT bytes)
{
    static const bool fast = [] { int r[4]; __cpuid(r, 1); return (r[2] >> 19 & 1) != 0; }(); if (!fast || ((UINT64)from & 15) || (bytes & 15)) { memcpy(to, from, bytes); return; } _mm_mfence(); for (UINT i = 0; i < bytes; i += 16) _mm_store_si128(reinterpret_cast<__m128i*>(static_cast<char*>(to) + i), _mm_stream_load_si128(reinterpret_cast<__m128i*>(const_cast<char*>(static_cast<const char*>(from)) + i)));
}
// A plain call (Draw, DrawIndexed), after PrepareDraw. True: it has been drawn, in pieces.
inline bool Context::ObjDirect(bool indexed, UINT count, UINT start, INT base)
{
    ID3D12GraphicsCommandList* list = rec->list.Get(); if (!ObjOn()) { ObjState(0, list); return false; }
    const Buffer* b = stage[kVS].cb[2]; const void* b2 = b && b->kind == Buffer::kRenamed ? ChunkOf(const_cast<Buffer*>(b)).cpu : nullptr; const UINT bytes = b2 ? b->desc.ByteWidth : 0; UINT state;   // (upload memory: slow to read, so the callee reads little of it)
    if (!ObjPieces(nullptr, indexed, 1, &start, &count, b2, bytes, &state)) { ObjState(state, list); return false; }
    alignas(16) unsigned char copy[1024]; const UINT have = bytes < sizeof copy ? bytes : (UINT)sizeof copy; if (!indexed) FromUpload(copy, b2, have);
    for (const ObjPiece& x : objPieces) { ObjState(x.state, list); if (indexed) { list->DrawIndexedInstanced(x.count, 1, start + x.first, base, 0); continue; } const D3D12_GPU_VIRTUAL_ADDRESS a = ObjConstants(copy, have, x.first); if (!a) continue; list->SetGraphicsRootConstantBufferView(kRootCbBase + 2, a); list->DrawInstanced(x.count, 1, 0, 0); }
    if (!indexed) list->SetGraphicsRootConstantBufferView(kRootCbBase + 2, stage[kVS].cbAddr[2]); rec->draws += objPieces.size(); return true;
}

// The draw just made, once more: into the mask an outline is drawn from. What the list has for it is written down; MaskReplay makes it. Not
// while the pipeline is not there yet (a worker makes it).
inline void Context::MaskDraw(UINT count, UINT start, INT base, const void* bones, const void* world)
{
    if (deferred || !ib || !stage[kPS].shader || !stage[kPS].shader->tint || stage[kHS].shader || stage[kGS].shader || !dev->maskView || !CutHere() || !currentPso) return;
    if (!bones && !world) { const StageState& v = stage[kVS]; if (v.shader->skinned && v.cb[10]) bones = ChunkOf(v.cb[10]).cpu; else if (v.cb[2]) world = ChunkOf(v.cb[2]).cpu; }   // an ordinary call: from the buffers
    UINT ref = 0; float at[4]; if (!dev->maskFor(static_cast<ID3D11Buffer*>(ib), ibOffset + (UINT64)start * (ibFormat == DXGI_FORMAT_R32_UINT ? 4 : 2), static_cast<const float*>(bones), static_cast<const float*>(world), &ref, at)) return;
    const bool skip = psoSkip; ID3D12PipelineState* p = Pipeline(true); psoSkip = skip; if (!p) return;
    if (maskRec != rec->id) { maskItems.clear(); maskRec = rec->id; } if (maskItems.size() >= 1024) return; maskItems.emplace_back(); MaskItem& m = maskItems.back(); m = {}; m.pso = p; m.ref = ref; m.count = count; m.start = start; m.base = base; m.topology = (UINT)topology; m.samplerGen = rec->samplerGen;
    for (UINT s = 0; s < 2; ++s) { const StageState& st = stage[s ? kPS : kVS]; const ShaderInfo& in = st.shader->info;
        for (UINT b = in.cbMask & kRootCbMask; b; b &= b - 1) { unsigned long i; _BitScanForward(&i, b); const UINT slot = RootCbSlot(i); m.cb[s][slot] = st.cbAddr[i] != ~0ull ? st.cbAddr[i] : dev->zeros.gpu; m.cbRoot[s] |= 1u << slot; }
        if (in.cbMask & ~kRootCbMask) m.cbTable[s] = st.cbTableGpu; if (in.srvCount) m.srvTable[s] = st.srvTableGpu; if (in.samplerCount) m.samplerTable[s] = st.samplerTableGpu; }
    for (UINT i = 0; i < vbEnd && i < kVbSlots; ++i) if (vb[i]) { D3D12_VERTEX_BUFFER_VIEW& v = m.vb[i]; v.BufferLocation = AddressOf(vb[i]) + vbOffset[i]; v.SizeInBytes = vb[i]->desc.ByteWidth > vbOffset[i] ? vb[i]->desc.ByteWidth - vbOffset[i] : 0; v.StrideInBytes = vbStride[i]; m.vbCount = i + 1; }
    m.ib.BufferLocation = AddressOf(ib) + ibOffset; m.ib.SizeInBytes = ib->desc.ByteWidth > ibOffset ? ib->desc.ByteWidth - ibOffset : 0; m.ib.Format = ibFormat; m.place = { at[0], at[1], at[2], at[3], viewports[0].MinDepth, viewports[0].MaxDepth };
}
// All that was written down, into the mask. The list has our settings afterwards, so everything counts as never set.
__declspec(noinline) inline void Context::MaskReplay()
{
    static thread_local std::vector<MaskItem> items; items.clear(); items.swap(maskItems); DepthStencilView* const m = dev->maskView; if (!m || !rec || !rec->list || maskRec != rec->id) return; ID3D12GraphicsCommandList* list = rec->list.Get(); Unpredicated all(this);
    const UINT stageWas = prof ? prof->stage : 0; if (prof) { prof->stage = prof->Stage("mask"); ProfDraw(~0u); }
    ViewRange r = m->range; r.all = false; r.plane0 = 0; r.planeCount = 1; Require(&m->core->r, r, m->core, D3D12_RESOURCE_STATE_DEPTH_WRITE); if (m->core->planes > 1) { r.plane0 = 1; Require(&m->core->r, r, m->core, D3D12_RESOURCE_STATE_DEPTH_WRITE); }
    if (!graphicsRootSet) list->SetGraphicsRootSignature(dev->rootGraphics.Get()); list->OMSetRenderTargets(0, nullptr, FALSE, &m->handle); const D3D12_RECT whole = { 0, 0, 16384, 16384 }; list->RSSetScissorRects(1, &whole); const MaskItem* was = nullptr;
    for (const MaskItem& k : items) {
        if (k.samplerGen != rec->samplerGen) continue;   // its tables lie in a heap this list has left
        for (UINT s = 0; s < 2; ++s) { for (UINT b = k.cbRoot[s]; b; b &= b - 1) { unsigned long i; _BitScanForward(&i, b); list->SetGraphicsRootConstantBufferView(kRootCbBase + s * kRootCbPerStage + i, k.cb[s][i]); }
            const UINT64 table[3] = { k.cbTable[s], k.srvTable[s], k.samplerTable[s] }; for (UINT i = 0; i < 3; ++i) if (table[i]) { D3D12_GPU_DESCRIPTOR_HANDLE h; h.ptr = table[i]; list->SetGraphicsRootDescriptorTable(s * 3 + i, h); } }
        if (!was || was->pso != k.pso) list->SetPipelineState(k.pso); if (!was || was->topology != k.topology) list->IASetPrimitiveTopology((D3D12_PRIMITIVE_TOPOLOGY)k.topology); if (!was || was->ref != k.ref) list->OMSetStencilRef(k.ref); if (!was || memcmp(&was->place, &k.place, sizeof k.place)) list->RSSetViewports(1, &k.place);
        if (k.vbCount) list->IASetVertexBuffers(0, k.vbCount, k.vb); list->IASetIndexBuffer(&k.ib); list->DrawIndexedInstanced(k.count, 1, k.start, k.base, 0); was = &k;
    }
    if (prof) prof->stage = stageWas; const bool compute = computeRootSet; MarkAllDirty(); computeRootSet = compute;   // (the space-1 parameters are set again with the root signature)
}

inline void Context::PrepareCompute()
{
    Note("dispatch"); CheckAlive(dev, "start of a dispatch"); hitch::Scope hs(hitch::kDraw);
    StageState& st = stage[kCS]; if (!st.shader || FAILED(Open())) return;
    ID3D12GraphicsCommandList* list = rec->list.Get();
    if (!computeRootSet) { list->SetComputeRootSignature(dev->rootCompute.Get()); computeRootSet = true; st.dirtyCb = st.dirtySrv = st.dirtySampler = true; dirtyUav = true; }
    if (dirtyUav) st.dirtySrv = true;   // other outputs: which views collide with them has changed
    const ShaderInfo& in = st.shader->info;
    bool writes = false;
    for (UINT i = 0; i < in.uavCount && i < kUavSlots; ++i) if (UnorderedAccessView* u = csUav[i]) { Require(&u->core->r, u->range, u->core, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); if (u->counter.res) RequireAll(&u->counter, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); writes = true; }
    if (writes) { D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; list->ResourceBarrier(1, &b); }   // Direct3D 11 runs dispatches in order: this one sees what the last one wrote
    UINT64 m = in.srvMask;
    for (UINT i = 0; m; ++i, m >>= 1) if ((m & 1) && st.srv[i] && !WrittenByDispatch(st.srv[i])) Require(&st.srv[i]->core->r, st.srv[i]->range, st.srv[i]->core, ReadStateOf(st.srv[i]->core));
    for (UINT i = 0; i < in.cbCount; ++i) if (st.cb[i] && st.cb[i]->kind == Buffer::kGpu) RequireAll(&st.cb[i]->core.r, kBufferRead);
    ComputeShader* cs = static_cast<ComputeShader*>(static_cast<ID3D11ComputeShader*>(st.shaderObject));
    ID3D12PipelineState* p;
    {
        UINT64 hash = HashBytes(&st.shader->id, sizeof(UINT), 0x9e3779b97f4a7c15ull);
        hitch::Guard<std::mutex> hold(dev->psoLock, hitch::kLockPso); auto it = dev->pso.find(hash);
        if (it != dev->pso.end()) p = it->second.Get();
        else {
            hitch::Scope hsPso(hitch::kPsoOther);
            D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = dev->rootCompute.Get(); d.CS.pShaderBytecode = cs->s.bytes.data(); d.CS.BytecodeLength = cs->s.bytes.size();
            PipelineCache& cache = dev->psoCache; UINT64 stable[2] = {}; bool stored = false;
            ComPtr<ID3D12PipelineState> made; HRESULT hr = S_OK;
            bool useDxil = dev->dxil && cs->s.dxil;   // the replacement shader (n11_dxil.h): one stage, so nothing to mix
            if (useDxil && g_shaders.psoFilter) { StableKey(d, stable); useDxil = g_shaders.PipelineAllowed(stable[0]); }
            for (int originals = useDxil ? 0 : 1; originals < 2 && !made; ++originals) {   // with the replacement first; if Direct3D 12 refuses that, with the original
                d.CS.pShaderBytecode = originals ? cs->s.bytes.data() : cs->s.dxil; d.CS.BytecodeLength = originals ? cs->s.bytes.size() : cs->s.dxilSize; d.CachedPSO = {}; stored = false;
                std::vector<unsigned char> planBlob; bool planned = false;
                if (cache.active) { StableKey(d, stable); made = cache.TakeAhead(stable); if (!made) stored = cache.Find(stable, &d.CachedPSO); if (!made && !stored && (planned = dev->psoPlan.Take(stable, planBlob)) == true) { d.CachedPSO.pCachedBlob = planBlob.data(); d.CachedPSO.CachedBlobSizeInBytes = planBlob.size(); } }   // (F4RHI_PSOPLAN, n11_plan.h)
                if (!made) {
                    hr = dev->d12->CreateComputePipelineState(&d, IID_PPV_ARGS(&made));
                    if (stored && FAILED(hr) && !IsLoss(hr) /* hitch-s1d */) { cache.Reject(hr); stored = false; d.CachedPSO = {}; hr = dev->d12->CreateComputePipelineState(&d, IID_PPV_ARGS(&made)); }
                    else if (planned && FAILED(hr) && !IsLoss(hr)) { dev->psoPlan.Refused(hr); d.CachedPSO = {}; hr = dev->d12->CreateComputePipelineState(&d, IID_PPV_ARGS(&made)); }
                    if (planned && SUCCEEDED(hr)) ++dev->psoPlan.hits;
                    if (FAILED(hr) && !originals && !IsLoss(hr)) { if (++dev->dxilFallbacks <= 32) Log("native: compute pipeline state with the replacement shader -> 0x%08lx; made from the original shader instead (key %016llx)", hr, cs->s.key); continue; }
                    if (IsLoss(hr)) ReportLoss(dev, "compute pipeline creation");
                    if (FAILED(hr)) Log("native: compute pipeline state -> 0x%08lx", hr);
                    if (stored) ++cache.loaded; else if (cache.active && SUCCEEDED(hr)) cache.Add(stable, made.Get(), nullptr, &d);
                    ++dev->psoCreated;
                }
                if (made && !originals) ++dev->dxilPipelines;
                if (!made) break;   // (failed with the original, or the device is lost)
            }
            dev->pso[hash] = made; p = made.Get();
        }
    }
    if (!p) { st.shader = nullptr; return; }
    list->SetPipelineState(p); currentPso = nullptr; dirtyPipeline = true;
    BindStage(kCS, 0); if (rebind) { rebind = false; BindStage(kCS, 0); }
    if (dirtyUav && in.uavCount) {
        D3D12_CPU_DESCRIPTOR_HANDLE cpu; D3D12_GPU_DESCRIPTOR_HANDLE gpu; AllocVisible(in.uavCount, &cpu, &gpu); D3D12_CPU_DESCRIPTOR_HANDLE src[kUavSlots];
        for (UINT i = 0; i < in.uavCount; ++i) src[i] = i < kUavSlots && csUav[i] ? csUav[i]->handle : dev->nullUav;
        dev->d12->CopyDescriptors(1, &cpu, &in.uavCount, in.uavCount, src, nullptr, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        list->SetComputeRootDescriptorTable(2, gpu);
    }
    dirtyUav = false;
}

// The pixel shader's unordered-access views (root parameter kRootOmUav): states before each draw, the table when it changed.
inline void Context::OutputUavStates()
{
    StageState& st = stage[kPS]; if (!st.shader || !st.shader->info.uavCount) return; bool writes = false;
    for (UINT i = 0; i < st.shader->info.uavCount && i < kUavSlots; ++i) if (UnorderedAccessView* u = omUav[i]) { Require(&u->core->r, u->range, u->core, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); if (u->counter.res) RequireAll(&u->counter, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); writes = true; }
    if (writes) { D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; rec->list->ResourceBarrier(1, &b); }
}
inline void Context::BindOutputUavs()
{
    dirtyOmUav = false; StageState& st = stage[kPS]; if (!st.shader || !st.shader->info.uavCount) return; const UINT n = st.shader->info.uavCount;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu; D3D12_GPU_DESCRIPTOR_HANDLE gpu; AllocVisible(n, &cpu, &gpu); D3D12_CPU_DESCRIPTOR_HANDLE src[kUavSlots];
    for (UINT i = 0; i < n; ++i) src[i] = i < kUavSlots && omUav[i] ? omUav[i]->handle : dev->nullUav;
    dev->d12->CopyDescriptors(1, &cpu, &n, n, src, nullptr, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    rec->list->SetGraphicsRootDescriptorTable(kRootOmUav, gpu);
}
// Draws and dispatches whose arguments the GPU reads from a buffer.
inline void Context::Indirect(UINT kind, ID3D11Buffer* args, UINT offset)
{
    Buffer* b = static_cast<Buffer*>(args); if (!b) return;
    static const UINT sizes[3] = { sizeof(D3D12_DRAW_ARGUMENTS), sizeof(D3D12_DRAW_INDEXED_ARGUMENTS), sizeof(D3D12_DISPATCH_ARGUMENTS) }; if ((UINT64)offset + sizes[kind] > b->desc.ByteWidth) return;
    if (prof) { if (kind == 2) ProfCompute(); else ProfDraw(~0u); }
    if (kind == 2) { PrepareCompute(); if (!stage[kCS].shader || !rec || !rec->list) return; } else if (!PrepareDraw(kind == 1)) return;
    ID3D12Resource* res; UINT64 at;
    if (b->kind == Buffer::kRenamed) { const Chunk& c = ChunkOf(b); res = c.page; at = c.offset + offset; }
    else if (b->kind == Buffer::kGpu) { RequireAll(&b->core.r, kBufferRead | D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT); res = b->core.r.res.Get(); at = offset; }
    else return;
    if (kind != 2) ObjState(0, rec->list.Get());
    if (ID3D12CommandSignature* sig = dev->Indirect(kind)) rec->list->ExecuteIndirect(sig, 1, res, at, nullptr, 0);
    dirtyStates = true;
}
// Sets, or takes off, the caller's predicate on the open list. Direct3D 11 skips what follows when the predicate's answer
// equals the value given; a predicate that has no answer in GPU memory (not ended, or counted across a submit) is not
// applied, so what follows is carried out.
inline void Context::ApplyPredication()
{
    if (!rec || !rec->list) return;
    Query* q = predicate;
    if (q && q->pred.res && (q->ended || deferred)) {   // a deferred context's list reads the answer when it runs
        RequireAll(&q->pred, D3D12_RESOURCE_STATE_PREDICATION);
        rec->list->SetPredication(q->pred.res.Get(), 0, predicateValue ? D3D12_PREDICATION_OP_NOT_EQUAL_ZERO : D3D12_PREDICATION_OP_EQUAL_ZERO); predicationOn = true;
        if (deferred && std::find(rec->held.begin(), rec->held.end(), q) == rec->held.end()) { q->Pin(); rec->held.push_back(q); }
    } else if (predicationOn) { rec->list->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO); predicationOn = false; }
}
// A predicate that was open across submits has one answer per list in predParts. They are combined on the GPU, since the
// lists need not have run yet: `pred` is zeroed, and for each part a copy of a non-zero value into it is predicated on
// that part's answer (Direct3D 12 predicates copies too). Leaves the list without predication.
inline void Context::CombinePredicate(Query* q)
{
    Chunk c = dev->upload.Alloc(16); if (!c) return; memset(c.cpu, 0, 8); memset(c.cpu + 8, 0xff, 8); rec->retired.push_back(c);
    ID3D12GraphicsCommandList* l = rec->list.Get(); l->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO); predicationOn = false;
    RequireAll(&q->pred, D3D12_RESOURCE_STATE_COPY_DEST); RequireAll(&q->predParts, D3D12_RESOURCE_STATE_PREDICATION);
    l->CopyBufferRegion(q->pred.res.Get(), 0, c.page, c.offset, 8);
    for (size_t k = 0; k <= q->parts.size(); ++k) { l->SetPredication(q->predParts.res.Get(), 8ull * k, D3D12_PREDICATION_OP_EQUAL_ZERO); l->CopyBufferRegion(q->pred.res.Get(), 0, c.page, c.offset + 8, 8); }
    l->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
}
// Bytes of a buffer in GPU memory, read now: copied to CPU-readable memory by the open list, which is submitted and
// waited for. For the rare operation whose destination only exists as CPU-written memory.
inline bool Context::ReadBackNow(Res* src, D3D12_RESOURCE_STATES readState, UINT64 offset, UINT64 bytes, unsigned char* out)
{
    if (deferred || !bytes || FAILED(Open())) return false;
    { static std::atomic<bool> said{ false }; if (!said.exchange(true)) Log("native: a GPU buffer is copied into a dynamic buffer: its bytes are read back first, which waits for the GPU (said once)"); }
    D3D12_HEAP_PROPERTIES hp = HeapProps(D3D12_HEAP_TYPE_READBACK); D3D12_RESOURCE_DESC d = BufferDesc12(bytes); ComPtr<ID3D12Resource> back;
    if (FAILED(Seen(dev, dev->d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&back)), "a read-back buffer"))) return false;
    { Unpredicated off(this); RequireAll(src, readState); rec->list->CopyBufferRegion(back.Get(), 0, src->res.Get(), offset, bytes); }
    { hitch::Scope hs(hitch::kWaitReadBack); Submit(); dev->WaitFor(dev->fenceValue, hitch::kWaitReadBack); }
    void* p = nullptr; D3D12_RANGE all = { 0, (SIZE_T)bytes }, none = { 0, 0 }; if (FAILED(back->Map(0, &all, &p)) || !p) return false;
    memcpy(out, p, (size_t)bytes); back->Unmap(0, &none); return true;
}
inline void Context::SetCounter(UnorderedAccessView* u, UINT value)
{
    if (!u->counter.res || FAILED(Open())) return;
    Chunk c = dev->upload.Alloc(4); if (!c) return; memcpy(c.cpu, &value, 4);
    Unpredicated off(this); RequireAll(&u->counter, D3D12_RESOURCE_STATE_COPY_DEST);
    rec->list->CopyBufferRegion(u->counter.res.Get(), 0, c.page, c.offset, 4); rec->retired.push_back(c);
}
inline void STDMETHODCALLTYPE Context::CopyStructureCount(ID3D11Buffer* dstB, UINT offset, ID3D11UnorderedAccessView* v)
{
    Buffer* b = static_cast<Buffer*>(dstB); UnorderedAccessView* u = static_cast<UnorderedAccessView*>(v);
    if (!b || !u || !u->counter.res || (UINT64)offset + 4 > b->desc.ByteWidth || FAILED(Open())) return;
    if (b->kind == Buffer::kRenamed && !Promote(b)) {   // a dynamic buffer is CPU-written memory: the count is read back and written as data
        unsigned char count[4];
        if (!ReadBackNow(&u->counter, D3D12_RESOURCE_STATE_COPY_SOURCE, 0, 4, count)) { N11_TODO("CopyStructureCount into a dynamic buffer on a deferred context"); return; }
        const Chunk old = ChunkOf(b); unsigned char* p = Rename(b); memcpy(p, old.cpu, b->desc.ByteWidth); memcpy(p + offset, count, 4); return;
    }
    RequireAll(&u->counter, D3D12_RESOURCE_STATE_COPY_SOURCE); RequireAll(&b->core.r, D3D12_RESOURCE_STATE_COPY_DEST); if (b->kind == Buffer::kStaging) rec->stagingWritten.push_back(&b->core);
    rec->list->CopyBufferRegion(b->core.r.res.Get(), offset, u->counter.res.Get(), 0, 4);
}
// Constant buffers of DEFAULT usage live in upload memory (renamed at every write), which the GPU cannot copy into. The
// first time one is the destination of a GPU copy it moves to GPU memory for good.
inline bool Context::Promote(Buffer* b)
{
    if (b->kind != Buffer::kRenamed) return true;
    if (deferred || b->desc.Usage != D3D11_USAGE_DEFAULT || FAILED(Open())) return false;
    D3D12_HEAP_PROPERTIES hp = HeapProps(D3D12_HEAP_TYPE_DEFAULT); D3D12_RESOURCE_DESC d = BufferDesc12(AlignUp(b->desc.ByteWidth, 65536)); ComPtr<ID3D12Resource> made;   // 64 KB: zeros after the contents, all a shader may declare (Buffer::cbRows)
    HRESULT hr = Seen(dev, dev->d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&made)), "moving a constant buffer to GPU memory"); if (FAILED(hr)) { Log("native: a constant buffer could not move to GPU memory: 0x%08lx", hr); return false; }
    Res& r = b->core.r; r.res = made; r.state = D3D12_RESOURCE_STATE_COMMON; r.per.clear(); r.subresources = 1; r.tracked = true;
    { Unpredicated off(this); RequireAll(&r, D3D12_RESOURCE_STATE_COPY_DEST); rec->list->CopyBufferRegion(made.Get(), 0, b->chunk.page, b->chunk.offset, b->desc.ByteWidth); }
    // Where it is bound as a constant buffer nothing needs marking: a draw compares the address each register was given
    // (AddressOf now answers the new resource's) and asks for its state (BindStage, PrepareCompute).
    rec->retired.push_back(b->chunk); b->chunk = Chunk(); b->kind = Buffer::kGpu; b->cbRows = 4096; b->gpuVa = 0; ++b->version; BufferChanged(b); dirtyStates = true;
    return true;
}

// =====================================================================================================================
// clears
// =====================================================================================================================
inline void Context::ClearUav(ID3D11UnorderedAccessView* v, const UINT* asUint, const FLOAT* asFloat)
{
    Note("clear uav"); if (!v || FAILED(Open())) return; UnorderedAccessView* u = Stand(static_cast<UnorderedAccessView*>(v));
    if (asFloat && u->clearHandle.ptr) return;   // a structured or raw buffer holds no floats as far as a clear goes: Direct3D 11 does nothing
    Require(&u->core->r, u->range, u->core, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const D3D12_CPU_DESCRIPTOR_HANDLE view = u->clearHandle.ptr ? u->clearHandle : u->handle;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu; D3D12_GPU_DESCRIPTOR_HANDLE gpu; AllocVisible(1, &cpu, &gpu); dev->d12->CopyDescriptorsSimple(1, cpu, view, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (asUint) rec->list->ClearUnorderedAccessViewUint(gpu, view, u->core->r.res.Get(), asUint, 0, nullptr);
    else rec->list->ClearUnorderedAccessViewFloat(gpu, view, u->core->r.res.Get(), asFloat, 0, nullptr);
}
inline bool (*g_clearHook)(const float* colour) = nullptr;   // N11_SetClearHook
inline void STDMETHODCALLTYPE Context::ClearRenderTargetView(ID3D11RenderTargetView* v, const FLOAT c[4])
{
    Note("clear target", v ? (UINT64)static_cast<RenderTargetView*>(v)->format : 0);
    if (!v || FAILED(Open())) return; RenderTargetView* r = Stand(static_cast<RenderTargetView*>(v)); if (prof) ProfTexture(GpuProf::kClear, r->core);
    Require(&r->core->r, r->range, r->core, D3D12_RESOURCE_STATE_RENDER_TARGET);
    static const FLOAT black[4] = {}; if (dev->cut && r->core == dev->cutColour.load(std::memory_order_relaxed)) c = black;   // the world's picture while something is cut open: where nothing is left there is nothing, not the colour of a sky
    static const FLOAT opaqueBlack[4] = { 0, 0, 0, 1 }; if (g_clearHook && g_clearHook(c)) c = opaqueBlack;   // the background of a room whose fog gets its light later
    rec->list->ClearRenderTargetView(r->handle, c, 0, nullptr);
}
inline void STDMETHODCALLTYPE Context::ClearDepthStencilView(ID3D11DepthStencilView* v, UINT flags, FLOAT d, UINT8 s)
{
    Note("clear depth", flags);
    if (!v) return; DepthStencilView* r = static_cast<DepthStencilView*>(v);
    if (r->readOnlyDepth) flags &= ~(UINT)D3D11_CLEAR_DEPTH; if (r->readOnlyStencil) flags &= ~(UINT)D3D11_CLEAR_STENCIL;   // Direct3D 11 ignores a clear of what the view may not write
    if (!flags || FAILED(Open())) return; if (prof) ProfTexture(GpuProf::kClear, r->core);
    ViewRange p = r->range; p.all = r->range.all; p.plane0 = 0; p.planeCount = r->core->planes;
    Require(&r->core->r, p, r->core, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    D3D12_CLEAR_FLAGS f = (D3D12_CLEAR_FLAGS)0; if (flags & D3D11_CLEAR_DEPTH) f |= D3D12_CLEAR_FLAG_DEPTH; if ((flags & D3D11_CLEAR_STENCIL) && HasStencil(r->format)) f |= D3D12_CLEAR_FLAG_STENCIL;
    if (f) rec->list->ClearDepthStencilView(r->writeHandle.ptr ? r->writeHandle : r->handle, f, d, s, 0, nullptr);
}

// =====================================================================================================================
// copies
// =====================================================================================================================
inline void Context::WaitForStaging(ResourceCore* core)
{
    if (deferred) return;
    if (geoOpen && !rec) Submit();   // a closed segment may have written it
    if (rec) for (ResourceCore* c : rec->stagingWritten) if (c == core) { Submit(); break; }
    if (core->lastWriteFence > dev->fence->GetCompletedValue()) dev->WaitFor(core->lastWriteFence, hitch::kWaitStaging);
}
inline bool IsStaging(const ResourceCore* c) { return c->usage == D3D11_USAGE_STAGING; }
// A staging resource is about to be mapped, for reading or writing: the GPU must first have written what was copied into
// it. False: the caller asked not to wait and the GPU is not there yet (what was recorded is submitted, so it will be).
inline bool Context::StagingReady(ResourceCore* core, UINT flags)
{
    if (!(flags & D3D11_MAP_FLAG_DO_NOT_WAIT)) { WaitForStaging(core); return true; }
    if (!deferred && geoOpen && !rec) Submit();
    if (!deferred && rec) for (ResourceCore* c : rec->stagingWritten) if (c == core) { Submit(); break; }
    return core->lastWriteFence <= dev->fence->GetCompletedValue();
}

// Formats that differ only in how a texel's bits are read, as one number: the family's format without a type (DXGI numbers them in rows).
inline int FormatFamily(DXGI_FORMAT f)
{
    static const unsigned char first[] = { 1, 5, 9, 15, 19, 23, 26, 27, 33, 39, 44, 48, 53, 60, 65, 66, 67, 68, 69, 70, 73, 76, 79, 82, 85, 86, 87, 88, 89, 94, 97, 100 };
    const int n = (int)f; if (n == DXGI_FORMAT_B8G8R8A8_TYPELESS || n == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) return 87; if (n == DXGI_FORMAT_B8G8R8X8_TYPELESS || n == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB) return 88; if (n == DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM) return 23;
    int family = n; for (unsigned char a : first) if (a <= n) family = a; return n >= 100 ? n : family;
}
// May one be copied into the other? The same family; or blocks (and the shared exponent) to and from whole numbers of the same size, as both interfaces allow.
inline bool FormatsCopy(DXGI_FORMAT a, DXGI_FORMAT b)
{
    const int x = FormatFamily(a), y = FormatFamily(b); if (x == y) return true;
    auto pair = [&](int p, int q) { return (x == p && y == q) || (x == q && y == p); };
    for (int bc : { 70, 79 }) if (pair(bc, 9) || pair(bc, 15)) return true; for (int bc : { 73, 76, 82, 94, 97 }) if (pair(bc, 1)) return true; return pair(67, 39);
}
inline bool IsBlockCompressed(DXGI_FORMAT f) { return (f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC5_SNORM) || (f >= DXGI_FORMAT_BC6H_TYPELESS && f <= DXGI_FORMAT_BC7_UNORM_SRGB); }
// A box of texels between two subresources in CPU memory, clipped to both. Sizes are in texels; rows are rows of 4x4
// blocks for a block-compressed format. srcRowBytes: the bytes of one full source row (which gives the size of a texel).
inline void CopyRows(unsigned char* dst, UINT dstRowPitch, UINT dstSlicePitch, UINT dx, UINT dy, UINT dz, UINT dstW, UINT dstH, UINT dstD,
                     const unsigned char* src, UINT srcRowPitch, UINT srcSlicePitch, D3D11_BOX box, UINT srcW, UINT srcH, UINT srcD, DXGI_FORMAT format, UINT64 srcRowBytes)
{
    const UINT blk = IsBlockCompressed(format) ? 4u : 1u; const UINT across = (srcW + blk - 1) / blk; if (!across) return; const UINT unit = (UINT)(srcRowBytes / across);
    if (box.right > srcW) box.right = srcW; if (box.bottom > srcH) box.bottom = srcH; if (box.back > srcD) box.back = srcD;
    if (box.right <= box.left || box.bottom <= box.top || box.back <= box.front || dx >= dstW || dy >= dstH || dz >= dstD) return;
    UINT w = box.right - box.left, h = box.bottom - box.top, dp = box.back - box.front;
    if (dx + w > dstW) w = dstW - dx; if (dy + h > dstH) h = dstH - dy; if (dz + dp > dstD) dp = dstD - dz;
    const UINT cols = (w + blk - 1) / blk, rows = (h + blk - 1) / blk;
    for (UINT z = 0; z < dp; ++z) for (UINT r = 0; r < rows; ++r)
        memcpy(dst + (size_t)(dz + z) * dstSlicePitch + (size_t)(dy / blk + r) * dstRowPitch + (size_t)(dx / blk) * unit,
               src + (size_t)(box.front + z) * srcSlicePitch + (size_t)(box.top / blk + r) * srcRowPitch + (size_t)(box.left / blk) * unit, (size_t)cols * unit);
}
// Does a copy between these two subresources fit? Direct3D 11 leaves one out that does not (another format, a level that is not there) and cuts a box at the edges. Direct3D 12
// refuses the whole command list for it and the device is lost: the game's character creator copies its face mask into an 8-bit texture whatever the file on the disk holds.
struct CopySide { DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; UINT w = 0, h = 0, d = 0; };
inline bool SideOf(const ResourceCore* c, UINT sub, CopySide* s)
{
    if (sub >= c->mips * c->array * c->planes) return false;
    if (c->usage == D3D11_USAGE_STAGING) { if (sub >= c->footprints.size()) return false; const D3D12_SUBRESOURCE_FOOTPRINT& f = c->footprints[sub].Footprint; s->format = f.Format; s->w = f.Width; s->h = f.Height; s->d = f.Depth; }
    else { const D3D12_RESOURCE_DESC r = c->r.res->GetDesc(); const UINT mip = sub % c->mips; s->format = r.Format; s->w = (UINT)(r.Width >> mip); s->h = r.Height >> mip; s->d = r.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? r.DepthOrArraySize >> mip : 1; }
    if (!s->w) s->w = 1; if (!s->h) s->h = 1; if (!s->d) s->d = 1; if (IsBlockCompressed(s->format)) { s->w = (s->w + 3) & ~3u; s->h = (s->h + 3) & ~3u; } return true;
}
inline void CopyLeftOut(const char* what, const ResourceCore* dst, UINT dstSub, const ResourceCore* src, UINT srcSub)
{
    static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: %s that does not fit was left out, as Direct3D 11 does: %ux%u format %d level %u into %ux%u format %d level %u", what, src->width, src->height, (int)src->format, srcSub, dst->width, dst->height, (int)dst->format, dstSub);
}
// The part to copy comes back in `part` when it had to be cut (`cut`).
inline bool CopyFits(const ResourceCore* dst, UINT dstSub, UINT x, UINT y, UINT z, const ResourceCore* src, UINT srcSub, const D3D11_BOX* box, D3D11_BOX* part, bool* cut)
{
    CopySide d, s; if (!SideOf(dst, dstSub, &d) || !SideOf(src, srcSub, &s) || dst->samples != src->samples) return false;
    if (dst->planes == 1 && src->planes == 1 && !FormatsCopy(d.format, s.format)) return false;
    const D3D11_BOX all = { 0, 0, 0, s.w, s.h, s.d }; *part = box ? *box : all; *cut = false; D3D11_BOX& b = *part;
    auto edge = [&](UINT& v, UINT64 most) { if (v > most) { v = (UINT)most; *cut = true; } }; edge(b.right, s.w); edge(b.bottom, s.h); edge(b.back, s.d); if (b.right <= b.left || b.bottom <= b.top || b.back <= b.front) return false;
    const bool sb = IsBlockCompressed(s.format), db = IsBlockCompressed(d.format); if (sb != db) return true;   // (blocks and whole numbers count differently: none in this game)
    if (x >= d.w || y >= d.h || z >= d.d) return false; edge(b.right, (UINT64)b.left + d.w - x); edge(b.bottom, (UINT64)b.top + d.h - y); edge(b.back, (UINT64)b.front + d.d - z); return true;
}
// One subresource (or a box of it) from src to dst at (dx, dy, dz). Either side may be a staging texture, which is a
// buffer laid out by footprints.
inline void Context::CopyTexel(ResourceCore* dst, UINT dstSub, UINT dx, UINT dy, UINT dz, ResourceCore* src, UINT srcSub, const D3D11_BOX* box)
{
    if (HdrCopyRefused(dst, src)) return;
    D3D11_BOX part; bool cut = false; if (!CopyFits(dst, dstSub, dx, dy, dz, src, srcSub, box, &part, &cut)) { CopyLeftOut("a copy", dst, dstSub, src, srcSub); return; } if (cut) box = &part;
    if (IsStaging(dst) && IsStaging(src)) {   // both are CPU memory (and Direct3D 12 has no footprint-to-footprint copy): copied here, once the GPU has written what it still had to
        if (dstSub >= dst->footprints.size() || srcSub >= src->footprints.size()) return;
        WaitForStaging(src); WaitForStaging(dst); Open();
        const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& sf = src->footprints[srcSub]; const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& df = dst->footprints[dstSub];
        D3D11_BOX all = { 0, 0, 0, sf.Footprint.Width, sf.Footprint.Height, sf.Footprint.Depth }; if (!box) box = &all;
        CopyRows(dst->stagingCpu + df.Offset, df.Footprint.RowPitch, df.Footprint.RowPitch * dst->rows[dstSub], dx, dy, dz, df.Footprint.Width, df.Footprint.Height, df.Footprint.Depth,
                 src->stagingCpu + sf.Offset, sf.Footprint.RowPitch, sf.Footprint.RowPitch * src->rows[srcSub], *box, sf.Footprint.Width, sf.Footprint.Height, sf.Footprint.Depth, sf.Footprint.Format, src->rowBytes[srcSub]);
        return;
    }
    ID3D12GraphicsCommandList* list = rec->list.Get();
    D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = dst->r.res.Get(); s.pResource = src->r.res.Get();
    if (IsStaging(dst)) { if (dstSub >= dst->footprints.size()) return; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint = dst->footprints[dstSub]; RequireAll(&dst->r, D3D12_RESOURCE_STATE_COPY_DEST); rec->stagingWritten.push_back(dst); }
    else { d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.SubresourceIndex = dstSub; ViewRange r; r.all = false; r.mip0 = dstSub % dst->mips; r.slice0 = (dstSub / dst->mips) % dst->array; r.plane0 = dstSub / (dst->mips * dst->array); Require(&dst->r, r, dst, D3D12_RESOURCE_STATE_COPY_DEST); }
    if (IsStaging(src)) {
        if (srcSub >= src->footprints.size()) return; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = src->footprints[srcSub];
        // The copy must see the staging contents as they are now: the caller may map and overwrite them before this list
        // runs (Scaleform reuses one staging texture for many uploads). So the pixels are copied out to upload memory here.
        bool pending = src->lastWriteFence > dev->fence->GetCompletedValue(); for (ResourceCore* c : rec->stagingWritten) if (c == src) pending = true;
        UINT64 bytes = (UINT64)s.PlacedFootprint.Footprint.RowPitch * src->rows[srcSub] * s.PlacedFootprint.Footprint.Depth; if (s.PlacedFootprint.Offset + bytes > src->totalBytes) bytes = src->totalBytes - s.PlacedFootprint.Offset;
        Chunk snap; if (!pending) snap = dev->upload.Alloc(bytes);
        if (snap) { memcpy(snap.cpu, src->stagingCpu + s.PlacedFootprint.Offset, (size_t)bytes); s.pResource = snap.page; s.PlacedFootprint.Offset = snap.offset; rec->retired.push_back(snap); }
        else RequireAll(&src->r, D3D12_RESOURCE_STATE_COPY_SOURCE);
    }
    else { s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; s.SubresourceIndex = srcSub; ViewRange r; r.all = false; r.mip0 = srcSub % src->mips; r.slice0 = (srcSub / src->mips) % src->array; r.plane0 = srcSub / (src->mips * src->array); Require(&src->r, r, src, D3D12_RESOURCE_STATE_COPY_SOURCE); }
    D3D12_BOX b; if (box) { b.left = box->left; b.top = box->top; b.front = box->front; b.right = box->right; b.bottom = box->bottom; b.back = box->back; }
    list->CopyTextureRegion(&d, dx, dy, dz, &s, box ? &b : nullptr);
}
inline void STDMETHODCALLTYPE Context::CopyResource(ID3D11Resource* dstR, ID3D11Resource* srcR)
{
    Note("copy resource"); CheckAlive(dev, "start of a resource copy");
    ResourceCore* dst = CoreOf(dstR); ResourceCore* src = CoreOf(srcR); if (!dst || !src || dst == src || FAILED(Open())) return;
    if (dst->dim == D3D11_RESOURCE_DIMENSION_BUFFER) { D3D11_BOX all = { 0, 0, 0, src->width, 1, 1 }; CopySubresourceRegion(dstR, 0, 0, 0, 0, srcR, 0, &all); return; }
    if (prof) ProfTexture(GpuProf::kCopy, dst);
    if (src->dim != dst->dim || src->width != dst->width || src->height != dst->height || src->depth != dst->depth || src->mips != dst->mips || src->array != dst->array) { CopyLeftOut("a whole copy", dst, 0, src, 0); return; }
    if (!IsStaging(dst) && !IsStaging(src)) {
        if (HdrCopyRefused(dst, src)) return;
        D3D11_BOX part; bool cut = false; if (!CopyFits(dst, 0, 0, 0, 0, src, 0, nullptr, &part, &cut)) { CopyLeftOut("a whole copy", dst, 0, src, 0); return; }
        RequireAll(&dst->r, D3D12_RESOURCE_STATE_COPY_DEST); RequireAll(&src->r, D3D12_RESOURCE_STATE_COPY_SOURCE);
        rec->list->CopyResource(dst->r.res.Get(), src->r.res.Get()); return;
    }
    UINT subs = dst->mips * dst->array; if (src->mips * src->array < subs) subs = src->mips * src->array;
    for (UINT i = 0; i < subs; ++i) CopyTexel(dst, i, 0, 0, 0, src, i, nullptr);
}
inline void STDMETHODCALLTYPE Context::CopySubresourceRegion(ID3D11Resource* dstR, UINT dstSub, UINT x, UINT y, UINT z, ID3D11Resource* srcR, UINT srcSub, const D3D11_BOX* box)
{
    Note("copy region", ((UINT64)dstSub << 32) | srcSub); CheckAlive(dev, "start of a region copy");
    ResourceCore* dst = CoreOf(dstR); ResourceCore* src = CoreOf(srcR); if (!dst || !src || FAILED(Open())) return;
    if (dst->dim != D3D11_RESOURCE_DIMENSION_BUFFER) {
        if (box && (box->right <= box->left || box->bottom <= box->top || box->back <= box->front)) return;
        if (prof) ProfTexture(GpuProf::kCopy, dst);
        CopyTexel(dst, dstSub, x, y, z, src, srcSub, box);
        if (!IsStaging(dst) && !IsStaging(src) && dst->planes > 1 && src->planes > 1 && !box) CopyTexel(dst, dstSub + dst->mips * dst->array, x, y, z, src, srcSub + src->mips * src->array, nullptr);
        return;
    }
    Buffer* db = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(dstR)); Buffer* sb = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(srcR));
    UINT64 from = box ? box->left : 0, to = box ? box->right : sb->desc.ByteWidth; if (to > sb->desc.ByteWidth) to = sb->desc.ByteWidth; if (to <= from) return;
    UINT64 bytes = to - from; if (x + bytes > db->desc.ByteWidth) { if (x >= db->desc.ByteWidth) return; bytes = db->desc.ByteWidth - x; }
    if (db->kind == Buffer::kRenamed && sb->kind != Buffer::kRenamed && (db->desc.Usage != D3D11_USAGE_DEFAULT || deferred)) {
        // The destination is CPU-written memory that will stay so (a dynamic buffer; or a constant buffer on a deferred
        // context, where it cannot move to GPU memory): the source's bytes are fetched and written as data. A staging
        // buffer is CPU memory once the GPU is done with it; a buffer in GPU memory is read back.
        std::vector<unsigned char> data((size_t)bytes); bool have = false;
        if (sb->kind == Buffer::kStaging) { if (!deferred) { WaitForStaging(&sb->core); memcpy(data.data(), sb->core.stagingCpu + from, (size_t)bytes); have = true; } }
        else have = ReadBackNow(&sb->core.r, kBufferRead, from, bytes, data.data());
        if (!have) { N11_TODO("CopySubresourceRegion from a GPU buffer into a dynamic buffer on a deferred context"); return; }
        Open(); const Chunk old = ChunkOf(db); unsigned char* p = Rename(db); if (!p) return; memcpy(p, old.cpu, db->desc.ByteWidth); memcpy(p + x, data.data(), (size_t)bytes); return;
    }
    ID3D12Resource* sres; UINT64 soff;
    if (sb->kind == Buffer::kRenamed) { const Chunk& c = ChunkOf(sb); sres = c.page; soff = c.offset + from; }
    else if (sb->kind == Buffer::kStaging && sb->core.lastWriteFence <= dev->fence->GetCompletedValue() && std::find(rec->stagingWritten.begin(), rec->stagingWritten.end(), &sb->core) == rec->stagingWritten.end()) {
        Chunk snap = dev->upload.Alloc(bytes); if (!snap) return;   // as for staging textures: the contents as they are now
        memcpy(snap.cpu, sb->core.stagingCpu + from, (size_t)bytes); sres = snap.page; soff = snap.offset; rec->retired.push_back(snap);
    }
    else { sres = sb->core.r.res.Get(); soff = from; RequireAll(&sb->core.r, sb->kind == Buffer::kStaging ? D3D12_RESOURCE_STATE_COPY_SOURCE : kBufferRead); }
    if (db->kind == Buffer::kRenamed) {
        // a renamed buffer's memory is CPU memory, which the GPU cannot copy into: a CPU-side source is copied here
        if (sb->kind == Buffer::kRenamed) { const Chunk& sc = ChunkOf(sb); std::vector<unsigned char> t(sc.cpu + from, sc.cpu + from + bytes); const Chunk old = ChunkOf(db); unsigned char* p = Rename(db); memcpy(p, old.cpu, db->desc.ByteWidth); memcpy(p + x, t.data(), (size_t)bytes); return; }
        if (!Promote(db)) return;   // a constant buffer of default usage: from now on in GPU memory (anything else was handled above)
    }
    RequireAll(&db->core.r, D3D12_RESOURCE_STATE_COPY_DEST); if (db->kind == Buffer::kStaging) rec->stagingWritten.push_back(&db->core);
    rec->list->CopyBufferRegion(db->core.r.res.Get(), x, sres, soff, bytes); LoadAdd(kLsCopies); LoadAdd(kLsCopyBytes, bytes);
}
// CPU data into one subresource of a GPU texture, through upload memory.
inline void Context::WriteSubresource(ResourceCore* dst, UINT sub, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT depthPitch)
{
    Note("write", sub); CheckAlive(dev, "start of a texture write"); hitch::Scope hs(hitch::kTexWrite); if (sub >= dst->mips * dst->array) { CopyLeftOut("a write", dst, sub, dst, sub); return; }
    UINT mip = sub % dst->mips;
    UINT w = dst->width >> mip, h = dst->height >> mip, dp = dst->dim == D3D11_RESOURCE_DIMENSION_TEXTURE3D ? dst->depth >> mip : 1; if (!w) w = 1; if (!h) h = 1; if (!dp) dp = 1;
    UINT x = 0, y = 0, z = 0;
    if (box) { x = box->left; y = box->top; z = box->front; w = box->right - box->left; h = box->bottom - box->top; dp = box->back - box->front; if (!w || !h || !dp) return; }
    D3D12_RESOURCE_DESC rd = dst->r.res->GetDesc(); rd.Width = w; rd.Height = h; rd.DepthOrArraySize = (UINT16)(rd.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? dp : 1); rd.MipLevels = 1; rd.Flags = D3D12_RESOURCE_FLAG_NONE; rd.Alignment = 0;
    if (DepthResource(dst)) { WriteDepth(dst, sub, box, data, rowPitch); return; }
    // block-compressed formats: sizes round up to whole blocks
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT rows; UINT64 rowBytes, total;
    dev->d12->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &rowBytes, &total);
    if (total == ~0ull || !total) { rd.Width = AlignUp(w, 4); rd.Height = (UINT)AlignUp(h, 4); dev->d12->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &rowBytes, &total); if (total == ~0ull || !total) { Log("native: no footprint for a %ux%u update, format %d", w, h, (int)rd.Format); return; } }
    Chunk c = dev->upload.Alloc(total); if (!c) return; hs.Add(0, total);
    if (!rowPitch) rowPitch = (UINT)rowBytes; if (!depthPitch) depthPitch = rowPitch * rows;
    for (UINT s = 0; s < dp; ++s) for (UINT r = 0; r < rows; ++r)
        memcpy(c.cpu + (size_t)s * fp.Footprint.RowPitch * rows + (size_t)r * fp.Footprint.RowPitch, (const unsigned char*)data + (size_t)s * depthPitch + (size_t)r * rowPitch, (size_t)(rowBytes < rowPitch ? rowBytes : rowPitch));
    D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = dst->r.res.Get(); d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.SubresourceIndex = sub;
    s.pResource = c.page; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = fp; s.PlacedFootprint.Offset = c.offset;
    ViewRange r; r.all = false; r.mip0 = mip; r.slice0 = (sub / dst->mips) % dst->array; Require(&dst->r, r, dst, D3D12_RESOURCE_STATE_COPY_DEST);
    rec->list->CopyTextureRegion(&d, x, y, z, &s, nullptr); rec->retired.push_back(c);
}
// CPU data into a whole subresource of a depth-stencil texture. Direct3D 11 takes depth and stencil interleaved, as the
// format lays a texel out; Direct3D 12 copies each plane on its own: depth as 32 or 16 bits a texel (of a 24-bit depth
// the low 24), stencil as 8.
inline void Context::WriteDepth(ResourceCore* dst, UINT sub, const D3D11_BOX* box, const void* data, UINT rowPitch)
{
    if (box || dst->samples > 1 || sub >= dst->mips * dst->array) { N11_TODO("UpdateSubresource on part of a depth texture, or on a multisampled one"); return; }   // (Direct3D 11 allows neither)
    const DXGI_FORMAT f = DepthFormatOf(dst->format); const UINT mip = sub % dst->mips; UINT w = dst->width >> mip, h = dst->height >> mip; if (!w) w = 1; if (!h) h = 1;
    const UINT texel = f == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? 8u : f == DXGI_FORMAT_D16_UNORM ? 2u : 4u; if (!rowPitch) rowPitch = w * texel;
    const D3D12_RESOURCE_DESC rd = dst->r.res->GetDesc();
    for (UINT plane = 0; plane < dst->planes; ++plane) {
        const UINT index = sub + plane * dst->mips * dst->array; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT rows; UINT64 rowBytes, total;
        dev->d12->GetCopyableFootprints(&rd, index, 1, 0, &fp, &rows, &rowBytes, &total);
        if (total == ~0ull || !total || rowBytes < (UINT64)w * (plane ? 1u : texel == 2 ? 2u : 4u)) { Log("native: no copy layout for plane %u of a depth texture, format %d", plane, (int)dst->format); return; }
        Chunk c = dev->upload.Alloc(total); if (!c) return;
        for (UINT y = 0; y < h; ++y) {
            const unsigned char* s = static_cast<const unsigned char*>(data) + (size_t)y * rowPitch; unsigned char* d = c.cpu + (size_t)y * fp.Footprint.RowPitch;
            if (plane == 1) for (UINT x = 0; x < w; ++x) d[x] = s[(size_t)x * texel + (texel == 8 ? 4 : 3)];
            else if (f == DXGI_FORMAT_D24_UNORM_S8_UINT) for (UINT x = 0; x < w; ++x) { UINT32 v; memcpy(&v, s + (size_t)x * 4, 4); v &= 0xffffffu; memcpy(d + (size_t)x * 4, &v, 4); }
            else if (texel == 8) for (UINT x = 0; x < w; ++x) memcpy(d + (size_t)x * 4, s + (size_t)x * 8, 4);
            else memcpy(d, s, (size_t)w * texel);
        }
        D3D12_TEXTURE_COPY_LOCATION to = {}, from = {}; to.pResource = dst->r.res.Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; to.SubresourceIndex = index;
        from.pResource = c.page; from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; from.PlacedFootprint = fp; from.PlacedFootprint.Offset = c.offset;
        ViewRange r; r.all = false; r.mip0 = mip; r.slice0 = (sub / dst->mips) % dst->array; r.plane0 = plane; Require(&dst->r, r, dst, D3D12_RESOURCE_STATE_COPY_DEST);
        rec->list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr); rec->retired.push_back(c);
    }
}
inline void STDMETHODCALLTYPE Context::UpdateSubresource(ID3D11Resource* dstR, UINT sub, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT depthPitch)
{
    ResourceCore* dst = CoreOf(dstR); if (!dst || !data || FAILED(Open())) return; LoadAdd(kLsUpdates);
    if (dst->dim != D3D11_RESOURCE_DIMENSION_BUFFER) {
        if (IsStaging(dst)) return;   // Direct3D 11 does not write staging resources here (measured: the call changes nothing)
        WriteSubresource(dst, sub, box, data, rowPitch, depthPitch); return;
    }
    Buffer* b = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(dstR));
    UINT from = box ? box->left : 0, to = box ? box->right : b->desc.ByteWidth; if (to > b->desc.ByteWidth) to = b->desc.ByteWidth; if (to <= from) return;
    if (b->kind == Buffer::kRenamed) {
        if (from == 0 && to == b->desc.ByteWidth) { memcpy(Rename(b), data, to); return; }
        const Chunk old = ChunkOf(b); unsigned char* p = Rename(b); memcpy(p, old.cpu, b->desc.ByteWidth); memcpy(p + from, data, to - from); return;
    }
    if (b->kind == Buffer::kStaging) return;   // as for staging textures
    hitch::Scope hs(hitch::kBufWrite, 1, to - from);
    Chunk c = dev->upload.Alloc(to - from); if (!c) return; memcpy(c.cpu, data, to - from);
    RequireAll(&b->core.r, D3D12_RESOURCE_STATE_COPY_DEST);
    rec->list->CopyBufferRegion(b->core.r.res.Get(), from, c.page, c.offset, to - from); rec->retired.push_back(c);
}
inline void STDMETHODCALLTYPE Context::ResolveSubresource(ID3D11Resource* dstR, UINT dstSub, ID3D11Resource* srcR, UINT srcSub, DXGI_FORMAT f)
{
    Note("resolve", (UINT64)f);
    ResourceCore* dst = CoreOf(dstR); ResourceCore* src = CoreOf(srcR); if (!dst || !src || FAILED(Open())) return;
    RequireAll(&dst->r, D3D12_RESOURCE_STATE_RESOLVE_DEST); RequireAll(&src->r, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
    rec->list->ResolveSubresource(dst->r.res.Get(), dstSub, src->r.res.Get(), srcSub, f);
}

// =====================================================================================================================
// maps
// =====================================================================================================================
// Called with the bytes of a constant buffer of g_cbHookBytes bytes when the game has filled it (N11_SetConstantsHook): the
// module changes values there on their way to the shaders. The upload memory itself is write-combined, and on a card with a
// resizable BAR it is the card's own (every read crosses the bus: 0.45 ms a frame at Faneuil Hall, RX 7800 XT), so the game
// is given ordinary memory to fill (one buffer at a time), the hook works there, and Unmap copies the result once.
inline void (*g_cbHook)(void* data) = nullptr; inline UINT g_cbHookBytes = 0;
struct HookedMap { const void* owner = nullptr; alignas(64) unsigned char data[1024]; };
inline thread_local HookedMap g_hookedMap;
inline bool IsHooked(const Buffer* b) { return g_cbHook && b->desc.ByteWidth == g_cbHookBytes && b->kind == Buffer::kRenamed && (b->desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER); }
inline HRESULT STDMETHODCALLTYPE Context::Map(ID3D11Resource* r, UINT sub, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* out)
{
    ResourceCore* core = CoreOf(r); if (!core) return E_INVALIDARG; CheckAlive(dev, "start of a map");
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (core->dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        Buffer* b = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(r)); m.RowPitch = m.DepthPitch = b->desc.ByteWidth;
        if (b->kind == Buffer::kRenamed) {
            m.pData = type == D3D11_MAP_WRITE_DISCARD ? Rename(b) : ChunkOf(b).cpu;
            if (type == D3D11_MAP_WRITE_DISCARD && m.pData && IsHooked(b) && b->desc.ByteWidth <= sizeof g_hookedMap.data && (!g_hookedMap.owner || g_hookedMap.owner == b)) { g_hookedMap.owner = b; m.pData = g_hookedMap.data; }
        }
        else if (b->kind == Buffer::kStaging) {
            if (!StagingReady(core, flags)) return DXGI_ERROR_WAS_STILL_DRAWING;
            m.pData = core->stagingCpu;
        } else {   // a dynamic buffer that shaders also read as a resource: the caller writes a CPU copy, which goes to the GPU at Unmap
            if (b->shadow.empty()) return E_INVALIDARG;
            m.pData = b->shadow.data();
        }
        if (out) *out = m; return m.pData ? S_OK : E_OUTOFMEMORY;
    }
    if (sub >= core->footprints.size()) { N11_TODO("Map of a texture that is neither staging nor dynamic"); return E_INVALIDARG; }
    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp = core->footprints[sub];
    m.RowPitch = fp.Footprint.RowPitch; m.DepthPitch = fp.Footprint.RowPitch * core->rows[sub];
    if (IsStaging(core)) {
        if (!StagingReady(core, flags)) return DXGI_ERROR_WAS_STILL_DRAWING;
        m.pData = core->stagingCpu + fp.Offset;
    } else {   // dynamic texture
        if (core->mapChunk) { Open(); rec->retired.push_back(core->mapChunk); }
        core->mapChunk = dev->upload.Alloc((UINT64)m.DepthPitch * fp.Footprint.Depth); core->mapSub = sub; m.pData = core->mapChunk.cpu;
    }
    if (out) *out = m; return m.pData ? S_OK : E_OUTOFMEMORY;
}
inline void STDMETHODCALLTYPE Context::Unmap(ID3D11Resource* r, UINT sub)
{
    CheckAlive(dev, "start of an unmap"); ResourceCore* core = CoreOf(r); if (!core) return;
    if (core->dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        Buffer* b = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(r));
        if (g_hookedMap.owner == b) { g_hookedMap.owner = nullptr; if (IsHooked(b)) g_cbHook(g_hookedMap.data); memcpy(ChunkOf(b).cpu, g_hookedMap.data, b->desc.ByteWidth); }
        else if (IsHooked(b)) g_cbHook(ChunkOf(b).cpu);
        if (b->shadow.empty() || FAILED(Open())) return;
        hitch::Scope hs(hitch::kBufWrite, 1, b->desc.ByteWidth);
        Chunk c = dev->upload.Alloc(b->desc.ByteWidth); if (!c) return; memcpy(c.cpu, b->shadow.data(), b->desc.ByteWidth);
        Unpredicated off(this); RequireAll(&core->r, D3D12_RESOURCE_STATE_COPY_DEST);
        rec->list->CopyBufferRegion(core->r.res.Get(), 0, c.page, c.offset, b->desc.ByteWidth); rec->retired.push_back(c);
        return;
    }
    if (!core->mapChunk || FAILED(Open())) return;
    {
        if (sub != core->mapSub || sub >= core->footprints.size()) return;
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = core->r.res.Get(); d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.SubresourceIndex = sub;
        s.pResource = core->mapChunk.page; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = core->footprints[sub]; s.PlacedFootprint.Offset = core->mapChunk.offset;
        ViewRange range; range.all = false; range.mip0 = sub % core->mips; range.slice0 = (sub / core->mips) % core->array; Require(&core->r, range, core, D3D12_RESOURCE_STATE_COPY_DEST);
        Unpredicated off(this); rec->list->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
    }
    rec->retired.push_back(core->mapChunk); core->mapChunk = Chunk();
}
// =====================================================================================================================
// GenerateMips: each level is drawn from the one above it with a linear filter (Direct3D 12 has no such call)
// =====================================================================================================================
inline void STDMETHODCALLTYPE Context::GenerateMips(ID3D11ShaderResourceView* v)
{
    Note("mips"); CheckAlive(dev, "start of mip generation");
    if (!v) return; ShaderResourceView* s = static_cast<ShaderResourceView*>(v); ResourceCore* c = s->core;
    if (!c || c->dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D || s->range.mipCount < 2 || !(c->bind & D3D11_BIND_RENDER_TARGET) || FAILED(Open())) return;
    Device::MipKit& kit = dev->mips; std::mutex& lock = kit.lock; ComPtr<ID3D12RootSignature>& root = kit.root; ComPtr<ID3DBlob>& vs = kit.vs; ComPtr<ID3DBlob>& ps = kit.ps; auto& pipelines = kit.pipelines; D3D12_CPU_DESCRIPTOR_HANDLE& scratch = kit.scratch; bool& failed = kit.failed;
    ID3D12PipelineState* pso = nullptr; const DXGI_FORMAT format = s->desc.Format;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (failed) return;
        if (!root) {
            static const char* src = "Texture2D t : register(t0); SamplerState s : register(s0);\n"
                "struct V { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
                "V vs(uint id : SV_VertexID) { V o; o.uv = float2((id << 1) & 2, id & 2); o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }\n"
                "float4 ps(V i) : SV_Target { return t.SampleLevel(s, i.uv, 0); }\n";
            ComPtr<ID3DBlob> err, blob;
            if (FAILED(D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, &err)) || FAILED(D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err))) { failed = true; Log("native: GenerateMips shaders did not compile"); return; }
            D3D12_DESCRIPTOR_RANGE r = {}; r.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r.NumDescriptors = 1;
            D3D12_ROOT_PARAMETER rp = {}; rp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp.DescriptorTable.NumDescriptorRanges = 1; rp.DescriptorTable.pDescriptorRanges = &r; rp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            D3D12_STATIC_SAMPLER_DESC sm = {}; sm.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT; sm.AddressU = sm.AddressV = sm.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; sm.MaxLOD = D3D12_FLOAT32_MAX; sm.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            D3D12_ROOT_SIGNATURE_DESC d = {}; d.NumParameters = 1; d.pParameters = &rp; d.NumStaticSamplers = 1; d.pStaticSamplers = &sm;
            if (FAILED(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)) || FAILED(dev->d12->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)))) { failed = true; return; }
            scratch = dev->rtvPool.Alloc();
        }
        auto it = pipelines.find((UINT)format);
        if (it == pipelines.end()) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {}; d.pRootSignature = root.Get(); d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() }; d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
            d.BlendState.RenderTarget[0].RenderTargetWriteMask = 0xf; d.SampleMask = ~0u; d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; d.NumRenderTargets = 1; d.RTVFormats[0] = format; d.SampleDesc.Count = 1;
            ComPtr<ID3D12PipelineState> made; HRESULT hr = dev->d12->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&made));
            if (FAILED(hr)) { Log("native: GenerateMips pipeline for format %d -> 0x%08lx", (int)format, hr); }
            it = pipelines.emplace((UINT)format, made).first;
        }
        pso = it->second.Get();
    }
    if (!pso) return;
    ID3D12GraphicsCommandList* list = rec->list.Get();
    list->SetGraphicsRootSignature(root.Get()); list->SetPipelineState(pso); list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (UINT slice = s->range.slice0; slice < s->range.slice0 + s->range.sliceCount; ++slice)
        for (UINT mip = s->range.mip0 + 1; mip < s->range.mip0 + s->range.mipCount; ++mip) {
            ViewRange from, to; from.all = to.all = false; from.mip0 = mip - 1; to.mip0 = mip; from.slice0 = to.slice0 = slice;
            Require(&c->r, from, c, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); Require(&c->r, to, c, D3D12_RESOURCE_STATE_RENDER_TARGET);
            D3D12_CPU_DESCRIPTOR_HANDLE cpu; D3D12_GPU_DESCRIPTOR_HANDLE gpu; AllocVisible(1, &cpu, &gpu);
            D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Format = format; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            sd.Texture2DArray.MostDetailedMip = mip - 1; sd.Texture2DArray.MipLevels = 1; sd.Texture2DArray.FirstArraySlice = slice; sd.Texture2DArray.ArraySize = 1;
            dev->d12->CreateShaderResourceView(c->r.res.Get(), &sd, cpu);
            D3D12_RENDER_TARGET_VIEW_DESC rd = {}; rd.Format = format; rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY; rd.Texture2DArray.MipSlice = mip; rd.Texture2DArray.FirstArraySlice = slice; rd.Texture2DArray.ArraySize = 1;
            dev->d12->CreateRenderTargetView(c->r.res.Get(), &rd, scratch);
            UINT w = c->width >> mip, h = c->height >> mip; if (!w) w = 1; if (!h) h = 1;
            D3D12_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 }; D3D12_RECT sc = { 0, 0, (LONG)w, (LONG)h };
            list->OMSetRenderTargets(1, &scratch, FALSE, nullptr); list->RSSetViewports(1, &vp); list->RSSetScissorRects(1, &sc);
            list->SetGraphicsRootDescriptorTable(0, gpu); list->DrawInstanced(3, 1, 0, 0);
        }
    MarkAllDirty();
}
}   // namespace n11
#include "n11_gpuprof.inl"
