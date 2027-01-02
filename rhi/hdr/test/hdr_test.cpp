// hdr_test.cpp: the offline checks of HDR output (docs\port\hdr_output.md, section 8).
//
//   powershell -File rhi\hdr\test\build.ps1 [-Run] [-Blobs <folder with the game's .dxbc files>] [-Gpu]
//   rhi\out\hdr\hdr_test.exe [--blobs <folder>] [--gpu] [--adapter <part of a name>]
//
// Parts 1 to 4 need no graphics card: arithmetic on the CPU and the shaders of hdr_shaders.h on WARP (Microsoft's
// software rasteriser), against the game's own tone-map and colour-table bytecode when --blobs names a folder holding
// it (game data: never in the repository). Part 5 (--gpu) makes a hidden window and the layer's swap chain on the real
// adapter: what the display reports, the HDR formats and colour spaces, the way back to SDR, video memory and the GPU
// time of the passes at 3840x2160. It reads the display's state and changes nothing of it; the window is never shown.
#include "../../native/n11.cpp"
#include <d3dcompiler.h>
#include <cmath>
#include <cstdint>
#include <random>
#include <functional>
#include "../hdr_math.h"
#include "../hdr_shaders.h"
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")
using Microsoft::WRL::ComPtr;

static int g_fail = 0, g_pass = 0;
static void Check(bool ok, const char* f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); printf("%s  %s\n", ok ? "PASS" : "FAIL", b); (ok ? g_pass : g_fail)++; fflush(stdout); }
static void Say(const char* f, ...) { char b[2048]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); printf("      %s\n", b); fflush(stdout); }

// ---- part 1: arithmetic ---------------------------------------------------------------------------------------------------
static void PartArithmetic()
{
    printf("== 1. encodings and matrices (CPU)\n");
    // ST 2084 reference points: the standard's own constants give 10000 -> 1 and 0 -> 0; 100 nits = 0.5081,
    // 203 nits (BT.2408 reference white) = 0.5807, 1000 nits = 0.7518, 4000 nits = 0.9026 (the published four-digit values).
    const double ref[][2] = { { 0, 0.0 }, { 100, 0.5081 }, { 203, 0.5807 }, { 1000, 0.7518 }, { 4000, 0.9026 }, { 10000, 1.0 } }; double worst = 0;
    for (auto& r : ref) worst = fmax(worst, fabs(hdrm::PqEncode(r[0]) - r[1]));
    Check(worst < 6e-5, "PQ encode at 0, 100, 203, 1000, 4000, 10000 nits against the published values (four digits): largest difference %.1e; computed %.6f %.6f %.6f %.6f", worst, hdrm::PqEncode(100), hdrm::PqEncode(203), hdrm::PqEncode(1000), hdrm::PqEncode(4000));
    worst = 0; for (double n = 0.001; n <= 10000; n *= 1.07) worst = fmax(worst, fabs(hdrm::PqDecode(hdrm::PqEncode(n)) / n - 1));
    Check(worst < 1e-9, "PQ encode then decode, 0.001 to 10000 nits: largest relative error %.2e", worst);
    worst = 0; for (int code = 154; code < 1020; ++code) worst = fmax(worst, hdrm::PqDecode((code + 1) / 1023.0) / hdrm::PqDecode(code / 1023.0) - 1);
    Say("one 10-bit PQ step is at most %.2f %% of the luminance from 1 nit (code 154) up", worst * 100);
    Check(fabs(hdrm::ScRgbEncode(80) - 1) < 1e-12 && fabs(hdrm::ScRgbDecode(hdrm::ScRgbEncode(1234.5)) - 1234.5) < 1e-9, "scRGB: 80 nits = 1.0, and back");
    // matrices from the chromaticities of BT.709 and BT.2020 (D65)
    const double p709[4][2] = { { 0.64, 0.33 }, { 0.30, 0.60 }, { 0.15, 0.06 }, { 0.3127, 0.3290 } }, p2020[4][2] = { { 0.708, 0.292 }, { 0.170, 0.797 }, { 0.131, 0.046 }, { 0.3127, 0.3290 } };
    double a[3][3], b[3][3], bi[3][3], m[3][3]; hdrm::RgbToXyz(p709, a); hdrm::RgbToXyz(p2020, b); hdrm::Invert3(b, bi);
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) m[r][c] = bi[r][0] * a[0][c] + bi[r][1] * a[1][c] + bi[r][2] * a[2][c];
    worst = 0; for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) worst = fmax(worst, fabs(m[r][c] - hdrm::k709to2020[r][c]));
    Check(worst < 5e-7, "BT.709 -> BT.2020 matrix against the one derived from the primaries: largest difference %.1e", worst);
    worst = 0; for (int r = 0; r < 3; ++r) worst = fmax(worst, fabs(hdrm::k709to2020[r][0] + hdrm::k709to2020[r][1] + hdrm::k709to2020[r][2] - 1));
    Check(worst < 1e-9, "white stays white (rows sum to 1): %.1e", worst);
    worst = 0; for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) { double v = 0; for (int k = 0; k < 3; ++k) v += hdrm::k2020to709[r][k] * hdrm::k709to2020[k][c]; worst = fmax(worst, fabs(v - (r == c))); }
    Check(worst < 1e-8, "BT.2020 -> BT.709 is the inverse: %.1e", worst);
    double lo = 1; for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) lo = fmin(lo, hdrm::k709to2020[r][c]);
    Check(lo > 0, "every BT.709 colour lies inside BT.2020 (no negative entry; smallest %.4f)", lo);
}

// ---- part 2: the curve ----------------------------------------------------------------------------------------------------
static void PartCurve()
{
    printf("== 2. the tone curve and its extension (CPU)\n");
    const double Es[] = { 0.0, 0.01, 0.02, 0.04, 0.08 }, Ps[] = { 1.0, 2.0, 5.0, 7.5, 20.0 }, Ss[] = { 0.25, 0.5, 0.75 };
    double worstSame = 0, worstJoin = 0, worstStep = 0, worstSlope = 0, worstPeakMiss = 0, worstIdentity = 0; bool mono = true, above = true;
    for (double E : Es) for (double P : Ps) for (double s : Ss) {
        const double cs = hdrm::ShoulderInput(s, E);
        worstJoin = fmax(worstJoin, fabs(hdrm::GameCurve(cs, E) - s) * (P - s) / (1 - s));
        double prev = -1e9, prevC = 0;
        for (double c = 0; c < 4000; c = c < 0.01 ? c + 0.0005 : c * 1.003) {
            const double y = hdrm::ExtendedCurve(c, E, P, s), g = hdrm::GameCurve(c, E);
            if (c <= cs) worstSame = fmax(worstSame, fabs(y - g)); else if (y < g - 1e-7) { if (above) Say("below the game's curve: E %.2f P %.1f s %.2f c %.4f (cs %.4f): %.6f against %.6f", E, P, s, c, cs, y, g); above = false; }
            if (P == 1.0) worstIdentity = fmax(worstIdentity, fabs(y - g));
            if (c > cs && y < prev - 1e-12) { if (mono) Say("not monotonic: E %.2f P %.1f s %.2f c %.4f: %.9f after %.9f", E, P, s, c, y, prev); mono = false; }
            if (prev > -1e8) worstStep = fmax(worstStep, (y - prev) / fmax(P, 1.0) / fmax((c - prevC) / fmax(c, 0.01), 1e-9));   // step relative to the input's relative step
            prev = y; prevC = c;
        }
        // slope on both sides of the shoulder
        const double h = cs * 1e-3, below = (hdrm::ExtendedCurve(cs - h, E, P, s) - hdrm::ExtendedCurve(cs - 2 * h, E, P, s)) / h, over = (hdrm::ExtendedCurve(cs + 2 * h, E, P, s) - hdrm::ExtendedCurve(cs + h, E, P, s)) / h;
        worstSlope = fmax(worstSlope, fabs(over / below - 1));
        // the game's curve reaches 1 at c = 5.6 (2c = 11.2); the extended one reaches P at cs + k (5.6 - cs)
        const double k = (P - s) / (1 - s); worstPeakMiss = fmax(worstPeakMiss, fabs(hdrm::ExtendedCurve(cs + k * (5.6 - cs), E, P, s) / P - 1));
    }
    Check(worstSame == 0, "below the shoulder the extended curve is the game's curve: largest difference %.1e (5 curve parameters x 5 peaks x 3 shoulders)", worstSame);
    Check(worstJoin < 1e-6, "at the shoulder the two pieces meet: largest step %.1e (the shoulder's place is solved with the constants as the shader rounds them)", worstJoin);
    Check(worstIdentity == 0, "peak = paper white: the game's curve everywhere (difference %.1e)", worstIdentity);
    Check(mono && above, "above the shoulder: monotonic up to 4000, and never below the game's curve (below the shoulder it is the game's curve, which for a curve parameter over 0.03 dips under zero near black on its own)");
    Check(worstSlope < 6e-3, "slope across the shoulder: right over left differs from 1 by at most %.1e (differences taken 0.1 %% to 0.2 %% of the input away on each side)", worstSlope);
    Check(worstStep < 3.0, "continuous: no step larger than %.2f x the relative input step (in units of the peak)", worstStep);
    Check(worstPeakMiss < 1e-6, "the peak is reached where the game's curve, enlarged, reaches 1: largest miss %.1e", worstPeakMiss);
    // the table of the doc: E = 0.02, shoulder 0.5
    Say("output (1 = paper white) for exposed scene values c, curve parameter 0.02, shoulder 0.5:");
    Say("      c     game   peak 2x   peak 5x  peak 7.5x");
    for (double c : { 0.09, 0.18, 0.5, 1.0, 2.0, 3.0, 5.6, 10.0, 20.0, 40.0, 80.0 })
        Say("  %6.2f   %6.3f   %6.3f   %6.3f   %6.3f", c, fmin(hdrm::GameCurve(c, 0.02), 1.0), fmin(hdrm::ExtendedCurve(c, 0.02, 2, 0.5), 2.0), fmin(hdrm::ExtendedCurve(c, 0.02, 5, 0.5), 5.0), fmin(hdrm::ExtendedCurve(c, 0.02, 7.5, 0.5), 7.5));
}

