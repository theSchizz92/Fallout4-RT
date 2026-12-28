// Native mode: draw packets (f4geo.h, docs/port/CHANGES.md 3.1; dev notes native_geometry.md). A run of draws the game hands over as records goes
// straight into the open command list.
//
// What a packet costs: its constants are copied once into upload memory handed out linearly and bound as root constant
// buffer views by address; its textures are compared with what the run has and, when they differ, a resource-view table
// is found by content among those already written in this list (or written); pipeline, sampler table, vertex and index
// buffer views are sent only when they change.
//
// Coherence with the Direct3D 11 state (Context): state objects, samplers, vertex and index buffers go into the context's
// state as the Direct3D 11 calls would put them (they change seldom). Shader resource views and the constants of
// b2 / b9 / b10 are kept in Context::geo while the run lasts, and GeoReconcile writes them into the context's state:
// the views are bound, a constant buffer the calls would have mapped gets the last bytes written to it. GeoReconcile
// runs at the end of a run, and inside one whenever the list or the resource states changed under it (a submit, a copy
// made while the game waited for an upload): GeoSync then prepares the list again from the context's state, with the
// code every other draw uses.
#pragma once
#include "n11_draw.h"

namespace n11 {

static_assert(sizeof(F4GeoDraw) == 688 && sizeof(F4GeoRun) == 24, "f4geo.h: the game source declares the same layout");

inline unsigned char* Context::GeoConstants(const void* data, UINT bytes, UINT minBytes, D3D12_GPU_VIRTUAL_ADDRESS* gpu)
{
    // At least what the shader declares for the register: a root view carries no size, and what the shader reads has to
    // exist. Where the caller gives fewer bytes than that, zeros follow them: on Direct3D 11 they would have gone into a
    // constant buffer of that size, and a shader reads zeros past the end of a buffer smaller than its cbuffer.
    const UINT need = (UINT)AlignUp(bytes > minBytes ? bytes : minBytes, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    if (need > kGeoSlabBytes) { Chunk c = dev->upload.Alloc(need); if (!c) return nullptr; geoRetired.push_back(c); memcpy(c.cpu, data, bytes); if (bytes < minBytes) memset(c.cpu + bytes, 0, minBytes - bytes); *gpu = c.gpu; return c.cpu; }
    if (!geoSlab || geoSlabUsed + need > kGeoSlabBytes) {
        if (geoSlab) geoRetired.push_back(geoSlab);   // still read through GeoState::last: handed back when the run is reconciled
        geoSlab = TakeChunk(UploadPool::ClassFor(kGeoSlabBytes), kGeoSlabBytes); geoSlabUsed = 0; if (!geoSlab) return nullptr;
    }
    unsigned char* p = geoSlab.cpu + geoSlabUsed; *gpu = geoSlab.gpu + geoSlabUsed; geoSlabUsed += need; memcpy(p, data, bytes); if (bytes < minBytes) memset(p + bytes, 0, minBytes - bytes); return p;
}
// A constant buffer object that a packet names (or that is bound when a chunk starts) for a register whose cbuffer has
// more rows than the buffer: its contents with zeros after them, in the run's upload memory (see Context::PaddedConstants,
// which does the same for ordinary draws). Made each time the buffer is named so; the game is not known to do this.
__declspec(noinline) inline D3D12_GPU_VIRTUAL_ADDRESS Context::GeoPadded(Buffer* b, UINT rows)
{
    { static std::atomic<bool> said{ false }; if (!said.exchange(true)) Log("native: a draw packet binds a constant buffer of %u bytes where the shader declares %u: a copy with zeros after it is bound instead, made for every such packet (said once)", b->desc.ByteWidth, rows * 16); }
    if (rows > 4096) rows = 4096; const UINT bytes = rows * 16, have = b->desc.ByteWidth < bytes ? b->desc.ByteWidth : bytes;
    g_paddedCopies.fetch_add(1, std::memory_order_relaxed); g_paddedBytes.fetch_add(bytes, std::memory_order_relaxed);
    if (b->kind == Buffer::kRenamed && rows > b->padRows) { b->padRows = rows; b->padClass = UploadPool::ClassFor(bytes); }   // (as PaddedConstants)
    D3D12_GPU_VIRTUAL_ADDRESS a; return GeoConstants(ChunkOf(b).cpu, have, bytes, &a) ? a : dev->zeros.gpu;
}

// Constants of one kind (kGeoVsB2 ...): the bytes a Map(WRITE_DISCARD) of `target` would have been given go to upload
// memory, and `gpu` is where. The buffer object itself gets the latest bytes when the run is reconciled. Until then the
// run remembers where the caller keeps them (F4GeoDraw: the memory lasts the run); upload memory is never read back,
// it is write-combined and reading it costs more than the whole packet.
inline unsigned char* Context::GeoWrite(UINT k, Buffer* target, const void* data, UINT bytes, D3D12_GPU_VIRTUAL_ADDRESS* gpu)
{
    GeoState& g = geo; if (g.last[k] && g.target[k] != target) GeoDeferConstants(k);
    unsigned char* c = GeoConstants(data, bytes, g.minBytes[k], gpu); if (!c) return nullptr;
    g.last[k] = static_cast<const unsigned char*>(data); g.lastBytes[k] = bytes; g.target[k] = target; return c;
}
inline void Context::GeoDeferConstants(UINT k)
{
    GeoState& g = geo; Buffer* b = g.target[k]; const unsigned char* data = g.last[k]; const UINT bytes = g.lastBytes[k];
    g.last[k] = nullptr; g.target[k] = nullptr; if (!data || !b || b->kind != Buffer::kRenamed) return;
    for (UINT i = 0; i < g.pendingCount; ++i) if (g.pending[i].buffer == b) { g.pending[i].data = data; g.pending[i].bytes = bytes; return; }
    if (g.pendingCount < _countof(g.pending)) { b->Pin(); g.pending[g.pendingCount++] = { b, data, bytes }; return; }
    if (unsigned char* to = Rename(b)) memcpy(to, data, bytes < b->desc.ByteWidth ? bytes : b->desc.ByteWidth);
}
inline void Context::GeoFlushConstants()
{
    GeoState& g = geo; for (UINT k = 0; k < kGeoConstants; ++k) GeoDeferConstants(k);
    for (UINT i = 0; i < g.pendingCount; ++i) { Buffer* b = g.pending[i].buffer; if (unsigned char* to = Rename(b)) memcpy(to, g.pending[i].data, g.pending[i].bytes < b->desc.ByteWidth ? g.pending[i].bytes : b->desc.ByteWidth); b->Unpin(); }
    g.pendingCount = 0;
}
// Writes what the run holds into the Direct3D 11 state, and marks what the next ordinary draw has to send again.
inline void Context::GeoReconcile()
{
    GeoState& g = geo;
    for (UINT s = 0; s < 2; ++s) {
        StageState& st = stage[s ? kPS : kVS]; if (!g.touched[s]) continue;
        for (UINT64 m = g.touched[s]; m; m &= m - 1) { unsigned long i; _BitScanForward64(&i, m); if (st.srv[i] != g.srv[s][i]) Assign(st.srv[i], g.srv[s][i]); }
        st.dirtySrv = true; g.touched[s] = 0;
    }
    if (g.psCbSet) { if (stage[kPS].cb[2] != g.psCb) Assign(stage[kPS].cb[2], g.psCb); g.psCbSet = false; }
    if (g.bonesPrevBuffer) { if (stage[kVS].cb[9] != g.bonesPrevBuffer) Assign(stage[kVS].cb[9], g.bonesPrevBuffer); g.bonesPrevBuffer = nullptr; }
    GeoFlushConstants();
    if (!geoRetired.empty() && SUCCEEDED(Open())) { for (const Chunk& c : geoRetired) rec->retired.push_back(c); geoRetired.clear(); }
    dirtyVb = dirtyIb = dirtyStates = true;
}

// Prepares the open list for packets from the context's Direct3D 11 state: everything a draw needs but its own part.
inline bool Context::GeoSync()
{
    GeoState& g = geo; g.recId = 0;
    if (!PrepareDraw(false, true)) return false;
    g.recId = rec->id;
    const StageState& vs = stage[kVS]; const StageState& ps = stage[kPS];
    memcpy(g.srv[0], vs.srv, sizeof g.srv[0]); memcpy(g.raw[0], vs.srv, sizeof g.raw[0]); memcpy(g.srv[1], ps.srv, sizeof g.srv[1]); memcpy(g.raw[1], ps.srv, sizeof g.raw[1]);
    g.srvHash[0] = g.srvHash[1] = 0; memset(g.vbv, 0, sizeof g.vbv); memset(&g.ibv, 0, sizeof g.ibv);
    const ShaderInfo& vi = vs.shader->info; static const ShaderInfo none; const ShaderInfo& pi = ps.shader ? ps.shader->info : none;
    g.cbMask[0] = vi.cbMask; g.cbMask[1] = pi.cbMask; g.srvMask[0] = vi.srvMask; g.srvMask[1] = pi.srvMask;
    g.minBytes[kGeoVsB2] = vi.cbRows[2] * 16; g.minBytes[kGeoPsB2] = pi.cbRows[2] * 16; g.psRows = pi.cbRows[2]; g.minBytes[kGeoVsB10] = vi.cbRows[10] * 16; g.minBytes[kGeoVsB9] = vi.cbRows[9] * 16;
    return true;
}

inline bool Context::GeoBegin(const F4GeoRun& run)
{
    GeoState& g = geo;
    if (g.active || run.version != 1 || deferred) return false;
    // what the packet path does not cover stays with the Direct3D 11 calls
    if (!stage[kVS].shader || stage[kHS].shader || stage[kDS].shader || stage[kGS].shader || topology == D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED || omUavCount) return false;
    if (prof) ProfDraw(~0u);
    if (!GeoSync()) return false;
    g.indexed = run.indexed != 0;
    static const float one[4] = { 1, 1, 1, 1 }; memcpy(g.blendFactor, run.blendFactor ? run.blendFactor : one, sizeof g.blendFactor);
    if (!geoInit) GeoSetup();
    g.split = geoWorkers != 0; g.capturing = false; g.count = 0;
    if (g.split) {
        UINT64 key = ((UINT64)stage[kVS].shader->id << 32 | (stage[kPS].shader ? stage[kPS].shader->id : 0u)) * 0x9e3779b97f4a7c15ull ^ (UINT64)(UINT_PTR)(rtCount && rtv[0] ? (void*)rtv[0] : (void*)dsv);
        key ^= key >> 29; if (!key) key = 1;
        g.runKey = key; g.runSlot = (UINT)(key & (kGeoRunSlots - 1)); const GeoRunLength& last = geoRunLength[g.runSlot];
        g.from = last.key == key && last.packets >= geoMinRun ? 0 : geoSplit;
    }
    g.active = true; ++statGeoRuns; return true;
}

inline void Context::GeoEnd()
{
    if (!geo.active) return;
    if (geo.split) { geoRunLength[geo.runSlot].key = geo.runKey; geoRunLength[geo.runSlot].packets = geo.count; }
    if (geo.capturing) { geo.capturing = false; GeoChunkFlush(); }
    if (!geoChunks.empty()) GeoCloseSegment();   // what follows on this context comes after the chunks
    GeoReconcile(); geo.active = false;
}

// The stage's resource-view table for what the run has bound, found by content among those this list already has.
__declspec(noinline) inline void Context::GeoBindSrvTable(UINT s)
{
    GeoState& g = geo; StageState& st = stage[s ? kPS : kVS]; const ShaderInfo& in = st.shader->info; ShaderResourceView* const* views = g.srv[s];
    UINT64 h = 0x9e3779b97f4a7c15ull ^ st.shader->id;
    for (UINT64 m = in.srvMask; m; m &= m - 1) { unsigned long i; _BitScanForward64(&i, m); h = (h ^ (views[i] ? views[i]->id : 0u)) * 0xff51afd7ed558ccdull; h ^= h >> 32; }
    if (!h) h = 1;
    if (h == g.srvHash[s]) return;   // the table the list has
    g.srvHash[s] = h;
    GeoTable& t = geoTables[h & (kGeoTables - 1)]; D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    if (t.hash == h && t.recId == rec->id) gpu.ptr = t.gpu;
    else {
        D3D12_CPU_DESCRIPTOR_HANDLE cpu; AllocVisible(in.srvCount, &cpu, &gpu); D3D12_CPU_DESCRIPTOR_HANDLE src[kSrvSlots];
        for (UINT i = 0; i < in.srvCount; ++i) { ShaderResourceView* v = (in.srvMask >> i & 1) ? views[i] : nullptr; src[i] = v ? v->handle : dev->nullSrv[in.srvDim[i] < 12 ? in.srvDim[i] : D3D12_SRV_DIMENSION_TEXTURE2D]; }
        dev->d12->CopyDescriptors(1, &cpu, &in.srvCount, in.srvCount, src, nullptr, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        t.hash = h; t.recId = rec->id; t.gpu = gpu.ptr;
    }
    rec->list->SetGraphicsRootDescriptorTable((s ? 3u : 0u) + 1, gpu); st.srvTableGpu = gpu.ptr;
}

// What a packet puts into the Direct3D 11 state as the calls would: state objects, samplers, vertex and index buffers.
// True: a buffer was bound that was not (its state has to be asked for).
__forceinline bool Context::GeoApplyState(const F4GeoDraw& p, UINT& streamsOut)
{
    GeoState& g = geo; StageState& ps = stage[kPS];
    bool newBuffer = false;
    if (p.set) {
        if (p.set & F4GEO_SET_LAYOUT) Context::IASetInputLayout(static_cast<ID3D11InputLayout*>(p.inputLayout));
        if (p.set & F4GEO_SET_BLEND) Context::OMSetBlendState(static_cast<ID3D11BlendState*>(p.blend), g.blendFactor, 0xffffffffu);
        if (p.set & F4GEO_SET_RASTER) Context::RSSetState(static_cast<ID3D11RasterizerState*>(p.raster));
        if (p.set & F4GEO_SET_DEPTH) Context::OMSetDepthStencilState(static_cast<ID3D11DepthStencilState*>(p.depthStencil), p.stencilRef);
        if (p.set & F4GEO_SET_IB) {
            Buffer* b = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(p.ib)); if (ib != b) { Assign(ib, b); newBuffer = true; }
            if (ibFormat != (DXGI_FORMAT)p.ibFormat) { ibFormat = (DXGI_FORMAT)p.ibFormat; dirtyPipeline = true; }
            ibOffset = p.ibOffset;
        }
    }
    for (UINT i = 0; i < p.texCount; ++i) {
        const UINT slot = p.tex[i].slot; SamplerState* x = static_cast<SamplerState*>(static_cast<ID3D11SamplerState*>(p.tex[i].sampler));
        if (slot < kSamplerSlots && ps.sampler[slot] != x) { ps.sampler[slot] = x; ps.dirtySampler = true; }
    }
    const UINT streams = p.vb0 ? (p.vb1 ? 2u : 1u) : 0u;
    if (streams) {
        Buffer* b0 = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(p.vb0)); if (vb[0] != b0) { Assign(vb[0], b0); newBuffer = true; }
        vbStride[0] = p.vbStride0; vbOffset[0] = p.vbOffset0;
        if (streams == 2) { Buffer* b1 = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(p.vb1)); if (vb[1] != b1) { Assign(vb[1], b1); newBuffer = true; } vbStride[1] = p.vbStride1; vbOffset[1] = p.vbOffset1; }
        if (vbEnd < streams) vbEnd = streams;
    }
    streamsOut = streams; return newBuffer;
}

