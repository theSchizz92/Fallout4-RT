// The three stages of F4RHI_DLSS_HDR (rhi\dlss\dlss_hdr.inl) driven as the game drives them, without the game: this program makes
// the render targets, the renderer data and the target manager the DLL reads, draws a picture whose right answer is known, calls
// F4RHI_DlssHdr(0), (1), a chain of full-screen effects that swap between targets 1 and 2, F4RHI_DlssGame and F4RHI_DlssHdr(2), and
// looks at what comes out. Needs the real card (NGX). A hidden window, nothing on the screen, a few seconds.
//   stage_test.exe [-rr] [-time]      -rr: Ray Reconstruction in place of Super Resolution; -time: 3840x2160, both orders timed
// Built and run by rhi\dlss\test\build_stage.ps1, which puts f4rhi.dll and NVIDIA's DLLs beside it.
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <math.h>
#include <stdio.h>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;

namespace game {   // as in rhi\f4rhi.cpp
struct RenderTarget { ID3D11Texture2D* texture; ID3D11Texture2D* copyTexture; ID3D11RenderTargetView* rtView; ID3D11ShaderResourceView* srView; ID3D11ShaderResourceView* copySRView; ID3D11UnorderedAccessView* uaView; };
struct RendererWindow { HWND window; int x, y, width, height; IDXGISwapChain* swapChain; RenderTarget swapChainRenderTarget; };
struct DepthStencilTarget { ID3D11Texture2D* texture; ID3D11DepthStencilView* dsView[4]; ID3D11DepthStencilView* a[4]; ID3D11DepthStencilView* b[4]; ID3D11DepthStencilView* c[4]; ID3D11ShaderResourceView* srViewDepth; ID3D11ShaderResourceView* srViewStencil; };
struct RendererData {
    void* shadowState; void* resourceCreator; unsigned adapter; DXGI_RATIONAL desiredRefreshRate, actualRefreshRate; int scaleMode, scanlineMode, fullScreen;
    bool appFullScreen, borderlessWindow, vsync, initialized, requestWindowSizeChange; unsigned newWidth, newHeight, presentInterval;
    ID3D11Device* device; ID3D11DeviceContext* context; RendererWindow renderWindow[32]; RenderTarget renderTargets[101]; DepthStencilTarget depthStencilTargets[13];
};
static_assert(offsetof(RendererData, device) == 0x48 && offsetof(RendererData, renderTargets) == 0xa58, "RendererData");
const size_t kRenderTargetIds = 3524, kDepthStencilTargetIds = 3924;
}

static int g_fail = 0, g_pass = 0;
#define CHECK(c, ...) do { const bool ok_ = (c); ++(ok_ ? g_pass : g_fail); printf("%s  ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)
static UINT W = 2560, H = 1440, RW, RH;
static ComPtr<ID3D11Device> dev; static ComPtr<ID3D11DeviceContext> ctx; static ComPtr<IDXGISwapChain> chain;
static game::RendererData* rd; static std::vector<char> mgr; static float offsets[2];

