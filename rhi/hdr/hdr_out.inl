// HDR display output (docs/port/hdr_output.md).
//
// Included into rhi\f4rhi.cpp after ContextState11. Uses from there: g, Log, EnvIs, ComPtr, ContextState11,
// g_presentIndex, N11_Park / N11_Resource12. The layer's side is rhi\native\n11_hdr.h.
//
//   F4RHI_HDR=1            HDR10 output (R10G10B10A2, ST.2084, BT.2020) when the display the game's window is on reports
//                          HDR as active; otherwise a line in the log and the game runs exactly as without the switch.
//                          Native mode only. Nothing of Windows' display configuration is ever changed.
//   F4RHI_HDR=scrgb        the same with an scRGB swap chain (R16G16B16A16 float, linear, BT.709 primaries).
//   F4RHI_HDR=force / forcescrgb   tests: the display's report is ignored (the desktop compositor converts).
//   F4RHI_HDR_PAPERWHITE=<nits>    what the game's white (1.0 after its tone map) is shown at. Default 200.
//   F4RHI_HDR_BRIGHTNESS=<50..250>  percent of that: "HDR brightness (%)" in the menu, live. Default 100.
//   F4RHI_HDR_PEAK=<nits>          the display's peak instead of the one it reports.
//   F4RHI_HDR_UI=<nits>            white of menus, HUD, Pip-Boy screen text, subtitles. Default: paper white.
//   F4RHI_HDR_SHOULDER=<0.05..0.95>  the output level (linear, 1 = paper white) up to which the game's tone curve is
//                          kept as it is. Default 0.5.
//   F4RHI_HDR_GAMUT=<0..1>         0 (default): BT.709 colours are shown as they are. Above: that share of the colour is
//                          read as BT.2020 (more saturated; not what the game's artists saw).
//   F4RHI_HDR_GAMMA=srgb           the 8-bit signal is decoded with the sRGB curve instead of a 2.2 power (default 2.2:
//                          what an SDR display does with it; srgb: what Windows does with an SDR window on an HDR desktop).
//   F4RHI_HDR_TONEMAP=0            the game's tone map and colour tables stay as they are: the SDR picture in the HDR signal.
//   F4RHI_HDR_DEBUG=<n>            1 luminance in steps (legend in the doc), 2 grey picture with everything over paper
//                          white orange and everything at the display's peak magenta, 3 the interface only, 4 the picture
//                          with nothing above white. "hdrdebug N" in the F4RHI_CONSOLE list changes it.
//   F4RHI_HDR_UICLAMP=0            the menus' drawing is not held to interface white (default 1: an additive HUD element over a
//                          bright background ends at white, as in the 8-bit picture; costs a copy of the back buffer a frame).
//   F4RHI_HDR_SHOTFLOAT=1          screenshots (f4rhi_shots) also save NAME_nn.pfm: linear BT.709 in nits, 32-bit floats.
#include "hdr/hdr_math.h"
#include "hdr/hdr_shaders.h"
#include "hdr/hdr_hook.h"      // g_hdrHook, HdrHookInstall: the replacement at ID3D11Device::CreatePixelShader (apart for rhi\hdr\test\chain_test.cpp)
#include "native/n11_hdr.h"
extern "C" void N11_SetHdr(int want, void (*encode)(ID3D11Texture2D*, ID3D11Texture2D*));
extern "C" int N11_HdrInfo(IDXGISwapChain* layer, N11HdrInfo* out);

static struct HdrOut {
    int want = -1; bool on = false, tonemap = true, srgb = false, shotFloat = false, uiClamp = true; int mode = 0;
    double paper = 200, ui = 200, peak = 1000, peakAsked = 1000, shoulder = 0.5, gamut = 0; bool uiNamed = false; std::atomic<int> view{ 0 };
    N11HdrInfo info = {};
    bool tried = false, ready = false; unsigned long long presents = 0, failed = 0;
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11Buffer> args;
    ComPtr<ID3D11RasterizerState> raster; ComPtr<ID3D11DepthStencilState> noDepth; ComPtr<ID3D11BlendState> noBlend;
    ComPtr<ID3D11Texture2D> before, hudEncoded, shot8; UINT64 beforeAt = ~0ull;
} g_out;

