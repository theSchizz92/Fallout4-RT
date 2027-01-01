// See rt_passes.h. Shader headers (k...Cs arrays) come from rhi\rt\test\build.ps1 (dxc, cs_6_5) in rhi\out\rt\.
#include "rt_passes.h"
#include "rt_nrd.h"
#include <d3dcompiler.h>
#include <vector>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include "rt_prep_cs.h"
#include "rt_shadow_cs.h"
#include "rt_gi_trace_cs.h"
#include "rt_gi_checker_cs.h"
#include "rt_gi_upsample_cs.h"
#include "rt_gi_downsample_cs.h"
#include "rt_temporal_cs.h"
#include "rt_temporal_sun_cs.h"
#include "rt_spots_give_cs.h"
#include "rt_spots_take_cs.h"
#include "rt_atrous_cs.h"
#include "rt_change_cs.h"
#include "rt_level_blocks_cs.h"
#include "rt_steady_cs.h"
#include "rt_level_cs.h"
#include "rt_lights_trace_cs.h"
#include "rt_lights_accumulate_cs.h"
#include "rt_lights_resolve_cs.h"
#include "rt_lights_down_cs.h"
#include "rt_lights_census_cs.h"

using Microsoft::WRL::ComPtr;
namespace rtp {

static_assert(sizeof(Constants) == 688, "Constants must match RtCb in rt_common.hlsli");
static_assert(sizeof(Light) == 64, "Light must match RtLight in rt_common.hlsli");
static_assert(sizeof(Instance) == 64, "Instance must match RtInstance in rt_common.hlsli");
enum { P_PREP, P_SHADOW, P_GI_TRACE, P_GI_UPSAMPLE, P_TEMPORAL, P_ATROUS, P_LS_TRACE, P_LS_ACCUMULATE, P_LS_RESOLVE, P_LS_DOWN, P_LS_CENSUS, P_GI_DOWNSAMPLE, P_CHANGE, P_LEVEL_BLOCKS, P_LEVEL, P_SPOTS_GIVE, P_SPOTS_TAKE, P_STEADY, P_GI_CHECKER, P_TEMPORAL_SUN, P_COUNT };
enum { kFrameSets = 4, kCbSlots = 64, kCbSize = 768 };
const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

// ---- blue noise: void-and-cluster (Ulichney 1993) on a 64 x 64 torus -------------------------------------------------
void MakeBlueNoise(unsigned char* out)
{
    const int S = 64, N = S * S; const float sigma = 1.9f;
    std::vector<float> lut(N), energy(N, 0.0f); std::vector<unsigned char> on(N, 0); std::vector<int> rank(N, 0);
    for (int y = 0; y < S; ++y) for (int x = 0; x < S; ++x) {
        int dx = x > S / 2 ? S - x : x, dy = y > S / 2 ? S - y : y; lut[y * S + x] = std::exp(-(dx * dx + dy * dy) / (2 * sigma * sigma));
    }
    auto set = [&](int p, bool v) {
        on[p] = v; int px = p % S, py = p / S; float sgn = v ? 1.0f : -1.0f;
        for (int y = 0; y < S; ++y) { const float* row = &lut[((y - py + S) % S) * S]; float* e = &energy[y * S];
            for (int x = 0; x < S; ++x) e[x] += sgn * row[(x - px + S) % S]; }
    };
    auto find = [&](bool among, bool highest) { int best = -1; float bv = 0;
        for (int p = 0; p < N; ++p) if ((on[p] != 0) == among && (best < 0 || (highest ? energy[p] > bv : energy[p] < bv))) { best = p; bv = energy[p]; }
        return best; };
    unsigned seed = 12345; int ones = N / 10;
    for (int k = 0; k < ones;) { seed = seed * 1664525u + 1013904223u; int p = (seed >> 8) % N; if (!on[p]) { set(p, true); ++k; } }
    for (int guard = 0; guard < 20000; ++guard) {   // even the starting pattern out: move the tightest point into the largest gap until that is where it came from
        int c = find(true, true); set(c, false); int v = find(false, false); set(v, true); if (v == c) break;
    }
    std::vector<unsigned char> start = on; std::vector<float> startEnergy = energy;
    for (int r = ones - 1; r >= 0; --r) { int c = find(true, true); set(c, false); rank[c] = r; }
    on = start; energy = startEnergy;
    for (int r = ones; r < N; ++r) { int v = find(false, false); set(v, true); rank[v] = r; }
    for (int p = 0; p < N; ++p) out[p] = (unsigned char)(rank[p] * 256 / N);
}

// ---- the light grid --------------------------------------------------------------------------------------------------
// A box of at most 32 x 32 x 16 cells around the lights within range, the cell's edge chosen so that the box holds them
// (64 units at least); a light is listed in every cell its sphere touches. If the lists come to more than half a
// million entries the cells are doubled until they do not.
void BuildLightGrid(const Light* lights, UINT count, const float* centre, float range, Constants& c, std::vector<UINT>& out, UINT orderAbove)
{
    out.clear(); c.gridDim[0] = c.gridDim[1] = c.gridDim[2] = 0; c.gridInvCell = 0; c.gridMin[0] = c.gridMin[1] = c.gridMin[2] = 0;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f }; UINT used = 0;
    auto inRange = [&](const Light& l) { if (!(l.radius > 0)) return false; float d2 = 0; for (int k = 0; k < 3; ++k) { const float d = l.pos[k] - centre[k]; d2 += d * d; } return d2 < (range + l.radius) * (range + l.radius); };
    for (UINT i = 0; i < count; ++i) { const Light& l = lights[i]; if (!inRange(l)) continue; ++used;
        for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], l.pos[k] - l.radius); hi[k] = (std::max)(hi[k], l.pos[k] + l.radius); } }
    if (!used) return;
    for (int k = 0; k < 3; ++k) { lo[k] = (std::max)(lo[k], centre[k] - range); hi[k] = (std::min)(hi[k], centre[k] + range); if (hi[k] < lo[k] + 1) hi[k] = lo[k] + 1; }
    const UINT maxDim[3] = { 32, 32, 16 }; float cell = 64;
    for (int k = 0; k < 3; ++k) cell = (std::max)(cell, (hi[k] - lo[k]) / maxDim[k]);
    std::vector<UINT> counts;
    for (int attempt = 0; attempt < 8; ++attempt, cell *= 2) {
        UINT dim[3]; for (int k = 0; k < 3; ++k) { dim[k] = (UINT)std::ceil((hi[k] - lo[k]) / cell); if (dim[k] < 1) dim[k] = 1; if (dim[k] > maxDim[k]) dim[k] = maxDim[k]; }
        const UINT cells = dim[0] * dim[1] * dim[2];
        // two passes over the same walk: count, then fill
        auto walk = [&](const Light& l, UINT index, bool fill) {
            int a[3], b[3];
            for (int k = 0; k < 3; ++k) { a[k] = (int)std::floor((l.pos[k] - l.radius - lo[k]) / cell); b[k] = (int)std::floor((l.pos[k] + l.radius - lo[k]) / cell);
                if (a[k] < 0) a[k] = 0; if (b[k] > (int)dim[k] - 1) b[k] = (int)dim[k] - 1; }
            for (int z = a[2]; z <= b[2]; ++z) for (int y = a[1]; y <= b[1]; ++y) for (int x = a[0]; x <= b[0]; ++x) {
                const float mn[3] = { lo[0] + x * cell, lo[1] + y * cell, lo[2] + z * cell }; float d2 = 0;   // the sphere against the cell's box
                for (int k = 0; k < 3; ++k) { const float v = l.pos[k] < mn[k] ? mn[k] - l.pos[k] : l.pos[k] > mn[k] + cell ? l.pos[k] - mn[k] - cell : 0; d2 += v * v; }
                if (d2 > l.radius * l.radius) continue;
                const UINT at = ((UINT)z * dim[1] + (UINT)y) * dim[0] + (UINT)x;
                if (fill) out[counts[at]++] = index; else ++counts[at];
            } };
        counts.assign(cells, 0);
        for (UINT i = 0; i < count; ++i) if (inRange(lights[i])) walk(lights[i], i, false);
        UINT64 total = 0; for (UINT v : counts) total += v;
        if (total > (512u << 10) && attempt < 7) continue;
        out.resize(cells + 1 + (size_t)total);
        UINT at = cells + 1; for (UINT i = 0; i < cells; ++i) { out[i] = at; at += counts[i]; counts[i] = out[i]; } out[cells] = at;
        for (UINT i = 0; i < count; ++i) if (inRange(lights[i])) walk(lights[i], i, true);
        for (int k = 0; k < 3; ++k) { c.gridMin[k] = lo[k]; c.gridDim[k] = dim[k]; } c.gridInvCell = 1 / cell;
        if (orderAbove) {   // the most a light can give a cell: its colour x its falloff at the cell's nearest point
            std::vector<std::pair<float, UINT>> keyed;
            for (UINT i = 0; i < cells; ++i) { const UINT n = out[i + 1] - out[i]; if (n <= orderAbove) continue;
                const UINT x = i % dim[0], y = (i / dim[0]) % dim[1], z = i / (dim[0] * dim[1]); const float mn[3] = { lo[0] + x * cell, lo[1] + y * cell, lo[2] + z * cell };
                keyed.clear();
                for (UINT j = 0; j < n; ++j) { const UINT index = out[out[i] + j]; const Light& l = lights[index]; float d2 = 0;
                    for (int k = 0; k < 3; ++k) { const float v = l.pos[k] < mn[k] ? mn[k] - l.pos[k] : l.pos[k] > mn[k] + cell ? l.pos[k] - mn[k] - cell : 0; d2 += v * v; }
                    const float xr = (std::min)(std::sqrt(d2) / l.radius, 1.0f), fall = (l.flags & LIGHT_SPOT) && l.exponent < 0 ? 1 - xr : 1 - (std::min)((std::max)(l.atten[0] + l.atten[1] * std::pow(xr, l.atten[2]), 0.0f), 1.0f);   // (the first: a light he carries, rt_lights.hlsl CarriedEgg)
                    keyed.push_back({ -(0.2126f * l.color[0] + 0.7152f * l.color[1] + 0.0722f * l.color[2]) * std::pow(fall, 2.2f), index }); }
                std::sort(keyed.begin(), keyed.end());
                for (UINT j = 0; j < n; ++j) out[out[i] + j] = keyed[j].second; }
        }
        return;
    }
}