static const char kShaders[] = R"(
cbuffer C : register(b0) { float4 size; float4 jitter; };   // size: the rectangle's width and height
Texture2D<float4> t : register(t0);
float4 vs(uint id : SV_VertexID) : SV_Position { float2 uv = float2((id << 1) & 2, id & 2); return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); }
// dark to bright from left to right, a different slope for each colour; the lower half the same with thin bright bars, whose edges the upscaler has to resolve
float3 Picture(float2 uv) { float3 c = lerp(float3(0.004, 0.006, 0.010), float3(0.35, 0.30, 0.25), uv.x * uv.x); if (uv.y > 0.5 && frac(uv.x * 40 + uv.y * 7) < 0.12) c = 6; return c; }
struct Out { float4 colour : SV_Target0; float4 mask : SV_Target1; float4 motion : SV_Target2; float4 albedo : SV_Target3; float4 normal : SV_Target4; float4 bend : SV_Target5; float depth : SV_Depth; };
Out scene(float4 pos : SV_Position) { Out o; float2 uv = (pos.xy + jitter.xy) / size.xy; o.colour = float4(Picture(uv), 1); float2 at = pos.xy / size.xy; o.mask = float4(at, 0.5, 1); o.motion = float4(at * 1e-5, 0, 0); o.albedo = float4(0.5, 0.5, 0.5, 1); o.normal = float4(0.5, 0.5, 0, 0); o.bend = float4(at, 0.25, 1); o.depth = 0.5 + 0.4 * at.x; return o; }
float4 same(float4 pos : SV_Position) : SV_Target { return t.Load(int3(pos.xy, 0)); }
float4 shown(float4 pos : SV_Position) : SV_Target { float4 c = t.Load(int3(pos.xy, 0)); return float4(pow(max(c.rgb, 0), 1 / 2.2), c.a); }
)";
static ComPtr<ID3D11VertexShader> vs; static ComPtr<ID3D11PixelShader> scene, same, shown; static ComPtr<ID3D11Buffer> cb; static ComPtr<ID3D11RasterizerState> raster; static ComPtr<ID3D11DepthStencilState> depthOn, depthOff;
static float Lerp(float a, float b, float t) { return a + (b - a) * t; }
static void Want(float u, float* c) { const float a[3] = { 0.004f, 0.006f, 0.010f }, b[3] = { 0.35f, 0.30f, 0.25f }; for (int i = 0; i < 3; ++i) c[i] = Lerp(a[i], b[i], u * u); }

static bool Target(int id, DXGI_FORMAT f, bool uav)
{
    game::RenderTarget& t = rd->renderTargets[id]; D3D11_TEXTURE2D_DESC d = {}; d.Width = W; d.Height = H; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.Format = f; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &t.texture)) && SUCCEEDED(dev->CreateRenderTargetView(t.texture, nullptr, &t.rtView)) && SUCCEEDED(dev->CreateShaderResourceView(t.texture, nullptr, &t.srView)) && (!uav || SUCCEEDED(dev->CreateUnorderedAccessView(t.texture, nullptr, &t.uaView)));
}
static float Half(unsigned short h) { const unsigned s = h >> 15, e = (h >> 10) & 31, m = h & 1023; const double v = !e ? ldexp((double)m, -24) : e == 31 ? 65504.0 : ldexp((double)(m | 1024), (int)e - 25); return (float)(s ? -v : v); }
static float Small(unsigned v, int bits) { const unsigned e = v >> bits, m = v & ((1u << bits) - 1); return (float)(!e ? ldexp((double)m, -14 - bits) : ldexp((double)(m | (1u << bits)), (int)e - 15 - bits)); }
static std::vector<float> Read(ID3D11Texture2D* t)   // four floats a pixel
{
    D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); D3D11_TEXTURE2D_DESC s = d; s.Usage = D3D11_USAGE_STAGING; s.BindFlags = 0; s.MiscFlags = 0; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ComPtr<ID3D11Texture2D> c; dev->CreateTexture2D(&s, nullptr, &c); ctx->CopyResource(c.Get(), t);
    D3D11_MAPPED_SUBRESOURCE m; std::vector<float> o((size_t)d.Width * d.Height * 4); if (FAILED(ctx->Map(c.Get(), 0, D3D11_MAP_READ, 0, &m))) { printf("FAIL  map\n"); ++g_fail; return o; }
    for (UINT y = 0; y < d.Height; ++y) { const unsigned char* row = static_cast<const unsigned char*>(m.pData) + (size_t)m.RowPitch * y; float* p = &o[(size_t)y * d.Width * 4];
        for (UINT x = 0; x < d.Width; ++x, p += 4) switch (d.Format) {
            case DXGI_FORMAT_R8G8B8A8_UNORM: for (int k = 0; k < 4; ++k) p[k] = row[x * 4 + k] / 255.0f; break;
            case DXGI_FORMAT_R16G16B16A16_FLOAT: for (int k = 0; k < 4; ++k) p[k] = Half(reinterpret_cast<const unsigned short*>(row)[x * 4 + k]); break;
            case DXGI_FORMAT_R16G16_FLOAT: for (int k = 0; k < 2; ++k) p[k] = Half(reinterpret_cast<const unsigned short*>(row)[x * 2 + k]); break;
            case DXGI_FORMAT_R24G8_TYPELESS: p[0] = (reinterpret_cast<const UINT*>(row)[x] & 0xffffff) / 16777215.0f; break;
            case DXGI_FORMAT_R11G11B10_FLOAT: { const UINT v = reinterpret_cast<const UINT*>(row)[x]; p[0] = Small(v & 2047, 6); p[1] = Small((v >> 11) & 2047, 6); p[2] = Small(v >> 22, 5); p[3] = 1; } break;
            default: break; } }
    ctx->Unmap(c.Get(), 0); return o;
}
static void Constants(float w, float h, float jx, float jy) { D3D11_MAPPED_SUBRESOURCE m; ctx->Map(cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m); float v[8] = { w, h, 0, 0, jx, jy, 0, 0 }; memcpy(m.pData, v, 32); ctx->Unmap(cb.Get(), 0); }
static void Common(UINT w, UINT h)
{
    const D3D11_VIEWPORT v = { 0, 0, (float)w, (float)h, 0, 1 }; const D3D11_RECT r = { 0, 0, (LONG)w, (LONG)h }; ctx->RSSetViewports(1, &v); ctx->RSSetScissorRects(1, &r); ctx->RSSetState(raster.Get()); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(vs.Get(), nullptr, 0); ctx->PSSetConstantBuffers(0, 1, cb.GetAddressOf()); ctx->OMSetBlendState(nullptr, nullptr, ~0u);
}
static void Effect(ID3D11PixelShader* ps, ID3D11ShaderResourceView* from, ID3D11RenderTargetView* to)   // one of the game's image-space effects: the viewport is the target's size times the manager's ratio, while the manager says so
{
    const float* f = reinterpret_cast<const float*>(mgr.data() + 0xf88); const bool scaled = mgr[0xfa7] != 0; ID3D11ShaderResourceView* none = nullptr; ctx->PSSetShaderResources(0, 1, &none); ctx->OMSetRenderTargets(1, &to, nullptr); ctx->OMSetDepthStencilState(depthOff.Get(), 0);
    Common(scaled ? (UINT)floorf(W * f[0]) : W, scaled ? (UINT)floorf(H * f[1]) : H); ctx->PSSetShader(ps, nullptr, 0); ctx->PSSetShaderResources(0, 1, &from); ctx->Draw(3, 0);
}
static float Halton(int i, int b) { float f = 1, r = 0; for (; i; i /= b) { f /= b; r += f * (i % b); } return r; }

