// See rt_fog.h. The shader headers come from rhi\build.ps1 / rhi\rt\test\build.ps1 in rhi\out\rt\.
#include "rt_fog.h"
#include <cmath>
#include <cstring>
#include "rt_fog_light_cs.h"
#include "rt_fog_sum_cs.h"

namespace rtp {

static const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

bool FogLight::Init(ID3D12Device5* device, ID3D12RootSignature* passesRoot)
{
    light_[0].Reset(); light_[1].Reset(); sum_.Reset(); psoLight_.Reset(); psoSum_.Reset(); reset_ = true; cur_ = 0;
    D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = passesRoot;
    d.CS.pShaderBytecode = kRtFogLightCs; d.CS.BytecodeLength = sizeof kRtFogLightCs; if (FAILED(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&psoLight_)))) { error_ = "pipeline state (light)"; return false; }
    d.CS.pShaderBytecode = kRtFogSumCs; d.CS.BytecodeLength = sizeof kRtFogSumCs; if (FAILED(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&psoSum_)))) { error_ = "pipeline state (sum)"; return false; }
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC t = {}; t.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; t.Width = W; t.Height = H * D; t.DepthOrArraySize = 1; t.MipLevels = 1; t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; t.SampleDesc.Count = 1; t.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    for (int i = 0; i < 3; ++i) {
        Microsoft::WRL::ComPtr<ID3D12Resource> r; if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &t, kRead, nullptr, IID_PPV_ARGS(&r)))) { error_ = "textures"; return false; }
        (i < 2 ? light_[i] : sum_) = r;   // (the sum last: Ready() is its being there)
    }
    return true;
}

void FogLight::Render(ID3D12GraphicsCommandList4* list, Passes& host, const Constants& c, bool reset)
{
    if (!Ready()) return;
    if (reset) reset_ = true;
    for (int i = 0; i < 4 && !reset_; i += 2) if (!(std::fabs(c.fog[0][i] - rows_[0][i]) <= 0.01f * std::fabs(rows_[0][i]))) reset_ = true;   // the slices lie elsewhere (row 41: x and z). Less than that is the weather on its way, a little every frame, and moves them by a fraction of a slice
    std::memcpy(rows_, c.fog, sizeof rows_);
    auto turn = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER x = {}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; x.Transition.StateBefore = a; x.Transition.StateAfter = b; list->ResourceBarrier(1, &x); };
    ID3D12Resource* const last = light_[cur_].Get(); cur_ ^= 1; ID3D12Resource* const now = light_[cur_].Get();
    { ID3D12Resource* in[6] = { nullptr, nullptr, last }; ID3D12Resource* out[3] = { now };
      turn(now, kRead, kWrite); host.Custom(list, psoLight_.Get(), "fog light", W, H * D, in, out, (reset_ ? 0u : 1u) | (missesDark ? 2u : 0u) | (sunIn ? 4u : 0u), history, true); turn(now, kWrite, kRead); }
    { ID3D12Resource* in[6] = { nullptr, nullptr, now }; ID3D12Resource* out[3] = { sum_.Get() };
      turn(sum_.Get(), kRead, kWrite); host.Custom(list, psoSum_.Get(), "fog sum", W, H, in, out, 0, 0, false); turn(sum_.Get(), kWrite, kRead); }
    reset_ = false;
}

}
