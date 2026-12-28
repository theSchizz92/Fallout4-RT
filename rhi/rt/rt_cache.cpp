// See rt_cache.h. The shader header (kRtCacheUpdateCs) comes from rhi\build.ps1 / rhi\rt\test\build.ps1 in rhi\out\rt\.
#include "rt_cache.h"
#include <cstring>
#include "rt_cache_update_cs.h"

using Microsoft::WRL::ComPtr;
namespace rtp {

namespace {
struct CacheCb {                   // rt_cache.hlsli: CacheCb
    float origin[3], cell;
    float levelDist; UINT mask, frame, flags;
    float scale, jitter; UINT history, budget;
    UINT evict, maxSamples; float spare; UINT debug;
    float near_[4], map[4]; UINT places[128];
};
static_assert(sizeof(CacheCb) == 608, "CacheCb must match rt_cache.hlsli");
enum : UINT { RC_RECURSE = 1, RC_ALWAYS = 2, RC_NOVIS = 4, RC_CHECK_ALL = 8, RC_ADD = 16, RC_AROUND = 32, RC_ONLYAT = 64, kWords = 12, kRow = 1024, kCbSlots = 64, kCbSize = 768 };
}

bool RadianceCache::Init(ID3D12Device5* device, ID3D12RootSignature* passesRoot, UINT log2Cells)
{
    table_.Reset(); cb_.Reset(); pso_.Reset(); cbAt_ = nullptr; frame_ = 0; clear_ = false; attached_ = false;
    if (log2Cells < 12) log2Cells = 12; if (log2Cells > 24) log2Cells = 24;
    cells_ = 1u << log2Cells; bytes_ = (UINT64)(cells_ + 1) * kWords * 4;
    D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = passesRoot; d.CS.pShaderBytecode = kRtCacheUpdateCs; d.CS.BytecodeLength = sizeof kRtCacheUpdateCs;
    if (FAILED(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&pso_)))) { error_ = "pipeline state"; return false; }
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC bd = {}; bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = bytes_; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    // (a committed resource starts as zeros: every cell free)
    if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&table_)))) { pso_.Reset(); error_ = "table"; return false; }
    hp.Type = D3D12_HEAP_TYPE_UPLOAD; bd.Width = kCbSlots * kCbSize; bd.Flags = D3D12_RESOURCE_FLAG_NONE;
    if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&cb_))) ||
        FAILED(cb_->Map(0, nullptr, reinterpret_cast<void**>(&cbAt_)))) { table_.Reset(); pso_.Reset(); error_ = "constant buffer"; return false; }
    return true;
}

void RadianceCache::Attach(Frame& frame, const float origin[3])
{
    if (!table_) return;
    const CacheSettings& s = settings; CacheCb c = {};
    memcpy(c.origin, origin, sizeof c.origin); c.cell = s.cell > 0.5f ? s.cell : 0.5f; c.levelDist = s.levelDistance > 1 ? s.levelDistance : 1;
    c.mask = cells_ - 1; c.frame = ++frame_;
    c.flags = (s.everyBounce ? RC_RECURSE : 0) | (s.mode >= 2 ? RC_ALWAYS : 0) | (s.visibility ? 0 : RC_NOVIS) | (s.checkEveryHit ? RC_CHECK_ALL : 0) | (s.addToAmbient ? RC_ADD : 0) | (s.nearOn ? RC_AROUND : 0) | (s.placesOn ? RC_ONLYAT : 0);
    memcpy(c.near_, s.nearAt, sizeof s.nearAt); if (s.placesOn) { c.map[0] = s.placesAt[0]; c.map[1] = s.placesAt[1]; c.map[2] = 1 / (s.placesCell > 1 ? s.placesCell : 1.0f); memcpy(c.places, s.places, sizeof c.places); }
    c.scale = s.scale >= 0 ? s.scale : 0; c.jitter = s.jitter < 0 ? 0 : s.jitter > 1 ? 1 : s.jitter;
    c.history = s.history < 1 ? 1 : s.history > 1024 ? 1024 : s.history; c.budget = s.budget < 1024 ? 1024 : s.budget;
    c.evict = s.evictAfter < 2 ? 2 : s.evictAfter > 4000 ? 4000 : s.evictAfter; c.maxSamples = s.maxSamples < 1 ? 1 : s.maxSamples > 64 ? 64 : s.maxSamples; c.debug = s.debug;
    cbSlot_ = (cbSlot_ + 1) % kCbSlots; memcpy(cbAt_ + cbSlot_ * kCbSize, &c, sizeof c);
    frame.cache = table_->GetGPUVirtualAddress(); frame.cacheCb = cb_->GetGPUVirtualAddress() + cbSlot_ * kCbSize; frame.c.flags |= FLAG_CACHE;
    attached_ = true;
}

void RadianceCache::Update(ID3D12GraphicsCommandList4* list, Passes& host)
{
    if (!table_ || !attached_) return;
    attached_ = false;
    D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = table_.Get();
    ID3D12Resource* none6[6] = {}; ID3D12Resource* none3[3] = {};
    list->ResourceBarrier(1, &b);   // (last frame's hits marked cells; so did anything earlier on this list)
    if (clear_) { clear_ = false; host.Custom(list, pso_.Get(), "gi cache clear", kRow, cells_ / kRow, none6, none3, 1, 0, false); list->ResourceBarrier(1, &b); }
    host.Custom(list, pso_.Get(), "gi cache update", kRow, cells_ / kRow, none6, none3, 0, 0, false);
    list->ResourceBarrier(1, &b);
}

}