typedef int(__cdecl* DlssHdr_t)(int, void*, void*, float*); typedef int(__cdecl* DlssGame_t)(void*, void*, unsigned, unsigned, float, float);
static DlssHdr_t dlssHdr; static DlssGame_t dlssGame; static void Present() { dlssHdr(3, nullptr, nullptr, nullptr); }   // (stage 3: only for this test)
static ComPtr<ID3D11Texture2D> back; static int frameNo = 0; static bool trouble = false;
struct Seen { int s0 = 0, s1 = 0, slot = 0, s2 = 0; bool inside = false, putBack = false; };
static Seen WorldFrame()
{
    Seen o; Present(); ++frameNo;
    float* f = reinterpret_cast<float*>(mgr.data() + 0xf88); f[0] = f[1] = f[2] = f[3] = 683.0f / 1024; mgr[0xfa5] = 1; mgr[0xfa7] = 1;
    const float jx = Halton(frameNo % 18 + 1, 2) - 0.5f, jy = Halton(frameNo % 18 + 1, 3) - 0.5f;   // in render pixels
    offsets[0] = 2 * jx / W; offsets[1] = -2 * jy / H; const float was[2] = { offsets[0], offsets[1] };   // (the DLL: jitter in pixels = offset x half the target's size)
    game::RenderTarget* t = rd->renderTargets; ID3D11ShaderResourceView* none = nullptr; ctx->PSSetShaderResources(0, 1, &none);
    ID3D11RenderTargetView* rt[6] = { t[1].rtView, t[30].rtView, t[32].rtView, t[26].rtView, t[27].rtView, t[14].rtView }; ctx->OMSetRenderTargets(6, rt, rd->depthStencilTargets[1].dsView[0]); ctx->OMSetDepthStencilState(depthOn.Get(), 0);
    Constants((float)RW, (float)RH, -jx, -jy); Common(RW, RH); ctx->PSSetShader(scene.Get(), nullptr, 0); ctx->Draw(3, 0);
    o.s0 = dlssHdr(0, rd, mgr.data(), offsets); o.s1 = dlssHdr(1, rd, mgr.data(), offsets); o.inside = f[0] == 1 && f[1] == 1 && !mgr[0xfa7] && offsets[0] == 0 && offsets[1] == 0;
    Effect(same.Get(), t[1].srView, t[2].rtView); Effect(same.Get(), t[2].srView, t[1].rtView); Effect(shown.Get(), t[1].srView, t[2].rtView);
    Effect(same.Get(), t[2].srView, rd->renderWindow[0].swapChainRenderTarget.rtView);   // what the game's own temporal pass leaves
    o.slot = dlssGame(rd, mgr.data(), 2, 0, was[0], was[1]);
    o.s2 = dlssHdr(2, rd, mgr.data(), offsets); o.putBack = f[0] == 683.0f / 1024 && f[3] == 683.0f / 1024 && mgr[0xfa7] == 1 && offsets[0] == was[0] && offsets[1] == was[1];
    mgr[0xfa7] = 0; return o;
}
// The smooth upper half against the right answer, in steps of an 8-bit picture: each column's mean over 256 rows (fine noise averages out, contour lines do not).
struct Error { double mean = 0, worst = 0; };
static Error Smooth(const std::vector<float>& p, bool encoded)
{
    Error e; int n = 0; for (UINT x = 64; x + 64 < W; ++x) { float want[3]; Want((x + 0.5f) / W, want); for (int k = 0; k < 3; ++k) { double sum = 0; for (UINT y = 200; y < 456; ++y) { const double v = p[((size_t)y * W + x) * 4 + k]; sum += encoded ? v : pow(v > 0 ? v : 0, 1 / 2.2); }
        const double d = fabs(sum / 256 - pow(want[k], 1 / 2.2)) * 255; e.mean += d; ++n; if (d > e.worst) e.worst = d; } }
    e.mean /= n; return e;
}
static void Wait() { ctx->Flush(); D3D11_QUERY_DESC q = { D3D11_QUERY_EVENT, 0 }; ComPtr<ID3D11Query> e; dev->CreateQuery(&q, &e); ctx->End(e.Get()); BOOL done = FALSE; while (ctx->GetData(e.Get(), &done, sizeof done, 0) != S_OK || !done) SwitchToThread(); }