// ---- resources -------------------------------------------------------------------------------------------------------
bool Passes::MakeTex(Tex& t, UINT w, UINT h, DXGI_FORMAT f)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = f;
    d.SampleDesc.Count = 1; d.Flags = f == DXGI_FORMAT_R8_UNORM ? D3D12_RESOURCE_FLAG_NONE : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    t.r.Reset();
    t.state = f == DXGI_FORMAT_R8_UNORM ? D3D12_RESOURCE_STATE_COPY_DEST : kRead;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, t.state, nullptr, IID_PPV_ARGS(&t.r)))) return false;
    bytes_ += (UINT64)w * h * (f == DXGI_FORMAT_R8_UNORM ? 1 : f == DXGI_FORMAT_R16G16_FLOAT ? 4 : 8);
    return true;
}
void Passes::Use(ID3D12GraphicsCommandList4* list, Tex& t, D3D12_RESOURCE_STATES s)
{
    if (t.state == s) return;
    D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = t.r.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = t.state; b.Transition.StateAfter = s;
    list->ResourceBarrier(1, &b); t.state = s;
}

bool Passes::Init(ID3D12Device5* device, UINT width, UINT height, UINT maxMaterialTextures)
{
    device_ = device; w_ = width; h_ = height; hw_ = (width + 1) / 2; hh_ = (height + 1) / 2; maxTex_ = maxMaterialTextures;
    bytes_ = 0; ownAt_[0] = ownAt_[1] = cur_ - 2;
    rw_ = rh_ = rhw_ = rhh_ = 0; reset_ = true; blueSent_ = false;   // (called again for another size: the blue noise texture is a new one and has to be filled again)
    inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    D3D12_DESCRIPTOR_RANGE pass[2] = {}, mat = {};
    pass[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; pass[0].NumDescriptors = kSrvs; pass[0].BaseShaderRegister = 4; pass[0].OffsetInDescriptorsFromTableStart = 0;
    pass[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; pass[1].NumDescriptors = kUavs; pass[1].BaseShaderRegister = 0; pass[1].OffsetInDescriptorsFromTableStart = kSrvs;
    mat.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; mat.NumDescriptors = maxTex_; mat.BaseShaderRegister = 0; mat.RegisterSpace = 1;
    D3D12_ROOT_PARAMETER p[11] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[1].Constants.ShaderRegister = 1; p[1].Constants.Num32BitValues = 4;
    for (int i = 0; i < 4; ++i) { p[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[2 + i].Descriptor.ShaderRegister = i; }   // t0 scene, t1 instances, t2 triangle attributes, t3 lights
    p[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[6].DescriptorTable.NumDescriptorRanges = 2; p[6].DescriptorTable.pDescriptorRanges = pass;
    p[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[7].DescriptorTable.NumDescriptorRanges = 1; p[7].DescriptorTable.pDescriptorRanges = &mat;
    D3D12_STATIC_SAMPLER_DESC s = {}; s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; s.MaxLOD = D3D12_FLOAT32_MAX;
    p[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[8].Descriptor.ShaderRegister = 14;   // t14 the light grid
    p[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; p[9].Descriptor.ShaderRegister = 8;     // u8 the radiance cache's table (rt_cache.hlsli)
    p[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[10].Descriptor.ShaderRegister = 3;   // b3 its constants
    D3D12_ROOT_SIGNATURE_DESC rd = {}; rd.NumParameters = 11; rd.pParameters = p; rd.NumStaticSamplers = 1; rd.pStaticSamplers = &s;
    ComPtr<ID3DBlob> blob, err;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, &err)) ||
        FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_)))) { error_ = "root signature"; return false; }

    static const struct { const unsigned char* code; size_t size; } shaders[P_COUNT] = {
        { kRtPrepCs, sizeof kRtPrepCs }, { kRtShadowCs, sizeof kRtShadowCs }, { kRtGiTraceCs, sizeof kRtGiTraceCs },
        { kRtGiUpsampleCs, sizeof kRtGiUpsampleCs }, { kRtTemporalCs, sizeof kRtTemporalCs }, { kRtAtrousCs, sizeof kRtAtrousCs },
        { kRtLightsTraceCs, sizeof kRtLightsTraceCs }, { kRtLightsAccumulateCs, sizeof kRtLightsAccumulateCs }, { kRtLightsResolveCs, sizeof kRtLightsResolveCs }, { kRtLightsDownCs, sizeof kRtLightsDownCs }, { kRtLightsCensusCs, sizeof kRtLightsCensusCs }, { kRtGiDownsampleCs, sizeof kRtGiDownsampleCs }, { kRtChangeCs, sizeof kRtChangeCs }, { kRtLevelBlocksCs, sizeof kRtLevelBlocksCs }, { kRtLevelCs, sizeof kRtLevelCs }, { kRtSpotsGiveCs, sizeof kRtSpotsGiveCs }, { kRtSpotsTakeCs, sizeof kRtSpotsTakeCs }, { kRtSteadyCs, sizeof kRtSteadyCs }, { kRtGiCheckerCs, sizeof kRtGiCheckerCs }, { kRtTemporalSunCs, sizeof kRtTemporalSunCs } };
    static_assert(P_COUNT <= kPipelines, "a place for every pipeline");
    for (int i = 0; i < P_COUNT; ++i) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = root_.Get(); d.CS.pShaderBytecode = shaders[i].code; d.CS.BytecodeLength = shaders[i].size;
        if (FAILED(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&pso_[i])))) { error_ = "pipeline state"; return false; }
    }

    D3D12_DESCRIPTOR_HEAP_DESC hd = {}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = kFrameSets * kPasses * kSlots + maxTex_; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_)))) { error_ = "descriptor heap"; return false; }
    for (UINT i = 0; i < maxTex_; ++i) SetMaterialTexture(i, nullptr);

    D3D12_HEAP_PROPERTIES up = {}; up.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bd = {}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = kCbSlots * kCbSize; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&cb_))) ||
        FAILED(cb_->Map(0, nullptr, reinterpret_cast<void**>(&cbAt_)))) { error_ = "constant buffer"; return false; }
    bd.Width = 64 * 256;   // zeros for the buffers a caller does not have; also carries the blue noise to its texture (rows 256 bytes apart)
    void* at = nullptr;
    if (FAILED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&blueUpload_))) ||
        FAILED(blueUpload_->Map(0, nullptr, &at))) { error_ = "upload buffer"; return false; }
    { unsigned char noise[4096]; MakeBlueNoise(noise); memset(at, 0, 64 * 256); for (int y = 0; y < 64; ++y) memcpy((unsigned char*)at + y * 256, noise + y * 64, 64); }
    bd.Width = 4096;
    if (FAILED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&dummy_)))) { error_ = "dummy buffer"; return false; }
    { void* z = nullptr; if (SUCCEEDED(dummy_->Map(0, nullptr, &z))) { memset(z, 0, 4096); dummy_->Unmap(0, nullptr); } }
    { D3D12_HEAP_PROPERTIES dp = {}; dp.Type = D3D12_HEAP_TYPE_DEFAULT; bd.Width = 65536; bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;   // never read or written: the shaders touch u8 only under RT_FLAG_CACHE
      if (FAILED(device->CreateCommittedResource(&dp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&noCache_)))) { error_ = "cache stand-in"; return false; } }

    const DXGI_FORMAT F = DXGI_FORMAT_R16G16B16A16_FLOAT, M = DXGI_FORMAT_R16G16_FLOAT;
    const bool gi = settings.giTextures; giRaw_.r.Reset(); giFull_.r.Reset(); giPrev_.r.Reset(); giFilt_[0].r.Reset();
    bool ok = MakeTex(blue_, 64, 64, DXGI_FORMAT_R8_UNORM) && MakeTex(shRaw_, w_, h_, F) && (!gi || (MakeTex(giRaw_, hw_, hh_, F) && MakeTex(giFull_, w_, h_, F) && MakeTex(giPrev_, hw_, hh_, F)));
    for (int i = 0; i < 2 && ok; ++i) ok = MakeTex(geo_[i], w_, h_, F) && MakeTex(geoHalf_[i], hw_, hh_, F);
    ok = ok && MakeTex(shFilt_[0], w_, h_, F) && (!gi || MakeTex(giFilt_[0], hw_, hh_, F));   // where a denoiser's result lands, NRD's too
    // the rest of the own denoiser's textures wait until it runs (OwnTextures): with NRD denoising a signal they are never made
    for (int i = 0; i < 2; ++i) { shHist_[i].r.Reset(); shMom_[i].r.Reset(); giHist_[i].r.Reset(); giMom_[i].r.Reset(); }
    shFilt_[1].r.Reset(); giFilt_[1].r.Reset(); giRawFull_.r.Reset(); giOutside_.r.Reset(); giLevel_[0].r.Reset(); giLevel_[1].r.Reset(); giDetail_[0].r.Reset(); giDetail_[1].r.Reset(); giChange_[0].r.Reset(); giChange_[1].r.Reset(); giGive_.r.Reset(); (void)M;
    if (!ok) { error_ = "textures"; return false; }
    return true;
}
bool Passes::OwnTextures(UINT scale)
{
    const DXGI_FORMAT F = DXGI_FORMAT_R16G16B16A16_FLOAT, M = scale == 1 ? DXGI_FORMAT_R16G16_FLOAT : F; const bool full = scale == 1;   // (the indirect light's moments: with what "change" adds up)
    const UINT w = full ? w_ : hw_, h = full ? h_ : hh_; Tex* hist = full ? shHist_ : giHist_; Tex* mom = full ? shMom_ : giMom_; Tex* filt = full ? shFilt_ : giFilt_;
    const bool ok = MakeTex(hist[0], w, h, F) && MakeTex(hist[1], w, h, F) && MakeTex(mom[0], w, h, M) && MakeTex(mom[1], w, h, M) && MakeTex(filt[1], w, h, F) && (full || (MakeTex(giChange_[0], (w + 7) / 8, (h + 7) / 8, F) && MakeTex(giChange_[1], (w + 7) / 8, (h + 7) / 8, F)));
    if (!ok) { for (int i = 0; i < 2; ++i) { hist[i].r.Reset(); mom[i].r.Reset(); } filt[1].r.Reset(); }
    ownAt_[full ? 0 : 1] = cur_ - 2;   // new textures hold nothing
    return ok;
}

