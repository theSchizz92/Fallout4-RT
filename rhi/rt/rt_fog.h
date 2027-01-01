// How much light reaches the fog indoors (F4RHI_FOGLIGHT; shaders rt_fog.hlsl, design and results docs\port\rt_fog.md). The class
// owns the volume's textures and its two pipelines and runs them through rtp::Passes::Custom, as rtp::RadianceCache does.
//
//     fog.Init(device, passes.RootSignature());              // once; the volume's size does not depend on the picture's
//     ... each frame ...
//     memcpy(frame.c.fog, rows, sizeof rows);                // before the frame goes to Passes::Begin: rows 41 to 46 of the game's per-frame constants (FogRows)
//     passes.Begin(list, frame);
//     cache.Update(list, passes);                            // (when there is a radiance cache: the volume's hits read it)
//     fog.Render(list, passes, frame.c, reset);
//     ... fog.Result() ...                                   // rt_fog.hlsli FogLit() reads it
#pragma once
#include "rt_passes.h"

namespace rtp {

// The game's six rows as the shaders take them: heights in scene space (up: PosAdjust's z, world height = scene height + up).
inline void FogRows(const float game[24], float up, float out[6][4])
{
    memcpy(out, game, 96); out[5][2] = game[22] - up * game[20]; out[5][3] = game[23] - up * game[21];
}

class FogLight {
public:
    enum { W = 128, H = 72, D = 24 };   // rt_fog.hlsli: FOG_W, FOG_H, FOG_D
    bool Init(ID3D12Device5* device, ID3D12RootSignature* passesRoot);   // false: see Error()
    const char* Error() const { return error_; }
    bool Ready() const { return sum_ != nullptr; }
    UINT history = 12;          // most frames a cell's light is averaged over (two rays each)
    bool missesDark = true;     // a ray that meets nothing meets no light (a room without a sky); false: the ambient, as the indirect light has it
    bool sunIn = false;         // the sun or the moon shines in (a room lit as if out of doors): c.sunColor from c.toSun lights the air and the surfaces round it
    void Reset() { reset_ = true; }   // nothing of last frame's volume is to be used
    void Render(ID3D12GraphicsCommandList4* list, Passes& host, const Constants& c, bool reset);   // two dispatches, "fog light" and "fog sum" to host.mark
    ID3D12Resource* Result() const { return sum_.Get(); }            // W x H * D, RGBA16F, NON_PIXEL_SHADER_RESOURCE: x the lit share up to the far edge of the slice
    ID3D12Resource* Light() const { return light_[cur_].Get(); }     // (for tests) the same size: the light in each cell, a: frames averaged
    UINT64 Bytes() const { return 3ull * W * H * D * 8; }

private:
    Microsoft::WRL::ComPtr<ID3D12Resource> light_[2], sum_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> psoLight_, psoSum_;
    float rows_[6][4] = {}; UINT cur_ = 0; bool reset_ = true;
    const char* error_ = "";
};

}
