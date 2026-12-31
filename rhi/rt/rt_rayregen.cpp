// See rt_rayregen.h.
#include "rt_rayregen.h"
#include "rt_nrd.h"      // the camera's split into view and projection
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#ifdef F4RHI_RAYREGEN
#include "api/include/ffx_api.h"
#include "api/include/dx12/ffx_api_dx12.h"
#include "denoisers/include/ffx_denoiser.h"
#include "rt_rayregen_geometry_cs.h"
#include "rt_rayregen_signal_cs.h"
#include "rt_rrg_guides_cs.h"
#include "rt_rrg_albedos_cs.h"
#include "rt_rrg_sun_in_cs.h"
#include "rt_rrg_sun_out_cs.h"
#include "rt_rrg_gi_in_cs.h"
#include "rt_rrg_reflection_in_cs.h"
#include "rt_rrg_lights_in_cs.h"
#include "rt_rrg_lights_out_cs.h"
using Microsoft::WRL::ComPtr;
#endif

namespace rtp {

#ifndef F4RHI_RAYREGEN
struct RayRegen::Impl {};
RayRegen::RayRegen() : p_(nullptr) {}
RayRegen::~RayRegen() {}
int RayRegen::Offered(ID3D12Device*, char* why, size_t size) { snprintf(why, size, "this build was made without Ray Regeneration."); return -1; }
bool RayRegen::Init(ID3D12Device5*, void (*)(const char*)) { return false; }
bool RayRegen::Ready() const { return false; }
const char* RayRegen::Error() const { return "this build has no Ray Regeneration (no FidelityFX SDK with its denoiser at build time)"; }
ID3D12Resource* RayRegen::SunIn() const { return nullptr; }
bool RayRegen::Fits(UINT, UINT) const { return true; }
bool RayRegen::Denoise(ID3D12GraphicsCommandList4*, Reflections&, const ReflectFrame&, const ReflectSignal&, bool) { return false; }
bool RayRegen::FitsRendered(UINT, UINT) const { return true; }
bool RayRegen::Take(ID3D12GraphicsCommandList4*, Passes&, const HandOver&, const RayRegenTargets&) { return false; }
bool RayRegen::TakeIndirect(ID3D12GraphicsCommandList4*, Passes&, const HandOver*, const ReflectSignal*, const Constants&, const RayRegenTargets&, bool) { return false; }
#else
namespace {
const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
const float kMetres = 0.01428f;   // a scene unit
const DXGI_FORMAT kHalf4 = DXGI_FORMAT_R16G16B16A16_FLOAT, kByte4 = DXGI_FORMAT_R8G8B8A8_UNORM;
void (*g_log)(const char*);
void Say(const char* format, ...) { if (!g_log) return; char t[600]; va_list a; va_start(a, format); vsnprintf(t, sizeof t, format, a); va_end(a); g_log(t); }
void Message(uint32_t type, const wchar_t* text)
{
    static int said = 0; if (said++ >= 20) return;
    Say("Ray Regeneration says (%s): %ls", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", text ? text : L"");
}
struct Tex { ComPtr<ID3D12Resource> r; D3D12_RESOURCE_STATES s = kWrite; };
void Move(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to }; list->ResourceBarrier(1, &b);
}
void Use(ID3D12GraphicsCommandList* list, Tex& t, D3D12_RESOURCE_STATES to) { if (t.s != to) Move(list, t.r.Get(), t.s, to); t.s = to; }
FfxApiResource Input(Tex& t) { return ffxApiGetResourceDX12(t.r.Get(), FFX_API_RESOURCE_STATE_COMPUTE_READ, FFX_API_RESOURCE_USAGE_READ_ONLY); }
FfxApiResource Output(Tex& t) { return ffxApiGetResourceDX12(t.r.Get(), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS, FFX_API_RESOURCE_USAGE_UAV); }
UINT Bits(float v) { UINT u; memcpy(&u, &v, sizeof u); return u; }

// What the denoiser sees of the scene, on one grid. Written once a frame.
enum { G_DEPTH, G_MOTION, G_NORMAL, G_DIFFUSE, G_SPECULAR, G_COUNT };
const DXGI_FORMAT kGuide[G_COUNT] = { DXGI_FORMAT_R32_FLOAT, kHalf4, kHalf4, kByte4, kByte4 };
struct Guides { Tex t[G_COUNT]; UINT w = 0, h = 0, frame = 0; bool made = false; float camera[16] = {}; };
// One of AMD's contexts: its own history, its own signals, their raw input and denoised output.
struct Context { const char* name; ffxContext x = nullptr; UINT w = 0, h = 0, signals = 0, index = 0, last = 0; bool fresh = true; Tex in[2], out[2]; };
enum { C_REFLECTIONS, C_SUN, C_INDIRECT, C_LAMPS, C_COUNT };
enum { S_GEOMETRY, S_SIGNAL, S_GUIDES, S_ALBEDOS, S_SUN_IN, S_SUN_OUT, S_GI_IN, S_REFLECTION_IN, S_LIGHTS_IN, S_LIGHTS_OUT, S_COUNT };
const struct { const void* code; size_t bytes; } kShaders[S_COUNT] = {
    { kRtRayregenGeometryCs, sizeof kRtRayregenGeometryCs }, { kRtRayregenSignalCs, sizeof kRtRayregenSignalCs }, { kRtRrgGuidesCs, sizeof kRtRrgGuidesCs }, { kRtRrgAlbedosCs, sizeof kRtRrgAlbedosCs },
    { kRtRrgSunInCs, sizeof kRtRrgSunInCs }, { kRtRrgSunOutCs, sizeof kRtRrgSunOutCs }, { kRtRrgGiInCs, sizeof kRtRrgGiInCs }, { kRtRrgReflectionInCs, sizeof kRtRrgReflectionInCs },
    { kRtRrgLightsInCs, sizeof kRtRrgLightsInCs }, { kRtRrgLightsOutCs, sizeof kRtRrgLightsOutCs } };
enum : UINT { RRG_SRGB = 0x10, RRG_REFL = 0x20, RRG_MATERIAL = 0x40, RRG_ALBEDO = 0x80, RRG_METAL = 0x100, RRG_ENV = 0x200, RRG_GGX = 0x400, RRG_NOTHING = 0x800, RRG_NEAREST = 0x1000 };   // rt_rayregen_suite.hlsl
}
struct RayRegen::Impl {
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12RootSignature> root[2]; ComPtr<ID3D12PipelineState> pso[S_COUNT];   // [0]: rtp::Reflections' (the first two shaders), [1]: rtp::Passes'
    PfnFfxCreateContext create = nullptr; PfnFfxDestroyContext destroy = nullptr; PfnFfxConfigure configure = nullptr; PfnFfxQuery query = nullptr; PfnFfxDispatch dispatch = nullptr;
    Context contexts[C_COUNT]; Guides reflGuides, full, half; UINT giFrame = 0; bool giDone = false, ready = false; char error[200] = "not started";
    Impl() { contexts[C_REFLECTIONS].name = "reflections"; contexts[C_SUN].name = "sun"; contexts[C_INDIRECT].name = "indirect light"; contexts[C_LAMPS].name = "lamps"; }
    bool Fail(const char* what, unsigned code) { snprintf(error, sizeof error, "%s (0x%x)", what, code); ready = false; return false; }
    bool Make(Tex& t, UINT w, UINT h, DXGI_FORMAT f)
    {
        t.r.Reset(); t.s = kWrite; D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h;
        d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = f; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, kWrite, nullptr, IID_PPV_ARGS(&t.r)); return SUCCEEDED(hr) || Fail("no textures", (unsigned)hr);
    }
    bool Shaders(int first, int count, int which, ID3D12RootSignature* r)
    {
        if (root[which].Get() == r) return true;
        root[which] = r; D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = r;
        for (int k = first; k < first + count; ++k) {
            d.CS = { kShaders[k].code, kShaders[k].bytes }; const HRESULT hr = device->CreateComputePipelineState(&d, IID_PPV_ARGS(&pso[k]));
            if (FAILED(hr)) { root[which].Reset(); return Fail("no pipeline", (unsigned)hr); }
        }
        return true;
    }
    void Drop(Context& k) { if (k.x) destroy(&k.x, nullptr); k.x = nullptr; k.w = k.h = 0; }
    // The context for these signals at this size: made anew when either changes (the caller has seen to it that the GPU is idle then).
    bool Need(Context& k, UINT w, UINT h, UINT signals, DXGI_FORMAT in, DXGI_FORMAT out, int textures, float bias, bool validate)
    {
        if (k.x && k.w == w && k.h == h && k.signals == signals) return true;
        Drop(k);
        ffxCreateBackendDX12Desc backend = {}; backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12; backend.device = device.Get();
        ffxCreateContextDescDenoiser d = {}; d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_DENOISER; d.header.pNext = &backend.header; d.version = FFX_DENOISER_VERSION;
        d.maxRenderSize = { w, h }; d.signalFlags = signals; if (validate) d.flags = FFX_DENOISER_ENABLE_VALIDATION | FFX_DENOISER_ENABLE_DEBUGGING;
        const ffxReturnCode_t r = create(&k.x, &d.header, nullptr);
        if (r != FFX_API_RETURN_OK || !k.x) { k.x = nullptr; return Fail("AMD's denoiser did not start", r); }
        float was = -1; ffxQueryDescDenoiserGetDefaultKeyValue ask = {}; ask.header.type = FFX_API_QUERY_DESC_TYPE_DENOISER_GET_DEFAULT_KEYVALUE; ask.key = FFX_API_CONFIGURE_DENOISER_KEY_STABILITY_BIAS; ask.count = 1; ask.data = &was;
        if (query(&k.x, &ask.header) != FFX_API_RETURN_OK) was = -1;
        if (bias >= 0) {
            ffxConfigureDescDenoiserKeyValue key = {}; key.header.type = FFX_API_CONFIGURE_DESC_TYPE_DENOISER_KEYVALUE; key.key = FFX_API_CONFIGURE_DENOISER_KEY_STABILITY_BIAS; key.count = 1; key.data = &bias;
            configure(&k.x, &key.header);   // (refused: AMD's default stays, softer but usable)
        }
        for (int i = 0; i < textures; ++i) if (!Make(k.in[i], w, h, in) || !Make(k.out[i], w, h, out)) { Drop(k); return false; }
        FfxApiEffectMemoryUsage m = {}; ffxQueryDescDenoiserGetGPUMemoryUsage mem = {}; mem.header.type = FFX_API_QUERY_DESC_TYPE_DENOISER_GPU_MEMORY_USAGE; mem.device = device.Get(); mem.maxRenderSize = { w, h };
        mem.signalFlags = signals; mem.flags = d.flags; mem.gpuMemoryUsage = &m; if (query(&k.x, &mem.header) != FFX_API_RETURN_OK) m = {};
        char b[40]; if (bias >= 0) snprintf(b, sizeof b, "%.2f", bias); else snprintf(b, sizeof b, "AMD's default"); 
        Say("Ray Regeneration: %s: %ux%u, signals 0x%x, %.0f MB of video memory in AMD's library; stability %s (its default is %.2f)%s", k.name, w, h, signals, m.totalUsageInBytes / 1048576.0, b, was, validate ? "; its checks are on" : "");
        k.w = w; k.h = h; k.signals = signals; k.fresh = true; return true;
    }
    // The camera, in AMD's terms (their matrices multiply row vectors: ours, transposed; lengths in metres), and what every call has.
    // Where the camera is, for the view matrix. The game counts its scene from a point that goes along with the camera, so its own matrices hardly
    // show a step; AMD's header asks for a world that stands still, and for the step beside it. So the steps are added up here, in metres, from
    // where the camera was first seen, and from a new point every 256 m, before a float gets too coarse for what is near.
    double at[3] = {}; UINT atFrame = 0;
    void Follow(const Constants& c)
    {
        if (c.frame == atFrame) return;   // (another call of the same frame)
        const bool on = c.frame == atFrame + 1; atFrame = c.frame; double far_ = 0;
        for (int i = 0; i < 3; ++i) { at[i] = on ? at[i] + (c.cameraPos[i] - c.prevCameraPos[i]) * (double)kMetres : 0; far_ += at[i] * at[i]; }
        if (!(far_ < 256.0 * 256.0)) at[0] = at[1] = at[2] = 0;
    }
    bool Head(ffxDispatchDescDenoiser& d, ID3D12GraphicsCommandList* list, const Constants& c, UINT ratio, UINT w, UINT h)
    {
        rtnrd::Camera cam; rtnrd::Denoiser::Unjitter(c.clipToWorld, c.jitter, (UINT)c.size[0], (UINT)c.size[1], cam.clipToWorld); memcpy(cam.worldToPrevClip, c.worldToPrevClip, sizeof cam.worldToPrevClip);
        rtnrd::Denoiser::Views views; if (!rtnrd::Denoiser::Decompose(cam, views)) return false;   // (no perspective this frame)
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_DENOISER; d.commandList = list; d.motionVectorScale = { 1, 1, 1 };
        // a traced pixel is the corner pixel of its block, so on the traced grid everything lies (ratio - 1) / 2 of the game's pixels further on
        const float k = 1.0f / ratio, corner = 0.5f * (ratio - 1); d.jitterOffsets = { (c.jitter[0] + corner) * k, (c.jitter[1] + corner) * k };
        d.cameraPositionDelta = { (c.prevCameraPos[0] - c.cameraPos[0]) * kMetres, (c.prevCameraPos[1] - c.cameraPos[1]) * kMetres, (c.prevCameraPos[2] - c.cameraPos[2]) * kMetres };
        float view[16], proj[16]; for (int r = 0; r < 4; ++r) for (int q = 0; q < 4; ++q) { view[q * 4 + r] = (float)views.worldToView[r * 4 + q]; proj[q * 4 + r] = (float)(views.viewToClip[r * 4 + q] * (q == 3 && r == 2 ? kMetres : 1)); }
        Follow(c); for (int q = 0; q < 3; ++q) view[12 + q] = (float)-(at[0] * view[q] + at[1] * view[4 + q] + at[2] * view[8 + q]);
        static_assert(sizeof d.view == sizeof view, "a matrix is sixteen floats"); memcpy(&d.view, view, sizeof view); memcpy(&d.projection, proj, sizeof proj);
        d.linearDepthBounds.min = 0.01f; d.linearDepthBounds.max = 1e5f;   /* the sky is at 2e5: rt_rayregen_suite.hlsl */ d.renderSize = { w, h };
        return true;
    }
    void Guide(ffxDispatchDescDenoiser& d, ID3D12GraphicsCommandList* list, Guides& g, bool diffuse, bool specular)
    {
        for (int k = 0; k < G_COUNT; ++k) if (g.t[k].r) Use(list, g.t[k], kRead);
        d.linearDepth = Input(g.t[G_DEPTH]); d.motionVectors = Input(g.t[G_MOTION]); d.normals = Input(g.t[G_NORMAL]);
        if (diffuse) d.diffuseAlbedo = Input(g.t[G_DIFFUSE]); if (specular) d.specularAlbedo = Input(g.t[G_SPECULAR]);
    }
    // The call. Its inputs are readable, its outputs writable, as Need made them.
    bool Go(Context& k, ID3D12GraphicsCommandList* list, ffxDispatchDescDenoiser& d, int textures, bool reset)
    {
        for (int i = 0; i < textures; ++i) { Use(list, k.in[i], kRead); Use(list, k.out[i], kWrite); }
        d.frameIndex = ++k.index; if (reset || k.fresh) d.flags |= FFX_DENOISER_DISPATCH_RESET;
        const ffxReturnCode_t r = dispatch(&k.x, &d.header); if (r != FFX_API_RETURN_OK) return Fail("AMD's denoiser refused a frame", r);
        k.fresh = false; return true;
    }
    bool MakeGuides(Guides& g, UINT w, UINT h) { if (g.w == w && g.h == h) return true; g.w = g.h = 0; g.made = false; for (int k = 0; k < G_COUNT; ++k) if (!Make(g.t[k], w, h, kGuide[k])) return false; g.w = w; g.h = h; return true; }
    static UINT Flags(const RayRegenTargets& t) { return (t.srgb ? RRG_SRGB : 0) | (t.material ? RRG_MATERIAL : 0) | (t.albedo ? RRG_ALBEDO : 0) | (t.metal ? RRG_METAL : 0) | (t.ggx ? RRG_GGX : 0); }
    // The passes' heap and root signature are on the list. reflGeo: the reflections' geometry on this grid.
    bool Write(Guides& g, ID3D12GraphicsCommandList4* list, Passes& p, const Constants& c, UINT ratio, UINT w, UINT h, const RayRegenTargets& t, ID3D12Resource* reflGeo)
    {
        if (!MakeGuides(g, w, h)) return false;
        if (g.made && !reflGeo && ratio == 1 && g.frame == c.frame && !memcmp(g.camera, c.clipToWorld, sizeof g.camera)) return true;   // (the lamps after the sun)
        for (Tex& x : g.t) Use(list, x, kWrite);
        const UINT flags = ratio | Flags(t) | (reflGeo ? RRG_REFL : 0) | (reflGeo && t.envmap ? RRG_ENV : 0);
        { ID3D12Resource* srv[6] = { reflGeo, nullptr, nullptr, t.material }; ID3D12Resource* uav[3] = { g.t[G_DEPTH].r.Get(), g.t[G_MOTION].r.Get(), g.t[G_NORMAL].r.Get() }; p.Custom(list, pso[S_GUIDES].Get(), "rayregen inputs", w, h, srv, uav, flags, Bits(kMetres), true, nullptr, Bits(t.envGain)); }
        { ID3D12Resource* srv[6] = { reflGeo, nullptr, t.albedo, t.material, reflGeo ? t.envmap : nullptr }; ID3D12Resource* uav[3] = { g.t[G_DIFFUSE].r.Get(), g.t[G_SPECULAR].r.Get(), nullptr }; p.Custom(list, pso[S_ALBEDOS].Get(), "rayregen inputs", w, h, srv, uav, flags, Bits(kMetres), true, nullptr, Bits(t.envGain)); }
        g.made = true; g.frame = c.frame; memcpy(g.camera, c.clipToWorld, sizeof g.camera); return true;
    }
    void Copy(ID3D12GraphicsCommandList* list, Tex& from, ID3D12Resource* to, UINT w, UINT h)   // to: left writable, as it came
    {
        Use(list, from, D3D12_RESOURCE_STATE_COPY_SOURCE); Move(list, to, kWrite, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {}; d.pResource = to; s.pResource = from.r.Get(); d.Type = s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; const D3D12_BOX box = { 0, 0, 0, w, h, 1 };
        list->CopyTextureRegion(&d, 0, 0, 0, &s, &box); Move(list, to, D3D12_RESOURCE_STATE_COPY_DEST, kWrite);
    }
};
RayRegen::RayRegen() : p_(new Impl) {}
RayRegen::~RayRegen() { delete p_; }   // (the contexts are left to the process's end: AMD's library may already be unloaded here)
bool RayRegen::Ready() const { return p_->ready; }
const char* RayRegen::Error() const { return p_->error; }
ID3D12Resource* RayRegen::SunIn() const { return p_->contexts[C_SUN].in[0].r.Get(); }
bool RayRegen::Fits(UINT width, UINT height) const { const Context& k = p_->contexts[C_REFLECTIONS]; return !k.x || (k.w == width && k.h == height); }
bool RayRegen::FitsRendered(UINT w, UINT h) const
{
    const UINT hw = (w + 1) / 2, hh = (h + 1) / 2; const Context* c = p_->contexts; const UINT both = FFX_DENOISER_SIGNAL_INDIRECT_DIFFUSE | (joint ? FFX_DENOISER_SIGNAL_INDIRECT_SPECULAR : 0);
    auto fits = [](UINT aw, UINT ah, UINT bw, UINT bh) { return !aw || (aw == bw && ah == bh); };
    return fits(c[C_SUN].w, c[C_SUN].h, w, h) && fits(c[C_LAMPS].w, c[C_LAMPS].h, w, h) && fits(c[C_INDIRECT].w, c[C_INDIRECT].h, hw, hh) && (!c[C_INDIRECT].x || c[C_INDIRECT].signals == both) && fits(p_->full.w, p_->full.h, w, h) && fits(p_->half.w, p_->half.h, hw, hh);
}

static HMODULE Loader(DWORD* error)   // AMD's loader, from beside the executable and nowhere else, as f4up.cpp
{
    char path[MAX_PATH]; const DWORD n = GetModuleFileNameA(nullptr, path, sizeof path); char* slash = n && n < sizeof path ? strrchr(path, '\\') : nullptr; *error = 0;
    const char kDll[] = "amd_fidelityfx_loader_dx12.dll"; if (!slash || (size_t)(slash + 1 - path) + sizeof kDll > sizeof path) return nullptr; memcpy(slash + 1, kDll, sizeof kDll);
    const HMODULE m = LoadLibraryExA(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS); if (!m) *error = GetLastError(); return m;
}
static ffxReturnCode_t Versions(PfnFfxQuery query, ID3D12Device* device, uint64_t* count, uint64_t* ids, const char** names)
{
    ffxQueryDescGetVersions q = {}; q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS; q.createDescType = FFX_API_EFFECT_ID_DENOISER; q.device = device; q.outputCount = count; q.versionIds = ids; q.versionNames = names;
    return query(nullptr, &q.header);
}
int RayRegen::Offered(ID3D12Device* device, char* why, size_t size)
{
    DWORD error; const HMODULE m = Loader(&error); const PfnFfxQuery query = m ? (PfnFfxQuery)GetProcAddress(m, "ffxQuery") : nullptr; uint64_t count = 0; const ffxReturnCode_t r = query ? Versions(query, device, &count, nullptr, nullptr) : FFX_API_RETURN_OK;
    if (query && r == FFX_API_RETURN_OK) return (int)count;   // (AMD's loader: this and an empty list for a card it does not support, "no provider" without the denoiser's file)
    if (!query) snprintf(why, size, "amd_fidelityfx_loader_dx12.dll is not beside the game."); else if (r == FFX_API_RETURN_NO_PROVIDER) snprintf(why, size, "amd_fidelityfx_denoiser_dx12.dll is not beside the game."); else snprintf(why, size, "AMD's library answers with error %u.", (unsigned)r);
    return -1;
}

bool RayRegen::Init(ID3D12Device5* device, void (*log)(const char*))
{
    Impl& i = *p_; i.device = device; g_log = log;
    DWORD error; const HMODULE m = Loader(&error); if (!m) return i.Fail("amd_fidelityfx_loader_dx12.dll is not beside the executable", error);
    i.create = (PfnFfxCreateContext)GetProcAddress(m, "ffxCreateContext"); i.destroy = (PfnFfxDestroyContext)GetProcAddress(m, "ffxDestroyContext"); i.configure = (PfnFfxConfigure)GetProcAddress(m, "ffxConfigure");
    i.query = (PfnFfxQuery)GetProcAddress(m, "ffxQuery"); i.dispatch = (PfnFfxDispatch)GetProcAddress(m, "ffxDispatch");
    if (!i.create || !i.destroy || !i.configure || !i.query || !i.dispatch) return i.Fail("AMD's loader lacks the functions this was written for", 0);
    uint64_t count = 0; ffxReturnCode_t r = Versions(i.query, device, &count, nullptr, nullptr); if (r != FFX_API_RETURN_OK || !count) return i.Fail("AMD's loader offers no Ray Regeneration for this card; is amd_fidelityfx_denoiser_dx12.dll beside it?", r);
    { const char* names[8] = {}; uint64_t ids[8] = {}; count = (std::min)(count, (uint64_t)8); r = Versions(i.query, device, &count, ids, names);
      if (r == FFX_API_RETURN_OK) for (uint64_t k = 0; k < count && k < 8; ++k) Say("Ray Regeneration: AMD's loader offers version %s%s", names[k] ? names[k] : "?", k ? "" : " (used)"); }
    ffxConfigureDescGlobalDebug say = {}; say.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG; say.effectId = FFX_API_EFFECT_ID_DENOISER; say.fpMessage = Message; say.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS; i.configure(nullptr, &say.header);
    i.ready = true; i.error[0] = 0; return true;
}

bool RayRegen::Denoise(ID3D12GraphicsCommandList4* list, Reflections& pass, const ReflectFrame& frame, const ReflectSignal& s, bool reset)
{
    Impl& i = *p_; Context& k = i.contexts[C_REFLECTIONS]; Guides& g = i.reflGuides;
    if (!i.ready || !i.Shaders(S_GEOMETRY, 2, 0, pass.RootSignature()) || !i.Need(k, s.width, s.height, FFX_DENOISER_SIGNAL_INDIRECT_SPECULAR, kHalf4, kHalf4, 1, stability, validate) || !i.MakeGuides(g, s.width, s.height)) return false;
    ffxDispatchDescDenoiser d = {}; if (!i.Head(d, list, frame.scene.c, s.ratio, s.width, s.height)) return false;
    for (Tex& x : g.t) Use(list, x, kWrite); Use(list, k.in[0], kWrite);
    { ID3D12Resource* srv[6] = { s.geo }; ID3D12Resource* uav[3] = { g.t[G_DEPTH].r.Get(), g.t[G_MOTION].r.Get(), g.t[G_NORMAL].r.Get() }; pass.Custom(list, frame, i.pso[S_GEOMETRY].Get(), "reflect rayregen inputs", s.width, s.height, srv, uav, 0, Bits(kMetres), true); }
    { ID3D12Resource* srv[6] = { s.geo, nullptr, s.raw }; ID3D12Resource* uav[3] = { k.in[0].r.Get(), g.t[G_SPECULAR].r.Get(), nullptr }; pass.Custom(list, frame, i.pso[S_SIGNAL].Get(), "reflect rayregen inputs", s.width, s.height, srv, uav, 0, Bits(kMetres), true); }
    i.Guide(d, list, g, false, true);
    ffxDispatchDescDenoiserIndirectSpecular sp = {}; sp.header.type = FFX_API_DISPATCH_DESC_TYPE_DENOISER_INDIRECT_SPECULAR; sp.signal.input = Input(k.in[0]); sp.signal.output = Output(k.out[0]); d.header.pNext = &sp.header;
    if (!i.Go(k, list, d, 1, reset)) return false;
    i.Copy(list, k.out[0], s.dest, s.width, s.height);
    if (pass.mark) pass.mark(list, "reflect rayregen");
    return true;
}

bool RayRegen::TakeIndirect(ID3D12GraphicsCommandList4* list, Passes& p, const HandOver* gi, const ReflectSignal* s, const Constants& c, const RayRegenTargets& t, bool reset)
{
    Impl& i = *p_; Context& k = i.contexts[C_INDIRECT]; if (!i.ready || (!gi && !s) || (s && !joint)) return false;
    const UINT w = gi ? gi->width : s->width, h = gi ? gi->height : s->height, ratio = 2; if (s && (s->ratio != ratio || s->width != w || s->height != h)) return false;
    const UINT signals = FFX_DENOISER_SIGNAL_INDIRECT_DIFFUSE | (joint ? FFX_DENOISER_SIGNAL_INDIRECT_SPECULAR : 0);
    if (!i.Shaders(S_GUIDES, S_COUNT - S_GUIDES, 1, p.RootSignature()) || !i.Need(k, w, h, signals, kHalf4, kHalf4, joint ? 2 : 1, joint ? stability : stabilityOther, validate)) return false;
    ffxDispatchDescDenoiser d = {}; if (!i.Head(d, list, c, ratio, w, h)) return false;
    p.Restore(list);
    if (!i.Write(i.half, list, p, c, ratio, w, h, t, s ? s->geo : nullptr)) return false;
    // AMD wants every signal of the context in every call: one that was not traced this frame is darkness
    { Use(list, k.in[0], kWrite); ID3D12Resource* srv[6] = { nullptr, nullptr, gi ? gi->in : nullptr }; ID3D12Resource* uav[3] = { k.in[0].r.Get() }; p.Custom(list, i.pso[S_GI_IN].Get(), "rayregen inputs", w, h, srv, uav, ratio | (gi ? 0 : RRG_NOTHING), Bits(kMetres), true); }
    if (joint) { Use(list, k.in[1], kWrite); ID3D12Resource* srv[6] = { s ? s->geo : nullptr, nullptr, s ? s->raw : nullptr }; ID3D12Resource* uav[3] = { k.in[1].r.Get() }; p.Custom(list, i.pso[S_REFLECTION_IN].Get(), "rayregen inputs", w, h, srv, uav, ratio | (s ? 0 : RRG_NOTHING), Bits(kMetres), true); }
    i.Guide(d, list, i.half, true, joint);
    ffxDispatchDescDenoiserIndirectDiffuse df = {}; df.header.type = FFX_API_DISPATCH_DESC_TYPE_DENOISER_INDIRECT_DIFFUSE; df.signal.input = Input(k.in[0]); df.signal.output = Output(k.out[0]);
    ffxDispatchDescDenoiserIndirectSpecular sp = {}; if (joint) { sp.header.type = FFX_API_DISPATCH_DESC_TYPE_DENOISER_INDIRECT_SPECULAR; sp.signal.input = Input(k.in[1]); sp.signal.output = Output(k.out[1]); df.header.pNext = &sp.header; }
    d.header.pNext = &df.header;
    const bool ok = i.Go(k, list, d, joint ? 2 : 1, reset || k.last + 1 != c.frame); k.last = c.frame; if (!ok) return false;
    if (gi) { i.Copy(list, k.out[0], gi->out, w, h); i.giFrame = c.frame; i.giDone = true; }
    if (s) i.Copy(list, k.out[1], s->dest, w, h);
    if (p.mark) p.mark(list, joint ? "rayregen indirect+refl" : "rayregen indirect");
    return true;
}

bool RayRegen::Take(ID3D12GraphicsCommandList4* list, Passes& p, const HandOver& job, const RayRegenTargets& t)
{
    Impl& i = *p_; const Constants& c = *job.c;
    if (job.what == HAND_GI) {
        const bool done = i.giDone && i.giFrame == c.frame; i.giDone = false; if (done) return true;   // (TakeIndirect had it)
        return TakeIndirect(list, p, &job, nullptr, c, t, job.reset);
    }
    const bool sun = job.what == HAND_SUN; if (!i.ready || (!sun && job.what != HAND_LIGHTS)) return false;
    Context& k = i.contexts[sun ? C_SUN : C_LAMPS]; const UINT w = job.width, h = job.height;
    const UINT signals = sun ? FFX_DENOISER_SIGNAL_DOMINANT_LIGHT_VISIBILITY : FFX_DENOISER_SIGNAL_DIRECT_DIFFUSE | FFX_DENOISER_SIGNAL_DIRECT_SPECULAR; const DXGI_FORMAT f = sun ? DXGI_FORMAT_R16_FLOAT : kHalf4;
    if (!i.Shaders(S_GUIDES, S_COUNT - S_GUIDES, 1, p.RootSignature()) || !i.Need(k, w, h, signals, f, f, sun ? 1 : 2, stabilityOther, validate)) return false;
    ffxDispatchDescDenoiser d = {}; if (!i.Head(d, list, c, 1, w, h)) return false;
    p.Restore(list);
    if (!i.Write(i.full, list, p, c, 1, w, h, t, nullptr)) return false;
    i.Guide(d, list, i.full, true, true);
    ffxDispatchDescDenoiserDominantLight dl = {}; ffxDispatchDescDenoiserDirectDiffuse dd = {}; ffxDispatchDescDenoiserDirectSpecular ds = {}; const UINT gap = k.last + 1 != c.frame; k.last = c.frame;
    if (sun) {
        Use(list, k.in[0], kWrite); ID3D12Resource* srv[6] = { nullptr, nullptr, job.in }; ID3D12Resource* uav[3] = { k.in[0].r.Get() }; p.Custom(list, i.pso[S_SUN_IN].Get(), "rayregen sun rays", w, h, srv, uav, 1 | (p.settings.sunNearest ? RRG_NEAREST : 0), Bits(kMetres), true);
        dl.header.type = FFX_API_DISPATCH_DESC_TYPE_DENOISER_DOMINANT_LIGHT; dl.signal.input = Input(k.in[0]); dl.signal.output = Output(k.out[0]); dl.direction = { -c.toSun[0], -c.toSun[1], -c.toSun[2] };
        const bool lit = c.sunColor[0] + c.sunColor[1] + c.sunColor[2] > 0; dl.emission = { lit ? c.sunColor[0] : 1, lit ? c.sunColor[1] : 1, lit ? c.sunColor[2] : 1 };
        dl.angularRadius = (std::max)(std::atan(c.sunTanRadius), 1e-4f); d.header.pNext = &dl.header;
    } else {
        for (Tex& x : k.in) Use(list, x, kWrite); ID3D12Resource* srv[6] = { nullptr, nullptr, job.in, job.in2, i.full.t[G_SPECULAR].r.Get() }; ID3D12Resource* uav[3] = { k.in[0].r.Get(), k.in[1].r.Get() }; p.Custom(list, i.pso[S_LIGHTS_IN].Get(), "rayregen inputs", w, h, srv, uav, 1, Bits(kMetres), true);
        dd.header.type = FFX_API_DISPATCH_DESC_TYPE_DENOISER_DIRECT_DIFFUSE; dd.signal.input = Input(k.in[0]); dd.signal.output = Output(k.out[0]);
        ds.header.type = FFX_API_DISPATCH_DESC_TYPE_DENOISER_DIRECT_SPECULAR; ds.signal.input = Input(k.in[1]); ds.signal.output = Output(k.out[1]); dd.header.pNext = &ds.header; d.header.pNext = &dd.header;
    }
    if (!i.Go(k, list, d, sun ? 1 : 2, job.reset || gap)) return false;
    if (p.mark) p.mark(list, sun ? "rayregen sun" : "rayregen lamps");
    p.Restore(list); Use(list, k.out[0], kRead);
    if (sun) { ID3D12Resource* srv[6] = { nullptr, nullptr, job.in, k.out[0].r.Get() }; ID3D12Resource* uav[3] = { job.out }; p.Custom(list, i.pso[S_SUN_OUT].Get(), "rayregen results", w, h, srv, uav, 1, 0, true); }
    else {
        Use(list, k.out[1], kRead); Move(list, job.out, kRead, kWrite); Move(list, job.out2, kRead, kWrite);
        ID3D12Resource* srv[6] = { nullptr, nullptr, k.out[0].r.Get(), k.out[1].r.Get(), i.full.t[G_SPECULAR].r.Get() }; ID3D12Resource* uav[3] = { job.out, job.out2 }; p.Custom(list, i.pso[S_LIGHTS_OUT].Get(), "rayregen results", w, h, srv, uav, 1, 0, true);
        Move(list, job.out, kWrite, kRead); Move(list, job.out2, kWrite, kRead);
    }
    return true;
}
#endif

}