int main(int argc, char** argv)
{
    bool rr = false, timed = false; for (int i = 1; i < argc; ++i) { if (!strcmp(argv[i], "-rr")) rr = true; if (!strcmp(argv[i], "-time")) timed = true; } setvbuf(stdout, nullptr, _IONBF, 0);
    if (timed) { W = 3840; H = 2160; } RW = (UINT)floorf(W * 683.0f / 1024); RH = (UINT)floorf(H * 683.0f / 1024);
    for (const char* e : { "F4RHI_DEFAULTS=0", "F4RHI_INI=0", "F4RHI_MODE=native", "F4RHI_DLSS=quality", "F4RHI_PSOCACHE=0", "F4RHI_BACKGROUND=1" }) { std::string s = e; const size_t at = s.find('='); SetEnvironmentVariableA(s.substr(0, at).c_str(), s.c_str() + at + 1); }
    SetEnvironmentVariableA("F4RHI_DLSS_RR", rr ? "1" : "0");
    char path[MAX_PATH]; GetModuleFileNameA(nullptr, path, MAX_PATH); strcpy_s(strrchr(path, '\\') + 1, 32, "f4rhi.dll"); HMODULE dll = LoadLibraryA(path); if (!dll) { printf("FAIL  %s did not load (%lu)\n", path, GetLastError()); return 1; }
    typedef HRESULT(__stdcall * Create_t)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    Create_t create = (Create_t)GetProcAddress(dll, "F4RHI_CreateDeviceAndSwapChain"); dlssHdr = (DlssHdr_t)GetProcAddress(dll, "F4RHI_DlssHdr"); dlssGame = (DlssGame_t)GetProcAddress(dll, "F4RHI_DlssGame");
    auto available = (int(__stdcall*)())GetProcAddress(dll, "F4RHI_DlssAvailable"); auto mode = (int(__stdcall*)())GetProcAddress(dll, "F4RHI_Mode"); auto find = (int(__cdecl*)(const char*))GetProcAddress(dll, "F4RHI_OptionFind"); auto set = (int(__cdecl*)(int, const char*))GetProcAddress(dll, "F4RHI_OptionSet");
    if (!create || !dlssHdr || !dlssGame || !find || !set) { printf("FAIL  an export is missing\n"); return 1; }
    WNDCLASSA wc = {}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "f4stage"; RegisterClassA(&wc); HWND w = CreateWindowExA(WS_EX_NOACTIVATE, "f4stage", "stage test", WS_POPUP, 0, 0, (int)W, (int)H, nullptr, nullptr, wc.hInstance, nullptr);   // never shown
    DXGI_SWAP_CHAIN_DESC sd = {}; sd.BufferDesc.Width = W; sd.BufferDesc.Height = H; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 1; sd.OutputWindow = w; sd.Windowed = TRUE; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0, got;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &sd, &chain, &dev, &got, &ctx); CHECK(SUCCEEDED(hr) && mode() == 3 && available(), "the DLL makes a native device and DLSS is there (0x%08lx, mode %d, DLSS %d)", hr, mode(), available()); if (g_fail) return 1;

    rd = static_cast<game::RendererData*>(calloc(1, sizeof(game::RendererData))); rd->device = dev.Get(); rd->context = ctx.Get(); mgr.assign(0x4000, 0);
    for (UINT i = 0; i < 101; ++i) reinterpret_cast<UINT*>(mgr.data() + game::kRenderTargetIds)[i] = i; for (UINT i = 0; i < 13; ++i) reinterpret_cast<UINT*>(mgr.data() + game::kDepthStencilTargetIds)[i] = i;
    bool made = Target(1, DXGI_FORMAT_R11G11B10_FLOAT, true) && Target(2, DXGI_FORMAT_R11G11B10_FLOAT, true) && Target(14, DXGI_FORMAT_R8G8B8A8_UNORM, false) && Target(15, DXGI_FORMAT_R8G8B8A8_UNORM, false) && Target(26, DXGI_FORMAT_R8G8B8A8_UNORM, false) && Target(27, DXGI_FORMAT_R16G16_UNORM, false) && Target(30, DXGI_FORMAT_R8G8B8A8_UNORM, false) && Target(32, DXGI_FORMAT_R16G16_FLOAT, false) && Target(54, DXGI_FORMAT_R11G11B10_FLOAT, false);
    { game::DepthStencilTarget& t = rd->depthStencilTargets[1]; D3D11_TEXTURE2D_DESC d = {}; d.Width = W; d.Height = H; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.Format = DXGI_FORMAT_R24G8_TYPELESS; d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
      D3D11_DEPTH_STENCIL_VIEW_DESC dv = {}; dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D; D3D11_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
      made = made && SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &t.texture)) && SUCCEEDED(dev->CreateDepthStencilView(t.texture, &dv, &t.dsView[0])) && SUCCEEDED(dev->CreateShaderResourceView(t.texture, &sv, &t.srViewDepth)); }
    { game::RendererWindow& rw = rd->renderWindow[0]; rw.window = w; rw.width = (int)W; rw.height = (int)H; rw.swapChain = chain.Get(); made = made && SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) && SUCCEEDED(dev->CreateRenderTargetView(back.Get(), nullptr, &rw.swapChainRenderTarget.rtView)); }
    auto ps = [&](const char* entry, ComPtr<ID3D11PixelShader>& p) { ComPtr<ID3DBlob> b, e; if (FAILED(D3DCompile(kShaders, sizeof kShaders - 1, "t", nullptr, nullptr, entry, "ps_5_0", 0, 0, &b, &e))) { printf("%s\n", e ? (const char*)e->GetBufferPointer() : "?"); return false; } return SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &p)); };
    { ComPtr<ID3DBlob> b, e; D3DCompile(kShaders, sizeof kShaders - 1, "t", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &b, &e); made = made && b && SUCCEEDED(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs)) && ps("scene", scene) && ps("same", same) && ps("shown", shown); }
    D3D11_BUFFER_DESC bd = { 32, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE }; D3D11_RASTERIZER_DESC ra = {}; ra.FillMode = D3D11_FILL_SOLID; ra.CullMode = D3D11_CULL_NONE; ra.DepthClipEnable = TRUE; D3D11_DEPTH_STENCIL_DESC on = {}; on.DepthEnable = TRUE; on.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; on.DepthFunc = D3D11_COMPARISON_ALWAYS; D3D11_DEPTH_STENCIL_DESC off = {}; off.DepthFunc = D3D11_COMPARISON_ALWAYS;
    made = made && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb)) && SUCCEEDED(dev->CreateRasterizerState(&ra, &raster)) && SUCCEEDED(dev->CreateDepthStencilState(&on, &depthOn)) && SUCCEEDED(dev->CreateDepthStencilState(&off, &depthOff)); CHECK(made, "targets as the game has them (1 and 2 in R11G11B10), %ux%u, drawn at %ux%u", W, H, RW, RH); if (!made) return 1;

    const int option = find("F4RHI_DLSS_HDR"); const char* who = rr ? "Ray Reconstruction" : "Super Resolution";
    auto run = [&](int n) { Seen s; for (int i = 0; i < n; ++i) s = WorldFrame(); return s; };
    if (timed) {   // both orders, one after the other and again, the card kept busy: the time of a frame of this small chain
        run(20); for (int pass = 0; pass < 2; ++pass) for (int order = 0; order < 2; ++order) { set(option, order ? "1" : "0"); run(60); Wait(); LARGE_INTEGER a, b, q; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a); run(400); Wait(); QueryPerformanceCounter(&b);
            printf("      %s, %s: %.3f ms a frame (4 full-screen effects of one read each, %ux%u -> %ux%u)\n", who, order ? "before the effects" : "after the effects", (b.QuadPart - a.QuadPart) * 1000.0 / q.QuadPart / 400, RW, RH, W, H); }
        return 0;
    }
    // ---- today's order
    Seen s = run(40); CHECK(!s.s0 && !s.s1 && s.slot == 1 && !s.s2, "%s after the effects: stages %d %d %d, slot %d", who, s.s0, s.s1, s.s2, s.slot); const Error old = Smooth(Read(back.Get()), true);
    // ---- switched over while running
    set(option, "1"); run(16); s = run(40); CHECK(s.s0 == 1 && s.s1 == 1 && s.slot == 1 && s.s2 == 1, "%s before the effects, switched on while running: stages %d %d %d, slot %d", who, s.s0, s.s1, s.s2, s.slot); CHECK(s.inside && s.putBack, "ratio 1, no scaled viewport and no jitter during the effects (%d); all put back after them (%d)", s.inside, s.putBack);
    const Error now = Smooth(Read(back.Get()), true); CHECK(now.mean < 0.5 && now.worst < 1.5, "the smooth half of the finished 8-bit picture against the right answer, column means: %.2f of a step on average, %.2f at worst (the order before: %.2f and %.2f)", now.mean, now.worst, old.mean, old.worst);
    const Error kept = Smooth(Read(rd->renderTargets[1].texture), false); CHECK(kept.mean < 2 && kept.worst < 8, "target 1 itself holds the picture after the effects (%.2f of a step, %.2f at worst: that format's own rounding)", kept.mean, kept.worst);
    { const std::vector<float> m = Read(rd->renderTargets[30].texture), v = Read(rd->renderTargets[32].texture), d = Read(rd->depthStencilTargets[1].texture); double a = 0, b = 0, c = 0, al = 0; for (UINT y = 40; y + 40 < H; y += 7) for (UINT x = 40; x + 40 < W; x += 5) { const size_t i = ((size_t)y * W + x) * 4; const double u = (x + 0.5) / W, t = (y + 0.5) / H;
        a = fmax(a, fmax(fabs(m[i] - u), fabs(m[i + 1] - t))); al = fmax(al, fabs(m[i + 3] - 1)); b = fmax(b, fmax(fabs(v[i] * 1e5 - u), fabs(v[i + 1] * 1e5 - t))); c = fmax(c, fabs(d[i] - (0.5 + 0.4 * u))); }
      CHECK(a < 0.004 && al == 0 && b < 0.01 && c < 0.0003, "mask, motion and depth fill their targets as the picture does: largest miss %.4f, %.4f, %.5f (one 8-bit step is 0.0039)", a, b, c); }
    { const std::vector<float> r = Read(rd->renderTargets[14].texture); double a = 0; for (UINT y = 40; y + 40 < H; y += 7) for (UINT x = 40; x + 40 < W; x += 5) { const size_t i = ((size_t)y * W + x) * 4; a = fmax(a, fmax(fabs(r[i] - (x + 0.5) / W), fabs(r[i + 1] - (y + 0.5) / H))); }
      CHECK(a < 0.004, "the refraction target too (heat above a fire): largest miss %.4f", a); }
    { double most = 0; const std::vector<float> p = Read(back.Get()); for (UINT y = H * 3 / 4; y < H * 3 / 4 + 64; ++y) for (UINT x = 0; x < W; ++x) most = fmax(most, p[((size_t)y * W + x) * 4]); CHECK(most > 0.99, "the bright bars come out white (%.2f)", most); }
    // ---- a menu holds the picture: no world drawn, the game puts its kept copy back into target 1 and runs the effects (no temporal pass)
    { game::RenderTarget* t = rd->renderTargets; Present(); ctx->CopyResource(t[54].texture, t[1].texture); const float zero[4] = {}; ctx->ClearRenderTargetView(t[1].rtView, zero); mgr[0xfa7] = 0; Effect(same.Get(), t[54].srView, t[1].rtView); mgr[0xfa7] = 1; const int a = dlssHdr(1, rd, mgr.data(), offsets);
      Effect(same.Get(), t[1].srView, t[2].rtView); Effect(same.Get(), t[2].srView, t[1].rtView); Effect(shown.Get(), t[1].srView, rd->renderWindow[0].swapChainRenderTarget.rtView); const int b = dlssHdr(2, rd, mgr.data(), offsets); const Error e = Smooth(Read(back.Get()), true);
      CHECK(a == 1 && b == 1 && e.mean < 2 && e.worst < 8, "a held picture goes through at the output size: stages %d %d, %.2f of a step off on average, %.2f at worst", a, b, e.mean, e.worst);
      // the switch goes off while the picture is held: it is still an output-size picture
      set(option, "0"); for (int i = 0; i < 20; ++i) Present(); mgr[0xfa7] = 1; const int c = dlssHdr(1, rd, mgr.data(), offsets), d = dlssHdr(2, rd, mgr.data(), offsets); CHECK(c == 1 && d == 1, "switched off meanwhile, the held picture still counts as output size (%d %d)", c, d); mgr[0xfa7] = 0; }
    // ---- and back
    s = run(40); const Error again = Smooth(Read(back.Get()), true); CHECK(!s.s0 && !s.s1 && s.slot == 1 && !s.s2 && fabs(again.mean - old.mean) < 0.2, "switched off again: today's order (%d %d %d, slot %d), its picture as before (%.2f of a step)", s.s0, s.s1, s.s2, s.slot, again.mean);
    // ---- a frame that never reaches stage 2: cleaned up at the next present
    set(option, "1"); run(20); dlssHdr(0, rd, mgr.data(), offsets); Present(); { const float red[4] = { 1, 0, 0, 1 }; ctx->ClearRenderTargetView(rd->renderTargets[2].rtView, red); const std::vector<float> p = Read(rd->renderTargets[2].texture); CHECK(p[0] == 1 && p[1] == 0, "a frame that never reached stage 2: at the next present the game's own targets are its own again (%.2f %.2f)", p[0], p[1]); }
    s = run(3); CHECK(s.s0 == 1 && s.slot == 1 && s.s2 == 1, "and the next frames run as usual (%d %d %d)", s.s0, s.slot, s.s2);
    hr = chain->Present(0, 0); CHECK(SUCCEEDED(hr), "present (0x%08lx)", hr);
    printf("%d checks passed, %d failed (%s)\n", g_pass, g_fail, who); fflush(stdout); TerminateProcess(GetCurrentProcess(), g_fail ? 1 : 0); return 0;   // (no orderly end: the DLL's threads belong to a game that never ends in order)
}
