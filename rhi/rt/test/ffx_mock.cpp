// A stand-in for AMD's FidelityFX loader with Ray Regeneration, built as amd_fidelityfx_loader_dx12.dll into rhi\out\rt\ffx_mock\
// (test\build_ffx_mock.ps1) for test programs on cards AMD's library does not run on. It offers one version, 1.2.1, and:
//   - checks every call against the rules of AMD's header and guide: the version, the signals of a call against the context's, the
//     textures' sizes, formats and flags, the frame's number, the matrices, the camera's step, the sun's values. A breach is an error code
//     and a line for the message callback and ffxMockComplaints;
//   - looks at every pixel of the inputs (ffx_mock.hlsl, check);
//   - denoises, simply, from nothing but those inputs, so that what comes out can be compared with a reference.
//   - hands everything else (upscaling) on to AMD's real loader, when FFX_MOCK_REAL names its file: for a run of the game with both.
// What it does not tell: how AMD's network likes the picture. That takes the card.
// Never to be shipped, and never beside a game that is to use AMD's library.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "api/include/ffx_api.h"
#include "api/include/dx12/ffx_api_dx12.h"
#include "denoisers/include/ffx_denoiser.h"
#include "ffx_mock.h"
#include "ffx_mock_check_cs.h"
#include "ffx_mock_temporal_cs.h"
#include "ffx_mock_blur_cs.h"
#include "ffx_mock_finish_cs.h"
#include "ffx_mock_keep_cs.h"
using Microsoft::WRL::ComPtr;

