// World-space radiance cache: the further bounces of the indirect light, on screen or not (check R10; design and
// results in docs\port\rt_bounces.md). Shaders: rt_cache.hlsli (the lookup, compiled into every shader that includes
// rt_gi.hlsl: rtp::Passes::Gi and rtp::RestirGi both shade their hits with its Shade()) and rt_cache.hlsl (the update).
// The class owns the table (one buffer, always in UNORDERED_ACCESS) and one pipeline; it runs its update through
// rtp::Passes::Custom, so it has no root signature, heap or scene bindings of its own.
//
//     cache.Init(device, passes.RootSignature());            // once; the table outlives resizes of the passes
//     ... each frame ...
//     cache.Attach(frame, origin);                           // before the frame goes to Passes::Begin / RestirGi::Render
//     passes.Begin(list, frame);                             // (or Bind)
//     cache.Update(list, passes);                            // before anything that shades hits: Passes::Gi, RestirGi::Render
// Without Attach a frame's hits are shaded exactly as before the cache existed.
#pragma once
#include "rt_passes.h"

namespace rtp {

struct CacheSettings {
    UINT mode = 1;                 // 1: hits the screen has no answer for take their further bounces from the cache; 2: every hit does (the screen's last-frame light is not used)
    bool everyBounce = true;       // the cache's own rays read the cache at their hits. false: it holds one bounce, so a pixel gets two
    bool visibility = true;        // a hit uses a cell only if it sees the cell's anchor (false, for comparison: light crosses walls a cell straddles)
    bool checkEveryHit = false;    // the anchor ray at every hit, also in cells that have long had no wall in them (dearer; closes the one-off gap described in rt_cache.hlsli)
    bool addToAmbient = false;     // a hit keeps its share of the ambient (Constants::offscreenBounce) and the cell's light comes on top; false: the cell's light replaces it. A share of the ambient at every hit is a light source like any other: the sum stays finite while surfaces reflect less than all
    float cell = 16.0f;            // edge of the smallest cells, scene units (16 = 23 cm in the game)
    float levelDistance = 1024.0f; // cells within this distance of the camera are the smallest; the edge doubles with each doubling beyond
    float scale = 1.0f;            // LOOK CONTROL, not physical: multiplies what hits take from the cache (the cache itself stays physical, so no value makes it run away)
    float jitter = 0.5f;           // lookups are shifted at random by up to this share of a cell's edge (0: cells show as squares where they are the only light)
    UINT history = 4;              // updates a cell's light is averaged over: how fast it follows a change against how steady it is
    UINT budget = 65536;           // rays the update may start a frame (each also costs its hit's shadow rays)
    UINT maxSamples = 8;           // most rays one cell sends a frame (when the budget allows)
    UINT evictAfter = 600;         // frames without a hit asking before a cell is freed
    bool nearOn = false; float nearAt[3] = {};   // the cells are the smallest round this point (scene space) instead of round the camera
    bool placesOn = false; float placesAt[2] = {}, placesCell = 64; UINT places[128] = {};   // hits ask the cache only where this map of 64 x 64 cells has a bit (row by row; placesAt: its corner in the space of Attach's origin). Everywhere else they are shaded as without it
    UINT debug = 0;                // 1: rtp::Passes::Gi's result is the cache's light at the visible surface (magenta: no answer)
};

class RadianceCache {
public:
    bool Init(ID3D12Device5* device, ID3D12RootSignature* passesRoot, UINT log2Cells = 19);   // false: see Error(). 48 bytes a cell
    const char* Error() const { return error_; }
    bool Ready() const { return table_ != nullptr; }
    void Reset() { clear_ = true; }                 // everything forgotten at the next Update
    CacheSettings settings;
    // Points the frame at the cache and sets FLAG_CACHE. origin: this frame's scene space + origin is a space in which the
    // world stands still from frame to frame (f4rhi: PosAdjust; a renderer whose scene space is the world: zeros).
    void Attach(Frame& frame, const float origin[3]);
    void Update(ID3D12GraphicsCommandList4* list, Passes& host);   // one dispatch, named "gi cache update" to host.mark
    UINT64 Bytes() const { return bytes_; }
    UINT Cells() const { return cells_; }
    ID3D12Resource* Table() const { return table_.Get(); }   // for tests: Cells() + 1 records of 12 UINTs (rt_cache.hlsli)

private:
    Microsoft::WRL::ComPtr<ID3D12Resource> table_, cb_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    unsigned char* cbAt_ = nullptr;
    UINT cells_ = 0, frame_ = 0, cbSlot_ = 0; UINT64 bytes_ = 0;
    bool clear_ = false, attached_ = false;
    const char* error_ = "";
};

}