// ---- the colour of highlights (F4RHI_HDR_COLOUR) ------------------------------------------------------------------------
// Hue and saturation (Oklab) of warm colours at rising brightness: the game's picture as it clips at white, and the extended
// one before and after MatchColour. The picture that is seen has its luminance from the extended curve and must have the
// colour of the game's.
static void PartColour()
{
    printf("== 2b. the colour of highlights (CPU)\n");
    struct Named { const char* name; double c[3]; }; const Named set[] = { { "yellow", { 1, 0.8, 0.15 } }, { "amber", { 1, 0.55, 0.1 } }, { "orange", { 1, 0.35, 0.06 } }, { "red", { 1, 0.08, 0.05 } }, { "skin", { 1, 0.6, 0.4 } }, { "sky", { 0.35, 0.6, 1 } } };
    const double E = 0.02, P = 7.4, s = 0.5; double worstHue = 0, worstSat = 0, worstLum = 0, most0 = 0, mostSat0 = 0, worstDim = 0; bool under = true;
    Say("peak 7.4 x paper white; hue in degrees (yellow about 105, orange 60, red 30), saturation = chroma over lightness:");
    Say("  colour  exposure   game: hue   sat      0 %%: hue   sat    100 %%: hue   sat");
    for (const Named& n : set) for (double e : { 0.5, 1.0, 2.0, 4.0, 8.0, 16.0 }) {
        double game[3], wide[3], clip[3], out[3]; bool over = false; const double cs = hdrm::ShoulderInput(s, E);
        for (int i = 0; i < 3; ++i) { const double c = n.c[i] * e; game[i] = hdrm::GameCurve(c, E); wide[i] = hdrm::ExtendedCurve(c, E, P, s); clip[i] = fmin(fmax(game[i], 0), 1); if (c > cs) over = true; }
        if (over) hdrm::MatchColour(wide, game, 1, out); else for (int i = 0; i < 3; ++i) { out[i] = wide[i]; if (wide[i] != game[i]) under = false; }
        double L, C, H, L0, C0, H0, L1, C1, H1; hdrm::OkLch(clip, &L, &C, &H); hdrm::OkLch(wide, &L0, &C0, &H0); hdrm::OkLch(out, &L1, &C1, &H1);
        auto turn = [](double a, double b) { double d = fabs(a - b); return d > 180 ? 360 - d : d; };
        if (C / L > 0.01) { worstHue = fmax(worstHue, turn(H, H1)); most0 = fmax(most0, turn(H, H0)); } worstSat = fmax(worstSat, fabs(C1 / L1 - C / L)); mostSat0 = fmax(mostSat0, C0 / L0 - C / L);
        const double lw = 0.2126 * wide[0] + 0.7152 * wide[1] + 0.0722 * wide[2], lo = 0.2126 * out[0] + 0.7152 * out[1] + 0.0722 * out[2]; worstLum = fmax(worstLum, fabs(lo / lw - 1)); worstDim = fmax(worstDim, fmax(out[0], fmax(out[1], out[2])) / P);
        Say("  %-7s %5.1f       %6.1f  %.3f     %6.1f  %.3f     %6.1f  %.3f", n.name, e, H, C / L, H0, C0 / L0, H1, C1 / L1);
    }
    Check(most0 > 20 && mostSat0 > 0.1, "at 0 %% the fault is there: hue off by up to %.1f degrees, saturation higher by up to %.3f", most0, mostSat0);
    Check(worstHue < 1e-6 && worstSat < 1e-9, "at 100 %% hue and saturation are the game's: largest differences %.1e degrees, %.1e", worstHue, worstSat);
    Check(worstLum < 1e-9 && worstDim <= 1.0001, "and the luminance stays the extended curve's (%.1e), no channel over the peak (highest %.3f of it)", worstLum, worstDim);
    Check(under, "a pixel with every channel under the shoulder is not touched");
}

// ---- a small Direct3D 11 harness (WARP, or any device) -------------------------------------------------------------------
struct Gpu {
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11SamplerState> point, linear;
    ComPtr<ID3D11RasterizerState> raster;
};
static const char kTestVs[] = "struct V { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };\n"
    "V main(uint id : SV_VertexID) { V o; o.uv = float2((id << 1) & 2, id & 2); o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }\n";
static ComPtr<ID3DBlob> Compile(const char* src, size_t len, const char* entry, const char* target, const D3D_SHADER_MACRO* m = nullptr)
{
    ComPtr<ID3DBlob> b, err; HRESULT hr = D3DCompile(src, len, entry, m, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &err);
    if (FAILED(hr)) { printf("FAIL  shader %s does not compile: %s\n", entry, err ? (const char*)err->GetBufferPointer() : "?"); ++g_fail; b.Reset(); }
    return b;
}
static bool SetUp(Gpu& g)
{
    if (!g.dev) { D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0, got; if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, &got, &g.ctx))) return false; }
    ComPtr<ID3DBlob> v = Compile(kTestVs, sizeof kTestVs - 1, "main", "vs_5_0"); if (!v) return false;
    g.dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &g.vs);
    D3D11_SAMPLER_DESC s = {}; s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; s.MaxLOD = D3D11_FLOAT32_MAX; s.ComparisonFunc = D3D11_COMPARISON_NEVER;
    g.dev->CreateSamplerState(&s, &g.point); s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT; g.dev->CreateSamplerState(&s, &g.linear);
    D3D11_RASTERIZER_DESC r = {}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE; g.dev->CreateRasterizerState(&r, &g.raster);
    return g.vs && g.point && g.linear;
}
struct Tex { ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11RenderTargetView> rtv; UINT w = 0, h = 0; DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN; };
static Tex MakeTex(Gpu& g, UINT w, UINT h, DXGI_FORMAT f, const void* data, UINT pitch, bool target = false)
{
    Tex o; o.w = w; o.h = h; o.f = f; D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (target ? D3D11_BIND_RENDER_TARGET : 0);
    D3D11_SUBRESOURCE_DATA sd = { data, pitch, 0 }; if (FAILED(g.dev->CreateTexture2D(&d, data ? &sd : nullptr, &o.t))) return o;
    g.dev->CreateShaderResourceView(o.t.Get(), nullptr, &o.srv); if (target) g.dev->CreateRenderTargetView(o.t.Get(), nullptr, &o.rtv); return o;
}
static ComPtr<ID3D11ShaderResourceView> MakeLut(Gpu& g, const std::vector<unsigned char>& px)   // 16 x 16 x 16, RGBA8
{
    D3D11_TEXTURE3D_DESC d = {}; d.Width = d.Height = d.Depth = 16; d.MipLevels = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { px.data(), 64, 1024 }; ComPtr<ID3D11Texture3D> t; ComPtr<ID3D11ShaderResourceView> v; g.dev->CreateTexture3D(&d, &sd, &t); if (t) g.dev->CreateShaderResourceView(t.Get(), nullptr, &v); return v;
}
static ComPtr<ID3D11Buffer> MakeCb(Gpu& g, const void* data, UINT bytes)
{
    D3D11_BUFFER_DESC d = {}; d.ByteWidth = (bytes + 15) & ~15u; d.BindFlags = D3D11_BIND_CONSTANT_BUFFER; std::vector<unsigned char> pad(d.ByteWidth); memcpy(pad.data(), data, bytes);
    D3D11_SUBRESOURCE_DATA sd = { pad.data(), 0, 0 }; ComPtr<ID3D11Buffer> b; g.dev->CreateBuffer(&d, &sd, &b); return b;
}
static void Draw(Gpu& g, ID3D11PixelShader* ps, Tex& target, ID3D11ShaderResourceView* const* srv, UINT srvCount, ID3D11SamplerState* const* smp, UINT smpCount, ID3D11Buffer* cb, UINT cbSlot, ID3D11BlendState* blend = nullptr)
{
    D3D11_VIEWPORT v = { 0, 0, (float)target.w, (float)target.h, 0, 1 }; ID3D11RenderTargetView* rt = target.rtv.Get(); const float factor[4] = {};
    g.ctx->OMSetRenderTargets(1, &rt, nullptr); g.ctx->OMSetBlendState(blend, factor, 0xffffffff); g.ctx->RSSetState(g.raster.Get()); g.ctx->RSSetViewports(1, &v);
    g.ctx->IASetInputLayout(nullptr); g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g.ctx->VSSetShader(g.vs.Get(), nullptr, 0); g.ctx->PSSetShader(ps, nullptr, 0);
    if (srvCount) g.ctx->PSSetShaderResources(0, srvCount, srv); if (smpCount) g.ctx->PSSetSamplers(0, smpCount, smp); if (cb) g.ctx->PSSetConstantBuffers(cbSlot, 1, &cb);
    g.ctx->Draw(3, 0); ID3D11ShaderResourceView* none[8] = {}; g.ctx->PSSetShaderResources(0, 8, none); rt = nullptr; g.ctx->OMSetRenderTargets(1, &rt, nullptr);
}
// The texture's pixels as doubles, four a pixel. Formats: R32G32B32A32_FLOAT, R16G16B16A16_FLOAT, R8G8B8A8_UNORM, R10G10B10A2_UNORM.
static std::vector<double> Read(Gpu& g, Tex& t)
{
    std::vector<double> o((size_t)t.w * t.h * 4); D3D11_TEXTURE2D_DESC d; t.t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> s; if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &s))) return o; g.ctx->CopyResource(s.Get(), t.t.Get());
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(g.ctx->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m))) return o;
    for (UINT y = 0; y < t.h; ++y) { const unsigned char* row = static_cast<const unsigned char*>(m.pData) + (size_t)m.RowPitch * y; double* out = o.data() + (size_t)y * t.w * 4;
        for (UINT x = 0; x < t.w; ++x) for (int c = 0; c < 4; ++c) {
            if (t.f == DXGI_FORMAT_R32G32B32A32_FLOAT) out[x * 4 + c] = reinterpret_cast<const float*>(row)[x * 4 + c];
            else if (t.f == DXGI_FORMAT_R16G16B16A16_FLOAT) out[x * 4 + c] = hdrm::HalfToFloat(reinterpret_cast<const unsigned short*>(row)[x * 4 + c]);
            else if (t.f == DXGI_FORMAT_R8G8B8A8_UNORM) out[x * 4 + c] = row[x * 4 + c] / 255.0;
            else { const UINT v = reinterpret_cast<const UINT*>(row)[x]; out[x * 4 + c] = c < 3 ? ((v >> (10 * c)) & 1023) / 1023.0 : (v >> 30) / 3.0; } } }
    g.ctx->Unmap(s.Get(), 0); return o;
}
static std::vector<unsigned char> ReadFile(const std::string& path) { std::vector<unsigned char> b; FILE* f = nullptr; if (fopen_s(&f, path.c_str(), "rb") || !f) return b; fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); b.resize(n > 0 ? n : 0); if (n > 0 && fread(b.data(), 1, n, f) != (size_t)n) b.clear(); fclose(f); return b; }
static ComPtr<ID3D11PixelShader> Replacement(Gpu& g, int which, double P, double shoulder, double scene, bool positive = false)
{
    D3D_SHADER_MACRO m[8]; HdrMacroText t; HdrMacros(m, &t, P, shoulder, scene, which == 1, P > 1.0001, positive);
    ComPtr<ID3DBlob> b = Compile(which == 2 ? kHdrLut : kHdrTonemap, which == 2 ? sizeof kHdrLut - 1 : sizeof kHdrTonemap - 1, "main", "ps_5_0", m); ComPtr<ID3D11PixelShader> ps;
    if (b) g.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps); return ps;
}