void Passes::SetMaterialTexture(UINT index, ID3D12Resource* texture, DXGI_FORMAT format)
{
    if (index >= maxTex_) return;
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)(kFrameSets * kPasses * kSlots + index) * inc_;
    D3D12_SHADER_RESOURCE_VIEW_DESC v = {}; v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Texture2D.MipLevels = (UINT)-1;
    v.Format = texture ? (format ? format : texture->GetDesc().Format) : DXGI_FORMAT_R8G8B8A8_UNORM;
    device_->CreateShaderResourceView(texture, &v, h);
}

// ---- a dispatch ------------------------------------------------------------------------------------------------------
static DXGI_FORMAT ReadFormat(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16G16_TYPELESS: return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    default: return f;
    }
}
// Writes one dispatch's descriptor table (10 textures, 3 writable textures; null where there is none) and binds it.
void Passes::Tables(ID3D12GraphicsCommandList4* list, ID3D12Resource* const srv[kSrvs], ID3D12Resource* const uav[kUavs])
{
    UINT set = (cur_ % kFrameSets) * kPasses + (pass_++ % kPasses);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap_->GetCPUDescriptorHandleForHeapStart(); cpu.ptr += (SIZE_T)set * kSlots * inc_;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = heap_->GetGPUDescriptorHandleForHeapStart(); gpu.ptr += (UINT64)set * kSlots * inc_;
    for (int i = 0; i < kSrvs; ++i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC v = {}; v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Texture2D.MipLevels = 1;
        v.Format = srv[i] ? ReadFormat(srv[i]->GetDesc().Format) : DXGI_FORMAT_R16G16B16A16_FLOAT;
        if (i == 6 && srv[i] && extAFormat_) v.Format = extAFormat_;
        D3D12_CPU_DESCRIPTOR_HANDLE at = cpu; at.ptr += (SIZE_T)i * inc_; device_->CreateShaderResourceView(srv[i], &v, at);
    }
    for (int i = 0; i < kUavs; ++i) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC v = {}; v.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; v.Format = uav[i] ? uav[i]->GetDesc().Format : DXGI_FORMAT_R16G16B16A16_FLOAT;
        D3D12_CPU_DESCRIPTOR_HANDLE at = cpu; at.ptr += (SIZE_T)(kSrvs + i) * inc_; device_->CreateUnorderedAccessView(uav[i], nullptr, &v, at);
    }
    list->SetComputeRootDescriptorTable(6, gpu);
}
void Passes::Dispatch(ID3D12GraphicsCommandList4* list, int pipeline, const char* name, UINT w, UINT h, Tex* const own[kSrvs - 4], Tex* const uav[kUavs], UINT a, UINT b, float c, ID3D12Resource* extB, UINT bits, ID3D12Resource* extA, ID3D12Resource* extGeoPrev)
{
    ID3D12Resource* srv[kSrvs] = { blue_.r.Get(), frame_.depth, frame_.normal, frame_.motion }; ID3D12Resource* out[kUavs] = {};
    if (inMotionSlot_) { Use(list, *inMotionSlot_, kRead); srv[3] = inMotionSlot_->r.Get(); }
    for (int i = 4; i < kSrvs; ++i) if (own[i - 4]) { Use(list, *own[i - 4], kRead); srv[i] = own[i - 4]->r.Get(); }
    for (int i = 0; i < kUavs; ++i) if (uav[i]) { Use(list, *uav[i], kWrite); out[i] = uav[i]->r.Get(); }
    if (extB) srv[4 + 3] = extB;   // t_b
    if (extA) srv[4 + 2] = extA;   // t_a
    if (extGeoPrev) srv[4 + 1] = extGeoPrev;   // t_geoPrev
    Tables(list, srv, out);
    UINT k[4] = { a, b, 0, (reset_ ? 1u : 0u) | (pipeline == P_TEMPORAL && a == 2 && !(bits & 8) ? 2u : 0u) | bits }; memcpy(&k[2], &c, 4);   // bit 1: the indirect light's history test (rt_denoise.hlsl)
    list->SetPipelineState(pso_[pipeline].Get());
    list->SetComputeRoot32BitConstants(1, 4, k, 0);
    list->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    if (mark) mark(list, name);
}
void Passes::Custom(ID3D12GraphicsCommandList4* list, ID3D12PipelineState* pso, const char* name, UINT w, UINT h, ID3D12Resource* const srvIn[6], ID3D12Resource* const uavIn[3], UINT a, UINT b, bool gameTextures, ID3D12Resource* uav3, UINT c)
{
    ID3D12Resource* srv[kSrvs] = { blue_.r.Get(), gameTextures ? frame_.depth : nullptr, gameTextures ? frame_.normal : nullptr, gameTextures ? frame_.motion : nullptr };
    for (int i = 0; i < 6; ++i) srv[4 + i] = srvIn[i];
    ID3D12Resource* uav[kUavs] = { uavIn[0], uavIn[1], uavIn[2], uav3 };
    Tables(list, srv, uav);
    UINT k[4] = { a, b, c, 0 };
    list->SetPipelineState(pso); list->SetComputeRoot32BitConstants(1, 4, k, 0);
    list->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    if (mark) mark(list, name);
}