static bool HdrOutOn() { return g_out.on; }
static IDXGISwapChain* g_hdrChain = nullptr;   // the layer's swap chain (not the proxy), no reference held

// Before the device and the swap chain are made (native mode): what is asked of the layer.
static void HdrOutBefore()
{
    char e[32] = ""; f4opt::Env("F4RHI_HDR", e, sizeof e);
    g_out.want = !_stricmp(e, "1") || !_stricmp(e, "hdr10") ? 1 : !_stricmp(e, "scrgb") ? 2 : !_stricmp(e, "force") ? 5 : !_stricmp(e, "forcescrgb") ? 6 : 0;
    if (g_out.want && EnvIs("F4RHI_HDR_PRETEND", "sdr")) g_out.want |= 8;   // tests: the display is taken as SDR
    N11_SetHdr(g_out.want, nullptr);   // the pass is named once the swap chain has turned out to be HDR
}

static void HdrOutPresent(ID3D11Texture2D* back, ID3D11Texture2D* encoded);
// The replacements of the game's two tone maps and its colour tables, compiled for these numbers and put in the game's way. P: the display's peak over paper white.
static void HdrOutShaders(ID3D11Device* device, double P, double sceneLevel)
{
    int made = 0; static const HdrHookRow newer[3] = { { kHdrGameShaders240[0].hash, kHdrGameShaders240[0].size, kHdrGameShaders240[0].name }, { kHdrGameShaders240[1].hash, kHdrGameShaders240[1].size, kHdrGameShaders240[1].name }, { kHdrGameShaders240[2].hash, kHdrGameShaders240[2].size, kHdrGameShaders240[2].name } };
    if (GameNew()) g_hdrHook.rows = newer;
    for (int i = 0; i < 3; ++i) {
        D3D_SHADER_MACRO m[8]; HdrMacroText t; HdrMacros(m, &t, P, g_out.shoulder, sceneLevel, i == 1, g_out.on || P > 1.0001, true, GameNew()); ComPtr<ID3DBlob> err;   // (under HDR always with the part above the shoulder: paper white may be at the peak now and lower later)
        const char* src = i == 2 ? kHdrLut : kHdrTonemap; const size_t len = i == 2 ? sizeof kHdrLut - 1 : sizeof kHdrTonemap - 1;
        HRESULT hr = D3DCompile(src, len, kHdrGameShaders[i].name, m, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &g_hdrHook.blob[i], &err);
        if (FAILED(hr)) { g_hdrHook.blob[i].Reset(); Log("HDR output: the replacement of %s does not compile (0x%08lx): %s", kHdrGameShaders[i].name, hr, err ? (const char*)err->GetBufferPointer() : ""); } else ++made;
    }
    g_hdrHook.say = Log; g_hdrHook.swapped = N11_PsoAlias; if (g.mode == 3) g_hdrHook.made = N11_MarkExposure; const bool hooked = made && HdrHookInstall(device);   // (once for the device's class; chains with the GGX hook on the same entry: hdr_hook.h)
    Log("HDR output: %d of 3 replacement shaders compiled (peak %.3f x paper white, scene level %.4f of the interface's)%s", made, P, sceneLevel, hooked ? "; they take the place of the game's when it creates them" : "; the device could not be hooked: the game's tone map stays");
}
// Without HDR output, but with DLSS before the tone map asked for (F4RHI_DLSS_HDR): the same three with the game's own arithmetic, only that they write nothing below 0 (hdr_shaders.h, HDR_POSITIVE).
static void HdrOutPlain(ID3D11Device* device)
{
    if (!device || g.mode != 3 || g_hdrHook.realCreate || !EnvIs("F4RHI_DLSS_HDR", "1")) return;
    Log("HDR output: not on; for F4RHI_DLSS_HDR the game's tone map and colour tables are replaced by the same arithmetic without negative values");
    HdrOutShaders(device, 1.0, 1.0);
}
// F4RHI_HDR_PAPERWHITE times F4RHI_HDR_BRIGHTNESS, at the start and while the game runs: white of the scene, of the interface when F4RHI_HDR_UI does not name its own, and the
// peak over it, which the replaced tone map and colour tables take from b11.
static void HdrOutPaper()
{
    char e[32]; double v = f4opt::Env("F4RHI_HDR_PAPERWHITE", e, sizeof e) && atof(e) > 0 ? atof(e) : 200; if (f4opt::Env("F4RHI_HDR_BRIGHTNESS", e, sizeof e) && atof(e) > 0) v *= atof(e) / 100; v = v < 40 ? 40 : v > 1000 ? 1000 : v;
    g_out.paper = v; if (!g_out.uiNamed) g_out.ui = v; g_out.peak = g_out.peakAsked < v ? v : g_out.peakAsked;
    N11_SetTuning(2, (float)(g_out.peak / g_out.paper)); N11_SetTuning(3, (float)pow(g_out.paper / g_out.ui, 1.0 / 2.2));
}
static void HdrOutLive(bool say)   // from ColourTick: at once after a change in the menu, and every 30 frames
{
    static double said = 0; if (!g_out.on) return;
    HdrOutPaper(); if (!said) said = g_out.paper;
    if (say && g_out.paper != said) { said = g_out.paper; Log("HDR output: paper white %.0f nits now (F4RHI_HDR_BRIGHTNESS), interface white %.0f nits, peak %.0f nits, %.3f x paper white", g_out.paper, g_out.ui, g_out.peak, g_out.peak / g_out.paper); }
}
// After them: what the display said, what the swap chain became, and the replacement shaders.
static void HdrOutAfter(IDXGISwapChain* layerChain, ID3D11Device* device)
{
    if (g_out.want <= 0 || !layerChain || !device) return;
    const int mode = N11_HdrInfo(layerChain, &g_out.info); const N11HdrInfo& n = g_out.info;
    if (n.outputFound) Log("HDR output: the display %ls reports colour space %d (%s), %d bits a colour, luminance %.3f to %.0f nits, %.0f nits full frame", n.device, n.colorSpace, n.colorSpace == 12 ? "HDR10: HDR is active" : n.colorSpace == 0 ? "sRGB: HDR is not active" : "neither sRGB nor HDR10", n.bitsPerColor, n.minNits, n.maxNits, n.maxFullFrameNits);
    else Log("HDR output: the display the window is on was not found among the adapters' outputs");
    if (!mode) { Log("HDR output: off: %s. The game runs as without F4RHI_HDR (swap chain format %u). Windows' own setting is not touched: switch HDR on there (Settings, System, Display) and start the game again", n.outputFound && n.colorSpace == 12 ? "the system refused the HDR swap chain (see the line above)" : "HDR is not active on this display", n.format); return; }
    char e[32]; auto num = [&e](const char* name, double otherwise) { return f4opt::Env(name, e, sizeof e) && atof(e) > 0 ? atof(e) : otherwise; };
    g_out.ui = num("F4RHI_HDR_UI", 0); g_out.uiNamed = g_out.ui > 0; if (g_out.ui < 40) g_out.ui = 40; if (g_out.ui > 1000) g_out.ui = 1000;
    const double reported = n.maxNits >= 100 && n.maxNits <= 10000 ? n.maxNits : 0; const bool named = f4opt::Env("F4RHI_HDR_PEAK", e, sizeof e) && atof(e) > 0;
    g_out.peakAsked = named ? atof(e) : reported ? reported : 1000; if (g_out.peakAsked > 10000) g_out.peakAsked = 10000; HdrOutPaper();
    g_out.shoulder = num("F4RHI_HDR_SHOULDER", 0.5); if (g_out.shoulder < 0.05) g_out.shoulder = 0.05; if (g_out.shoulder > 0.95) g_out.shoulder = 0.95;
    g_out.gamut = GetEnvironmentVariableA("F4RHI_HDR_GAMUT", e, sizeof e) ? atof(e) : 0; if (g_out.gamut < 0) g_out.gamut = 0; if (g_out.gamut > 1) g_out.gamut = 1;
    g_out.srgb = EnvIs("F4RHI_HDR_GAMMA", "srgb"); g_out.tonemap = !EnvIs("F4RHI_HDR_TONEMAP", "0"); g_out.shotFloat = EnvIs("F4RHI_HDR_SHOTFLOAT", "1"); g_out.uiClamp = !EnvIs("F4RHI_HDR_UICLAMP", "0");
    g_out.view = GetEnvironmentVariableA("F4RHI_HDR_DEBUG", e, sizeof e) ? atoi(e) : 0;
    g_out.mode = mode; g_out.on = true; N11_SetHdr(g_out.want, HdrOutPresent);
    Log("HDR output: on, %s (swap chain format %u)%s; paper white %.0f nits, interface white %.0f nits, peak %.0f nits (%s), the game's curve kept up to %.2f, gamut expansion %.2f, 8-bit signal decoded as %s, menus held to interface white %d, debug view %d",
        mode == 2 ? "scRGB" : "HDR10", n.format, n.forced ? ", forced although the display does not report HDR" : "", g_out.paper, g_out.ui, g_out.peak, named ? "F4RHI_HDR_PEAK" : reported ? "as the display reports" : "the display reports none: assumed",
        g_out.shoulder, g_out.gamut, g_out.srgb ? "sRGB" : "a 2.2 power", g_out.uiClamp ? 1 : 0, g_out.view.load());
    if (!g_out.tonemap) { Log("HDR output: the game's tone map and colour tables are left as they are (F4RHI_HDR_TONEMAP=0): the SDR picture in the HDR signal"); return; }
    HdrOutShaders(device, g_out.peak / g_out.paper, pow(g_out.paper / g_out.ui, 1.0 / 2.2));
}