static const char* kBlobNames[3] = { "42b6cee4ee417d5afbf199780e640ae2.dxbc", "83271ee289e8948ae62ae9a282b82c0d.dxbc", "84d2b5fa9c04fb21203b3245677b6a4f.dxbc" };
const UINT kN = 256;   // side of the test pictures

// ---- part 3: the replacement shaders against the game's own (WARP) -------------------------------------------------------
static void PartShaders(Gpu& g, const std::string& blobs)
{
    printf("== 3. the replacement shaders against the game's bytecode (WARP)\n");
    ComPtr<ID3D11PixelShader> game[3]; bool have = !blobs.empty();
    for (int i = 0; i < 3 && have; ++i) {
        std::vector<unsigned char> b = ReadFile(blobs + "\\" + kBlobNames[i]);
        if (b.empty()) { have = false; break; }
        Check(b.size() == kHdrGameShaders[i].size && HdrFnv(b.data(), b.size()) == kHdrGameShaders[i].hash, "%s: the bytecode in the folder has the length and hash the DLL looks for (%zu bytes, %016llx)", kHdrGameShaders[i].name, b.size(), HdrFnv(b.data(), b.size()));
        g.dev->CreatePixelShader(b.data(), b.size(), nullptr, &game[i]); if (!game[i]) have = false;
    }
    if (!have) Say("the game's bytecode was not given (--blobs): the replacements are compared with the CPU arithmetic only");
    std::mt19937 rng(7); std::uniform_real_distribution<float> u(0, 1);
    // scene: every row a level from 0.001 to 60 (log), colours random around it; bloom: small; mask: alpha 4/255 in one corner
    std::vector<float> scene((size_t)kN * kN * 4), bloom((size_t)kN * kN * 4); std::vector<unsigned char> mask((size_t)kN * kN * 4, 0);
    for (UINT y = 0; y < kN; ++y) for (UINT x = 0; x < kN; ++x) { float level = 0.001f * powf(60000.0f, (y + u(rng)) / kN); float* p = &scene[((size_t)y * kN + x) * 4];
        const bool grey = x < kN / 4; for (int c = 0; c < 3; ++c) p[c] = level * (grey ? 1.0f : 0.15f + 0.85f * u(rng)); p[3] = 1;
        float* b = &bloom[((size_t)y * kN + x) * 4]; for (int c = 0; c < 3; ++c) b[c] = 0.05f * level * u(rng); b[3] = 1;
        if (x >= kN - 8 && y < 8) mask[((size_t)y * kN + x) * 4 + 3] = 4; }
    Tex tScene = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, scene.data(), kN * 16), tBloom = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, bloom.data(), kN * 16), tMask = MakeTex(g, kN, kN, DXGI_FORMAT_R8G8B8A8_UNORM, mask.data(), kN * 4);
    Tex outA = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0, true), outB = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0, true);
    ID3D11SamplerState* smp[7] = { g.point.Get(), g.point.Get(), g.point.Get(), g.point.Get(), g.linear.Get(), g.linear.Get(), g.linear.Get() };
    struct Set { const char* name; float adapted; float P[6][4]; };
    const Set sets[] = {
        { "plain (no grading)", 0.5f, { { 0, 0, 0, 0 }, { 8, 0.25f, 0.5f, 0.02f }, { 1, 0, 1, 1 }, { 0, 0, 0, 0 }, { 0, 0, 1, 1 }, { 0, 0, 0, 0 } } },
        { "graded day", 0.8f, { { 0, 0, 0, 0 }, { 6, 0.4f, 0.9f, 0.02f }, { 1.25f, 0, 1.15f, 1.1f }, { 0.9f, 0.8f, 0.6f, 0.15f }, { 0, 0, 1, 1 }, { 0, 0, 0, 0.3f } } },
        { "night, desaturated, tinted", 0.06f, { { 0, 0, 0, 0 }, { 10, 0.5f, 0.35f, 0.04f }, { 0.7f, 0, 1.3f, 0.9f }, { 0.4f, 0.6f, 1.0f, 0.35f }, { 0, 0, 1, 1 }, { 1, 1, 1, 0.5f } } },
    };
    for (int variant = 0; variant < 2; ++variant) for (const Set& s : sets) {
        float ad[4] = { s.adapted, 0, 0, 0 }; Tex tAdapt = MakeTex(g, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, ad, 16);
        ComPtr<ID3D11Buffer> cb = MakeCb(g, s.P, variant ? 96 : 80); ID3D11ShaderResourceView* srv[4] = { tBloom.srv.Get(), tScene.srv.Get(), tAdapt.srv.Get(), tMask.srv.Get() };
        const double E = s.P[1][3]; double e = s.P[1][2] / (s.adapted + 0.001); if (e < s.P[1][1]) e = s.P[1][1]; if (s.P[1][0] < e) e = s.P[1][0];
        // (a) peak = paper white: the replacement must be the game's shader
        ComPtr<ID3D11PixelShader> same = Replacement(g, variant, 1.0, 0.5, 1.0); if (!same) return;
        Draw(g, same.Get(), outA, srv, 4, smp, 4, cb.Get(), 2); std::vector<double> a = Read(g, outA);
        if (have) { Draw(g, game[variant].Get(), outB, srv, 4, smp, 4, cb.Get(), 2); std::vector<double> b = Read(g, outB); double worstAbs = 0, worstRel = 0;
            for (size_t i = 0; i < a.size(); ++i) { const double d = fabs(a[i] - b[i]); worstAbs = fmax(worstAbs, d); if (fabs(b[i]) > 1e-3) worstRel = fmax(worstRel, d / fabs(b[i])); }
            Check(worstAbs < 2e-5 && worstRel < 2e-5, "%s, %s, peak = paper white: replacement against the game's shader over %u pixels (scene 0.001 to 60): largest difference %.1e absolute, %.1e relative", variant ? "fade variant" : "tone map", s.name, kN * kN, worstAbs, worstRel); }
        // (b) peak 5 x paper white, shoulder 0.5
        // with F4RHI_HDR_COLOUR = 0 (b11 x = 1): the extended curve and nothing more
        ComPtr<ID3D11PixelShader> wide = Replacement(g, variant, 5.0, 0.5, 1.0); if (!wide) return;
        auto keepAt = [&g](float x) { const float v[4] = { x, 0, 0, 0 }; ComPtr<ID3D11Buffer> b = MakeCb(g, v, 16); ID3D11Buffer* p = x > 0 ? b.Get() : nullptr; g.ctx->PSSetConstantBuffers(11, 1, &p); };
        keepAt(1);
        Draw(g, wide.Get(), outB, srv, 4, smp, 4, cb.Get(), 2); std::vector<double> w = Read(g, outB);
        const double cs = hdrm::ShoulderInput(0.5, E); double worstBelow = 0, worstCpu = 0; size_t nBelow = 0, nAbove = 0;
        for (UINT y = 0; y < kN; ++y) for (UINT x = 0; x < kN; ++x) { const size_t i = ((size_t)y * kN + x) * 4; if (mask[i + 3]) continue;
            double c[3], tm[3]; bool below = true; for (int k = 0; k < 3; ++k) { c[k] = ((double)scene[i + k] + bloom[i + k]) * e; if (c[k] > cs * 0.999) below = false; tm[k] = hdrm::ExtendedCurve(c[k], E, 5.0, 0.5); }
            if (below) { ++nBelow; for (int k = 0; k < 4; ++k) worstBelow = fmax(worstBelow, fabs(w[i + k] - a[i + k])); } else ++nAbove;
            // the grading of the shader, on the CPU's curve
            const double lum = 0.2125 * tm[0] + 0.7154 * tm[1] + 0.0721 * tm[2]; double v[3];
            for (int k = 0; k < 3; ++k) { v[k] = s.P[2][0] * (tm[k] - lum) + lum; v[k] = s.P[3][3] * (lum * s.P[3][k] - v[k]) + v[k]; v[k] = s.P[2][3] * v[k] - s.adapted; v[k] = s.P[2][2] * v[k] + s.adapted; if (variant) v[k] = s.P[5][3] * (s.P[5][k] - v[k]) + v[k];
                worstCpu = fmax(worstCpu, fabs(w[i + k] - v[k]) / fmax(fabs(v[k]), 0.05)); } }
        Check(worstBelow < 1e-6 && nBelow > 1000, "%s, %s, peak 5 x: where every channel is under the shoulder (%zu pixels) the picture is the peak = paper white picture: largest difference %.1e", variant ? "fade variant" : "tone map", s.name, nBelow, worstBelow);
        Check(worstCpu < 2e-4 && nAbove > 1000, "%s, %s, peak 5 x: all pixels against the CPU arithmetic (%zu of them above the shoulder): largest relative difference %.1e", variant ? "fade variant" : "tone map", s.name, nAbove, worstCpu);
        // (c) the same with 100 %, 60 %, and with nothing bound (which means 100 %)
        const float keeps[3] = { 2.0f, 1.6f, 0.0f };
        for (float k11 : keeps) { keepAt(k11); Draw(g, wide.Get(), outA, srv, 4, smp, 4, cb.Get(), 2); std::vector<double> m = Read(g, outA); const double keep = k11 >= 1 ? k11 - 1 : 1; double worst = 0, worstLow = 0, worstHue = 0; size_t hues = 0;
            for (UINT y = 0; y < kN; ++y) for (UINT x = 0; x < kN; ++x) { const size_t i = ((size_t)y * kN + x) * 4; if (mask[i + 3]) continue; double game[3], want[3], ext[3]; bool over = false;
                for (int k = 0; k < 3; ++k) { game[k] = a[i + k]; ext[k] = w[i + k]; if (((double)scene[i + k] + bloom[i + k]) * e > cs) over = true; }   // a: the game's picture (peak = paper white), w: the extended one
                if (over) hdrm::MatchColour(ext, game, keep, want); else for (int k = 0; k < 3; ++k) want[k] = ext[k];
                for (int k = 0; k < 3; ++k) (over ? worst : worstLow) = fmax(over ? worst : worstLow, fabs(m[i + k] - want[k]) / fmax(fabs(want[k]), 0.05));
                if (over && keep == 1) { double clip[3], got[3], L, C, H, L1, C1, H1; for (int k = 0; k < 3; ++k) { clip[k] = fmin(fmax(game[k], 0), 1); got[k] = m[i + k]; } hdrm::OkLch(clip, &L, &C, &H); hdrm::OkLch(got, &L1, &C1, &H1); if (L > 0.1 && C / L > 0.02) { double d = fabs(H - H1); if (d > 180) d = 360 - d; worstHue = fmax(worstHue, d); ++hues; } } }
            Check(worst < 2e-3 && worstLow < 1e-6 && (keep < 1 || (worstHue < 0.1 && hues > 1000)), "%s, %s, colour match %s: against the CPU arithmetic within %.1e; under the shoulder no difference from 0 %% (%.1e)%s", variant ? "fade variant" : "tone map", s.name, k11 == 0 ? "not given (100 %)" : keep == 1 ? "100 %" : "60 %", worst, worstLow, keep == 1 ? "; hue is the game's" : ""); }
        keepAt(0);
        {   // the peak from b11 (F4RHI_HDR_BRIGHTNESS changed while the game runs): compiled for 2 x and told 5 x is compiled for 5 x; also compiled for 1 x with the extension
            auto told = [&g](float z) { const float v[4] = { 1, 0, z, 0 }; ComPtr<ID3D11Buffer> b = MakeCb(g, v, 16); ID3D11Buffer* p = b.Get(); g.ctx->PSSetConstantBuffers(11, 1, &p); };
            for (double made : { 2.0, 1.00011 }) { ComPtr<ID3D11PixelShader> other = Replacement(g, variant, made, 0.5, 1.0); if (!other) return; told(5); Draw(g, other.Get(), outA, srv, 4, smp, 4, cb.Get(), 2); std::vector<double> m = Read(g, outA); double worst = 0;
                for (size_t i = 0; i < m.size(); ++i) worst = fmax(worst, fabs(m[i] - w[i]) / fmax(fabs(w[i]), 0.05));
                Check(worst < 2e-5, "%s, %s, compiled for %.0f x and told 5 x: the picture of the shader compiled for 5 x (%.1e)", variant ? "fade variant" : "tone map", s.name, made, worst); }
            keepAt(0); }
        // (d) nothing below 0 (what the DLL compiles in): otherwise the same picture
        for (double P : { 1.0, 5.0 }) { ComPtr<ID3D11PixelShader> plain = Replacement(g, variant, P, 0.5, 1.0), held = Replacement(g, variant, P, 0.5, 1.0, true); if (!plain || !held) return;
            Draw(g, plain.Get(), outA, srv, 4, smp, 4, cb.Get(), 2); std::vector<double> p = Read(g, outA); Draw(g, held.Get(), outA, srv, 4, smp, 4, cb.Get(), 2); std::vector<double> q = Read(g, outA); double worst = 0, least = 0; size_t below = 0;
            for (size_t i = 0; i < p.size(); ++i) { const double want = i % 4 < 3 ? fmax(p[i], 0) : p[i]; if (i % 4 < 3 && p[i] < 0) { ++below; least = fmin(least, p[i]); } worst = fmax(worst, fabs(q[i] - want) / fmax(fabs(want), 0.05)); }
            Check(worst < 1e-5, "%s, %s, peak %.0f x: with nothing below 0 the picture is otherwise the same (%.1e); %.1f %% of the values would have been below 0, down to %.3f", variant ? "fade variant" : "tone map", s.name, P, worst, 100.0 * below / (p.size() * 0.75), least); }
        // the masked corner is the scene colour untouched
        double worstMask = 0; for (UINT y = 0; y < 8; ++y) for (UINT x = kN - 8; x < kN; ++x) { const size_t i = ((size_t)y * kN + x) * 4; for (int k = 0; k < 3; ++k) worstMask = fmax(worstMask, fabs(w[i + k] - scene[i + k])); }
        if (variant == 0 && &s == &sets[0]) Check(worstMask == 0, "pixels with mask value 4 pass through untouched (difference %.1e)", worstMask);
    }
    // ---- colour tables
    std::vector<unsigned char> lut[4]; ComPtr<ID3D11ShaderResourceView> lutView[4];
    for (int k = 0; k < 4; ++k) { lut[k].resize(16 * 16 * 16 * 4); float gain[3] = { 0.85f + 0.3f * u(rng), 0.85f + 0.3f * u(rng), 0.85f + 0.3f * u(rng) }, gam = 0.8f + 0.5f * u(rng);
        for (int b = 0; b < 16; ++b) for (int gg = 0; gg < 16; ++gg) for (int r = 0; r < 16; ++r) { unsigned char* p = &lut[k][((b * 16 + gg) * 16 + r) * 4]; const float in[3] = { r / 15.0f, gg / 15.0f, b / 15.0f }; const float grey = (in[0] + in[1] + in[2]) / 3;
            for (int c = 0; c < 3; ++c) { float v = powf(in[c], gam) * gain[c]; v = v + (grey - v) * 0.15f * k; p[c] = (unsigned char)(fminf(fmaxf(v, 0), 1) * 255 + 0.5f); } p[3] = 255; }
        lutView[k] = MakeLut(g, lut[k]); }
    const float lutP[2][4] = { { 0, 0, 0, 0 }, { 0.4f, 0.3f, 0.2f, 0.1f } }; ComPtr<ID3D11Buffer> lutCb = MakeCb(g, lutP, 32);
    std::vector<float> lin((size_t)kN * kN * 4), norm((size_t)kN * kN * 4); std::vector<double> level((size_t)kN * kN);
    for (UINT y = 0; y < kN; ++y) for (UINT x = 0; x < kN; ++x) { const size_t i = ((size_t)y * kN + x) * 4; const float top = y < kN / 2 ? 1.0f : 1.0f + 5.0f * (y - kN / 2) / (kN / 2);   // upper half 0..1, lower half up to 6
        double m = 1; for (int c = 0; c < 3; ++c) { lin[i + c] = top * u(rng) * (x < 16 ? 1.0f : u(rng)); if (lin[i + c] > 5.0f) lin[i + c] = 5.0f; m = fmax(m, lin[i + c]); } lin[i + 3] = 0.25f + 0.5f * u(rng);
        level[(size_t)y * kN + x] = m; for (int c = 0; c < 3; ++c) norm[i + c] = (float)(lin[i + c] / m); norm[i + 3] = lin[i + 3]; }
    Tex tLin = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, lin.data(), kN * 16), tNorm = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, norm.data(), kN * 16);
    ID3D11ShaderResourceView* ls[7] = { tLin.srv.Get(), nullptr, nullptr, lutView[0].Get(), lutView[1].Get(), lutView[2].Get(), lutView[3].Get() }, *ln[7] = { tNorm.srv.Get(), nullptr, nullptr, lutView[0].Get(), lutView[1].Get(), lutView[2].Get(), lutView[3].Get() };
    ComPtr<ID3D11PixelShader> lutSame = Replacement(g, 2, 1.0, 0.5, 1.0), lutWide = Replacement(g, 2, 5.0, 0.5, 1.0), lutUi = Replacement(g, 2, 5.0, 0.5, pow(200.0 / 300.0, 1 / 2.2)); if (!lutSame || !lutWide || !lutUi) return;
    smp[3] = g.linear.Get();   // (sampler 3 is the first table's here; it was the mask's above)
    Draw(g, lutWide.Get(), outA, ls, 7, smp, 7, lutCb.Get(), 2); std::vector<double> lw = Read(g, outA);
    Draw(g, lutUi.Get(), outA, ls, 7, smp, 7, lutCb.Get(), 2); std::vector<double> lu = Read(g, outA);
    Draw(g, lutSame.Get(), outA, ls, 7, smp, 7, lutCb.Get(), 2); std::vector<double> l1 = Read(g, outA);
    {   // the same numbers from b11: compiled for 2 x with interface white = paper white, told 5 x and (200 / 300)^(1/2.2)
        ComPtr<ID3D11PixelShader> other = Replacement(g, 2, 2.0, 0.5, 1.0); if (!other) return; const float v[4] = { 0, 0, 5, (float)pow(200.0 / 300.0, 1 / 2.2) }; ComPtr<ID3D11Buffer> b = MakeCb(g, v, 16); ID3D11Buffer* p = b.Get(), *none = nullptr; g.ctx->PSSetConstantBuffers(11, 1, &p);
        Draw(g, other.Get(), outA, ls, 7, smp, 7, lutCb.Get(), 2); std::vector<double> m = Read(g, outA); g.ctx->PSSetConstantBuffers(11, 1, &none); double worst = 0; for (size_t i = 0; i < m.size(); ++i) worst = fmax(worst, fabs(m[i] - lu[i]));
        Check(worst < 1e-5, "colour tables: compiled for 2 x and told 5 x and another interface white: the picture of the shader compiled for those (%.1e)", worst); }
    if (have) {
        Draw(g, game[2].Get(), outB, ls, 7, smp, 7, lutCb.Get(), 2); std::vector<double> gl = Read(g, outB);
        Draw(g, game[2].Get(), outB, ln, 7, smp, 7, lutCb.Get(), 2); std::vector<double> gn = Read(g, outB);
        double w1 = 0, w2 = 0, w3 = 0, w4 = 0, w5 = 0; size_t over = 0;
        for (UINT y = 0; y < kN; ++y) for (UINT x = 0; x < kN; ++x) { const size_t i = ((size_t)y * kN + x) * 4; const double m = level[(size_t)y * kN + x], up = pow(m, 1 / 2.2);
            for (int k = 0; k < 4; ++k) {
                w1 = fmax(w1, fabs(l1[i + k] - gl[i + k]));                                    // peak = paper white: the game's shader, clip included
                if (m <= 1) w2 = fmax(w2, fabs(lw[i + k] - gl[i + k]));                        // peak 5 x, values up to 1: the game's shader
                if (k < 3) { w3 = fmax(w3, fabs(lw[i + k] - gn[i + k] * up) / up); w5 = fmax(w5, fabs(lu[i + k] / lw[i + k] - pow(200.0 / 300.0, 1 / 2.2)) * (lw[i + k] > 0.01)); }
                else w4 = fmax(w4, fabs(lw[i + k] - gl[i + k])); }
            if (m > 1) ++over; }
        Check(w1 < 3e-6, "colour tables, peak = paper white: replacement against the game's shader, inputs 0 to 5 (it clips as the game's does): largest difference %.1e", w1);
        Check(w2 < 3e-6, "colour tables, peak 5 x: inputs up to 1 come out as from the game's shader: largest difference %.1e", w2);
        Check(w3 < 3e-6 && over > 1000, "colour tables, peak 5 x: an input above 1 (%zu pixels) is the game's grading of the same colour brought to 'largest channel 1', times its level^(1/2.2): largest relative difference %.1e", over, w3);
        Check(w4 < 1e-6, "colour tables: alpha passes through (%.1e)", w4);
        {   // values below 0 (a float target keeps them): the game's tables give black's colour for them, as for 0; so does the replacement
            std::vector<float> neg = lin, zero = lin; std::mt19937 r2(5); for (size_t i = 0; i < lin.size(); ++i) if (i % 4 < 3 && r2() % 3 == 0) { neg[i] = -0.2f * lin[i] - 1e-4f; zero[i] = 0; }
            Tex tNeg = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, neg.data(), kN * 16), tZero = MakeTex(g, kN, kN, DXGI_FORMAT_R32G32B32A32_FLOAT, zero.data(), kN * 16); ComPtr<ID3D11PixelShader> held = Replacement(g, 2, 5.0, 0.5, 1.0, true); if (!held) return;
            ID3D11PixelShader* which[2] = { game[2].Get(), held.Get() };
            for (int k = 0; k < 2; ++k) { ID3D11ShaderResourceView* sv[7] = { tNeg.srv.Get(), nullptr, nullptr, lutView[0].Get(), lutView[1].Get(), lutView[2].Get(), lutView[3].Get() }; Draw(g, which[k], outB, sv, 7, smp, 7, lutCb.Get(), 2); std::vector<double> a = Read(g, outB);
                sv[0] = tZero.srv.Get(); Draw(g, which[k], outB, sv, 7, smp, 7, lutCb.Get(), 2); std::vector<double> b = Read(g, outB); double w = 0; size_t bad = 0; for (size_t i = 0; i < a.size(); ++i) { if (a[i] != a[i]) ++bad; else w = fmax(w, fabs(a[i] - b[i])); }
                Check(w < 3e-6 && !bad, "colour tables, %s: a value below 0 gives what 0 gives (largest difference %.1e, %zu not a number)", k ? "replacement" : "the game's shader", w, bad); } }
        Check(w5 < 1e-5, "colour tables: interface white 300 nits over paper white 200 scales the scene by (200/300)^(1/2.2): largest miss %.1e", w5);
    } else {
        double w = 0; for (size_t i = 0; i < lw.size(); ++i) if (level[i / 4] <= 1) w = fmax(w, fabs(lw[i] - l1[i]));
        Check(w < 1e-6, "colour tables: inputs up to 1 do not depend on the peak (%.1e)", w);
    }
}