void Passes::Bind(ID3D12GraphicsCommandList4* list, const Frame& frame)
{
    frame_ = frame;
    // the rectangle the game rendered into (its render scale): every dispatch covers it and no more; when it changes,
    // last frame's textures hold another picture and nothing of them may be used
    { UINT rw = (UINT)frame_.c.size[0], rh = (UINT)frame_.c.size[1]; if (rw < 1 || rw > w_) rw = w_; if (rh < 1 || rh > h_) rh = h_;
      if (rw != rw_ || rh != rh_) reset_ = true;
      rw_ = rw; rh_ = rh; rhw_ = (rw + 1) / 2; rhh_ = (rh + 1) / 2;
      frame_.c.size[0] = (float)rw; frame_.c.size[1] = (float)rh; frame_.c.invSize[0] = 1.0f / rw; frame_.c.invSize[1] = 1.0f / rh; }
    if (!(frame_.c.geoNormalReach > 0)) frame_.c.geoNormalReach = 20000.0f;
    if ((frame_.c.flags & FLAG_TRANSMIT) && !(frame_.c.thinLayers > 0)) frame_.c.thinLayers = 3.0f;
    if (reset_) frame_.c.flags &= ~(FLAG_FEEDBACK | FLAG_LIT);   // nothing of last frame is to be trusted
    if (!frame_.lit) frame_.c.flags &= ~FLAG_LIT;
    if (settings.denoise && nrd && nrd->Ready() && (settings.nrdShadow || settings.nrdGi)) frame_.c.flags |= FLAG_OCCLUDER_DIST;   // the traces leave NRD its distances
    if (!frame_.cache || !frame_.cacheCb) frame_.c.flags &= ~FLAG_CACHE;
    if (!frame_.lights || !frame_.lightGrid) { if (!frame_.lights) frame_.c.lightCount = 0; frame_.c.gridDim[0] = frame_.c.gridDim[1] = frame_.c.gridDim[2] = 0; }
    if (!blueSent_) {
        blueSent_ = true;
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {}; dst.pResource = blue_.r.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = blueUpload_.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8_UNORM; src.PlacedFootprint.Footprint.Width = 64; src.PlacedFootprint.Footprint.Height = 64; src.PlacedFootprint.Footprint.Depth = 1; src.PlacedFootprint.Footprint.RowPitch = 256;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); Use(list, blue_, kRead);
    }
    cbSlot_ = (cbSlot_ + 1) % kCbSlots; memcpy(cbAt_ + cbSlot_ * kCbSize, &frame_.c, sizeof frame_.c);
    Restore(list);
}
void Passes::Restore(ID3D12GraphicsCommandList4* list)
{
    ID3D12DescriptorHeap* heaps[] = { heap_.Get() }; list->SetDescriptorHeaps(1, heaps);
    list->SetComputeRootSignature(root_.Get());
    list->SetComputeRootConstantBufferView(0, cb_->GetGPUVirtualAddress() + cbSlot_ * kCbSize);
    D3D12_GPU_VIRTUAL_ADDRESS none = dummy_->GetGPUVirtualAddress();
    list->SetComputeRootShaderResourceView(2, frame_.tlas);
    list->SetComputeRootShaderResourceView(3, frame_.instances ? frame_.instances : none);
    list->SetComputeRootShaderResourceView(4, frame_.triAttr ? frame_.triAttr : none);
    list->SetComputeRootShaderResourceView(5, frame_.lights ? frame_.lights : none);
    list->SetComputeRootShaderResourceView(8, frame_.lightGrid ? frame_.lightGrid : none);
    const bool cache = (frame_.c.flags & FLAG_CACHE) != 0;
    list->SetComputeRootUnorderedAccessView(9, cache ? frame_.cache : noCache_->GetGPUVirtualAddress());
    list->SetComputeRootConstantBufferView(10, cache ? frame_.cacheCb : cb_->GetGPUVirtualAddress() + cbSlot_ * kCbSize);
    D3D12_GPU_DESCRIPTOR_HANDLE mat = heap_->GetGPUDescriptorHandleForHeapStart(); mat.ptr += (UINT64)kFrameSets * kPasses * kSlots * inc_;
    list->SetComputeRootDescriptorTable(7, mat);
}
void Passes::Begin(ID3D12GraphicsCommandList4* list, const Frame& frame)
{
    Bind(list, frame);
    geoCur_ = cur_ & 1; prepFrame_ = cur_;
    Tex* srv[kSrvs - 4] = {}; Tex* uav[kUavs] = { &geo_[cur_ & 1], &geoHalf_[cur_ & 1], nullptr };
    Dispatch(list, P_PREP, "prep", rw_, rh_, srv, uav, 0, 0, 0);
    nrdBegun_ = false; nrdRan_ = 0; outsideRan_ = 0; giHeld_ = giHanded_ = false;
    if (frame_.c.flags & FLAG_OCCLUDER_DIST) {   // NRD's guides and camera (rt_nrd.h)
        Use(list, geo_[cur_ & 1], kRead);
        // Constants::clipToWorld has the projection's jitter in (the traces rebuild the point that was drawn); NRD
        // takes the matrices without it and the jitter beside them (docs\port\integration_w3.md)
        rtnrd::Camera cam; rtnrd::Denoiser::Unjitter(frame_.c.clipToWorld, frame_.c.jitter, rw_, rh_, cam.clipToWorld); memcpy(cam.worldToPrevClip, frame_.c.worldToPrevClip, sizeof cam.worldToPrevClip);
        cam.jitter[0] = frame_.c.jitter[0] * settings.nrdJitter; cam.jitter[1] = frame_.c.jitter[1] * settings.nrdJitter; cam.shadingNormal = settings.nrdShadingNormal;
        cam.frame = frame_.c.frame; cam.reset = reset_; cam.frameMs = frameMs;   // reset_: also set by a change of the rendered rectangle (Bind), so NRD starts afresh with the own denoiser
        cam.renderW = rw_; cam.renderH = rh_;   // the drawn corner of the targets
        nrdBegun_ = nrd->Begin(list, *this, cam);
    }
}
void Passes::Denoise(ID3D12GraphicsCommandList4* list, const char* what, UINT scale, Tex& raw, Tex* hist, Tex* mom, Tex* filt, Tex* geo, UINT maxHistory, float clampK, UINT iterations, float sigma, Tex** result, UINT d)
{
    UINT c = geoCur_, p = c ^ 1, w = scale == 1 ? rw_ : rhw_, h = scale == 1 ? rh_ : rhh_;
    char name[48];
    if (!hist[0].r && !OwnTextures(scale)) { error_ = "textures (the own denoiser's history)"; *result = &raw; return; }   // (out of memory: the raw trace)
    const bool sun = hist == shHist_, own = sun || hist == giHist_;   // (the local lights' chains keep their own account of a gap: lsLast_, lsReset_)
    UINT skipped = ~1u; UINT& ranAt = own ? ownAt_[sun ? 0 : 1] : skipped; const bool gap = own && ranAt + 1 != cur_; ranAt = cur_;   // did not run last frame (NRD had the signal, or the textures are new): no history
    const bool blocks = hist == giHist_ && giChange_[1].r;
    // white spots shared out over their neighbours (Settings::giSpots); filt[1] is free until the first round below
    const UINT share = hist == giHist_ && settings.giSpots > 0 && (giGive_.r || MakeTex(giGive_, hw_, hh_, DXGI_FORMAT_R32G32B32A32_FLOAT)) ? 64u : 0u; Tex* in = &raw;
    if (share) {
        { Tex* srv[kSrvs - 4] = { &geo[c], nullptr, &raw, nullptr, nullptr, nullptr }; Tex* uav[kUavs] = { &giGive_, nullptr, nullptr }; Dispatch(list, P_SPOTS_GIVE, "gi spots", w, h, srv, uav, scale, (UINT)(settings.giSpots * 4), 0); }
        { Tex* srv[kSrvs - 4] = { &geo[c], nullptr, &raw, &giGive_, nullptr, nullptr }; Tex* uav[kUavs] = { &filt[1], nullptr, nullptr }; Dispatch(list, P_SPOTS_TAKE, "gi spots", w, h, srv, uav, scale, 0, 0); }
        in = &filt[1];
    }
    { Tex* srv[kSrvs - 4] = { &geo[c], &geo[p], in, &hist[p], &mom[p], blocks ? &giChange_[p] : nullptr }; Tex* uav[kUavs] = { &hist[c], &mom[c], &filt[0] };
      snprintf(name, sizeof name, "%s temporal", what);
      Dispatch(list, sun ? P_TEMPORAL_SUN : P_TEMPORAL, name, w, h, srv, uav, scale, maxHistory | (hist == giHist_ ? settings.giYoung << 16 | settings.giYoungGain << 24 : 0u), clampK, nullptr, d | share | (gap ? 1u : 0u)); }
    if (blocks) { Tex* srv[kSrvs - 4] = { &geo[c], nullptr, &mom[c], &giChange_[p], nullptr, nullptr }; Tex* uav[kUavs] = { &giChange_[c], nullptr, nullptr }; Dispatch(list, P_CHANGE, "gi change", (w + 7) / 8, (h + 7) / 8, srv, uav, scale, 0, 0, nullptr, gap ? 1u : 0u); }
    for (UINT i = 0; i < iterations; ++i) {
        Tex* srv[kSrvs - 4] = { &geo[c], nullptr, &filt[i & 1], nullptr, nullptr, nullptr }; Tex* uav[kUavs] = { &filt[(i & 1) ^ 1], nullptr, nullptr };
        snprintf(name, sizeof name, "%s atrous %u", what, i);
        Dispatch(list, P_ATROUS, name, w, h, srv, uav, scale, 1u << i, sigma, nullptr, sun && settings.atrousSkipFlat ? 4u : d & 32u);
    }
    *result = &filt[iterations & 1];
}