static bool HdrOutReady()
{
    if (g_out.tried) return g_out.ready;
    g_out.tried = true; ID3D11Device* device = g.device11.Get(); ComPtr<ID3DBlob> v, p, err; HRESULT hr;
    if (FAILED(hr = D3DCompile(kHdrEncode, sizeof kHdrEncode - 1, "hdrencode", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &v, &err)) ||
        FAILED(hr = D3DCompile(kHdrEncode, sizeof kHdrEncode - 1, "hdrencode", nullptr, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &p, &err))) {
        Log("HDR output: the encoding pass does not compile (0x%08lx): %s", hr, err ? (const char*)err->GetBufferPointer() : ""); return false; }
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 32; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    D3D11_RASTERIZER_DESC r = {}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE;
    D3D11_DEPTH_STENCIL_DESC d = {}; d.DepthEnable = FALSE; d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; d.DepthFunc = D3D11_COMPARISON_ALWAYS;
    D3D11_BLEND_DESC bl = {}; bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(hr = device->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &g_out.vs)) || FAILED(hr = device->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &g_out.ps)) ||
        FAILED(hr = device->CreateBuffer(&bd, nullptr, &g_out.args)) || FAILED(hr = device->CreateRasterizerState(&r, &g_out.raster)) || FAILED(hr = device->CreateDepthStencilState(&d, &g_out.noDepth)) || FAILED(hr = device->CreateBlendState(&bl, &g_out.noBlend))) {
        Log("HDR output: objects of the encoding pass -> 0x%08lx", hr); return false; }
    return g_out.ready = true;
}