// The parts of a mesh that are lit (N11_SetTint), for a packet: as PrepareDraw has it. A mesh drawn in several pieces has other constants for each.
inline bool Context::TintDraw(UINT start, ID3D12GraphicsCommandList* list)
{
    const D3D12_GPU_VIRTUAL_ADDRESS a = dev->tintFor(static_cast<ID3D11Buffer*>(ib), ibOffset + (UINT64)start * (ibFormat == DXGI_FORMAT_R32_UINT ? 4 : 2)); if (a) list->SetGraphicsRootConstantBufferView(kRootTint, a); return a != 0;
}
inline void Context::TintPacket(const F4GeoDraw& p, ID3D12GraphicsCommandList* list)
{
    UINT i = 0; while (i < p.drawCount && !p.indexCount[i]) ++i; const bool lit = i < p.drawCount && geo.indexed && ib && dev->tintFor && stage[kPS].shader && stage[kPS].shader->tint && CutHere() && TintDraw(p.startIndex ? p.startIndex[i] : 0, list);
    if (lit != (tintHere != 0)) dirtyPipeline = true; tintHere = lit ? 1 : 0;
}
inline void Context::GeoDraw(const F4GeoDraw& p)
{
    GeoState& g = geo; if (!g.active) return;
    hitch::Scope hs(hitch::kDraw);
    ++g.count;
    const bool lights = dev->tintOn.load(std::memory_order_relaxed); if (tintHere && !lights) { tintHere = 0; dirtyPipeline = true; }
    if (g.split && (g.capturing || (!lights && !(dev->maskOn.load(std::memory_order_relaxed) && CutHere()) && g.count > g.from && openQueries.empty() && !predicate))) { GeoCapture(p); return; }   // worker threads record it (below)
    Note("packet", statGeoPackets); ++statGeoPackets; StageState& vs = stage[kVS]; StageState& ps = stage[kPS];
    // ---- 1. what goes into the Direct3D 11 state as the calls would put it ----
    UINT streams; bool newBuffer = GeoApplyState(p, streams); Person(&p);
    // ---- 2. the list: prepared again when it, or a resource's state, changed since the last packet ----
    if (!rec || rec->id != g.recId || dirtyStates || dirtyTargets || !graphicsRootSet || vs.dirtySrv || (ps.dirtySrv && ps.shader)) { GeoReconcile(); if (!GeoSync()) return; newBuffer = true; }
    ID3D12GraphicsCommandList* list = rec->list.Get();
    if (lights) TintPacket(p, list);   // parts of this mesh are lit
    if (dirtyPipeline || !currentPso) {
        if (dev->cut) { const D3D12_GPU_VIRTUAL_ADDRESS c = CutAddress(); if (c != cutSeen) { cutSeen = c; list->SetGraphicsRootConstantBufferView(kRootCut, c); } }   // as in PrepareDraw
        ID3D12PipelineState* pso = Pipeline(); dirtyPipeline = false;
        if (psoSkip) { currentPso = nullptr; dirtyPipeline = true; return; }   // F4RHI_PSOASYNC=2: a worker is making it; the packet is left out and the next one asks again
        if (pso != currentPso) { currentPso = pso; if (pso) list->SetPipelineState(pso); }
    }
    if (dirtyScissor || dirtyBlendFactor || dirtyStencilRef) EmitDynamicState(list);
    if (ps.dirtySampler && ps.shader) {
        BindTables(kPS, 3);
        if (rebind) { rebind = false; GeoReconcile(); if (!GeoSync()) return; list = rec->list.Get(); newBuffer = true; }   // a new sampler heap: every table again
    }
    // From here on the transitions asked for are this packet's own reads: they do not send the next packet through GeoSync.
    const bool statesWere = dirtyStates;
    if (newBuffer) {
        for (UINT i = 0; i < vbEnd && i < 2; ++i) if (vb[i] && vb[i]->kind == Buffer::kGpu) RequireAll(&vb[i]->core.r, kBufferRead);
        if (ib && ib->kind == Buffer::kGpu) RequireAll(&ib->core.r, kBufferRead);
    }
    // ---- 3. constants ----
    D3D12_GPU_VIRTUAL_ADDRESS a;
    if (p.bonesPrevBuffer) g.bonesPrevBuffer = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(p.bonesPrevBuffer));
    if (p.boneBytes) {
        if (GeoWrite(kGeoVsB9, g.bonesPrevBuffer ? g.bonesPrevBuffer : vs.cb[9], p.bonesPrev, p.boneBytes, &a) && (g.cbMask[0] >> 9 & 1)) { list->SetGraphicsRootConstantBufferView(kRootCbBase + RootCbSlot(9), a); vs.cbAddr[9] = a; }
        if (GeoWrite(kGeoVsB10, vs.cb[10], p.bonesCur, p.boneBytes, &a) && (g.cbMask[0] >> 10 & 1)) { list->SetGraphicsRootConstantBufferView(kRootCbBase + RootCbSlot(10), a); vs.cbAddr[10] = a; }
    }
    if (p.vsGeomBytes && GeoWrite(kGeoVsB2, vs.cb[2], p.vsGeom, p.vsGeomBytes, &a) && (g.cbMask[0] & 4)) { list->SetGraphicsRootConstantBufferView(kRootCbBase + 2, a); vs.cbAddr[2] = a; }
    if (p.psGeomBytes && GeoWrite(kGeoPsB2, g.psCbSet ? g.psCb : ps.cb[2], p.psGeomData, p.psGeomBytes, &a) && (g.cbMask[1] & 4)) { list->SetGraphicsRootConstantBufferView(kRootCbBase + kRootCbPerStage + 2, a); ps.cbAddr[2] = a; }
    if (p.set & F4GEO_SET_PS_B2) {
        Buffer* b = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(p.psGeom)); g.psCb = b; g.psCbSet = true;
        if (g.cbMask[1] & 4) {
            if (b && b->kind == Buffer::kGpu) RequireAll(&b->core.r, kBufferRead);
            a = !b ? dev->zeros.gpu : g.psRows > b->cbRows ? GeoPadded(b, g.psRows) : AddressOf(b);   // (a buffer smaller than the shader's cbuffer: zeros past its end, as BindStage has it)
            if (a != ps.cbAddr[2]) { list->SetGraphicsRootConstantBufferView(kRootCbBase + kRootCbPerStage + 2, a); ps.cbAddr[2] = a; }
        }
    }
    // ---- 4. shader resource views ----
    bool changed[2] = { false, false };
    auto set = [&](UINT s, UINT slot, void* view) {
        if (slot >= kSrvSlots) return;
        ShaderResourceView* v = static_cast<ShaderResourceView*>(static_cast<ID3D11ShaderResourceView*>(view)); if (g.raw[s][slot] == v) return;
        g.raw[s][slot] = v; g.touched[s] |= 1ull << slot;
        if (v && HazardWithOutputs(v)) v = nullptr;   // Direct3D 11 binds nothing when the resource is a bound output
        if (g.srv[s][slot] == v) return;
        g.srv[s][slot] = v;
        if (g.srvMask[s] >> slot & 1) { changed[s] = true; if (v) Require(&v->core->r, v->range, v->core, ReadStateOf(v->core)); }
    };
    for (UINT i = 0; i < p.texCount; ++i) set(1, p.tex[i].slot, p.tex[i].srv);
    for (UINT i = 0; i < p.resCount; ++i) if (p.res[i].stage < 2) set(p.res[i].stage, p.res[i].slot, p.res[i].srv);
    if (changed[0]) GeoBindSrvTable(0);
    if (changed[1]) GeoBindSrvTable(1);
    // ---- 5. vertex and index buffer views, and the draws ----
    if (streams) {
        D3D12_VERTEX_BUFFER_VIEW v[2];
        for (UINT i = 0; i < streams; ++i) { v[i].BufferLocation = AddressOf(vb[i]) + vbOffset[i]; v[i].SizeInBytes = vb[i]->desc.ByteWidth > vbOffset[i] ? vb[i]->desc.ByteWidth - vbOffset[i] : 0; v[i].StrideInBytes = vbStride[i]; }
        if (memcmp(v, g.vbv, streams * sizeof v[0])) { list->IASetVertexBuffers(0, streams, v); memcpy(g.vbv, v, streams * sizeof v[0]); }
        if (vbEnd <= streams) dirtyVb = false;
    } else if (dirtyVb) { EmitVertexBuffers(list); memset(g.vbv, 0, sizeof g.vbv); }   // a bound buffer was given new contents by the game
    bool draw = currentPso != nullptr;
    if (g.indexed) {
        if (!ib) draw = false;
        else {
            D3D12_INDEX_BUFFER_VIEW v; v.BufferLocation = AddressOf(ib) + ibOffset; v.SizeInBytes = ib->desc.ByteWidth > ibOffset ? ib->desc.ByteWidth - ibOffset : 0; v.Format = ibFormat;
            if (memcmp(&v, &g.ibv, sizeof v)) { list->IASetIndexBuffer(&v); g.ibv = v; }
            dirtyIb = false;
        }
    }
    dirtyStates = statesWere;
    if (!draw) return;
    UINT n = 0; bool pieces = false;
    if (dev->objects) {   // what is cut open by placed objects
        UINT state = 0; const void* b2 = p.vsGeomBytes ? p.vsGeom : g.last[kGeoVsB2]; const UINT bytes = p.vsGeomBytes ? p.vsGeomBytes : g.lastBytes[kGeoVsB2]; pieces = !tintHere && ObjOn() && ObjPieces(&p, g.indexed, p.drawCount, p.startIndex, p.indexCount, b2, bytes, &state); if (tintHere && ObjOn()) { bool somebody; state = PersonOf(&p, &somebody); } if (!pieces) ObjState(state, list);
        else { for (const ObjPiece& x : objPieces) { ObjState(x.state, list); ++n; if (g.indexed) { list->DrawIndexedInstanced(x.count, 1, (p.startIndex ? p.startIndex[x.draw] : 0) + x.first, 0, 0); continue; } if ((a = ObjConstants(b2, bytes, x.first)) == 0) continue; list->SetGraphicsRootConstantBufferView(kRootCbBase + 2, a); list->DrawInstanced(x.count, 1, 0, 0); }
            if (!g.indexed) list->SetGraphicsRootConstantBufferView(kRootCbBase + 2, vs.cbAddr[2]); }
    }
    if (pieces) { if (g.indexed && dev->maskOn.load(std::memory_order_relaxed)) for (UINT i = 0; i < p.drawCount; ++i) if (p.indexCount[i]) MaskDraw(p.indexCount[i], p.startIndex ? p.startIndex[i] : 0, 0, p.boneBytes ? p.bonesCur : nullptr, p.vsGeomBytes ? p.vsGeom : nullptr); }
    else if (g.indexed) { for (UINT i = 0; i < p.drawCount; ++i) if (p.indexCount[i]) { if (tintHere && i) TintDraw(p.startIndex ? p.startIndex[i] : 0, list); list->DrawIndexedInstanced(p.indexCount[i], 1, p.startIndex ? p.startIndex[i] : 0, 0, 0); ++n; }
        if (dev->maskOn.load(std::memory_order_relaxed)) for (UINT i = 0; i < p.drawCount; ++i) if (p.indexCount[i]) MaskDraw(p.indexCount[i], p.startIndex ? p.startIndex[i] : 0, 0, p.boneBytes ? p.bonesCur : nullptr, p.vsGeomBytes ? p.vsGeom : nullptr); }
    else for (UINT i = 0; i < p.drawCount; ++i) if (p.indexCount[i]) { list->DrawInstanced(p.indexCount[i], 1, p.startIndex ? p.startIndex[i] : 0, 0); ++n; }
    rec->draws += n; statDraws += n; statGeoDraws += n;
}