void Passes::Shadow(ID3D12GraphicsCommandList4* list)
{
    Tex* srv[kSrvs - 4] = { &geo_[cur_ & 1] }; Tex* uav[kUavs] = { &shRaw_, nullptr, nullptr };
    const bool hand = Outside(HAND_SUN);
    Dispatch(list, P_SHADOW, "shadow trace", rw_, rh_, srv, uav, 0, 0, 0, nullptr, hand ? settings.sunNearest ? 0x300u : 0x100u : 0u);
    Tex* out = &shRaw_; nrdRan_ &= ~1u;
    if (hand) {
        Use(list, shRaw_, kRead); Use(list, shFilt_[0], kWrite);
        const HandOver h = { HAND_SUN, shRaw_.r.Get(), nullptr, shFilt_[0].r.Get(), nullptr, rw_, rh_, 1, reset_, &frame_.c };
        if (outside(list, h)) outsideRan_ |= HAND_SUN;
        Restore(list);
        if (outsideRan_ & HAND_SUN) { Use(list, shFilt_[0], kRead); shadowResult_ = shFilt_[0].r.Get(); return; }
    }
    if (settings.denoise && settings.nrdShadow && nrdBegun_ && !hand) {   // SIGMA; its result lands where the own denoiser's would
        rtnrd::ShadowArgs a; a.trace = shRaw_.r.Get(); memcpy(a.toLight, frame_.c.toSun, sizeof a.toLight); a.frames = settings.nrdShadowFrames; a.label = "shadow nrd";
        Use(list, shRaw_, kRead); Use(list, shFilt_[0], kWrite);
        if (nrd->Shadow(list, *this, nrdShadowSignal, a, shFilt_[0].r.Get())) { out = &shFilt_[0]; nrdRan_ |= 1; }
    }
    if (settings.denoise && !(nrdRan_ & 1)) Denoise(list, "shadow", 1, shRaw_, shHist_, shMom_, shFilt_, geo_, settings.shadowHistory, settings.shadowClamp, settings.shadowAtrous, settings.shadowSigma, &out);
    Use(list, *out, kRead); shadowResult_ = out->r.Get();
}