// One triangle: `from` (the float back buffer or a copy of it) into `to`. mode: 1 HDR10, 2 scRGB, 3 the 8-bit picture.
// The caller keeps the context's state.
static bool HdrOutDraw(ID3D11DeviceContext* c, ID3D11Texture2D* from, ID3D11Texture2D* to, int mode, int view, ID3D11Texture2D* before)
{
    ID3D11Device* device = g.device11.Get(); ComPtr<ID3D11ShaderResourceView> srv, was; ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device->CreateShaderResourceView(from, nullptr, &srv)) || FAILED(device->CreateRenderTargetView(to, nullptr, &rtv))) return false;
    if (before && FAILED(device->CreateShaderResourceView(before, nullptr, &was))) before = nullptr; if (view == 3 && !before) view = 0;
    D3D11_TEXTURE2D_DESC td; to->GetDesc(&td);
    D3D11_MAPPED_SUBRESOURCE map; if (FAILED(c->Map(g_out.args.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return false;
    struct { float ui, peak, paper, gamut; int mode, view, srgb, uiClamp; } a = { (float)g_out.ui, (float)g_out.peak, (float)g_out.paper, (float)g_out.gamut, mode, view, g_out.srgb ? 1 : 0, before ? 1 : 0 };
    memcpy(map.pData, &a, sizeof a); c->Unmap(g_out.args.Get(), 0);
    D3D11_VIEWPORT v = { 0, 0, (float)td.Width, (float)td.Height, 0, 1 }; D3D11_RECT sc = { 0, 0, (LONG)td.Width, (LONG)td.Height }; const float factor[4] = {};
    ID3D11ShaderResourceView* in[2] = { srv.Get(), was.Get() }; ID3D11ShaderResourceView* none[2] = {}; ID3D11RenderTargetView* target = rtv.Get(); ID3D11Buffer* cb = g_out.args.Get();
    c->PSSetShaderResources(0, 2, none);
    c->OMSetRenderTargets(1, &target, nullptr); c->OMSetBlendState(g_out.noBlend.Get(), factor, 0xffffffff); c->OMSetDepthStencilState(g_out.noDepth.Get(), 0);
    c->RSSetState(g_out.raster.Get()); c->RSSetViewports(1, &v); c->RSSetScissorRects(1, &sc);
    c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(g_out.vs.Get(), nullptr, 0); c->PSSetShader(g_out.ps.Get(), nullptr, 0); c->GSSetShader(nullptr, nullptr, 0); c->HSSetShader(nullptr, nullptr, 0); c->DSSetShader(nullptr, nullptr, 0);
    c->PSSetShaderResources(0, 2, in); c->PSSetConstantBuffers(0, 1, &cb);
    c->Draw(3, 0);
    c->PSSetShaderResources(0, 2, none); ID3D11RenderTargetView* noRt = nullptr; c->OMSetRenderTargets(1, &noRt, nullptr);
    return true;
}

// A texture like `like` with another format, made again when the size changes.
static bool HdrOutTexture(ComPtr<ID3D11Texture2D>& t, ID3D11Texture2D* like, DXGI_FORMAT format)
{
    D3D11_TEXTURE2D_DESC want; like->GetDesc(&want); D3D11_TEXTURE2D_DESC have = {}; if (t) t->GetDesc(&have);
    if (t && have.Width == want.Width && have.Height == want.Height && have.Format == format) return true;
    D3D11_TEXTURE2D_DESC m = {}; m.Width = want.Width; m.Height = want.Height; m.MipLevels = 1; m.ArraySize = 1; m.SampleDesc.Count = 1; m.Format = format; m.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    t.Reset(); return SUCCEEDED(g.device11->CreateTexture2D(&m, nullptr, &t));
}

// The layer's call at the start of every Present while HDR is on (any thread that presents: the loading screen's too).
static void HdrOutPresent(ID3D11Texture2D* back, ID3D11Texture2D* encoded)
{
    if (!back || !encoded || !HdrOutReady()) { if (g_out.failed++ == 0) Log("HDR output: the encoding pass is not available: the picture is not shown"); return; }
    ID3D11DeviceContext* c = g.context11.Get(); const int view = g_out.view.load();
    { ContextState11 saved(c);
      if (!HdrOutDraw(c, back, encoded, g_out.mode, view, g_out.beforeAt == g_presentIndex ? g_out.before.Get() : nullptr) && g_out.failed++ == 0) Log("HDR output: the encoding pass could not draw"); }
    if (++g_out.presents % 6000 == 600) Log("HDR output: %llu presents encoded, %llu failed; replaced at creation: tone map %ld, tone map with fade %ld, colour tables %ld (refused %ld); debug view %d",
        g_out.presents, g_out.failed, g_hdrHook.replaced[0].load(), g_hdrHook.replaced[1].load(), g_hdrHook.replaced[2].load(), g_hdrHook.refused.load(), view);
}

// From F4RHI_FgHudless (the game calls it just before the menus are drawn): the picture as it is now is kept, so that
// the pass at Present can hold what the menus draw to interface white (F4RHI_HDR_UICLAMP, default on) and for debug view 3.
static void HdrOutBeforeMenus(IDXGISwapChain* gameChain, int background)
{
    if (!g_out.on || (!g_out.uiClamp && g_out.view.load() != 3) || background || !gameChain) return;
    ComPtr<ID3D11Texture2D> back; if (FAILED(gameChain->GetBuffer(0, IID_PPV_ARGS(&back))) || !back || !HdrOutTexture(g_out.before, back.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT)) return;
    g.context11->CopyResource(g_out.before.Get(), back.Get()); g_out.beforeAt = g_presentIndex + 1;   // F4RHI_Frame counts the present before the layer's Present runs
}

// Frame generation's picture without the HUD, in the swap chain's encoding (the interpolator is given both pictures in
// the same one). Null when it cannot be made.
static ID3D11Texture2D* HdrOutEncodedCopy(ID3D11Texture2D* back)
{
    if (!g_out.on || !HdrOutReady() || !HdrOutTexture(g_out.hudEncoded, back, (DXGI_FORMAT)g_out.info.format)) return nullptr;
    ContextState11 saved(g.context11.Get());
    return HdrOutDraw(g.context11.Get(), back, g_out.hudEncoded.Get(), g_out.mode, 0, nullptr) ? g_out.hudEncoded.Get() : nullptr;
}

// Screenshots (SaveShot): the float back buffer as the 8-bit picture it would have been (values above interface white
// clip, as on an SDR display), and with F4RHI_HDR_SHOTFLOAT=1 the unclipped picture as a .pfm file in nits.
static ID3D11Texture2D* HdrOutShotSource(ID3D11Texture2D* source, const char* prefix, int number)
{
    if (!g_out.on || !HdrOutReady() || !HdrOutTexture(g_out.shot8, source, DXGI_FORMAT_R8G8B8A8_UNORM)) return nullptr;
    ID3D11DeviceContext* c = g.context11.Get();
    { ContextState11 saved(c); if (!HdrOutDraw(c, source, g_out.shot8.Get(), 3, 0, nullptr)) return nullptr; }
    if (g_out.shotFloat) {
        D3D11_TEXTURE2D_DESC d; source->GetDesc(&d); D3D11_TEXTURE2D_DESC sd = d; sd.MipLevels = 1; sd.ArraySize = 1; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.MiscFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging; D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(g.device11->CreateTexture2D(&sd, nullptr, &staging))) { c->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, nullptr);
            if (SUCCEEDED(c->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
                static UINT k = 0; if (!k) { char v[8]; k = GetEnvironmentVariableA("F4RHI_SHOTSCALE", v, sizeof v) && v[0] >= '1' && v[0] <= '8' ? (UINT)(v[0] - '0') : 4; }
                const UINT w = d.Width / k, h = d.Height / k; std::vector<float> px((size_t)w * h * 3); double top = 0, sum = 0;
                for (UINT y = 0; y < h; ++y) { const unsigned short* src = reinterpret_cast<const unsigned short*>(static_cast<const unsigned char*>(m.pData) + (size_t)m.RowPitch * (y * k)); float* dst = px.data() + (size_t)(h - 1 - y) * w * 3;
                    for (UINT x = 0; x < w; ++x) { float n[3]; for (int i = 0; i < 3; ++i) { n[i] = (float)(hdrm::DecodeGamma(hdrm::HalfToFloat(src[x * k * 4 + i]), g_out.srgb) * g_out.ui); if (n[i] > g_out.peak) n[i] = (float)g_out.peak; dst[x * 3 + i] = n[i]; }
                        const double lum = 0.2126 * n[0] + 0.7152 * n[1] + 0.0722 * n[2]; sum += lum; if (lum > top) top = lum; } }
                c->Unmap(staging.Get(), 0);
                char path[MAX_PATH]; HMODULE self = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&HdrOutShotSource, &self);
                GetModuleFileNameA(self, path, sizeof path); char* slash = strrchr(path, '\\');
                if (slash) { strcpy_s(slash + 1, sizeof path - (slash + 1 - path), "f4rhi_shots"); CreateDirectoryA(path, nullptr); size_t at = strlen(path); snprintf(path + at, sizeof path - at, "\\%s_%02d.pfm", prefix, number);
                    FILE* f = nullptr; if (!fopen_s(&f, path, "wb") && f) { fprintf(f, "PF\n%u %u\n-1.0\n", w, h); fwrite(px.data(), sizeof(float), px.size(), f); fclose(f); } }
                Log("HDR output: shot %s %02d: luminance mean %.1f nits, highest %.0f nits (paper white %.0f, peak %.0f)", prefix, number, w && h ? sum / ((double)w * h) : 0.0, top, g_out.paper, g_out.peak);
            } }
    }
    return g_out.shot8.Get();
}

static void HdrOutConsole(const char* arg)
{
    if (!g_out.on) { Log("console: hdrdebug: HDR output is not on"); return; }
    g_out.view = atoi(arg); Log("console: HDR debug view %d (0 none, 1 luminance steps, 2 over paper white and at peak, 3 interface only, 4 nothing above white)", g_out.view.load());
}