// =====================================================================================================================
// packets recorded on worker threads (F4RHI_GEO_WORKERS=<n>; see the note at Context::GeoHead)
// =====================================================================================================================
// A packet in a chunk: one word of flags and counts, then what the flags name, in this order.
enum : UINT { kRecPso = 1, kRecScissor = 2, kRecScissorOn = 4, kRecBlend = 8, kRecStencil = 16, kRecSampler = 32, kRecB9 = 64, kRecB10 = 128, kRecVsB2 = 256, kRecPsB2 = 512, kRecVb1 = 1024, kRecVb2 = 2048, kRecIb = 4096, kRecObj = 8192 };   // kRecObj: what kRootObj is to be. A packet drawn in pieces (Context::ObjPieces) is a record without draws and one more for each piece
static_assert(sizeof(D3D12_VERTEX_BUFFER_VIEW) == 16 && sizeof(D3D12_INDEX_BUFFER_VIEW) == 16, "buffer views are written to chunks as two words");

inline void Context::GeoSetup()
{
    geoInit = true;
    auto number = [](const char* name, UINT fallback, UINT lo, UINT hi) { char e[16]; DWORD n = GetEnvironmentVariableA(name, e, sizeof e); if (!n || n >= sizeof e) return fallback; UINT v = (UINT)strtoul(e, nullptr, 10); return v < lo ? lo : v > hi ? hi : v; };
    geoWorkers = number("F4RHI_GEO_WORKERS", 0, 0, kGeoMaxWorkers); geoSplit = number("F4RHI_GEO_SPLIT", 192, 0, 1u << 30); geoMinRun = number("F4RHI_GEO_MINRUN", 128, 0, 1u << 30); geoChunkPackets = number("F4RHI_GEO_CHUNK", 256, 1, 4096);
    if (geoWorkers) Log("native: draw packets are recorded on %u worker threads (F4RHI_GEO_WORKERS): a run whose last time had %u packets or more (F4RHI_GEO_MINRUN) from its first packet, any other from packet %u on (F4RHI_GEO_SPLIT), %u packets a list (F4RHI_GEO_CHUNK)", geoWorkers, geoMinRun, geoSplit + 1, geoChunkPackets);
}