namespace {
const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
ffxApiMessage g_message; std::string g_complaints; int g_complained;
void Talk(const char* format, ...)
{
    char path[MAX_PATH]; const DWORD n = GetEnvironmentVariableA("FFX_MOCK_TALK", path, sizeof path); if (!n || n >= sizeof path) return;
    FILE* f = nullptr; if (fopen_s(&f, path, "a") || !f) return; va_list a; va_start(a, format); vfprintf(f, format, a); va_end(a); fputc('\n', f); fclose(f);
}
bool Complain(const char* format, ...)   // false, for the caller to return
{
    char t[400]; va_list a; va_start(a, format); vsnprintf(t, sizeof t, format, a); va_end(a);
    if (++g_complained <= 40) { g_complaints += t; g_complaints += "\n"; }
    if (g_complained <= 200) Talk("COMPLAINT %s", t);
    if (g_message) { wchar_t w[400]; swprintf(w, 400, L"%hs", t); g_message(FFX_API_MESSAGE_TYPE_ERROR, w); }
    return false;
}
struct Cb { float view[16], proj[16], prevView[16], prevProj[16]; float mvScale[3]; UINT reset; float jitter[2], prevJitter[2]; UINT size[2]; float bounds[2]; float delta[3]; float frames; };
UINT Edge() { char e[8]; return GetEnvironmentVariableA("FFX_MOCK_EDGE", e, sizeof e) == 1 && e[0] >= '0' && e[0] <= '3' ? (UINT)(e[0] - '0') : 0; }   // (read at every call: a test compares)
UINT Told(const char* name) { char e[32]; const DWORD n = GetEnvironmentVariableA(name, e, sizeof e); const float f = n && n < sizeof e ? (float)atof(e) : 0; UINT u; memcpy(&u, &f, 4); return f > 0 && f < 1 ? u : 0; }   // FFX_MOCK_DRIFT, FFX_MOCK_BLOTCH, FFX_MOCK_SPARK: looked at in every call
const UINT kStats = 32, kSlots = 4, kPerFrame = 32, kRing = 8;   // descriptors: kPerFrame tables of 8 a call, kRing calls
struct Signal { UINT flag; const char* name; bool visibility; ComPtr<ID3D12Resource> mean[2], blur[2]; };
enum { P_CHECK, P_TEMPORAL, P_BLUR, P_FINISH, P_KEEP, P_COUNT };
struct Context {
    ComPtr<ID3D12Device> device; ComPtr<ID3D12RootSignature> root; ComPtr<ID3D12PipelineState> pso[P_COUNT]; ComPtr<ID3D12DescriptorHeap> heap; ComPtr<ID3D12Resource> cb, stats, readback, zero, past[2];
    unsigned char* cbAt = nullptr; UINT inc = 0, flags = 0, w = 0, h = 0, create = 0, calls = 0, resets = 0, index = 0, tables = 0, lastW = 0, lastH = 0; bool any = false; std::vector<Signal> signals;
    Cb last = {}; float stability = 1;
};
std::vector<Context*> g_all;
struct Real { PfnFfxCreateContext create; PfnFfxDestroyContext destroy; PfnFfxConfigure configure; PfnFfxQuery query; PfnFfxDispatch dispatch; };
const Real* RealOne()   // AMD's own loader, for what is not denoising; null: none named or not to be loaded
{
    static const Real* const r = []() -> const Real* {
        char path[MAX_PATH]; const DWORD n = GetEnvironmentVariableA("FFX_MOCK_REAL", path, sizeof path); if (!n || n >= sizeof path) return nullptr;
        const HMODULE m = LoadLibraryExA(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS); if (!m) return nullptr;
        static Real f; f.create = (PfnFfxCreateContext)(void*)GetProcAddress(m, "ffxCreateContext"); f.destroy = (PfnFfxDestroyContext)(void*)GetProcAddress(m, "ffxDestroyContext"); f.configure = (PfnFfxConfigure)(void*)GetProcAddress(m, "ffxConfigure");
        f.query = (PfnFfxQuery)(void*)GetProcAddress(m, "ffxQuery"); f.dispatch = (PfnFfxDispatch)(void*)GetProcAddress(m, "ffxDispatch"); return f.create && f.destroy && f.configure && f.query && f.dispatch ? &f : nullptr; }();
    return r;
}
bool Ours(ffxContext* c) { return c && *c && std::find(g_all.begin(), g_all.end(), (Context*)*c) != g_all.end(); }
const struct { UINT flag; uint64_t type; const char* name; bool visibility, wantsDiffuse, wantsSpecular; } kSignals[] = {
    { FFX_DENOISER_SIGNAL_AMBIENT_OCCLUSION, FFX_API_DISPATCH_DESC_TYPE_DENOISER_AMBIENT_OCCLUSION, "ambient occlusion", false, false, false },
    { FFX_DENOISER_SIGNAL_DIRECT_DIFFUSE, FFX_API_DISPATCH_DESC_TYPE_DENOISER_DIRECT_DIFFUSE, "direct diffuse", false, true, false },
    { FFX_DENOISER_SIGNAL_DIRECT_SPECULAR, FFX_API_DISPATCH_DESC_TYPE_DENOISER_DIRECT_SPECULAR, "direct specular", false, false, true },
    { FFX_DENOISER_SIGNAL_DOMINANT_LIGHT_VISIBILITY, FFX_API_DISPATCH_DESC_TYPE_DENOISER_DOMINANT_LIGHT, "dominant light", true, true, true },
    { FFX_DENOISER_SIGNAL_INDIRECT_DIFFUSE, FFX_API_DISPATCH_DESC_TYPE_DENOISER_INDIRECT_DIFFUSE, "indirect diffuse", false, true, false },
    { FFX_DENOISER_SIGNAL_INDIRECT_SPECULAR, FFX_API_DISPATCH_DESC_TYPE_DENOISER_INDIRECT_SPECULAR, "indirect specular", false, false, true },
    { FFX_DENOISER_SIGNAL_SPECULAR_OCCLUSION, FFX_API_DISPATCH_DESC_TYPE_DENOISER_SPECULAR_OCCLUSION, "specular occlusion", false, false, false } };

ComPtr<ID3D12Resource> Buffer(ID3D12Device* d, UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state, bool uav)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = heap; D3D12_RESOURCE_DESC r = {}; r.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; r.Width = size; r.Height = 1; r.DepthOrArraySize = 1; r.MipLevels = 1; r.SampleDesc.Count = 1; r.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (uav) r.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; ComPtr<ID3D12Resource> o; d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &r, state, nullptr, IID_PPV_ARGS(&o)); return o;
}
ComPtr<ID3D12Resource> Texture(ID3D12Device* d, UINT w, UINT h)
{
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC r = {}; r.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; r.Width = w; r.Height = h; r.DepthOrArraySize = 1; r.MipLevels = 1; r.SampleDesc.Count = 1;
    r.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; r.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; ComPtr<ID3D12Resource> o; d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &r, kRead, nullptr, IID_PPV_ARGS(&o)); return o;
}
void Move(ID3D12GraphicsCommandList* l, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER t = {}; t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; t.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b }; l->ResourceBarrier(1, &t);
}
bool Start(Context& c)
{
    ID3D12Device* d = c.device.Get();
    D3D12_DESCRIPTOR_RANGE r[2] = {}; r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[0].NumDescriptors = 6; r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; r[1].NumDescriptors = 2; r[1].OffsetInDescriptorsFromTableStart = 6;
    D3D12_ROOT_PARAMETER p[3] = {}; p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[1].Constants = { 1, 0, 8 };
    p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[2].DescriptorTable = { 2, r };
    D3D12_ROOT_SIGNATURE_DESC s = {}; s.NumParameters = 3; s.pParameters = p; ComPtr<ID3DBlob> b, e;
    if (FAILED(D3D12SerializeRootSignature(&s, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e)) || FAILED(d->CreateRootSignature(0, b->GetBufferPointer(), b->GetBufferSize(), IID_PPV_ARGS(&c.root)))) return false;
    const struct { const void* p; size_t n; } code[P_COUNT] = { { kFfxMockCheckCs, sizeof kFfxMockCheckCs }, { kFfxMockTemporalCs, sizeof kFfxMockTemporalCs }, { kFfxMockBlurCs, sizeof kFfxMockBlurCs }, { kFfxMockFinishCs, sizeof kFfxMockFinishCs }, { kFfxMockKeepCs, sizeof kFfxMockKeepCs } };
    for (int k = 0; k < P_COUNT; ++k) { D3D12_COMPUTE_PIPELINE_STATE_DESC q = {}; q.pRootSignature = c.root.Get(); q.CS = { code[k].p, code[k].n }; if (FAILED(d->CreateComputePipelineState(&q, IID_PPV_ARGS(&c.pso[k])))) return false; }
    D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; h.NumDescriptors = kPerFrame * 8 * kRing; h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; if (FAILED(d->CreateDescriptorHeap(&h, IID_PPV_ARGS(&c.heap)))) return false;
    c.inc = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    c.cb = Buffer(d, 512 * kRing, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false); c.stats = Buffer(d, kStats * 4, D3D12_HEAP_TYPE_DEFAULT, kWrite, true); c.readback = Buffer(d, kStats * 4 * kRing, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, false);
    c.zero = Buffer(d, kStats * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false); if (!c.cb || !c.stats || !c.readback || !c.zero) return false;
    void* z; c.zero->Map(0, nullptr, &z); memset(z, 0, kStats * 4); c.zero->Unmap(0, nullptr); c.cb->Map(0, nullptr, (void**)&c.cbAt);
    for (auto& t : c.past) if (!(t = Texture(d, c.w, c.h))) return false;
    for (Signal& g : c.signals) for (int k = 0; k < 2; ++k) if (!(g.mean[k] = Texture(d, c.w, c.h)) || !(g.blur[k] = Texture(d, c.w, c.h))) return false;
    return true;
}
// One of the compute passes. in, out: null for none.
void Pass(Context& c, ID3D12GraphicsCommandList* l, int pso, std::initializer_list<ID3D12Resource*> in, ID3D12Resource* out, const UINT (&k)[8])
{
    const UINT table = (c.calls % kRing) * kPerFrame + c.tables++ % kPerFrame; D3D12_CPU_DESCRIPTOR_HANDLE at = c.heap->GetCPUDescriptorHandleForHeapStart(); at.ptr += (SIZE_T)table * 8 * c.inc;
    UINT i = 0; for (; i < 6; ++i, at.ptr += c.inc) {
        ID3D12Resource* r = i < in.size() ? in.begin()[i] : nullptr; D3D12_SHADER_RESOURCE_VIEW_DESC v = {}; v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Texture2D.MipLevels = 1;
        v.Format = r ? r->GetDesc().Format : DXGI_FORMAT_R32G32B32A32_FLOAT; c.device->CreateShaderResourceView(r, &v, at); }
    { D3D12_UNORDERED_ACCESS_VIEW_DESC v = {}; v.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; v.Format = out ? out->GetDesc().Format : DXGI_FORMAT_R32G32B32A32_FLOAT; c.device->CreateUnorderedAccessView(out, nullptr, &v, at); at.ptr += c.inc; }
    { D3D12_UNORDERED_ACCESS_VIEW_DESC v = {}; v.ViewDimension = D3D12_UAV_DIMENSION_BUFFER; v.Format = DXGI_FORMAT_R32_TYPELESS; v.Buffer.NumElements = kStats; v.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW; c.device->CreateUnorderedAccessView(c.stats.Get(), nullptr, &v, at); }
    D3D12_GPU_DESCRIPTOR_HANDLE g = c.heap->GetGPUDescriptorHandleForHeapStart(); g.ptr += (UINT64)table * 8 * c.inc;
    l->SetPipelineState(c.pso[pso].Get()); l->SetComputeRoot32BitConstants(1, 8, k, 0); l->SetComputeRootDescriptorTable(2, g); l->Dispatch((c.lastW + 7) / 8, (c.lastH + 7) / 8, 1);
    D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; l->ResourceBarrier(1, &b);
}
bool CheckTexture(const Context& c, const FfxApiResource& r, const char* what, UINT w, UINT h, UINT state, bool write, int channels)
{
    if (!r.resource) return Complain("%s: no texture", what);
    ID3D12Resource* t = (ID3D12Resource*)r.resource; const D3D12_RESOURCE_DESC d = t->GetDesc();
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return Complain("%s: not a texture", what);
    if (d.Width < w || d.Height < h || d.Width > c.w * 4ull) return Complain("%s: %ux%u for a picture of %ux%u", what, (UINT)d.Width, d.Height, w, h);
    if (r.description.width != d.Width || r.description.height != d.Height) return Complain("%s: described as %ux%u, is %ux%u", what, r.description.width, r.description.height, (UINT)d.Width, d.Height);
    if (r.state != state) return Complain("%s: handed over in state %u, not %u", what, r.state, state);
    if (write && !(d.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) return Complain("%s: cannot be written", what);
    int have = 0; switch (d.Format) { case DXGI_FORMAT_R32G32B32A32_FLOAT: case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: have = 4; break;
        case DXGI_FORMAT_R11G11B10_FLOAT: have = 3; break; case DXGI_FORMAT_R16G16_FLOAT: have = 2; break; case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R8_UNORM: have = 1; break; default: break; }
    if (have < channels) return Complain("%s: format %d has not the %d channels it takes", what, (int)d.Format, channels);
    return true;
}
bool Finite(const float* v, int n) { for (int i = 0; i < n; ++i) if (!std::isfinite(v[i])) return false; return true; }
bool CheckCamera(const Context& c, const ffxDispatchDescDenoiser& d, const Cb& now, bool reset)
{
    const float* v = now.view; const float* p = now.proj;
    if (!Finite(v, 16) || !Finite(p, 16)) return Complain("the matrices: not numbers");
    for (int a = 0; a < 3; ++a) for (int b = a; b < 3; ++b) { double s = 0; for (int k = 0; k < 3; ++k) s += (double)v[a * 4 + k] * v[b * 4 + k]; if (std::fabs(s - (a == b)) > 1e-3) return Complain("the view matrix's axes %d and %d: %.4f where %d belongs", a, b, s, a == b); }
    if (v[3] || v[7] || v[11] || std::fabs(v[15] - 1) > 1e-6f) return Complain("the view matrix is not stored for row vectors: last column %g %g %g %g", v[3], v[7], v[11], v[15]);
    if (std::fabs(std::fabs(p[11]) - 1) > 1e-3f || std::fabs(p[15]) > 1e-3f || p[3] || p[7]) return Complain("the projection is no perspective for row vectors: last column %g %g %g %g", p[3], p[7], p[11], p[15]);
    if (!(p[0] > 0) || !(p[5] > 0)) return Complain("the projection mirrors: %g, %g", p[0], p[5]);
    if (std::fabs(d.jitterOffsets.x) > 1 || std::fabs(d.jitterOffsets.y) > 1) return Complain("the projection's shift is %g, %g pixels", d.jitterOffsets.x, d.jitterOffsets.y);
    if (!(d.linearDepthBounds.min >= 0) || !(d.linearDepthBounds.max > d.linearDepthBounds.min)) return Complain("the depth bounds: %g to %g", d.linearDepthBounds.min, d.linearDepthBounds.max);
    if (!(d.motionVectorScale.x && d.motionVectorScale.y && d.motionVectorScale.z)) return Complain("no scale for the motion vectors");
    if (!reset) {   // the camera's place, from both view matrices: their difference is the step
        auto eye = [](const float* m, double* o) { for (int k = 0; k < 3; ++k) o[k] = -((double)m[12] * m[k * 4] + (double)m[13] * m[k * 4 + 1] + (double)m[14] * m[k * 4 + 2]); };
        double a[3], b[3]; eye(now.view, a); eye(c.last.view, b); const float e[3] = { d.cameraPositionDelta.x, d.cameraPositionDelta.y, d.cameraPositionDelta.z };
        static const bool strict = GetEnvironmentVariableA("FFX_MOCK_STRICT", nullptr, 0) != 0;
        double jump = 0; for (int k = 0; k < 3; ++k) jump = (std::max)(jump, std::fabs(b[k] - a[k] - e[k]));   // (a world counted from a new point: allowed now and then, far off only)
        if (strict && jump < 50) for (int k = 0; k < 3; ++k) if (std::fabs(b[k] - a[k] - e[k]) > 1e-3 * (1 + std::fabs(a[k]))) { Complain("the camera's step %g %g %g is not the one of the view matrices, %g %g %g", e[0], e[1], e[2], b[0] - a[0], b[1] - a[1], b[2] - a[2]); return GetEnvironmentVariableA("FFX_MOCK_TALK", nullptr, 0) != 0; }   // (a run of the game goes on, and tells)
    }
    return true;
}
}