void Passes::Gi(ID3D12GraphicsCommandList4* list)
{
    UINT c = cur_ & 1, p = c ^ 1;
    if (!giRaw_.r) return;   // Settings::giTextures was off at Init
    // Settings::giFull (with the denoiser off): one ray at every pixel instead of every fourth, handed over as it is; the
    // half-resolution texture next frame's hits read for their further bounces is this frame's trace averaged 2 x 2.
    nrdRan_ &= ~2u;
    if (settings.giFull && !settings.denoise && (giRawFull_.r || MakeTex(giRawFull_, w_, h_, DXGI_FORMAT_R16G16B16A16_FLOAT))) {
        { Tex* srv[kSrvs - 4] = { &geo_[c], &geoHalf_[p], &giPrev_ }; Tex* uav[kUavs] = { &giRawFull_, nullptr, nullptr };
          Dispatch(list, P_GI_TRACE, "gi trace", rw_, rh_, srv, uav, 1, 0, 0, (frame_.c.flags & FLAG_LIT) ? frame_.lit : nullptr); }
        { Tex* srv[kSrvs - 4] = { &geo_[c], nullptr, &giRawFull_ }; Tex* uav[kUavs] = { &giPrev_, nullptr, nullptr };
          Dispatch(list, P_GI_DOWNSAMPLE, "gi feedback", rhw_, rhh_, srv, uav, 2, 0, 0); }
        Use(list, giRawFull_, kRead); Use(list, giPrev_, kRead);
        giResult_ = giRawFull_.r.Get(); giHalfResult_ = giPrev_.r.Get(); giHistory_ = giPrev_.r.Get();
        return;
    }
    giHanded_ = Outside(HAND_GI);
    { Tex* srv[kSrvs - 4] = { &geo_[c], &geoHalf_[p], &giPrev_ }; Tex* uav[kUavs] = { &giRaw_, nullptr, nullptr };
      const bool half = GiCheckered();   // (two pixels a thread)
      Dispatch(list, half ? P_GI_CHECKER : P_GI_TRACE, "gi trace", half ? (rhw_ + 1) / 2 : rhw_, rhh_, srv, uav, 2, 0, 0, (frame_.c.flags & FLAG_LIT) ? frame_.lit : nullptr, giHanded_ ? 0x100u : 0u); }
    if (giHanded_ && settings.giHold) { giHeld_ = true; return; }
    GiRest(list);
}
bool Passes::GiHandOver(ID3D12GraphicsCommandList4* list, HandOver& h)
{
    if (!giHanded_ || !giRaw_.r) return false;
    // (its result lands beside the own filter's textures, which runs as well: GiRest)
    const DXGI_FORMAT F = DXGI_FORMAT_R16G16B16A16_FLOAT; const bool beside = settings.scatter || settings.level || settings.metalMark;
    if (beside && !giOutside_.r && MakeTex(giOutside_, hw_, hh_, F) && !(MakeTex(giLevel_[0], (hw_ + 7) / 8, (hh_ + 7) / 8, F) && MakeTex(giLevel_[1], (hw_ + 7) / 8, (hh_ + 7) / 8, F))) giOutside_.r.Reset();
    giTo_ = beside && giOutside_.r ? &giOutside_ : &giFilt_[0];
    Use(list, giRaw_, kRead); Use(list, *giTo_, kWrite);
    h = { HAND_GI, giRaw_.r.Get(), nullptr, giTo_->r.Get(), nullptr, rhw_, rhh_, 2, reset_, &frame_.c };
    return true;
}
void Passes::GiFinish(ID3D12GraphicsCommandList4* list)
{
    if (!giHeld_) return;
    giHeld_ = false; Restore(list); GiRest(list);   // (other passes have set their own heap and root signature since)
}
// Everything after the trace: the denoiser, next frame's texture for further bounces, the step to full resolution.
void Passes::GiRest(ID3D12GraphicsCommandList4* list)
{
    const UINT c = cur_ & 1; Tex* out = &giRaw_; HandOver h;
    if (giHanded_ && GiHandOver(list, h)) {
        if (outside(list, h)) { out = giTo_; outsideRan_ |= HAND_GI; }
        Restore(list);
    }
    const bool taken = (outsideRan_ & HAND_GI) != 0;
    if (settings.denoise && settings.nrdGi && nrdBegun_ && !giHanded_) {   // ReLAX at half resolution
        rtnrd::RadianceArgs a; a.diffuse = giRaw_.r.Get(); a.frames = settings.nrdGiFrames; a.fastFrames = settings.nrdGiFastFrames; a.atrous = settings.nrdGiAtrous; a.prepassBlur = settings.nrdGiPrepass; a.label = "gi nrd";
        Use(list, giRaw_, kRead); Use(list, giFilt_[0], kWrite);
        if (nrd->Radiance(list, *this, nrdGiSignal, a, giFilt_[0].r.Get())) { out = &giFilt_[0]; nrdRan_ |= 2; }
    }
    if (settings.denoise && !taken && !(nrdRan_ & 2)) Denoise(list, "gi", 2, giRaw_, giHist_, giMom_, giFilt_, geoHalf_, settings.giHistory, settings.giClamp * (GiCheckered() ? 1.414f : 1.0f) /* half the samples around a pixel are copies: the mean's error is that much larger than their count says */, settings.giAtrous, settings.giSigma, &out, settings.scatter ? 32u : 0u);
    // The own filter runs beside the other denoiser: that one leaves grass and other tangles as raw as they came (it tells surfaces apart by their
    // normals), and its brightness wanders. So tangles are this filter's, metal too (Settings::metalMark), and so is the brightness of all the rest (rt_denoise.hlsl "level").
    if (taken && out == &giOutside_ && settings.giAtrous) {
        Tex* own = &giRaw_; Denoise(list, "gi", 2, giRaw_, giHist_, giMom_, giFilt_, geoHalf_, settings.giHistory, settings.giClamp, settings.giAtrous, settings.giSigma, &own, settings.scatter ? 32u : 0u);
        if (own != &giRaw_) {
            ID3D12Resource* const marks = settings.metalMark; const UINT metal = marks ? 2u : 0u;   // LEVEL_METAL
            if (settings.level) { Tex* srv[kSrvs - 4] = { &geoHalf_[c], nullptr, own, &giOutside_, nullptr, nullptr }; Tex* uav[kUavs] = { &giLevel_[0], &giLevel_[1], nullptr }; Dispatch(list, P_LEVEL_BLOCKS, "gi level", (rhw_ + 7) / 8, (rhh_ + 7) / 8, srv, uav, 2, metal, 0, nullptr, 0, nullptr, marks); }
            Tex* to = own == &giFilt_[0] ? &giFilt_[1] : &giFilt_[0]; Tex* srv[kSrvs - 4] = { &geoHalf_[c], nullptr, own, &giOutside_, &giLevel_[0], &giLevel_[1] }; Tex* uav[kUavs] = { to, nullptr, nullptr };
            Dispatch(list, P_LEVEL, "gi level", rhw_, rhh_, srv, uav, 2, (settings.level ? 1u : 0u) | metal, 0, nullptr, 0, nullptr, marks); out = to;
            const UINT p = c ^ 1;   // its detail, averaged over the frames, on the own filter's light
            if (settings.level && settings.levelFrames > 1 && (giDetail_[1].r || (MakeTex(giDetail_[0], hw_, hh_, DXGI_FORMAT_R16G16B16A16_FLOAT) && MakeTex(giDetail_[1], hw_, hh_, DXGI_FORMAT_R16G16B16A16_FLOAT)))) {
                Tex* sv[kSrvs - 4] = { &geoHalf_[c], &geoHalf_[p], own, to, &giDetail_[p], nullptr }; Tex* uv[kUavs] = { &giOutside_, &giDetail_[c], nullptr };
                Dispatch(list, P_STEADY, "gi level", rhw_, rhh_, sv, uv, 2, settings.levelFrames, 0, nullptr, steadyAt_ + 1 != cur_ ? 1u : 0u); steadyAt_ = cur_; out = &giOutside_;
            }
        }
    }
    Use(list, *out, D3D12_RESOURCE_STATE_COPY_SOURCE); Use(list, giPrev_, D3D12_RESOURCE_STATE_COPY_DEST);
    { D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {}; dst.pResource = giPrev_.r.Get(); src.pResource = out->r.Get(); D3D12_BOX box = { 0, 0, 0, rhw_, rhh_, 1 };
      list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box); }   // next frame's hits read it (further bounces); only the rendered rectangle
    // Settings::giHalfSplit (raw trace only): rare bright samples are cut to their neighbourhood and handed over on the one
    // traced pixel instead of as a 3 x 3 spot (rt_gi.hlsl, OutlierSplit). giFilt_[0] is free while no denoiser runs.
    Tex* up = out; const UINT gain = !settings.denoise ? (std::min)(settings.giHalfSplit, 255u) : 0;
    if (gain) { Tex* srv[kSrvs - 4] = { &geo_[c], &geoHalf_[c], out }; Tex* uav[kUavs] = { &giFilt_[0], nullptr, nullptr };
      Dispatch(list, P_GI_UPSAMPLE, "gi upsample", rhw_, rhh_, srv, uav, 2, 0x100 | ((std::min)(settings.giHalfSplitRank, 7u) << 9), settings.giHalfSplitK); up = &giFilt_[0]; }
    { Tex* srv[kSrvs - 4] = { &geo_[c], &geoHalf_[c], up }; Tex* uav[kUavs] = { &giFull_, nullptr, nullptr };
      Dispatch(list, P_GI_UPSAMPLE, "gi upsample", rw_, rh_, srv, uav, 2, gain | (gain && settings.giHalfSplitWhere ? 0x1000u : 0u), 0); }
    Use(list, giFull_, kRead); Use(list, *out, kRead);
    giResult_ = giFull_.r.Get(); giHalfResult_ = out->r.Get(); giHistory_ = giHist_[c].r.Get();
}

bool Passes::NrdRadiance(ID3D12GraphicsCommandList4* list, ID3D12Resource* noisy, ID3D12Resource* dest, bool reset)
{
    (void)reset;   // (NRD is told of a reset through Begin's camera; a reset of the caller's alone costs it a few frames of its own history tests)
    nrdRan_ &= ~2u;
    if (!(settings.denoise && settings.nrdGi && nrdBegun_) || !noisy || !dest) return false;
    Restore(list);   // rt_nrd.cpp's own passes go through this object's root signature
    rtnrd::RadianceArgs a; a.diffuse = noisy; a.frames = settings.nrdGiFrames; a.fastFrames = settings.nrdGiFastFrames; a.atrous = settings.nrdGiAtrous; a.prepassBlur = settings.nrdGiPrepass; a.label = "gi nrd";
    if (!nrd->Radiance(list, *this, nrdGiSignal, a, dest)) return false;
    nrdRan_ |= 2; return true;
}

void Passes::End(ID3D12GraphicsCommandList4*)
{
    ++cur_; reset_ = false;
}