// The sampler table of a stage for what the context has bound, without a command (BindTables is the same with one).
inline UINT64 Context::GeoSamplerTable(Stage s)
{
    StageState& st = stage[s]; const ShaderInfo& in = st.shader->info; if (!in.samplerCount) return 0;
    D3D12_CPU_DESCRIPTOR_HANDLE h[kSamplerSlots]; SamplerState* which[kSamplerSlots]; UINT64 key = in.samplerCount;
    for (UINT i = 0; i < in.samplerCount; ++i) { which[i] = st.sampler[i] ? st.sampler[i] : defaultSampler; h[i] = which[i]->handle; key = (key ^ which[i]->id) * 0xff51afd7ed558ccdull; key ^= key >> 32; }
    SamplerSlot& recent = samplerRecent[key & (kSamplerSlots2 - 1)];
    if (recent.hash == key && recent.gpu && recent.gen == dev->samplerGen) return recent.gpu;
    const UINT gen = dev->samplerGen; D3D12_GPU_DESCRIPTOR_HANDLE g = dev->SamplerTable(which, in.samplerCount, h); recent.hash = key; recent.gpu = g.ptr; recent.gen = gen; return g.ptr;
}

// What a list has to be given before the first packet of a chunk, from the context's state and what the run holds.
inline void Context::GeoSnapshot(GeoHead& h)
{
    GeoState& g = geo;
    if (dirtyPipeline || !currentPso) { currentPso = Pipeline(); dirtyPipeline = false; if (psoSkip) { currentPso = nullptr; dirtyPipeline = true; } }
    h.pso = currentPso; h.samplerHeap = dev->samplerHeap.Get(); if (dev->extras) dev->Extras(h.extra); h.cut = cutCaptured = dev->cut ? CutAddress() : 0;
    h.rtCount = rtCount; for (UINT i = 0; i < rtCount; ++i) h.rtv[i] = rtv[i] ? rtv[i]->handle : dev->nullRtv;
    h.hasDsv = dsv != nullptr; if (dsv) h.dsv = dsv->handle;
    h.viewportCount = viewportCount; memcpy(h.viewports, viewports, sizeof h.viewports); h.scissorCount = scissorCount; memcpy(h.scissors, scissors, sizeof h.scissors);
    h.scissorOn = (raster ? raster : defaultRaster)->desc.ScissorEnable != 0; h.topology = (UINT)topology; h.stencilRef = stencilRef; memcpy(h.blendFactor, blendFactor, sizeof h.blendFactor);
    dirtyScissor = dirtyBlendFactor = dirtyStencilRef = false;
    for (UINT s = 0; s < 2; ++s) {
        StageState& st = stage[s ? kPS : kVS]; h.shader[s] = st.shader; h.cbRoot[s] = 0; h.cbTable[s] = h.samplerTable[s] = 0; h.srvCount[s] = 0; if (!st.shader) continue;
        const ShaderInfo& in = st.shader->info;
        for (UINT m = in.cbMask & kRootCbMask; m; m &= m - 1) { unsigned long i; _BitScanForward(&i, m); const UINT slot = RootCbSlot(i); h.cb[s][slot] = st.cbAddr[i] != ~0ull ? st.cbAddr[i] : dev->zeros.gpu; h.cbRoot[s] |= 1u << slot; }   // (cbAddr: what the open list was given, also where that is a copy padded with zeros)
        if (in.cbMask & ~kRootCbMask) h.cbTable[s] = st.cbTableGpu;
        if (in.samplerCount) h.samplerTable[s] = cap.samplerTable[s];
        h.srvCount[s] = in.srvCount; memcpy(h.srv[s], g.srv[s], in.srvCount * sizeof h.srv[s][0]);
    }
    if (vbEnd > kVbSlots) vbEnd = kVbSlots; while (vbEnd && !vb[vbEnd - 1]) --vbEnd;
    h.vbCount = vbEnd;
    for (UINT i = 0; i < vbEnd; ++i) {
        D3D12_VERTEX_BUFFER_VIEW& v = h.vbv[i];
        if (vb[i]) { v.BufferLocation = AddressOf(vb[i]) + vbOffset[i]; v.SizeInBytes = vb[i]->desc.ByteWidth > vbOffset[i] ? vb[i]->desc.ByteWidth - vbOffset[i] : 0; v.StrideInBytes = vbStride[i]; }
        else { v.BufferLocation = 0; v.SizeInBytes = 0; v.StrideInBytes = 0; }
    }
    for (UINT i = 0; i < 2; ++i) if (i < vbEnd) g.vbv[i] = h.vbv[i]; else memset(&g.vbv[i], 0, sizeof g.vbv[i]);
    dirtyVb = false;
    h.indexed = g.indexed; h.hasIb = g.indexed && ib != nullptr;
    if (h.hasIb) { h.ibv.BufferLocation = AddressOf(ib) + ibOffset; h.ibv.SizeInBytes = ib->desc.ByteWidth > ibOffset ? ib->desc.ByteWidth - ibOffset : 0; h.ibv.Format = ibFormat; g.ibv = h.ibv; dirtyIb = false; }
    else memset(&g.ibv, 0, sizeof g.ibv);
}