extern "C" {
FFX_API_ENTRY ffxReturnCode_t ffxCreateContext(ffxContext* context, ffxCreateContextDescHeader* desc, const ffxAllocationCallbacks* memory)
{
    if (!context || !desc) return FFX_API_RETURN_ERROR_PARAMETER;
    if (desc->type != FFX_API_CREATE_CONTEXT_DESC_TYPE_DENOISER) return RealOne() ? RealOne()->create(context, desc, memory) : FFX_API_RETURN_NO_PROVIDER;
    const ffxCreateContextDescDenoiser& d = *(const ffxCreateContextDescDenoiser*)desc; const ffxCreateBackendDX12Desc* b = nullptr; bool ok = true;
    for (const ffxApiHeader* p = desc->pNext; p; p = p->pNext) if (p->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12) b = (const ffxCreateBackendDX12Desc*)p; else ok = Complain("creating: an unknown structure 0x%llx in the chain", (unsigned long long)p->type);
    if (d.version != FFX_DENOISER_VERSION) ok = Complain("creating: version 0x%x", d.version);
    if (!b || !b->device) ok = Complain("creating: no Direct3D 12 device");
    if (!d.maxRenderSize.width || !d.maxRenderSize.height || d.maxRenderSize.width > 7680 || d.maxRenderSize.height > 4320) ok = Complain("creating: size %ux%u", d.maxRenderSize.width, d.maxRenderSize.height);
    if (!d.signalFlags || (d.signalFlags & ~127u)) ok = Complain("creating: signals 0x%x", d.signalFlags);
    if (d.checkerboardSignalFlags & ~d.signalFlags) ok = Complain("creating: checkerboard signals 0x%x of 0x%x", d.checkerboardSignalFlags, d.signalFlags);
    if (!ok) return FFX_API_RETURN_ERROR_PARAMETER;
    Context* c = new Context; c->device = b->device; c->flags = d.signalFlags; c->w = d.maxRenderSize.width; c->h = d.maxRenderSize.height; c->create = d.flags;
    for (auto& s : kSignals) if (s.flag & d.signalFlags) { Signal g; g.flag = s.flag; g.name = s.name; g.visibility = s.visibility; c->signals.push_back(g); }
    if (!Start(*c)) { delete c; return FFX_API_RETURN_ERROR_RUNTIME_ERROR; }
    g_all.push_back(c); *context = c; return FFX_API_RETURN_OK;
}
FFX_API_ENTRY ffxReturnCode_t ffxDestroyContext(ffxContext* context, const ffxAllocationCallbacks* memory)
{
    if (!context || !*context) return FFX_API_RETURN_ERROR_PARAMETER; if (!Ours(context)) return RealOne() ? RealOne()->destroy(context, memory) : FFX_API_RETURN_ERROR_PARAMETER;
    Context* c = (Context*)*context; g_all.erase(std::remove(g_all.begin(), g_all.end(), c), g_all.end()); delete c; *context = nullptr; return FFX_API_RETURN_OK;
}
FFX_API_ENTRY ffxReturnCode_t ffxConfigure(ffxContext* context, const ffxConfigureDescHeader* desc)
{
    if (!desc) return FFX_API_RETURN_ERROR_PARAMETER;
    if (context && *context && !Ours(context)) return RealOne() ? RealOne()->configure(context, desc) : FFX_API_RETURN_ERROR_PARAMETER;
    if (desc->type == FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG && ((const ffxConfigureDescGlobalDebug*)desc)->effectId != FFX_API_EFFECT_ID_DENOISER) return RealOne() ? RealOne()->configure(context, desc) : FFX_API_RETURN_OK;
    if (desc->type == FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG) { g_message = ((const ffxConfigureDescGlobalDebug*)desc)->fpMessage; return FFX_API_RETURN_OK; }
    if (desc->type != FFX_API_CONFIGURE_DESC_TYPE_DENOISER_KEYVALUE || !context || !*context) return FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE;
    const ffxConfigureDescDenoiserKeyValue& k = *(const ffxConfigureDescDenoiserKeyValue*)desc; if (!k.data || !k.count || k.key < 1 || k.key > 7) { Complain("configuring: key %llu", (unsigned long long)k.key); return FFX_API_RETURN_ERROR_PARAMETER; }
    if (k.key == FFX_API_CONFIGURE_DENOISER_KEY_STABILITY_BIAS) { const float v = *(const float*)k.data; if (!(v >= 0 && v <= 1)) { Complain("configuring: stability %g", v); return FFX_API_RETURN_ERROR_PARAMETER; } ((Context*)*context)->stability = v; }
    return FFX_API_RETURN_OK;
}
FFX_API_ENTRY ffxReturnCode_t ffxQuery(ffxContext* context, ffxQueryDescHeader* desc)
{
    if (!desc) return FFX_API_RETURN_ERROR_PARAMETER;
    if (desc->type == FFX_API_QUERY_DESC_TYPE_GET_VERSIONS) {
        ffxQueryDescGetVersions& q = *(ffxQueryDescGetVersions*)desc; if (!q.outputCount) return FFX_API_RETURN_ERROR_PARAMETER; if ((q.createDescType & FFX_API_EFFECT_MASK) != FFX_API_EFFECT_ID_DENOISER) { if (RealOne()) return RealOne()->query(context, desc); *q.outputCount = 0; return FFX_API_RETURN_OK; }
        if (*q.outputCount) { if (q.versionIds) q.versionIds[0] = 1; if (q.versionNames) q.versionNames[0] = "1.2.1 (THE STAND-IN of rhi/rt/test/ffx_mock.cpp, not AMD's library)"; } *q.outputCount = 1; return FFX_API_RETURN_OK;
    }
    if (!Ours(context)) return RealOne() ? RealOne()->query(context, desc) : FFX_API_RETURN_ERROR_PARAMETER;
    if (desc->type == FFX_API_QUERY_DESC_TYPE_DENOISER_GET_DEFAULT_KEYVALUE) { ffxQueryDescDenoiserGetDefaultKeyValue& q = *(ffxQueryDescDenoiserGetDefaultKeyValue*)desc; if (!q.data || !q.count) return FFX_API_RETURN_ERROR_PARAMETER; *(float*)q.data = 1; return FFX_API_RETURN_OK; }
    if (desc->type == FFX_API_QUERY_DESC_TYPE_DENOISER_GPU_MEMORY_USAGE) { ffxQueryDescDenoiserGetGPUMemoryUsage& q = *(ffxQueryDescDenoiserGetGPUMemoryUsage*)desc; if (!q.gpuMemoryUsage || !q.device) return FFX_API_RETURN_ERROR_PARAMETER; const Context& c = *(Context*)*context; q.gpuMemoryUsage->totalUsageInBytes = (2 + 4 * c.signals.size()) * 16ull * c.w * c.h; return FFX_API_RETURN_OK; }
    return FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE;
}
FFX_API_ENTRY ffxReturnCode_t ffxDispatch(ffxContext* context, const ffxDispatchDescHeader* desc)
{
    if (!context || !*context || !desc) return FFX_API_RETURN_ERROR_PARAMETER; if (!Ours(context)) return RealOne() ? RealOne()->dispatch(context, desc) : FFX_API_RETURN_ERROR_PARAMETER;
    if (desc->type != FFX_API_DISPATCH_DESC_TYPE_DENOISER) { Complain("a call that does not begin with the denoiser's structure"); return FFX_API_RETURN_ERROR_PARAMETER; }
    Context& c = *(Context*)*context; const ffxDispatchDescDenoiser& d = *(const ffxDispatchDescDenoiser*)desc; ID3D12GraphicsCommandList* l = (ID3D12GraphicsCommandList*)d.commandList;
    const UINT w = d.renderSize.width, h = d.renderSize.height; bool ok = true;
    if (!l) ok = Complain("no command list"); if (!w || !h || w > c.w || h > c.h) ok = Complain("a picture of %ux%u from a context for %ux%u", w, h, c.w, c.h);
    std::vector<const FfxApiDenoiserSignal*> in(c.signals.size()); UINT seen = 0; bool diffuse = false, specular = false;
    for (const ffxApiHeader* p = desc->pNext; p; p = p->pNext) {
        size_t k = 0; while (k < 7 && kSignals[k].type != p->type) ++k; if (k == 7) { if (p->type != FFX_API_DISPATCH_DESC_TYPE_DENOISER_DEBUG_VIEW) ok = Complain("an unknown structure 0x%llx in the call's chain", (unsigned long long)p->type); continue; }
        const auto& s = kSignals[k]; if (!(s.flag & c.flags)) { ok = Complain("%s was handed over to a context without it", s.name); continue; } if (seen & s.flag) { ok = Complain("%s twice in one call", s.name); continue; }
        seen |= s.flag; diffuse |= s.wantsDiffuse; specular |= s.wantsSpecular; const FfxApiDenoiserSignal& g = ((const ffxDispatchDescDenoiserDirectDiffuse*)p)->signal;   // (every signal's structure begins alike)
        char what[64]; snprintf(what, sizeof what, "%s, input", s.name); ok &= CheckTexture(c, g.input, what, w, h, FFX_API_RESOURCE_STATE_COMPUTE_READ, false, s.visibility ? 1 : 4);
        snprintf(what, sizeof what, "%s, output", s.name); ok &= CheckTexture(c, g.output, what, w, h, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS, true, s.visibility ? 1 : 4);
        if (g.input.resource == g.output.resource) ok = Complain("%s: one texture for input and output", s.name); if (g.checkerboardOrigin) ok = Complain("%s: a checkerboard's origin without a checkerboard", s.name);
        for (size_t i = 0; i < c.signals.size(); ++i) if (c.signals[i].flag == s.flag) in[i] = &g;
        if (s.type == FFX_API_DISPATCH_DESC_TYPE_DENOISER_DOMINANT_LIGHT) {
            const auto& u = *(const ffxDispatchDescDenoiserDominantLight*)p; const float n = std::sqrt(u.direction.x * u.direction.x + u.direction.y * u.direction.y + u.direction.z * u.direction.z);
            if (!(std::fabs(n - 1) < 1e-3f)) ok = Complain("the sun's direction has the length %g", n); if (!(u.angularRadius > 0 && u.angularRadius < 1.6f)) ok = Complain("the sun's angular radius: %g", u.angularRadius);
            if (!(u.emission.x >= 0 && u.emission.y >= 0 && u.emission.z >= 0 && u.emission.x + u.emission.y + u.emission.z > 0)) ok = Complain("the sun's light: %g %g %g", u.emission.x, u.emission.y, u.emission.z);
        }
    }
    if (seen != c.flags) ok = Complain("signals 0x%x of the context's 0x%x: a context wants all of its signals in every call", seen, c.flags);
    ok &= CheckTexture(c, d.linearDepth, "linearDepth", w, h, FFX_API_RESOURCE_STATE_COMPUTE_READ, false, 1); ok &= CheckTexture(c, d.motionVectors, "motionVectors", w, h, FFX_API_RESOURCE_STATE_COMPUTE_READ, false, 3); ok &= CheckTexture(c, d.normals, "normals", w, h, FFX_API_RESOURCE_STATE_COMPUTE_READ, false, 4);
    if (diffuse || d.diffuseAlbedo.resource) ok &= CheckTexture(c, d.diffuseAlbedo, "diffuseAlbedo", w, h, FFX_API_RESOURCE_STATE_COMPUTE_READ, false, 3); if (specular || d.specularAlbedo.resource) ok &= CheckTexture(c, d.specularAlbedo, "specularAlbedo", w, h, FFX_API_RESOURCE_STATE_COMPUTE_READ, false, 3);
    if (d.flags & ~3u) ok = Complain("the call's flags: 0x%x", d.flags);
    const bool reset = (d.flags & FFX_DENOISER_DISPATCH_RESET) || !c.any || d.frameIndex != c.index + 1; if (c.any && d.frameIndex != c.index + 1 && !(d.flags & FFX_DENOISER_DISPATCH_RESET)) ok = Complain("frame %u after %u, without a reset", d.frameIndex, c.index);
    Cb k = {}; memcpy(k.view, &d.view, 64); memcpy(k.proj, &d.projection, 64); ok &= CheckCamera(c, d, k, reset);
    if (!ok) return FFX_API_RETURN_ERROR_PARAMETER;

    memcpy(k.prevView, c.any ? c.last.view : k.view, 64); memcpy(k.prevProj, c.any ? c.last.proj : k.proj, 64); memcpy(k.mvScale, &d.motionVectorScale, 12); k.reset = reset; k.jitter[0] = d.jitterOffsets.x; k.jitter[1] = d.jitterOffsets.y;
    memcpy(k.prevJitter, c.any ? c.last.jitter : k.jitter, 8); k.size[0] = w; k.size[1] = h; k.bounds[0] = d.linearDepthBounds.min; k.bounds[1] = d.linearDepthBounds.max; memcpy(k.delta, &d.cameraPositionDelta, 12); k.frames = 32;
    const UINT slot = c.calls % kRing; memcpy(c.cbAt + slot * 512, &k, sizeof k); c.tables = 0; c.lastW = w; c.lastH = h;
    ID3D12DescriptorHeap* heaps[1] = { c.heap.Get() }; l->SetDescriptorHeaps(1, heaps); l->SetComputeRootSignature(c.root.Get()); l->SetComputeRootConstantBufferView(0, c.cb->GetGPUVirtualAddress() + slot * 512);
    Move(l, c.stats.Get(), kWrite, D3D12_RESOURCE_STATE_COPY_DEST); l->CopyBufferRegion(c.stats.Get(), 0, c.zero.Get(), 0, kStats * 4); Move(l, c.stats.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kWrite);
    auto res = [](const FfxApiResource& r) { return (ID3D12Resource*)r.resource; }; ID3D12Resource *z = res(d.linearDepth), *m = res(d.motionVectors), *n = res(d.normals); const UINT now = c.calls & 1, was = now ^ 1;
    Pass(c, l, P_CHECK, { z, m, n, res(d.diffuseAlbedo), res(d.specularAlbedo) }, nullptr, { 0, 0, 0, d.diffuseAlbedo.resource != nullptr, d.specularAlbedo.resource != nullptr, 0, 0, 0 });
    for (UINT i = 0; i < c.signals.size(); ++i) {
        Signal& s = c.signals[i]; const UINT v = s.visibility; ID3D12Resource* mean = s.mean[now].Get(); ID3D12Resource* a = s.blur[0].Get(); ID3D12Resource* b = s.blur[1].Get();
        Move(l, mean, kRead, kWrite); Pass(c, l, P_TEMPORAL, { z, m, n, res(in[i]->input), s.mean[was].Get(), c.past[was].Get() }, mean, { i, v, 0, 0, 0, 0, 0, 0 }); Move(l, mean, kWrite, kRead);
        Move(l, a, kRead, kWrite); Pass(c, l, P_BLUR, { z, m, n, mean }, a, { i, v, 1, 0, 0, 0, 0, 0 }); Move(l, a, kWrite, kRead);
        Move(l, b, kRead, kWrite); Pass(c, l, P_BLUR, { z, m, n, a }, b, { i, v, 2, 0, 0, 0, 0, 0 }); Move(l, b, kWrite, kRead);
        Move(l, a, kRead, kWrite); Pass(c, l, P_BLUR, { z, m, n, b }, a, { i, v, 4, 0, 0, 0, 0, 0 }); Move(l, a, kWrite, kRead);
        Pass(c, l, P_FINISH, { z, m, n, a, res(in[i]->input) }, res(in[i]->output), { i, v, c.signals[i].flag == FFX_DENOISER_SIGNAL_INDIRECT_DIFFUSE ? Told("FFX_MOCK_BLOTCH") : 0, Edge(), Told("FFX_MOCK_SPARK"), 0, c.signals[i].flag == FFX_DENOISER_SIGNAL_INDIRECT_DIFFUSE ? Told("FFX_MOCK_DRIFT") : 0, d.frameIndex });
    }
    Move(l, c.past[now].Get(), kRead, kWrite); Pass(c, l, P_KEEP, { z, m, n }, c.past[now].Get(), { 0, 0, 0, 0, 0, 0, 0, 0 }); Move(l, c.past[now].Get(), kWrite, kRead);
    Move(l, c.stats.Get(), kWrite, D3D12_RESOURCE_STATE_COPY_SOURCE); l->CopyBufferRegion(c.readback.Get(), slot * kStats * 4, c.stats.Get(), 0, kStats * 4); Move(l, c.stats.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kWrite);
    c.last = k; c.index = d.frameIndex; c.any = true; ++c.calls; c.resets += reset;
    // in the game there is nobody to ask: now and then what was seen some calls ago
    if (c.calls % 120 == 60 && GetEnvironmentVariableA("FFX_MOCK_TALK", nullptr, 0)) {   // a run of the game: what the check saw, into the file FFX_MOCK_TALK names
        const UINT keep = c.calls; c.calls -= 4; FfxMockReport r; extern int ffxMockReport(unsigned, FfxMockReport*); ffxMockReport(c.flags, &r); c.calls = keep;
        wchar_t t[500]; int at = swprintf(t, 500, L"signals 0x%x, call %u (%u resets), %ux%u: %.0f pixels, %.0f outside; motion vectors: mean %.2f pixels long, off by %.3f, %.2f %% by more than 0.25; depth steps off %.2f %%; normals as the depth's %.1f %%; bad guides %.0f, albedos %.0f; signals (bad, met nothing, frames)", c.flags, c.calls, c.resets, w, h, r.pixels, r.outside, r.motion, r.motionMean, 100 * r.motionFar, 100 * r.depthFar, 100 * r.normals, r.guides, r.albedos);
        for (size_t i = 0; i < c.signals.size() && at > 0 && at < 440; ++i) at += swprintf(t + at, 500 - at, L" %.0f %.1f%% %.1f;", r.signalBad[i], 100 * r.signalFree[i], r.signalFrames[i]);
        Talk("%.1f s: %ls", GetTickCount64() / 1000.0, t);
    }
    return FFX_API_RETURN_OK;
}

__declspec(dllexport) int ffxMockReport(unsigned signals, FfxMockReport* o)
{
    for (Context* p : g_all) if (p->flags == signals && p->calls) {
        const Context& c = *p; unsigned char* at = nullptr; if (FAILED(c.readback->Map(0, nullptr, (void**)&at))) return 0; UINT s[kStats]; memcpy(s, at + (c.calls - 1) % kRing * kStats * 4, sizeof s); D3D12_RANGE none = {}; c.readback->Unmap(0, &none);
        FfxMockReport r = {}; r.calls = c.calls; r.resets = c.resets; r.width = c.lastW; r.height = c.lastH; const double px = s[0] ? s[0] : 1, cmp = s[2] ? s[2] : 1;
        r.pixels = s[0]; r.outside = s[1]; r.compared = s[2]; r.motionMean = s[3] / 255.0 / cmp; r.motionFar = s[4] / cmp; r.depthFar = s[5] / cmp; r.guides = s[6]; r.albedos = s[7]; r.motion = s[12] / 15.0 / cmp; r.motionMost = s[13] / 256.0; r.normals = s[14] ? (double)s[15] / s[14] : 0;
        for (size_t i = 0; i < c.signals.size() && i < kSlots; ++i) { r.signalBad[i] = s[16 + i * 4]; r.signalFree[i] = s[17 + i * 4] / px; r.signalFrames[i] = s[18 + i * 4] / px; }
        *o = r; return 1;
    }
    return 0;
}
__declspec(dllexport) int ffxMockComplaints(char* text, int size) { if (size > 0) snprintf(text, size, "%s", g_complaints.c_str()); const int n = g_complained; g_complaints.clear(); g_complained = 0; return n; }
}