// ---- local lights ----------------------------------------------------------------------------------------------------
UINT MaxCellLights(const Constants& c, const std::vector<UINT>& grid)
{
    if (!c.gridDim[0]) return c.lightCount;
    const size_t cells = (size_t)c.gridDim[0] * c.gridDim[1] * c.gridDim[2]; UINT most = 0;
    if (grid.size() < cells + 1) return 0;
    for (size_t i = 0; i < cells; ++i) most = (std::max)(most, grid[i + 1] - grid[i]);
    return most;
}
ID3D12Resource* Passes::Geo(ID3D12GraphicsCommandList4* list) { Use(list, geo_[geoCur_], kRead); return geo_[geoCur_].r.Get(); }
bool Passes::LightsCensus(ID3D12GraphicsCommandList4* list, const Frame& frameIn, const LightsIn& in)
{
    if (!in.albedo || !in.material) { error_ = "lights census: albedo and material are needed"; return false; }
    Frame frame = frameIn; frame.lightGrid = 0; if (frame.c.lightCount > kCensusLights) frame.c.lightCount = kCensusLights;
    const DXGI_FORMAT F = DXGI_FORMAT_R32G32B32A32_FLOAT;
    if (!lsCen_.r && !MakeTex(lsCen_, kCensusLights, kCensusRows, F)) { error_ = "lights census texture"; return false; }
    D3D12_RESOURCE_DESC td = lsCen_.r->GetDesc(); D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {}; UINT64 total = 0;
    device_->GetCopyableFootprints(&td, 0, 1, 0, &fp, nullptr, nullptr, &total);
    if (!lsCenRead_) {
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd = {}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&lsCenRead_)))) { error_ = "lights census read-back buffer"; return false; }
    }
    lsCenPitch_ = fp.Footprint.RowPitch;
    const bool wasReset = reset_; const UINT rwWas = rw_, rhWas = rh_;
    Bind(list, frame);
    if (rwWas == rw_ && rhWas == rh_) reset_ = wasReset;   // (the census is no reason to start the history afresh)
    { Tex* srv[kSrvs - 4] = {}; Tex* uav[kUavs] = { &lsCen_, nullptr, nullptr, nullptr };
      extAFormat_ = in.albedoFormat; Dispatch(list, P_LS_CENSUS, "lights census", kCensusLights, kCensusRows, srv, uav, kCensusCols, kCensusRows, 0, in.material, 0, in.albedo); extAFormat_ = DXGI_FORMAT_UNKNOWN; }
    Use(list, lsCen_, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {}; dst.pResource = lsCenRead_.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp;
    src.pResource = lsCen_.r.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    Use(list, lsCen_, kRead);
    lsCenAsked_ = true;
    return true;
}
bool Passes::LightsCensusRead(float* weight, float* lit, UINT count, float* reach)
{
    if (!lsCenAsked_ || !lsCenRead_) return false;
    const unsigned char* at = nullptr; D3D12_RANGE all = { 0, (SIZE_T)lsCenPitch_ * kCensusRows };
    if (FAILED(lsCenRead_->Map(0, &all, reinterpret_cast<void**>(const_cast<unsigned char**>(&at)))) || !at) return false;
    for (UINT i = 0; i < count; ++i) { double w = 0, n = 0;
        if (i < kCensusLights) for (UINT y = 0; y < kCensusRows; ++y) { const float* t = reinterpret_cast<const float*>(at + (size_t)y * lsCenPitch_) + (size_t)i * 4; w += t[0]; n += t[1]; if (reach) reach[(size_t)i * kCensusRows + y] = t[2]; }
        else if (reach) for (UINT y = 0; y < kCensusRows; ++y) reach[(size_t)i * kCensusRows + y] = 65504.0f;
        weight[i] = (float)w; lit[i] = (float)n; }
    D3D12_RANGE none = { 0, 0 }; lsCenRead_->Unmap(0, &none); lsCenAsked_ = false;
    return true;
}
bool Passes::LsNeed(Tex& t, UINT w, UINT h, DXGI_FORMAT f)
{
    if (t.r) { const D3D12_RESOURCE_DESC d = t.r->GetDesc(); if (d.Width == w && d.Height == h && d.Format == f) return true; }
    const UINT64 counted = bytes_; const bool made = MakeTex(t, w, h, f); bytes_ = counted;   // (TextureBytes() is Init's and the own denoiser's; these are LightsBytes())
    if (!made) { error_ = "lights textures"; return false; }
    lsReset_ = true;                                       // (a new texture holds nothing of last frame)
    return true;
}
bool Passes::Lights(ID3D12GraphicsCommandList4* list, const Frame& frameIn, const LightsIn& in)
{
    if (!in.albedo || !in.material) { error_ = "lights: albedo and material are needed"; return false; }
    if (lsLast_ + 1 != prepFrame_) lsReset_ = true;        // the pass did not run last frame: its history is of another time
    // What runs this frame. `den`: the shares are denoised. `carry`: things of last frame are used (the centring on
    // last frame's shares, reservoirs, the average of an estimated unshadowed light).
    Frame frame = frameIn;
    const bool noRays = (frame.c.lsFlags & LS_NOSHADOW) != 0;
    const bool hand = Outside(HAND_LIGHTS) && settings.lightsDenoise && !settings.lightsRaw && !noRays && in.view == 0;   // the raw estimates, put together, go to Passes::outside
    if (hand) frame.c.flags |= FLAG_WHITE_NOISE;
    const bool userRaw = hand || settings.lightsRaw || !(settings.denoise && settings.lightsDenoise);
    const bool den = !userRaw && !noRays && in.view != 2;
    const bool carry = !userRaw && !lsHookRaw_;
    const bool half = den && !denoiser && settings.lightsHalf;
    const bool centre = den && carry && (frame.c.lsFlags & LS_CENTRE);
    const bool signal = den && denoiser && settings.lightsSignal;
    const bool reuse = in.estimate && carry && !signal && (frame.c.lsFlags & (LS_TEMPORAL | LS_SPATIAL));
    const bool accumulate = in.estimate && carry;
    if (!centre) frame.c.lsFlags &= ~LS_CENTRE;
    if (!reuse) frame.c.lsFlags &= ~(LS_TEMPORAL | LS_SPATIAL);
    frame.c.lsFlags = signal ? frame.c.lsFlags | LS_SIGNAL : frame.c.lsFlags & ~LS_SIGNAL;
    const bool wasReset = reset_;
    Bind(list, frame);
    const UINT rw = rw_, rh = rh_, sw = half ? rhw_ : rw_, sh = half ? rhh_ : rh_;
    Tex* all[] = { &lsRaw_, &lsHalf_, &lsSig_, &lsRes_[0], &lsRes_[1], &lsUd_, &lsUs_, &lsAccD_[0], &lsAccD_[1], &lsAccS_[0], &lsAccS_[1], &lsHistD_[0], &lsHistD_[1], &lsMomD_[0], &lsMomD_[1], &lsFiltD_[0], &lsFiltD_[1],
                   &lsHistS_[0], &lsHistS_[1], &lsMomS_[0], &lsMomS_[1], &lsFiltS_[0], &lsFiltS_[1], &lsOutD_, &lsOutS_, &lsShare_[0], &lsShare_[1] };
    if (rw != lsW_ || rh != lsH_) { for (Tex* t : all) t->r.Reset(); lsW_ = rw; lsH_ = rh; lsReset_ = true; }   // another render scale: everything is made again at its size
    const DXGI_FORMAT F = DXGI_FORMAT_R16G16B16A16_FLOAT, M = DXGI_FORMAT_R16G16_FLOAT;
    const int chains = settings.lightsSpecular ? 2 : 1;
    auto chain = [&](int ch, UINT w, UINT h) { Tex* hist = ch ? lsHistS_ : lsHistD_; Tex* mom = ch ? lsMomS_ : lsMomD_; Tex* filt = ch ? lsFiltS_ : lsFiltD_; bool ok = true;
        for (int i = 0; i < 2 && ok; ++i) ok = LsNeed(hist[i], w, h, F) && LsNeed(mom[i], w, h, M) && LsNeed(filt[i], w, h, F); return ok; };
    bool ok = LsNeed(lsRaw_, rw, rh, F) && LsNeed(lsUd_, rw, rh, F) && LsNeed(lsUs_, rw, rh, F) && LsNeed(lsOutS_, rw, rh, F);
    if (ok && reuse) ok = LsNeed(lsRes_[0], rw, rh, F) && LsNeed(lsRes_[1], rw, rh, F);
    if (ok && accumulate) ok = LsNeed(lsAccD_[0], rw, rh, F) && LsNeed(lsAccD_[1], rw, rh, F) && LsNeed(lsAccS_[0], rw, rh, F) && LsNeed(lsAccS_[1], rw, rh, F);
    if (ok && den) ok = LsNeed(lsShare_[0], sw, sh, F) && LsNeed(lsShare_[1], sw, sh, F);
    if (ok && den && !denoiser) for (int ch = 0; ch < chains && ok; ++ch) ok = chain(ch, sw, sh);
    if (ok && half) ok = LsNeed(lsHalf_, sw, sh, F);
    if (ok && signal) ok = LsNeed(lsSig_, rw, rh, F) && LsNeed(lsFiltD_[0], rw, rh, F);
    if (ok && !den) ok = LsNeed(lsOutD_, rw, rh, F);
    // The player's own light with its rays every other frame (Constants::pad2 >= 1 and pad1 bits 2..3, rt_pipboy.h), while
    // nothing is denoised here: the one-ray estimates are written to lsShare_[c] (free then) in place of lsRaw_, so that
    // the next frame's trace finds them (rawT below). p_b bit 0 tells the trace that last frame's are there.
    const bool hold = !den && !noRays && !hand && frame.c.pad2 >= 1.0f && (((UINT)frame.c.pad1 >> 2) & 3u) != 0 && in.view == 0;
    if (ok && hold) ok = LsNeed(lsShare_[0], rw, rh, F) && LsNeed(lsShare_[1], rw, rh, F);
    if (!ok) { reset_ = wasReset; return false; }
    const bool holdPrev = hold && !lsReset_ && lsHeldAt_ + 1 == prepFrame_;
    reset_ = lsReset_ || !carry;
    const UINT c = geoCur_, p = c ^ 1; const Constants& k = frame_.c;
    // Reservoirs and averages are written only while a cell holds more lights than are looked at: after a break the textures are of an older time (StarMrGamer, pull request 28).
    const bool resPrev = reuse && !lsReset_ && lsResAt_ + 1 == prepFrame_, accPrev = accumulate && !lsReset_ && lsAccAt_ + 1 == prepFrame_;
    if (reuse) lsResAt_ = prepFrame_; if (accumulate) lsAccAt_ = prepFrame_;
    Tex* const rawT = hold ? &lsShare_[c] : &lsRaw_; if (hold) lsHeldAt_ = prepFrame_;
    { Tex* srv[kSrvs - 4] = { &geo_[c], &geo_[p], nullptr, nullptr, resPrev ? &lsRes_[p] : nullptr, centre || holdPrev ? &lsShare_[p] : nullptr }; Tex* uav[kUavs] = { rawT, signal ? &lsSig_ : reuse ? &lsRes_[c] : nullptr, &lsUd_, &lsUs_ };
      extAFormat_ = in.albedoFormat; Dispatch(list, P_LS_TRACE, "lights trace", rw, rh, srv, uav, half ? 1u : 0u, holdPrev ? 1u : 0u, 0, in.material, 0, in.albedo); extAFormat_ = DXGI_FORMAT_UNKNOWN; }
    Tex* ud = &lsUd_; Tex* us = &lsUs_;
    if (accumulate) {
        Tex* srv[kSrvs - 4] = { &geo_[c], &geo_[p], &lsUd_, &lsUs_, accPrev ? &lsAccD_[p] : nullptr, accPrev ? &lsAccS_[p] : nullptr }; Tex* uav[kUavs] = { &lsAccD_[c], &lsAccS_[c], nullptr, nullptr };
        Dispatch(list, P_LS_ACCUMULATE, "lights accumulate", rw, rh, srv, uav, 0, (std::max)(settings.lightsHistory, 1u), 0);
        ud = &lsAccD_[c]; us = &lsAccS_[c];
    }
    // The shares: where the diffuse light's come from (rgb) and where the specular light's (sBits says which channel).
    Tex* shareD = rawT; Tex* shareS = rawT; UINT sBits = 2048;   // 2048: t_b's alpha
    if (den) {
        Tex* noisy = &lsRaw_;
        if (half) { Tex* srv[kSrvs - 4] = { &geo_[c], nullptr, &lsRaw_, &lsUd_, &lsUs_ }; Tex* uav[kUavs] = { &lsHalf_, nullptr, nullptr, nullptr };
                    Dispatch(list, P_LS_DOWN, "lights down", sw, sh, srv, uav, 0, 0, 0); noisy = &lsHalf_; }
        int rawAnswers = 0; bool signalDone = false;
        if (signal) {   // one job for both shares: the signal SIGMA takes
            Use(list, lsRaw_, kRead); Use(list, lsSig_, kRead); Use(list, lsFiltD_[0], kWrite); Use(list, geo_[c], kRead); Use(list, geo_[p], kRead);
            DenoiseJob j = { "lights signal", false, reset_, lsRaw_.r.Get(), lsFiltD_[0].r.Get(), frame_.depth, frame_.normal, frame_.motion, in.material, geo_[c].r.Get(), geo_[p].r.Get(), rw, rh, &frame_.c, lsSig_.r.Get(), 2 * frame_.c.lsLightSize };
            const int answer = denoiser(list, j); Bind(list, frame);
            if (answer == DENOISE_DONE) { signalDone = true; shareD = shareS = &lsFiltD_[0]; sBits = 512; }
        }
        for (int ch = 0; ch < chains && !signalDone; ++ch) {
            Tex* hist = ch ? lsHistS_ : lsHistD_; Tex* mom = ch ? lsMomS_ : lsMomD_; Tex* filt = ch ? lsFiltS_ : lsFiltD_; Tex* out = nullptr;
            int answer = DENOISE_BUILTIN;
            if (denoiser) {
                if (!LsNeed(filt[0], rw, rh, F)) { reset_ = wasReset; return false; }
                Use(list, lsRaw_, kRead); Use(list, filt[0], kWrite); Use(list, geo_[c], kRead); Use(list, geo_[p], kRead);
                DenoiseJob j = { ch ? "lights specular" : "lights diffuse", ch != 0, reset_, lsRaw_.r.Get(), filt[0].r.Get(), frame_.depth, frame_.normal, frame_.motion, in.material, geo_[c].r.Get(), geo_[p].r.Get(), rw, rh, &frame_.c };
                answer = denoiser(list, j);
                Bind(list, frame);                         // the denoiser may have set its own heap and root signature
                if (answer == DENOISE_DONE) out = &filt[0];
                if (answer == DENOISE_RAW) ++rawAnswers;
            }
            if (answer == DENOISE_BUILTIN) {
                if (denoiser) { const bool was = lsReset_; if (!chain(ch, rw, rh)) { reset_ = wasReset; return false; } if (lsReset_ && !was) reset_ = true; }
                Denoise(list, ch ? "lights specular" : "lights diffuse", half ? 2 : 1, *noisy, hist, mom, filt, half ? geoHalf_ : geo_, settings.lightsHistory, settings.lightsClamp, settings.lightsAtrous, settings.lightsSigma, &out, (ch ? 16u : 0u) | 8u | (settings.scatter ? 32u : 0u));   // bit 3: the shadow kind of history clamp at half resolution too
            }
            if (out) { if (ch) { shareS = out; sBits = 0; } else shareD = out; }
        }
        if (chains == 1 && shareD != &lsRaw_) { shareS = shareD; sBits = 512; }   // the specular share follows the diffuse one (its luma)
        lsHookRaw_ = denoiser && rawAnswers == chains;
    } else lsHookRaw_ = false;
    // (the one-ray estimates are in lsRaw_; when resolve does not read them the diffuse picture is written over them)
    Tex* outD = rawT;
    if (shareD == rawT || shareS == rawT || half) { if (!LsNeed(lsOutD_, rw, rh, F)) { reset_ = wasReset; return false; } outD = &lsOutD_; }
    { UINT a = (in.view & 255) | sBits | (half ? 1024u : 0u);
      Tex* srv[kSrvs - 4] = { &geo_[c], half ? &geoHalf_[c] : nullptr, shareD, shareS, ud, us }; Tex* uav[kUavs] = { outD, &lsOutS_, den ? &lsShare_[c] : nullptr, nullptr };
      inMotionSlot_ = half ? &lsRaw_ : nullptr;            // (rt_lights.hlsl: t_own)
      Dispatch(list, P_LS_RESOLVE, "lights resolve", rw, rh, srv, uav, a, 0, shareD == rawT ? 0.0f : k.lsSnap); inMotionSlot_ = nullptr; }
    Use(list, *outD, kRead); Use(list, lsOutS_, kRead); if (den) Use(list, lsShare_[c], kRead);
    lsDiffuse_ = outD->r.Get(); lsSpecular_ = lsOutS_.r.Get(); lsShares_ = den ? lsShare_[c].r.Get() : nullptr;
    outsideRan_ &= ~HAND_LIGHTS;
    if (hand) {
        const HandOver h = { HAND_LIGHTS, lsDiffuse_, lsSpecular_, lsDiffuse_, lsSpecular_, rw, rh, 1, lsReset_, &frame_.c };
        if (outside(list, h)) outsideRan_ |= HAND_LIGHTS;
        Restore(list);
    }
    lsBytes_ = 0; for (Tex* t : all) if (t->r) { const D3D12_RESOURCE_DESC d = t->r->GetDesc(); lsBytes_ += d.Width * d.Height * (d.Format == M ? 4u : 8u); }
    lsLast_ = prepFrame_; lsReset_ = false; reset_ = wasReset;
    return true;
}

}