inline void Context::GeoChunkNew()
{
    GeoChunk* c; if (geoFreeChunks.empty()) c = new GeoChunk; else { c = geoFreeChunks.back(); geoFreeChunks.pop_back(); }
    c->used = c->packets = 0; cap.chunk = c; cap.w = c->words.get(); cap.end = cap.w + kGeoChunkWords; cap.packets = 0; cap.obj = 0;
    GeoSnapshot(c->head);
}
// Hands the chunk being written to the worker threads. It belongs to the open list's segment from here on.
inline void Context::GeoChunkFlush()
{
    GeoChunk* c = cap.chunk; if (!c) return; cap.chunk = nullptr;
    if (!cap.packets) { geoFreeChunks.push_back(c); return; }
    c->used = (UINT)(cap.w - c->words.get()); c->packets = cap.packets; statGeoCaptured += cap.packets; ++statGeoChunks;
    // a list and an allocator the GPU is done with, when there are any (the recording thread makes what is missing)
    if (!geoFreeLists.empty()) { c->list = std::move(geoFreeLists.back()); geoFreeLists.pop_back(); }
    if (!geoSpareAllocators.empty()) {
        UINT64 done = dev->completed.load(std::memory_order_relaxed); if (geoSpareAllocators.front().fence > done) done = dev->fence->GetCompletedValue();
        if (geoSpareAllocators.front().fence <= done) { c->allocator = std::move(geoSpareAllocators.front().allocator); geoSpareAllocators.pop_front(); }
    }
    geoChunks.push_back(c);
    GeoPool& p = *geoPool; ++p.outstanding; { std::lock_guard<std::mutex> hold(p.lock); p.queue.push_back(c); ++p.queued; }
    if (p.sleepers.load() > 0 && p.queued.load() > p.spinning.load()) { if (p.threads.size() > p.active.load()) p.wake.notify_all(); else p.wake.notify_one(); }   // (a thread that is looking for a chunk finds it without being told)
}

// Starts writing packets to chunks, or starts again (restart) after a binding call inside the run or a new sampler heap.
// The open list is first made to agree with the context's state, as at the start of a run: that asks, in the open list, for the
// resource states the bindings need, and writes the tables the chunks take from it.
inline bool Context::GeoCaptureStart(bool restart)
{
    GeoState& g = geo; StageState& vs = stage[kVS]; StageState& ps = stage[kPS];
    if (g.capturing) { g.capturing = false; GeoChunkFlush(); }
    if (restart && !geoChunks.empty()) GeoCloseSegment();   // what changed may need a resource in another state than the chunks so far: a new list, which runs after them
    if (restart || !rec || rec->id != g.recId || dirtyStates || dirtyTargets || !graphicsRootSet || vs.dirtySrv || (ps.dirtySrv && ps.shader) || ps.dirtySampler) {
        vs.dirtySampler = ps.dirtySampler = true; GeoReconcile();
        if (!GeoSync()) { if (!geoChunks.empty()) GeoCloseSegment(); return false; }
    }
    if (!geoPool) geoPool.reset(new GeoPool);
    if (geoPool->active.load() != geoWorkers) {
        while (geoPool->threads.size() < geoWorkers) { const UINT i = (UINT)geoPool->threads.size(); geoPool->threads.emplace_back([this, i] { GeoWorker(i); }); }
        { std::lock_guard<std::mutex> hold(geoPool->lock); geoPool->active = geoWorkers; } geoPool->wake.notify_all();
    }
    cap.samplerGen = dev->samplerGen; cap.samplerTable[0] = vs.samplerTableGpu; cap.samplerTable[1] = ps.samplerTableGpu;
    GeoChunkNew(); g.capturing = true; geoOpen = true; return true;
}

// One packet, on the thread the game calls from: the Direct3D 11 state as GeoDraw keeps it, the constants copied, the
// resource states asked for in the open list, and a record of what a recording thread has to send.
inline void Context::GeoCapture(const F4GeoDraw& p)
{
    GeoState& g = geo; Note("packet", statGeoPackets); ++statGeoPackets; StageState& vs = stage[kVS]; StageState& ps = stage[kPS];
    UINT streams; bool newBuffer = GeoApplyState(p, streams); Person(&p);
    if (!g.capturing) { if (!GeoCaptureStart(false)) return; newBuffer = true; }
    else if (dirtyTargets || dirtyViewport || dirtyTopology || vs.dirtySrv || (ps.dirtySrv && ps.shader)) { if (!GeoCaptureStart(true)) return; newBuffer = true; }   // a binding call inside the run
    bool sampler = false;
    if (ps.dirtySampler) {
        ps.dirtySampler = false;
        if (ps.shader) {
            const UINT64 t = GeoSamplerTable(kPS);
            if (dev->samplerGen != cap.samplerGen) { if (!GeoCaptureStart(true)) return; newBuffer = true; }   // a new sampler heap: every list from here on names it
            else if (t != cap.samplerTable[1]) { cap.samplerTable[1] = t; sampler = true; }
        }
    }
    UINT objState = 0, objWords = 0; const void* b2 = nullptr; UINT b2Bytes = 0; bool pieces = false;
    if (dev->objects && ObjOn()) { b2 = p.vsGeomBytes ? p.vsGeom : g.last[kGeoVsB2]; b2Bytes = p.vsGeomBytes ? p.vsGeomBytes : g.lastBytes[kGeoVsB2]; pieces = ObjPieces(&p, g.indexed, p.drawCount, p.startIndex, p.indexCount, b2, b2Bytes, &objState); if (pieces) objWords = (UINT)objPieces.size() * 4 + 2; }
    if (cap.packets >= geoChunkPackets || (dev->cut && CutAddress() != cutCaptured) || cap.w + 64 + p.texCount + p.resCount + p.drawCount + objWords > cap.end || (!streams && dirtyVb)) {
        if (64 + p.texCount + p.resCount + p.drawCount + objWords > kGeoChunkWords) return;   // (no such packet exists)
        GeoChunkFlush(); GeoChunkNew(); sampler = false;
    }
    UINT64* w = cap.w; UINT64* const head = w++; UINT flags = 0;
    if (dirtyPipeline || !currentPso) {
        ID3D12PipelineState* pso = Pipeline(); dirtyPipeline = false;
        if (psoSkip) { currentPso = nullptr; dirtyPipeline = true; return; }   // F4RHI_PSOASYNC=2 (as in GeoDraw); nothing of this packet has been written to the chunk yet
        if (pso != currentPso) { currentPso = pso; if (pso) { flags |= kRecPso; *w++ = (UINT64)(UINT_PTR)pso; } }
    }
    if (dirtyScissor) { dirtyScissor = false; flags |= kRecScissor | ((raster ? raster : defaultRaster)->desc.ScissorEnable ? kRecScissorOn : 0u); }
    if (dirtyBlendFactor) { dirtyBlendFactor = false; flags |= kRecBlend; memcpy(w, blendFactor, 16); w += 2; }
    if (dirtyStencilRef) { dirtyStencilRef = false; flags |= kRecStencil; *w++ = stencilRef; }
    if (sampler) { flags |= kRecSampler; *w++ = cap.samplerTable[1]; }
    if (newBuffer) {
        for (UINT i = 0; i < vbEnd && i < 2; ++i) if (vb[i] && vb[i]->kind == Buffer::kGpu) RequireAll(&vb[i]->core.r, kBufferRead);
        if (ib && ib->kind == Buffer::kGpu) RequireAll(&ib->core.r, kBufferRead);
    }
    // constants: copied here, bound by the recording thread
    D3D12_GPU_VIRTUAL_ADDRESS a;
    if (p.bonesPrevBuffer) g.bonesPrevBuffer = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(p.bonesPrevBuffer));
    if (p.boneBytes) {
        if (GeoWrite(kGeoVsB9, g.bonesPrevBuffer ? g.bonesPrevBuffer : vs.cb[9], p.bonesPrev, p.boneBytes, &a) && (g.cbMask[0] >> 9 & 1)) { flags |= kRecB9; *w++ = a; vs.cbAddr[9] = a; }
        if (GeoWrite(kGeoVsB10, vs.cb[10], p.bonesCur, p.boneBytes, &a) && (g.cbMask[0] >> 10 & 1)) { flags |= kRecB10; *w++ = a; vs.cbAddr[10] = a; }
    }
    if (p.vsGeomBytes && GeoWrite(kGeoVsB2, vs.cb[2], p.vsGeom, p.vsGeomBytes, &a) && (g.cbMask[0] & 4)) { flags |= kRecVsB2; *w++ = a; vs.cbAddr[2] = a; }
    UINT64* psB2 = nullptr;
    if (p.psGeomBytes && GeoWrite(kGeoPsB2, g.psCbSet ? g.psCb : ps.cb[2], p.psGeomData, p.psGeomBytes, &a) && (g.cbMask[1] & 4)) { flags |= kRecPsB2; psB2 = w; *w++ = a; ps.cbAddr[2] = a; }
    if (p.set & F4GEO_SET_PS_B2) {
        Buffer* b = static_cast<Buffer*>(static_cast<ID3D11Buffer*>(p.psGeom)); g.psCb = b; g.psCbSet = true;
        if (g.cbMask[1] & 4) {
            if (b && b->kind == Buffer::kGpu) RequireAll(&b->core.r, kBufferRead);
            a = !b ? dev->zeros.gpu : g.psRows > b->cbRows ? GeoPadded(b, g.psRows) : AddressOf(b);   // (as in GeoDraw)
            if (a != ps.cbAddr[2]) { if (psB2) *psB2 = a; else { flags |= kRecPsB2; *w++ = a; } ps.cbAddr[2] = a; }
        }
    }
    // shader resource views: the slots that change, for the recording thread to make (or find) the table
    UINT views = 0;
    auto set = [&](UINT s, UINT slot, void* view) {
        if (slot >= kSrvSlots) return;
        ShaderResourceView* v = static_cast<ShaderResourceView*>(static_cast<ID3D11ShaderResourceView*>(view)); if (g.raw[s][slot] == v) return;
        g.raw[s][slot] = v; g.touched[s] |= 1ull << slot;
        if (v && HazardWithOutputs(v)) v = nullptr;   // Direct3D 11 binds nothing when the resource is a bound output
        if (g.srv[s][slot] == v) return;
        g.srv[s][slot] = v;
        if (g.srvMask[s] >> slot & 1) { *w++ = (UINT64)(UINT_PTR)v | (UINT64)(slot | s << 6) << 56; ++views; if (v) Require(&v->core->r, v->range, v->core, ReadStateOf(v->core)); }
    };
    for (UINT i = 0; i < p.texCount; ++i) set(1, p.tex[i].slot, p.tex[i].srv);
    for (UINT i = 0; i < p.resCount; ++i) if (p.res[i].stage < 2) set(p.res[i].stage, p.res[i].slot, p.res[i].srv);
    // vertex and index buffer views, and the draws
    if (streams) {
        D3D12_VERTEX_BUFFER_VIEW v[2];
        for (UINT i = 0; i < streams; ++i) { v[i].BufferLocation = AddressOf(vb[i]) + vbOffset[i]; v[i].SizeInBytes = vb[i]->desc.ByteWidth > vbOffset[i] ? vb[i]->desc.ByteWidth - vbOffset[i] : 0; v[i].StrideInBytes = vbStride[i]; }
        if (memcmp(v, g.vbv, streams * sizeof v[0])) { flags |= streams == 2 ? kRecVb2 : kRecVb1; memcpy(w, v, streams * sizeof v[0]); w += streams * 2; memcpy(g.vbv, v, streams * sizeof v[0]); }
        if (vbEnd <= streams) dirtyVb = false;
    }
    bool draw = currentPso != nullptr;
    if (g.indexed) {
        if (!ib) draw = false;
        else {
            D3D12_INDEX_BUFFER_VIEW v; v.BufferLocation = AddressOf(ib) + ibOffset; v.SizeInBytes = ib->desc.ByteWidth > ibOffset ? ib->desc.ByteWidth - ibOffset : 0; v.Format = ibFormat;
            if (memcmp(&v, &g.ibv, sizeof v)) { flags |= kRecIb; memcpy(w, &v, sizeof v); w += 2; g.ibv = v; }
            dirtyIb = false;
        }
    }
    UINT n = 0;
    if (dev->objects && draw && !pieces && objState != cap.obj) { flags |= kRecObj; *w++ = cap.obj = objState; }
    if (draw && !pieces) for (UINT i = 0; i < p.drawCount; ++i) if (p.indexCount[i]) { *w++ = p.indexCount[i] | (UINT64)(p.startIndex ? p.startIndex[i] : 0) << 32; ++n; }
    *head = flags | (UINT64)views << 16 | (UINT64)n << 24;
    if (pieces && draw) {   // what is cut open by placed objects: a record for each piece
        for (const ObjPiece& x : objPieces) { UINT f = kRecObj; UINT64* const h = w++; if (!g.indexed) { if ((a = ObjConstants(b2, b2Bytes, x.first)) == 0) { --w; continue; } f |= kRecVsB2; *w++ = a; } *w++ = cap.obj = x.state; *w++ = x.count | (UINT64)(g.indexed ? (p.startIndex ? p.startIndex[x.draw] : 0) + x.first : 0u) << 32; *h = f | (UINT64)1 << 24; ++n; }
        if (!g.indexed) { *w++ = kRecVsB2; *w++ = vs.cbAddr[2]; }   // the mesh's own constants again, should the next packet name none
    }
    cap.w = w; ++cap.packets; rec->draws += n; statDraws += n; statGeoDraws += n;
}