// ---- part 4: the encoding pass and the interface's blending (WARP) ------------------------------------------------------
struct EncodeArgs { float ui, peak, paper, gamut; int mode, view, srgb, uiClamp; };
static void PartEncode(Gpu& g)
{
    printf("== 4. the pass at Present and the interface's blending (WARP)\n");
    ComPtr<ID3DBlob> pb = Compile(kHdrEncode, sizeof kHdrEncode - 1, "ps", "ps_5_0"), vb = Compile(kHdrEncode, sizeof kHdrEncode - 1, "vs", "vs_5_0"); if (!pb || !vb) return;
    ComPtr<ID3D11PixelShader> ps; g.dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps);
    ComPtr<ID3D11VertexShader> vsOwn; g.dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vsOwn); Check(vsOwn && ps, "the pass compiles (vertex and pixel shader)");
    // a float back buffer: V from 0 to 2.6 down the picture, grey on the left, colours on the right
    std::mt19937 rng(11); std::uniform_real_distribution<float> u(0, 1); std::vector<unsigned short> half((size_t)kN * kN * 4); std::vector<double> V((size_t)kN * kN * 3);
    auto toHalf = [](float f) { unsigned short best = 0; unsigned b; memcpy(&b, &f, 4); const int e = (int)((b >> 23) & 255) - 127 + 15; if (f <= 0) return (unsigned short)0; if (e <= 0) return (unsigned short)0; best = (unsigned short)((e << 10) | ((b >> 13) & 1023)); return best; };
    for (UINT y = 0; y < kN; ++y) for (UINT x = 0; x < kN; ++x) { const float top = 0.02f + 2.6f * y / kN; for (int c = 0; c < 3; ++c) { const float v = top * (x < kN / 4 ? 1.0f : 0.1f + 0.9f * u(rng)); const unsigned short h = toHalf(v); half[((size_t)y * kN + x) * 4 + c] = h; V[((size_t)y * kN + x) * 3 + c] = hdrm::HalfToFloat(h); } half[((size_t)y * kN + x) * 4 + 3] = toHalf(1.0f); }
    Tex back = MakeTex(g, kN, kN, DXGI_FORMAT_R16G16B16A16_FLOAT, half.data(), kN * 8);
    Tex out10 = MakeTex(g, kN, kN, DXGI_FORMAT_R10G10B10A2_UNORM, nullptr, 0, true), out16 = MakeTex(g, kN, kN, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0, true), out8 = MakeTex(g, kN, kN, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, 0, true);
    ID3D11ShaderResourceView* srv[2] = { back.srv.Get(), back.srv.Get() };
    for (int srgb = 0; srgb < 2; ++srgb) for (double ui : { 200.0, 300.0 }) {
        const double peak = 1000; EncodeArgs a = { (float)ui, (float)peak, 200, 0, 1, 0, srgb, 0 }; ComPtr<ID3D11Buffer> cb = MakeCb(g, &a, sizeof a);
        Draw(g, ps.Get(), out10, srv, 2, nullptr, 0, cb.Get(), 0); std::vector<double> o = Read(g, out10); double worst = 0, worstLow = 0;
        for (size_t p = 0; p < (size_t)kN * kN; ++p) { double n709[3], want[3], got2020[3], got709[3];
            for (int c = 0; c < 3; ++c) n709[c] = hdrm::DecodeGamma(V[p * 3 + c], srgb != 0) * ui;
            hdrm::Mul3(hdrm::k709to2020, n709, want); for (int c = 0; c < 3; ++c) { if (want[c] > peak) want[c] = peak; got2020[c] = hdrm::PqDecode(o[p * 4 + c]); }
            (void)got709; for (int c = 0; c < 3; ++c) { const double err = fabs(got2020[c] - want[c]); if (want[c] >= 1) worst = fmax(worst, err / want[c]); else worstLow = fmax(worstLow, err); } }
        Check(worst < 0.012 && worstLow < 0.02, "HDR10, interface white %.0f nits, %s decode: the 10-bit PQ BT.2020 picture decoded on the CPU against the expected nits: within %.2f %% from 1 nit to the peak (one 10-bit step is up to 0.93 %%), %.3f nits below 1 nit", ui, srgb ? "sRGB" : "2.2", worst * 100, worstLow);
        a.mode = 2; cb = MakeCb(g, &a, sizeof a); Draw(g, ps.Get(), out16, srv, 2, nullptr, 0, cb.Get(), 0); o = Read(g, out16); worst = 0;
        for (size_t p = 0; p < (size_t)kN * kN; ++p) for (int c = 0; c < 3; ++c) { const double want = fmin(hdrm::DecodeGamma(V[p * 3 + c], srgb != 0) * ui, peak) / 80.0; worst = fmax(worst, fabs(o[p * 4 + c] - want) / fmax(want, 0.01)); }
        Check(worst < 2e-3, "scRGB, interface white %.0f nits, %s decode: against the expected values: within %.3f %% (16-bit floats)", ui, srgb ? "sRGB" : "2.2", worst * 100);
    }
    { EncodeArgs a = { 200, 1000, 200, 0, 3, 0, 0, 0 }; ComPtr<ID3D11Buffer> cb = MakeCb(g, &a, sizeof a); Draw(g, ps.Get(), out8, srv, 2, nullptr, 0, cb.Get(), 0); std::vector<double> o = Read(g, out8); double worst = 0;
      for (size_t p = 0; p < (size_t)kN * kN; ++p) for (int c = 0; c < 3; ++c) worst = fmax(worst, fabs(o[p * 4 + c] - fmin(V[p * 3 + c], 1.0)) * 255);
      Check(worst <= 0.51, "the 8-bit picture for screenshots is the back buffer clipped at 1: within %.2f grey levels", worst); }
    { EncodeArgs a = { 200, 1000, 200, 0, 1, 4, 0, 0 }; ComPtr<ID3D11Buffer> cb = MakeCb(g, &a, sizeof a); Draw(g, ps.Get(), out10, srv, 2, nullptr, 0, cb.Get(), 0); std::vector<double> o = Read(g, out10); double top = 0;
      for (size_t p = 0; p < (size_t)kN * kN; ++p) for (int c = 0; c < 3; ++c) top = fmax(top, hdrm::PqDecode(o[p * 4 + c]));
      Check(top < 203, "debug view 4: nothing brighter than interface white (highest %.1f nits of 200)", top); }
    { EncodeArgs a = { 200, 600, 200, 0, 1, 0, 0, 0 }; ComPtr<ID3D11Buffer> cb = MakeCb(g, &a, sizeof a); Draw(g, ps.Get(), out10, srv, 2, nullptr, 0, cb.Get(), 0); std::vector<double> o = Read(g, out10); double top = 0;
      for (size_t p = 0; p < (size_t)kN * kN; ++p) for (int c = 0; c < 3; ++c) top = fmax(top, hdrm::PqDecode(o[p * 4 + c]));
      Check(top < 606 && top > 594, "nothing is sent above the display's peak: highest %.1f nits with peak 600 (the picture holds up to %.0f)", top, hdrm::DecodeGamma(2.6, false) * 200); }

    // ---- the interface's blending: the same draws into an 8-bit target (the game as it is) and into the float back buffer
    static const char kFill[] = "cbuffer C : register(b0) { float4 colour; }; float4 main() : SV_Target { return colour; }";
    ComPtr<ID3DBlob> fb = Compile(kFill, sizeof kFill - 1, "main", "ps_5_0"); if (!fb) return; ComPtr<ID3D11PixelShader> fill; g.dev->CreatePixelShader(fb->GetBufferPointer(), fb->GetBufferSize(), nullptr, &fill);
    auto blendOf = [&g](D3D11_BLEND src, D3D11_BLEND dst) { D3D11_BLEND_DESC d = {}; d.RenderTarget[0].BlendEnable = TRUE; d.RenderTarget[0].SrcBlend = src; d.RenderTarget[0].DestBlend = dst; d.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        d.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; d.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO; d.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; d.RenderTarget[0].RenderTargetWriteMask = 15; ComPtr<ID3D11BlendState> b; g.dev->CreateBlendState(&d, &b); return b; };
    ComPtr<ID3D11BlendState> blends[3] = { blendOf(D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA), blendOf(D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE), blendOf(D3D11_BLEND_DEST_COLOR, D3D11_BLEND_ZERO) };
    const char* blendNames[3] = { "alpha over", "additive", "multiply" };
    Tex one8 = MakeTex(g, 4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, 0, true), oneF = MakeTex(g, 4, 4, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0, true), oneWas = MakeTex(g, 4, 4, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0, true), oneOut = MakeTex(g, 4, 4, DXGI_FORMAT_R10G10B10A2_UNORM, nullptr, 0, true);
    // The 8-bit target is what the game has today; its picture is shown by an SDR display as (value)^2.2 x white. The float
    // target goes through the pass at Present (with the picture from before the interface, as the DLL hands it over); the
    // PQ picture is decoded and both are compared as BT.2020 values on the 8-bit scale: 255 x (nits / 200)^(1/2.2).
    EncodeArgs ea = { 200, 1000, 200, 0, 1, 0, 0, 1 }; ComPtr<ID3D11Buffer> ecb = MakeCb(g, &ea, sizeof ea); EncodeArgs eo = ea; eo.uiClamp = 0; ComPtr<ID3D11Buffer> ecbOff = MakeCb(g, &eo, sizeof eo);
    for (int b = 0; b < 3; ++b) { double worstLevels = 0, worstFree = 0; int n = 0;
        for (float scene : { 0.0f, 0.2f, 0.5f, 0.8f, 1.0f }) for (float uiC : { 0.0f, 0.35f, 0.7f, 1.0f }) for (float alpha : { 0.1f, 0.25f, 0.5f, 0.75f, 1.0f }) {
            const float sc[4] = { scene, scene * 0.8f, scene * 0.6f, 1 }, uc[4] = { uiC, uiC * 0.9f, 1.0f - uiC, alpha }; ComPtr<ID3D11Buffer> c0 = MakeCb(g, sc, 16), c1 = MakeCb(g, uc, 16);
            Draw(g, fill.Get(), one8, nullptr, 0, nullptr, 0, c0.Get(), 0); Draw(g, fill.Get(), one8, nullptr, 0, nullptr, 0, c1.Get(), 0, blends[b].Get()); std::vector<double> r8 = Read(g, one8);
            Draw(g, fill.Get(), oneWas, nullptr, 0, nullptr, 0, c0.Get(), 0); Draw(g, fill.Get(), oneF, nullptr, 0, nullptr, 0, c0.Get(), 0); Draw(g, fill.Get(), oneF, nullptr, 0, nullptr, 0, c1.Get(), 0, blends[b].Get());
            ID3D11ShaderResourceView* s2[2] = { oneF.srv.Get(), oneWas.srv.Get() };
            for (int clamp = 1; clamp >= 0; --clamp) { Draw(g, ps.Get(), oneOut, s2, 2, nullptr, 0, clamp ? ecb.Get() : ecbOff.Get(), 0); std::vector<double> enc = Read(g, oneOut);
                double n2020[3], s709[3], s2020[3]; for (int c = 0; c < 3; ++c) { n2020[c] = hdrm::PqDecode(enc[c]); s709[c] = hdrm::DecodeGamma(r8[c], false) * 200; } hdrm::Mul3(hdrm::k709to2020, s709, s2020);
                for (int c = 0; c < 3; ++c) { const double d = 255 * fabs(hdrm::EncodeGamma(n2020[c] / 200) - hdrm::EncodeGamma(s2020[c] / 200)); if (clamp) worstLevels = fmax(worstLevels, d); else worstFree = fmax(worstFree, d); } }
            ++n; }
        Check(worstLevels <= 1.5, "interface blending, %s, %d combinations of scene, interface colour and alpha: the HDR picture, decoded and put on the 8-bit scale, against the 8-bit back buffer: within %.2f grey levels (the 8-bit path rounds twice, the 10-bit PQ once); without F4RHI_HDR_UICLAMP: %.1f", blendNames[b], n, worstLevels, worstFree); }    // a half-transparent element over a highlight: the blend is the same arithmetic on a value above 1
    { const float sc[4] = { 2.0f, 1.6f, 1.2f, 1 }, uc[4] = { 0.2f, 0.9f, 0.3f, 0.5f }; ComPtr<ID3D11Buffer> c0 = MakeCb(g, sc, 16), c1 = MakeCb(g, uc, 16);
      Draw(g, fill.Get(), oneF, nullptr, 0, nullptr, 0, c0.Get(), 0); Draw(g, fill.Get(), oneF, nullptr, 0, nullptr, 0, c1.Get(), 0, blends[0].Get()); std::vector<double> r = Read(g, oneF); double worst = 0;
      for (int c = 0; c < 3; ++c) worst = fmax(worst, fabs(r[c] - (uc[c] * 0.5 + sc[c] * 0.5)));
      Check(worst < 2e-3, "a half-transparent element over a highlight (back buffer value 2.0): colour x alpha + background x (1 - alpha), not clipped: within %.1e", worst); }
}

// ---- part 5: the layer's swap chain on the real adapter -----------------------------------------------------------------
static Gpu* g_layer = nullptr; static ComPtr<ID3D11PixelShader> g_encodePs; static ComPtr<ID3D11VertexShader> g_encodeVs; static ComPtr<ID3D11Buffer> g_encodeCb; static int g_encoded = 0;
static void TestEncode(ID3D11Texture2D* back, ID3D11Texture2D* encoded)
{
    Gpu& g = *g_layer; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11RenderTargetView> rtv; if (FAILED(g.dev->CreateShaderResourceView(back, nullptr, &srv)) || FAILED(g.dev->CreateRenderTargetView(encoded, nullptr, &rtv))) return;
    D3D11_TEXTURE2D_DESC d; encoded->GetDesc(&d); D3D11_VIEWPORT v = { 0, 0, (float)d.Width, (float)d.Height, 0, 1 }; ID3D11RenderTargetView* rt = rtv.Get(); ID3D11ShaderResourceView* s[2] = { srv.Get(), srv.Get() }; ID3D11Buffer* cb = g_encodeCb.Get();
    g.ctx->OMSetRenderTargets(1, &rt, nullptr); g.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff); g.ctx->RSSetState(g.raster.Get()); g.ctx->RSSetViewports(1, &v); g.ctx->IASetInputLayout(nullptr); g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g.ctx->VSSetShader(g_encodeVs.Get(), nullptr, 0); g.ctx->PSSetShader(g_encodePs.Get(), nullptr, 0); g.ctx->PSSetShaderResources(0, 2, s); g.ctx->PSSetConstantBuffers(0, 1, &cb); g.ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[2] = {}; g.ctx->PSSetShaderResources(0, 2, none); rt = nullptr; g.ctx->OMSetRenderTargets(1, &rt, nullptr); ++g_encoded;
}
static double VideoMb(IDXGIAdapter* a) { ComPtr<IDXGIAdapter3> a3; DXGI_QUERY_VIDEO_MEMORY_INFO i = {}; if (a && SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(&a3))) && SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &i))) return i.CurrentUsage / 1048576.0; return 0; }
// GPU time of `draws` per draw. The layer answers timestamp queries with the processor's clock, so the time is taken
// on the wall: everything queued before is waited for, then the draws are sent and waited for (a one-pixel read-back
// behind them waits until the card has done them). The best of three.
static void GpuWait(Gpu& g)
{
    D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = 1; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> probe, staging; ComPtr<ID3D11RenderTargetView> rtv; if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &probe)) || FAILED(g.dev->CreateRenderTargetView(probe.Get(), nullptr, &rtv))) return;
    d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &staging))) return;
    const float c[4] = { 1, 0, 0, 1 }; g.ctx->ClearRenderTargetView(rtv.Get(), c); g.ctx->CopyResource(staging.Get(), probe.Get());
    D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(g.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) g.ctx->Unmap(staging.Get(), 0);
}
static double GpuMs(Gpu& g, const std::function<void()>& draws, int count)
{
    double best = 1e9; LARGE_INTEGER f, a, b, c; QueryPerformanceFrequency(&f);
    for (int round = 0; round < 3; ++round) {
        GpuWait(g); QueryPerformanceCounter(&a); GpuWait(g); QueryPerformanceCounter(&b); draws(); GpuWait(g); QueryPerformanceCounter(&c);
        const double empty = (double)(b.QuadPart - a.QuadPart), full = (double)(c.QuadPart - b.QuadPart);
        best = fmin(best, fmax(full - empty, 0.0) * 1000.0 / (double)f.QuadPart / count);
    }
    return best;
}
static void PartLayer(const char* adapterName, const std::string& blobs)
{
    printf("== 5. the layer's swap chain on the real adapter (hidden window; the display is only read)\n");
    N11_SetLog([](const char* line) { if (strstr(line, "HDR")) printf("      layer: %s\n", line); });
    ComPtr<IDXGIFactory1> factory; CreateDXGIFactory1(IID_PPV_ARGS(&factory)); ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory && factory->EnumAdapters1(i, &adapter) == S_OK; ++i) { DXGI_ADAPTER_DESC1 d = {}; adapter->GetDesc1(&d); char name[128] = ""; WideCharToMultiByte(CP_ACP, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
        bool match = !adapterName[0]; for (const char* s = name; *s && !match; ++s) match = _strnicmp(s, adapterName, strlen(adapterName)) == 0; if (match && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) { Say("adapter: %s", name); break; } adapter.Reset(); }
    if (!adapter) { Check(false, "no adapter named '%s'", adapterName); return; }
    WNDCLASSA wc = {}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "f4hdrtest"; RegisterClassA(&wc);
    struct Case { const char* name; int want; UINT w, h; } cases[] = { { "as the game asks (F4RHI_HDR=1)", 1, 1280, 720 }, { "display taken as SDR (the way back)", 1 | 8, 1280, 720 }, { "switch off", 0, 3840, 2160 }, { "HDR10 forced", 1 | 4, 3840, 2160 }, { "scRGB forced", 2 | 4, 1280, 720 } };
    double usedOff = 0;
    for (const Case& cs : cases) {
        HWND w = CreateWindowExA(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, "f4hdrtest", "hdr test", WS_POPUP, 0, 0, cs.w, cs.h, nullptr, nullptr, wc.hInstance, nullptr);   // never shown
        const double before = VideoMb(adapter.Get());
        g_encoded = 0; N11_SetHdr(cs.want, TestEncode);
        DXGI_SWAP_CHAIN_DESC sd = {}; sd.BufferDesc.Width = cs.w; sd.BufferDesc.Height = cs.h; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT | DXGI_USAGE_UNORDERED_ACCESS; sd.BufferCount = 1; sd.OutputWindow = w; sd.Windowed = TRUE;
        Gpu g; ComPtr<IDXGISwapChain> swap; D3D_FEATURE_LEVEL got; HRESULT hr = N11_Create(adapter.Get(), 0, &sd, &swap, &g.dev, &got, &g.ctx);
        if (FAILED(hr) || !swap) { Check(false, "%s: the device and swap chain were not made (0x%08lx)", cs.name, hr); DestroyWindow(w); continue; }
        N11HdrInfo info = {}; const int mode = N11_HdrInfo(swap.Get(), &info);
        if (&cs == &cases[0]) {
            Say("the display the window is on: %ls, colour space %d (%s), %d bits a colour, luminance %.3f to %.0f nits, %.0f nits full frame", info.device, info.colorSpace, info.colorSpace == 12 ? "HDR10: HDR is ACTIVE in Windows" : info.colorSpace == 0 ? "sRGB: HDR is NOT active in Windows" : "other", info.bitsPerColor, info.minNits, info.maxNits, info.maxFullFrameNits);
            Check(info.outputFound == 1, "the display was found among the adapters' outputs and its description read");
            Check(mode == (info.colorSpace == 12 ? 1 : 0), "F4RHI_HDR=1 follows the display: HDR %s, swap chain mode %d, real format %u", info.colorSpace == 12 ? "active" : "not active", mode, info.format);
        }
        ComPtr<ID3D11Texture2D> back; swap->GetBuffer(0, IID_PPV_ARGS(&back)); D3D11_TEXTURE2D_DESC bd = {}; if (back) back->GetDesc(&bd); DXGI_SWAP_CHAIN_DESC now = {}; swap->GetDesc(&now);
        const bool wantHdr = (cs.want & 4) != 0 && !(cs.want & 8);
        if (cs.want & 8 || cs.want == 0) Check(mode == 0 && info.format == (unsigned)DXGI_FORMAT_R8G8B8A8_UNORM && bd.Format == DXGI_FORMAT_R8G8B8A8_UNORM, "%s: SDR: mode %d, real format %u, the caller's back buffer format %d", cs.name, mode, info.format, (int)bd.Format);
        else if (wantHdr) Check(mode == (cs.want & 3) && info.format == (unsigned)((cs.want & 3) == 2 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R10G10B10A2_UNORM) && bd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT, "%s: mode %d, real format %u with its colour space set, the caller's back buffer format %d (float)", cs.name, mode, info.format, (int)bd.Format);
        Check(now.BufferDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM, "%s: the swap chain still describes itself with the caller's format (%d)", cs.name, (int)now.BufferDesc.Format);
        g_layer = &g; SetUp(g);
        ComPtr<ID3DBlob> pb = Compile(kHdrEncode, sizeof kHdrEncode - 1, "ps", "ps_5_0"), vb = Compile(kHdrEncode, sizeof kHdrEncode - 1, "vs", "vs_5_0"); g_encodePs.Reset(); g_encodeVs.Reset();
        if (pb && vb) { g.dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &g_encodePs); g.dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &g_encodeVs); }
        EncodeArgs ea = { 200, 1000, 200, 0, mode ? mode : 1, 0, 0, 0 }; g_encodeCb = MakeCb(g, &ea, sizeof ea);
        // a few frames: clear the back buffer through a view made as the game makes it (no description), present
        ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11ShaderResourceView> srv; ComPtr<ID3D11UnorderedAccessView> uav;
        const HRESULT v1 = g.dev->CreateRenderTargetView(back.Get(), nullptr, &rtv), v2 = g.dev->CreateShaderResourceView(back.Get(), nullptr, &srv), v3 = g.dev->CreateUnorderedAccessView(back.Get(), nullptr, &uav);
        Check(SUCCEEDED(v1) && SUCCEEDED(v2) && SUCCEEDED(v3), "%s: target, resource and unordered-access views of the back buffer without a description (as the game makes them)", cs.name);
        HRESULT ph = S_OK; for (int f = 0; f < 4 && SUCCEEDED(ph); ++f) { const float c[4] = { 0.5f, 1.5f, 0.25f, 1 }; g.ctx->ClearRenderTargetView(rtv.Get(), c); ph = swap->Present(0, 0); }
        ComPtr<ID3D12Device> d12 = N11_Device12(); const HRESULT alive = d12 ? d12->GetDeviceRemovedReason() : E_FAIL;
        Check(SUCCEEDED(ph) && SUCCEEDED(alive) && g_encoded == (mode ? 4 : 0), "%s: four presents (0x%08lx), device alive (0x%08lx), the encoding pass ran %d times", cs.name, ph, alive, g_encoded);
        GpuWait(g); Sleep(150); const double used = VideoMb(adapter.Get());   // before the extra textures of the checks below
        if (mode) {
            // a copy between the float back buffer and an 8-bit texture is left out, and the device lives
            Tex t8 = MakeTex(g, cs.w, cs.h, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, 0, true); g.ctx->CopyResource(t8.t.Get(), back.Get()); g.ctx->Flush();
            Check(SUCCEEDED(d12->GetDeviceRemovedReason()), "%s: a copy from the back buffer into an 8-bit texture is refused by the layer, the device lives", cs.name);
            rtv.Reset(); srv.Reset(); uav.Reset(); back.Reset(); hr = swap->ResizeBuffers(1, cs.w, cs.h, DXGI_FORMAT_R8G8B8A8_UNORM, 0); N11HdrInfo after = {}; const int m2 = N11_HdrInfo(swap.Get(), &after);
            DXGI_SWAP_CHAIN_DESC1 real = {}; N11_SwapChain12(swap.Get())->GetDesc1(&real); swap->GetBuffer(0, IID_PPV_ARGS(&back)); back->GetDesc(&bd); g.dev->CreateRenderTargetView(back.Get(), nullptr, &rtv);
            const float c[4] = { 0.2f, 0.2f, 0.2f, 1 }; g.ctx->ClearRenderTargetView(rtv.Get(), c); ph = swap->Present(0, 0);
            Check(SUCCEEDED(hr) && m2 == mode && real.Format == (DXGI_FORMAT)info.format && bd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT && SUCCEEDED(ph), "%s: after ResizeBuffers with the caller's 8-bit format the real buffers keep format %d and the back buffer stays float; present 0x%08lx", cs.name, (int)real.Format, ph);
        }

        if (cs.w == 3840) { if (cs.want == 0) usedOff = used - before; else Say("video memory of this process at 3840x2160: %.0f MB with HDR10 against %.0f MB with the switch off: %+.0f MB (DXGI's count; the float back buffer and the encoded picture are 66 + 33 MB against 33 MB)", used - before, usedOff, used - before - usedOff); }
        if (cs.w == 3840 && mode == 1) {   // GPU time of the passes at 3840x2160 on this device (the card is shared with whatever else runs)
            Tex src = MakeTex(g, 3840, 2160, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0, true), dst10 = MakeTex(g, 3840, 2160, DXGI_FORMAT_R10G10B10A2_UNORM, nullptr, 0, true), dst11 = MakeTex(g, 3840, 2160, DXGI_FORMAT_R11G11B10_FLOAT, nullptr, 0, true), dst16 = MakeTex(g, 3840, 2160, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0, true), dst8 = MakeTex(g, 3840, 2160, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, 0, true), src11 = MakeTex(g, 3840, 2160, DXGI_FORMAT_R11G11B10_FLOAT, nullptr, 0, true), quarter = MakeTex(g, 960, 540, DXGI_FORMAT_R11G11B10_FLOAT, nullptr, 0, true), mask = MakeTex(g, 3840, 2160, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, 0, true);
            const float grey[4] = { 0.4f, 0.5f, 0.6f, 1 }, zero[4] = {}; g.ctx->ClearRenderTargetView(src.rtv.Get(), grey); g.ctx->ClearRenderTargetView(src11.rtv.Get(), grey); g.ctx->ClearRenderTargetView(quarter.rtv.Get(), grey); g.ctx->ClearRenderTargetView(mask.rtv.Get(), zero);
            float ad[4] = { 0.5f, 0, 0, 0 }; Tex adapt = MakeTex(g, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, ad, 16); std::vector<unsigned char> lutPx(16 * 16 * 16 * 4, 128); ComPtr<ID3D11ShaderResourceView> lut = MakeLut(g, lutPx);
            const float P[6][4] = { { 0, 0, 0, 0 }, { 8, 0.25f, 0.5f, 0.02f }, { 1.2f, 0, 1.1f, 1 }, { 1, 0.9f, 0.8f, 0.1f }, { 0, 0, 1, 1 }, { 0, 0, 0, 0 } }; ComPtr<ID3D11Buffer> tmCb = MakeCb(g, P, 96); const float LP[2][4] = { { 0, 0, 0, 0 }, { 0.25f, 0.25f, 0.25f, 0.25f } }; ComPtr<ID3D11Buffer> lutCb = MakeCb(g, LP, 32);
            ID3D11SamplerState* smp[7] = { g.linear.Get(), g.point.Get(), g.point.Get(), g.point.Get(), g.linear.Get(), g.linear.Get(), g.linear.Get() };
            ID3D11ShaderResourceView* tmSrv[4] = { quarter.srv.Get(), src11.srv.Get(), adapt.srv.Get(), mask.srv.Get() }, *lutSrv[7] = { src11.srv.Get(), nullptr, nullptr, lut.Get(), lut.Get(), lut.Get(), lut.Get() }, *encSrv[2] = { src.srv.Get(), src.srv.Get() };
            ComPtr<ID3D11PixelShader> tm = Replacement(g, 0, 5, 0.5, 1), lutPs = Replacement(g, 2, 5, 0.5, 1), gameTm, gameLut;
            if (!blobs.empty()) { std::vector<unsigned char> a = ReadFile(blobs + "\\" + kBlobNames[0]), b = ReadFile(blobs + "\\" + kBlobNames[2]); if (!a.empty()) g.dev->CreatePixelShader(a.data(), a.size(), nullptr, &gameTm); if (!b.empty()) g.dev->CreatePixelShader(b.data(), b.size(), nullptr, &gameLut); }
            const int n = 60; auto time = [&](ID3D11PixelShader* ps, Tex& t, ID3D11ShaderResourceView* const* s, UINT sc, ID3D11Buffer* cb, UINT slot) { return GpuMs(g, [&] { for (int i = 0; i < n; ++i) Draw(g, ps, t, s, sc, smp, 7, cb, slot); }, n); };
            const double tGameTm = gameTm ? time(gameTm.Get(), dst11, tmSrv, 4, tmCb.Get(), 2) : -1, tTm = time(tm.Get(), dst11, tmSrv, 4, tmCb.Get(), 2);
            const double tGameLut8 = gameLut ? time(gameLut.Get(), dst8, lutSrv, 7, lutCb.Get(), 2) : -1, tGameLut11 = gameLut ? time(gameLut.Get(), dst11, lutSrv, 7, lutCb.Get(), 2) : -1, tLut16 = time(lutPs.Get(), dst16, lutSrv, 7, lutCb.Get(), 2), tLut11 = time(lutPs.Get(), dst11, lutSrv, 7, lutCb.Get(), 2);
            const double tEnc = time(g_encodePs.Get(), dst10, encSrv, 2, g_encodeCb.Get(), 0);
            const double tCopy = GpuMs(g, [&] { for (int i = 0; i < n; ++i) g.ctx->CopyResource(dst16.t.Get(), src.t.Get()); }, n), tCopy10 = GpuMs(g, [&] { Tex o = MakeTex(g, 3840, 2160, DXGI_FORMAT_R10G10B10A2_UNORM, nullptr, 0, true); for (int i = 0; i < n; ++i) g.ctx->CopyResource(o.t.Get(), dst10.t.Get()); }, n);
            Say("GPU time at 3840x2160, one full-screen pass, wall clock from sending %d passes to the card having done them, less an empty round; best of three (shared GPU: a game was running):", n);
            Say("  tone map: the game's %.3f ms, the replacement %.3f ms", tGameTm, tTm);
            Say("  colour tables: the game's %.3f ms into 8 bits, %.3f ms into R11G11B10; the replacement %.3f ms into 16-bit floats (the back buffer), %.3f ms into R11G11B10", tGameLut8, tGameLut11, tLut16, tLut11);
            Say("  the pass at Present (float back buffer -> 10-bit PQ): %.3f ms; a copy of a 16-bit float picture %.3f ms, of a 10-bit one %.3f ms (the layer copied an 8-bit one before)", tEnc, tCopy, tCopy10);
            Check(tTm > 0 && tEnc > 0, "GPU timings were read");
        }
        g_encodePs.Reset(); g_encodeVs.Reset(); g_encodeCb.Reset(); rtv.Reset(); srv.Reset(); uav.Reset(); back.Reset(); g = Gpu(); swap.Reset(); g_layer = nullptr; DestroyWindow(w); Sleep(100);
    }
    N11_SetHdr(0, nullptr);
}

int main(int argc, char** argv)
{
    std::string blobs; bool gpu = false; const char* adapter = "NVIDIA";
    for (int i = 1; i < argc; ++i) { if (!strcmp(argv[i], "--blobs") && i + 1 < argc) blobs = argv[++i]; else if (!strcmp(argv[i], "--gpu")) gpu = true; else if (!strcmp(argv[i], "--adapter") && i + 1 < argc) adapter = argv[++i]; }
    PartArithmetic(); PartCurve(); PartColour();
    { Gpu g; if (!SetUp(g)) { Check(false, "no WARP device"); } else { PartShaders(g, blobs); PartEncode(g); } }
    if (gpu) PartLayer(adapter, blobs); else printf("== 5. skipped (give --gpu): the layer's swap chain on the real adapter\n");
    printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