// Something other than a packet is about to use the open list while chunks belong to it (Open): they are handed over
// and the segment is closed, so that what comes now runs after them.
__declspec(noinline) inline void Context::GeoInterrupt()
{
    geo.capturing = false; GeoChunkFlush(); ++statGeoInterrupts;
    if (!geoChunks.empty()) GeoCloseSegment();
}
// Closes the open list and sets it aside with its chunks. The context has no list afterwards (the next use opens one).
inline void Context::GeoCloseSegment()
{
    if (!rec || !rec->list) return;
    // (a resource kept in the common state between lists goes there in the last list of the submit: the chunks' lists still use it)
    rec->EachState([&](Res* r, Recording::Local&) { if (r->parked) geoParked.push_back(r); });
    EndParts();
    { HRESULT closed = rec->list->Close(); if (FAILED(closed)) { static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: a command list did not close: 0x%08lx after %llu draws (device state 0x%08lx)", closed, statDraws, dev->d12->GetDeviceRemovedReason()); } }
    if (!rec->blocks.empty() && rec->blockUsed < kBlockDescriptors && geoCarryBlock == ~0u) { geoCarryBlock = rec->blocks.back(); rec->blocks.pop_back(); geoCarryUsed = rec->blockUsed; }   // the next list goes on in its descriptor block
    geoCarryStaging.insert(geoCarryStaging.end(), rec->stagingWritten.begin(), rec->stagingWritten.end());
    geoAllocator = rec->allocator;   // the next list goes on in the same allocator
    geoPending.push_back({ std::move(rec), std::move(geoChunks) }); geoChunks.clear(); ++statGeoSegments; geoOpen = true;
}
// A list opened while segments wait: it takes over the descriptor block the last one was using, and knows which staging
// resources they wrote (a Map of one has to submit first).
inline void Context::GeoCarry()
{
    if (geoCarryBlock != ~0u) { rec->blocks.push_back(geoCarryBlock); rec->blockUsed = geoCarryUsed; geoCarryBlock = ~0u; }
    if (!geoCarryStaging.empty()) { rec->stagingWritten.insert(rec->stagingWritten.end(), geoCarryStaging.begin(), geoCarryStaging.end()); geoCarryStaging.clear(); }
}

// ---- the recording threads ----
inline Context::GeoChunk* Context::GeoTake()
{
    GeoPool& p = *geoPool; std::lock_guard<std::mutex> hold(p.lock); if (p.queue.empty()) return nullptr;
    GeoChunk* c = p.queue.front(); p.queue.pop_front(); --p.queued; return c;
}
inline void Context::GeoWorker(UINT index)
{
    GeoPool& p = *geoPool; GeoRecorder& r = p.recorders[index];
    for (;;) {
        GeoChunk* c = nullptr;
        if (index < p.active.load(std::memory_order_relaxed)) {   // chunks of a run follow one another within microseconds: looks for the next one for a while before sleeping
            const UINT64 t0 = __rdtsc(); ++p.spinning;
            do { if (p.queued.load(std::memory_order_relaxed) > 0 && (c = GeoTake()) != nullptr) break; _mm_pause(); } while (__rdtsc() - t0 < 200000);
            --p.spinning;
        }
        if (!c) {
            std::unique_lock<std::mutex> hold(p.lock); ++p.sleepers;
            p.wake.wait(hold, [&] { return p.stop || (!p.queue.empty() && index < p.active.load()); });
            --p.sleepers; if (p.stop) return;   // the context is being destroyed (GeoShutdown)
            c = p.queue.front(); p.queue.pop_front(); --p.queued;
        }
        GeoRecord(*c, r); --p.outstanding;
    }
}
// Before a submit: every chunk handed over has to be a closed list. This thread records what no worker has taken yet.
inline void Context::GeoJoin()
{
    if (!geoPool) return; GeoPool& p = *geoPool;
    for (UINT spins = 0; p.outstanding.load() > 0;) {
        GeoChunk* c = p.queued.load() > 0 ? GeoTake() : nullptr;
        if (c) { GeoRecord(*c, p.recorders[kGeoMaxWorkers]); --p.outstanding; ++statGeoOwnChunks; spins = 0; }
        else if (++spins < 20000) _mm_pause(); else { SwitchToThread(); if ((spins & 1023) == 0 && ShuttingDown()) break; }   // (at process exit the other threads are gone: nothing more will be recorded, and nothing is run)
    }
}
// The context is being destroyed: the recording threads end and are waited for, and what waited for a submit that will
// not come is given back (recordings as AbandonRecording has it, descriptor blocks, chunks; lists and allocators go with
// the members that hold them).
inline void Context::GeoShutdown()
{
    std::vector<UINT> blocks;
    if (geoPool) {
        GeoPool& p = *geoPool; { std::lock_guard<std::mutex> hold(p.lock); p.stop = true; } p.wake.notify_all();
        for (std::thread& t : p.threads) if (t.joinable()) t.join();
        for (GeoRecorder& r : p.recorders) if (r.block != ~0u) blocks.push_back(r.block);
        geoPool.reset();
    }
    auto drop = [&](GeoChunk* c) { if (!c) return; blocks.insert(blocks.end(), c->blocks.begin(), c->blocks.end()); delete c; };
    drop(cap.chunk); cap.chunk = nullptr;
    for (GeoSegment& s : geoPending) { if (s.rec) AbandonRecording(dev, *s.rec); for (GeoChunk* c : s.chunks) drop(c); } geoPending.clear();
    for (GeoChunk* c : geoChunks) drop(c); geoChunks.clear(); for (GeoChunk* c : geoFreeChunks) drop(c); geoFreeChunks.clear();
    if (geoCarryBlock != ~0u) { blocks.push_back(geoCarryBlock); geoCarryBlock = ~0u; }
    if (!blocks.empty()) { std::lock_guard<std::mutex> hold(dev->visible.lock); for (UINT b : blocks) dev->visible.freeBlocks.push_back(b); }
    geoFreeLists.clear(); geoSpareAllocators.clear(); geoAllocator.Reset(); geoSpareRecs.clear(); geoParked.clear(); geoCarryStaging.clear(); geoOpen = false;
}
// One chunk into a command list of its own. Runs on any thread; touches nothing of the context but the device.
inline void Context::GeoRecord(GeoChunk& c, GeoRecorder& r)
{
    ID3D12Device* d12 = dev->d12.Get(); const GeoHead& h = c.head;
    // (a pooled allocator comes with a fence value the GPU has passed, and the list recorded with it then was run under that value: GeoSubmit)
    HRESULT made = c.allocator ? c.allocator->Reset() : d12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&c.allocator));
    if (SUCCEEDED(made)) made = c.list ? c.list->Reset(c.allocator.Get(), nullptr) : d12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, c.allocator.Get(), nullptr, IID_PPV_ARGS(&c.list));
    if (FAILED(made) || !c.list) {   // a lost device, as a rule: the chunk has no list, and the submit runs the others
        c.list.Reset(); Seen(dev, made, "recording draw packets on a worker thread"); static std::atomic<int> said{ 0 }; if (said++ < 4) Log("native: no command list for a chunk of draw packets: 0x%08lx (device state 0x%08lx)", made, d12->GetDeviceRemovedReason());
        return;
    }
    ID3D12GraphicsCommandList* list = c.list.Get();
    ID3D12DescriptorHeap* heaps[2] = { dev->visible.heap.Get(), h.samplerHeap }; list->SetDescriptorHeaps(2, heaps);
    list->SetGraphicsRootSignature(dev->rootGraphics.Get()); if (dev->extras) dev->SetExtras(list, h.extra); if (dev->cut) list->SetGraphicsRootConstantBufferView(kRootCut, h.cut ? h.cut : dev->zeros.gpu); if (dev->objects) list->SetGraphicsRoot32BitConstant(kRootObj, 0, 0);
    list->OMSetRenderTargets(h.rtCount, h.rtCount ? h.rtv : nullptr, FALSE, h.hasDsv ? &h.dsv : nullptr);
    list->IASetPrimitiveTopology((D3D12_PRIMITIVE_TOPOLOGY)h.topology);
    if (h.viewportCount) list->RSSetViewports(h.viewportCount, reinterpret_cast<const D3D12_VIEWPORT*>(h.viewports));
    auto scissor = [&](bool on) {
        D3D12_RECT rc[4]; const UINT n = h.viewportCount ? h.viewportCount : 1;
        for (UINT i = 0; i < n; ++i) { if (on && i < h.scissorCount) rc[i] = h.scissors[i]; else { rc[i].left = rc[i].top = 0; rc[i].right = rc[i].bottom = 16384; } }
        list->RSSetScissorRects(n, rc);
    };
    scissor(h.scissorOn); list->OMSetBlendFactor(h.blendFactor); list->OMSetStencilRef(h.stencilRef);
    if (h.pso) list->SetPipelineState(h.pso);
    // resource-view tables: by content, among those this thread wrote into the descriptor block it holds
    ShaderResourceView* cur[2][kSrvSlots]; UINT64 curHash[2] = { 0, 0 };
    auto table = [&](UINT s) {
        const ShaderInfo& in = h.shader[s]->info; ShaderResourceView* const* views = cur[s];
        UINT64 hash = 0x9e3779b97f4a7c15ull ^ h.shader[s]->id;
        for (UINT64 m = in.srvMask; m; m &= m - 1) { unsigned long i; _BitScanForward64(&i, m); hash = (hash ^ (views[i] ? views[i]->id : 0u)) * 0xff51afd7ed558ccdull; hash ^= hash >> 32; }
        if (!hash) hash = 1;
        if (hash == curHash[s]) return;
        curHash[s] = hash;
        GeoRecorder::Table& t = r.tables[hash & (kGeoTables - 1)]; D3D12_GPU_DESCRIPTOR_HANDLE gpu;
        if (t.hash == hash && t.block == r.block && t.round == r.round && r.block != ~0u) gpu.ptr = t.gpu;
        else {
            if (r.blockUsed + in.srvCount > kBlockDescriptors) {   // a new block; the full one goes back once the submit this chunk is in has run
                if (r.block != ~0u) c.blocks.push_back(r.block);
                UINT block = ~0u;
                for (int tries = 0; block == ~0u; ++tries) {
                    {
                        std::lock_guard<std::mutex> hold(dev->visible.lock); VisibleBlocks& vis = dev->visible;
                        if (vis.freeBlocks.size() <= 1) { const UINT64 done = dev->fence->GetCompletedValue(); while (!vis.busy.empty() && vis.busy.front().fence <= done) { vis.freeBlocks.push_back(vis.busy.front().block); vis.busy.pop_front(); } }
                        if (vis.freeBlocks.size() > 1) { block = vis.freeBlocks.back(); vis.freeBlocks.pop_back(); }
                    }
                    if (block == ~0u) { if (tries > 20000) { Log("native: out of shader-visible descriptors (a recording thread)"); block = 0; } else Sleep(0); }
                }
                r.block = block; r.blockUsed = 0; ++r.round;
            }
            const UINT at = r.block * kBlockDescriptors + r.blockUsed; r.blockUsed += in.srvCount;
            D3D12_CPU_DESCRIPTOR_HANDLE cpu; cpu.ptr = dev->visible.cpuBase + (SIZE_T)at * dev->visible.step; gpu.ptr = dev->visible.gpuBase + (UINT64)at * dev->visible.step;
            D3D12_CPU_DESCRIPTOR_HANDLE src[kSrvSlots];
            for (UINT i = 0; i < in.srvCount; ++i) { ShaderResourceView* v = (in.srvMask >> i & 1) ? views[i] : nullptr; src[i] = v ? v->handle : dev->nullSrv[in.srvDim[i] < 12 ? in.srvDim[i] : D3D12_SRV_DIMENSION_TEXTURE2D]; }
            d12->CopyDescriptors(1, &cpu, &in.srvCount, in.srvCount, src, nullptr, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            t.hash = hash; t.block = r.block; t.round = r.round; t.gpu = gpu.ptr;
        }
        list->SetGraphicsRootDescriptorTable(s * 3 + 1, gpu);
    };
    for (UINT s = 0; s < 2; ++s) {
        if (!h.shader[s]) continue;
        for (UINT m = h.cbRoot[s]; m; m &= m - 1) { unsigned long i; _BitScanForward(&i, m); list->SetGraphicsRootConstantBufferView(kRootCbBase + s * kRootCbPerStage + i, h.cb[s][i]); }
        D3D12_GPU_DESCRIPTOR_HANDLE g;
        if (h.cbTable[s]) { g.ptr = h.cbTable[s]; list->SetGraphicsRootDescriptorTable(s * 3, g); }
        if (h.samplerTable[s]) { g.ptr = h.samplerTable[s]; list->SetGraphicsRootDescriptorTable(s * 3 + 2, g); }
        if (h.srvCount[s]) { memcpy(cur[s], h.srv[s], h.srvCount[s] * sizeof cur[s][0]); table(s); }
    }
    if (h.vbCount) list->IASetVertexBuffers(0, h.vbCount, h.vbv);
    if (h.hasIb) list->IASetIndexBuffer(&h.ibv);
    const UINT64* w = c.words.get(); const UINT64* const end = w + c.used;
    while (w < end) {
        const UINT64 head = *w++; const UINT f = (UINT)head & 0xffff, views = (UINT)(head >> 16) & 0xff, draws = (UINT)(head >> 24);
        if (f & kRecPso) list->SetPipelineState(reinterpret_cast<ID3D12PipelineState*>((UINT_PTR)*w++));
        if (f & kRecScissor) scissor((f & kRecScissorOn) != 0);
        if (f & kRecBlend) { list->OMSetBlendFactor(reinterpret_cast<const float*>(w)); w += 2; }
        if (f & kRecStencil) list->OMSetStencilRef((UINT)*w++);
        if (f & kRecSampler) { D3D12_GPU_DESCRIPTOR_HANDLE g; g.ptr = *w++; list->SetGraphicsRootDescriptorTable(5, g); }
        if (f & kRecB9) list->SetGraphicsRootConstantBufferView(kRootCbBase + RootCbSlot(9), *w++);
        if (f & kRecB10) list->SetGraphicsRootConstantBufferView(kRootCbBase + RootCbSlot(10), *w++);
        if (f & kRecVsB2) list->SetGraphicsRootConstantBufferView(kRootCbBase + 2, *w++);
        if (f & kRecPsB2) list->SetGraphicsRootConstantBufferView(kRootCbBase + kRootCbPerStage + 2, *w++);
        if (views) {
            UINT changed = 0;
            for (UINT i = 0; i < views; ++i) { const UINT64 x = *w++; const UINT at = (UINT)(x >> 56), s = at >> 6 & 1; cur[s][at & 63] = reinterpret_cast<ShaderResourceView*>((UINT_PTR)(x & 0x00ffffffffffffffull)); changed |= 1u << s; }
            if (changed & 1) table(0);
            if (changed & 2) table(1);
        }
        if (f & (kRecVb1 | kRecVb2)) { const UINT n = (f & kRecVb2) ? 2u : 1u; list->IASetVertexBuffers(0, n, reinterpret_cast<const D3D12_VERTEX_BUFFER_VIEW*>(w)); w += n * 2; }
        if (f & kRecIb) { list->IASetIndexBuffer(reinterpret_cast<const D3D12_INDEX_BUFFER_VIEW*>(w)); w += 2; }
        if (f & kRecObj) list->SetGraphicsRoot32BitConstant(kRootObj, (UINT)*w++, 0);
        if (h.indexed) for (UINT i = 0; i < draws; ++i) { const UINT64 x = *w++; list->DrawIndexedInstanced((UINT)x, 1, (UINT)(x >> 32), 0, 0); }
        else for (UINT i = 0; i < draws; ++i) { const UINT64 x = *w++; list->DrawInstanced((UINT)x, 1, (UINT)(x >> 32), 0); }
    }
    const HRESULT closed = list->Close();
    if (FAILED(closed)) { static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: a command list of draw packets did not close: 0x%08lx (device state 0x%08lx)", closed, d12->GetDeviceRemovedReason()); }
}

// The submit when segments wait: every closed list of this context with the lists of its chunks after it, then the open
// list, in one ExecuteCommandLists and under one fence value (what the lists gave up is handed back with that value, as
// if they were one list; Device::runs moves once, so an object released meanwhile outlives all of them).
inline void Context::GeoSubmit(bool wait)
{
    hitch::Scope hs(hitch::kSubmit);
    if (geo.capturing) { geo.capturing = false; GeoChunkFlush(); }
    GeoJoin();
    // (an open list that has chunks is closed as a segment first: what Park puts in the common state would otherwise get there in a list
    // that runs before its chunks, which still use it; the transitions go in a list of their own after them, below)
    if (rec && rec->list && !geoChunks.empty()) GeoCloseSegment();
    UINT64 value;
    {
        std::lock_guard<std::mutex> hold(dev->submitLock);
        if (!geoParked.empty()) { if (SUCCEEDED(OpenRaw())) for (Res* r : geoParked) if (r->parked) RequireAll(r, D3D12_RESOURCE_STATE_COMMON); geoParked.clear(); }
        if (rec && rec->list) {
            Park(); HRESULT closed = rec->list->Close(); if (FAILED(closed)) { static std::atomic<int> said{ 0 }; if (said++ < 8) Log("native: a command list did not close: 0x%08lx after %llu draws (device state 0x%08lx)", closed, statDraws, dev->d12->GetDeviceRemovedReason()); }
            geoPending.push_back({ std::move(rec), std::move(geoChunks) }); geoChunks.clear();
        }
        CheckAlive(dev, "before a submit"); dev->SubmitInit(); CheckAlive(dev, "after the upload list of a submit");
        geoRun.clear(); std::vector<D3D12_RESOURCE_BARRIER> fix; std::vector<ComPtr<ID3D12GraphicsCommandList>> fixLists; std::vector<ComPtr<ID3D12CommandAllocator>> fixAllocators;
        const UINT64 done = dev->fence->GetCompletedValue();
        for (GeoSegment& s : geoPending) {
            fix.clear(); FixStates(*s.rec, fix);
            if (!fix.empty()) {
                ComPtr<ID3D12CommandAllocator> a; ComPtr<ID3D12GraphicsCommandList> l;
                if (!spares.empty() && spares.front().fence <= done) { a = spares.front().allocator; spares.pop_front(); a->Reset(); } else dev->d12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
                if (!geoFreeLists.empty()) { l = std::move(geoFreeLists.back()); geoFreeLists.pop_back(); l->Reset(a.Get(), nullptr); } else dev->d12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&l));
                if (l) { l->ResourceBarrier((UINT)fix.size(), fix.data()); l->Close(); geoRun.push_back(l.Get()); fixLists.push_back(l); } fixAllocators.push_back(a);
            }
            geoRun.push_back(s.rec->list.Get());
            for (GeoChunk* c : s.chunks) if (c->list) geoRun.push_back(c->list.Get());
        }
        subq::Flush(); if (!geoRun.empty()) dev->queue->ExecuteCommandLists((UINT)geoRun.size(), geoRun.data());
        CheckAlive(dev, "after a submit");
        if (tracing) { HRESULT state = dev->d12->GetDeviceRemovedReason(); if (FAILED(state)) { ReportLoss(dev, "a submit with lists from worker threads"); } trail.clear(); }
        value = ++dev->fenceValue; if (FAILED(dev->queue->Signal(dev->fence.Get(), value)) || dev->fence->GetCompletedValue() == ~0ull) { if (FAILED(dev->d12->GetDeviceRemovedReason())) ReportLoss(dev, "a submit with lists from worker threads"); }   // (a lost device completes every fence)
        for (auto& a : fixAllocators) spares.push_back({ value, a }); for (auto& l : fixLists) geoFreeLists.push_back(std::move(l));
        {
            std::lock_guard<std::mutex> blocks(dev->visible.lock);
            for (GeoSegment& s : geoPending) { for (UINT b : s.rec->blocks) dev->visible.busy.push_back({ value, b }); for (GeoChunk* c : s.chunks) for (UINT b : c->blocks) dev->visible.busy.push_back({ value, b }); }
            if (geoCarryBlock != ~0u) { dev->visible.busy.push_back({ value, geoCarryBlock }); geoCarryBlock = ~0u; }
        }
        ComPtr<ID3D12CommandAllocator> lastAllocator;
        for (GeoSegment& s : geoPending) {
            Recording& r = *s.rec; if (r.allocator != lastAllocator) { lastAllocator = r.allocator; spares.push_back({ value, r.allocator }); } dev->upload.Retire(r.retired, value);
            for (Query* q : r.queries) { q->endFence = value; q->Unpin(); }
            for (ResourceCore* c : r.stagingWritten) c->lastWriteFence = value;
            geoFreeLists.push_back(std::move(r.list));
            for (GeoChunk* c : s.chunks) { if (c->allocator) geoSpareAllocators.push_back({ value, std::move(c->allocator) }); if (c->list) geoFreeLists.push_back(std::move(c->list)); c->blocks.clear(); geoFreeChunks.push_back(c); }
            // the recording object is used again by a later list (its state entries went back to the context in FixStates)
            r.allocator.Reset(); r.id = ++g_recordings; r.blocks.clear(); r.blockUsed = kBlockDescriptors; r.retired.clear(); r.queries.clear(); r.stagingWritten.clear(); r.draws = 0;
            if (r.states.empty() && r.renames.empty() && geoSpareRecs.size() < 64) geoSpareRecs.push_back(std::move(s.rec));
        }
        if (spareLists.lists.empty() && !geoFreeLists.empty()) { spareLists.Give(geoFreeLists.back()); geoFreeLists.pop_back(); }
        geoPending.clear(); geoCarryStaging.clear(); geoOpen = false; geoAllocator.Reset();
        ++statSubmits; ++statGeoBatches; ++dev->runs;
    }
    if (wait) dev->WaitFor(value);
    if ((statSubmits & 7) == 0) dev->Collect();
}}   // namespace n11
