// The fog indoors has the light that reaches it (F4RHI_FOGLIGHT; docs\port\rt_fog.md). Part of f4rhi.cpp, included after rt_rayregen_game.inl.
//
// The game blends whatever stands far off towards one fixed colour a cell, in every shader, whether the air in between is lit or
// not; and where nothing stands it shows that colour bare (Sky::UpdateInterior 0x14064e3e0 makes the far fog's colour, x 0.83333,
// the one the scene is cleared to). With traced light the surfaces are as dark as they should be, and a dark tunnel turned grey.
// A frame with the switch on, in a room:
//   1. the fog's colours are taken out on their way to the card (FogConstants: rows 42 to 45 of the per-frame constants; how thick
//      it is stays): what is far off still fades, towards black. The scene's clear goes to black too (FogLightClear).
//   2. rtp::FogLight traces how much light there is in the air (RtNextRun, after the radiance cache's update).
//   3. once the scene is drawn, before the image-space effects (F4RHI_SunGodrays, stage 1), a full-screen pass adds the fog the
//      game would have added, times the lit share.
// Whether a frame is done so is settled before it begins (FogLightTick) and holds for all of it; a frame so begun whose
// volume could not be traced gets the game's fog back whole from step 3.
// Rooms only: sky mode 1, and 2 and 3 with the sky showing (there a ray that meets nothing meets the sky, and the background is the
// sky's). Mode 3 is a room lit as if out of doors: its fog has the weather's colours, and the sun or the moon shines in.
// Out of doors (mode 3 without the room's flag) the fog is the game's, F4RHI_FOG_* and F4RHI_AIR.
#include "rt_fog.h"
#include "../out/fog_hlsli.h"   // kFogHlsli: the text of rt_fog.hlsli (build.ps1)
#include "rt_fog_apply.h"       // kFogApply, kFogApplyMain: the pixel shader of step 3
struct FogLightGame {
    rtp::FogLight volume; bool failed = false; ComPtr<ID3D11Texture2D> lit11; ComPtr<ID3D12Resource> lit12; ComPtr<ID3D11ShaderResourceView> litSrv;
    ComPtr<ID3D11PixelShader> ps; ComPtr<ID3D11BlendState> blend; ComPtr<ID3D11Buffer> cb; bool objects = false;
    std::atomic<int> compiled{ 0 }; ComPtr<ID3DBlob> blob, err; HRESULT hr = S_OK;   // 0 not started, 1 on its thread, 2 made, 3 failed
    bool now = false; int mode = 0;      // this frame: the game's colours are held back; the sky's mode
    float rows[24] = {}; UINT64 rowsAt = 0;       // the game's six rows, and the frame (present index + 1) they were held back in
    float empty[3] = {}; UINT64 emptyAt = 0;      // the colour the scene's empty background had, likewise
    UINT64 tracedAt = 0, stageAt = 0; long frames = 0, whole = 0;
};
static FogLightGame fogl;

static int SkyMode()   // TES (0x145aa4288) -> pSky +0x98 -> eMode +0x36c: 1 a room, 2 a room that shows the sky, 3 out of doors or a room lit as if; 0: cannot be read
{
    __try {
        const char* tes = *reinterpret_cast<const char* const*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + 0x5aa4288);
        const char* sky = tes ? *reinterpret_cast<const char* const*>(tes + 0x98) : nullptr; const int m = sky ? *reinterpret_cast<const int*>(sky + 0x36c) : 0;
        return m >= 1 && m <= 3 ? m : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static bool InRoom() { __try { return *(reinterpret_cast<const unsigned char*>(GetModuleHandleA(nullptr)) + 0x6721bc4) != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }

// Once a frame, before the game draws: is this one to be done so?
static void FogLightTick()
{
    static bool asked = false; static UINT64 at = 0; static int said = -1;
    if (g.mode != 3 || fogl.failed || !(RtNextFlags() & 2)) { fogl.now = false; return; }
    if (!at || g_presentIndex - at >= 30) { at = g_presentIndex; char e[16]; asked = f4opt::Env("F4RHI_FOGLIGHT", e, sizeof e) && e[0] == '1'; }
    if (asked && fogl.compiled.load() == 0) {
        fogl.compiled.store(1);
        std::thread([] { const std::string text = std::string(kFogApply) + kFogHlsli + kFogApplyMain;
            fogl.hr = D3DCompile(text.data(), text.size(), "fog", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &fogl.blob, &fogl.err); fogl.compiled.store(SUCCEEDED(fogl.hr) && fogl.blob ? 2 : 3); }).detach();
    }
    auto lately = [](UINT64 frame) { return frame && g_presentIndex + 1 - frame <= 2; };   // last frame, whichever side of the counter's step this call is on
    fogl.mode = asked ? SkyMode() : 0;
    const bool ready = asked && fogl.compiled.load() == 2 && fogl.volume.Ready() && fogl.litSrv, room = ready && fogl.mode != 0 && InRoom() && !classic::NoHaze();
    fogl.now = room && lately(rn.okAt) && (rn.result & 2) && lately(fogl.stageAt);   // the indirect light ran and step 3 was reached last frame: both will be there for this one
    if (fogl.compiled.load() == 3) { Log("fog light: the shader -> 0x%08lx %s; the game's fog stays", fogl.hr, fogl.err ? (const char*)fogl.err->GetBufferPointer() : ""); fogl.failed = true; fogl.now = false; return; }
    const int state = !asked ? 0 : fogl.now ? 1 : 2; if (state != said && state != 2) { said = state; Log("fog light (F4RHI_FOGLIGHT): %s", state ? fogl.mode == 1 ? "on: the fog in this room has the light that reaches it" : fogl.mode == 2 ? "on: the fog in this room has the light that reaches it, the sky's too" : "on: the fog in this room has the light that reaches it, the sky's and the sun's too" : "off: the game's fog"); }
}
// The per-frame constants on their way to the card: `range` is row 41. True: done with them.
static bool FogLightRows(float* range)
{
    if (!fogl.now) return false; if (!(range[0] > 0)) return true;   // (no fog in this cell)
    bool any = false; for (int row = 1; row <= 4; ++row) for (int i = 0; i < 3; ++i) any = any || range[row * 4 + i] > 0;
    if (!any) return true;   // black as it is (or already made so: what was kept this frame stays)
    memcpy(fogl.rows, range, sizeof fogl.rows); fogl.rowsAt = g_presentIndex + 1;
    for (int row = 1; row <= 4; ++row) range[row * 4] = range[row * 4 + 1] = range[row * 4 + 2] = 0; return true;
}
// A clear of a colour target (from the layer). True: to black. The scene's is told by its colour: 0x146722010 (three floats) to the power 2.2.
static bool FogLightClear(const float* c)
{
    if (!fogl.now || fogl.mode != 1) return false; float k[3];
    __try { const float* v = reinterpret_cast<const float*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + 0x6722010); for (int i = 0; i < 3; ++i) k[i] = v[i]; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!(k[0] > 0 || k[1] > 0 || k[2] > 0)) return false;
    for (float& v : k) { v = v > 0 && v < 64 ? powf(v, 2.2f) : 0; }
    for (int i = 0; i < 3; ++i) if (!(fabsf(c[i] - k[i]) <= 1e-5f + 0.002f * k[i])) return false;
    memcpy(fogl.empty, k, sizeof k); fogl.emptyAt = g_presentIndex + 1; return true;
}
// RtNextRun, when it makes its passes: the volume and the texture Direct3D 11 reads it from. Independent of the picture's size: once.
static void FogLightInit(ID3D12Device5* device, ID3D12RootSignature* root)
{
    if (fogl.failed || fogl.litSrv) return;
    HRESULT hr = S_OK; D3D11_TEXTURE2D_DESC s = {}; s.Width = rtp::FogLight::W; s.Height = rtp::FogLight::H * rtp::FogLight::D; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT;
    s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE; s.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (!fogl.volume.Init(device, root)) { Log("fog light: Init failed (%s); the game's fog stays", fogl.volume.Error()); fogl.failed = true; return; }
    if (FAILED(hr = ShareAs(s, fogl.lit11, fogl.lit12)) || FAILED(hr = g.device11->CreateShaderResourceView(fogl.lit11.Get(), nullptr, &fogl.litSrv))) { Log("fog light: shared texture -> 0x%08lx; the game's fog stays", hr); fogl.failed = true; return; }
    char e[16]; if (GetEnvironmentVariableA("F4RHI_FOGLIGHT_HISTORY", e, sizeof e)) { const int v = atoi(e); if (v >= 1 && v <= 250) fogl.volume.history = (UINT)v; }
    Log("fog light: ready: a volume of %u x %u x %u, %.1f MB, averaged over %u frames", (UINT)rtp::FogLight::W, (UINT)rtp::FogLight::H, (UINT)rtp::FogLight::D, fogl.volume.Bytes() / 1048576.0, fogl.volume.history);
}
static bool FogLightWanted() { return fogl.now && fogl.rowsAt == g_presentIndex + 1; }
// On the passes' list, between Begin (the rows are in its constants) and End.
static void FogLightRun12(ID3D12GraphicsCommandList4* list, const rtp::Constants& c, bool reset, bool haveSun)
{
    static UINT64 space = 0; if (space != g_spaceFrame + 1) { space = g_spaceFrame + 1; reset = true; }   // another room
    if (fogl.tracedAt + 1 != g_presentIndex + 1) reset = true;
    fogl.volume.missesDark = fogl.mode == 1; fogl.volume.sunIn = fogl.mode == 3 && haveSun && (c.sunColor[0] > 0 || c.sunColor[1] > 0 || c.sunColor[2] > 0);
    fogl.volume.Render(list, rn.passes, c, reset);
    ID3D12Resource* const from = fogl.volume.Result(); ID3D12Resource* const to = fogl.lit12.Get();
    Transition(from, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE); Transition(to, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(to, from);
    Transition(to, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON); Transition(from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    fogl.tracedAt = g_presentIndex + 1;
}
static bool FogLightObjects()
{
    if (fogl.objects) return true; HRESULT hr; int step = 1;
    D3D11_BLEND_DESC bl = {}; auto& b = bl.RenderTarget[0]; b.BlendEnable = TRUE; b.SrcBlend = D3D11_BLEND_INV_DEST_COLOR; b.DestBlend = D3D11_BLEND_ONE; b.BlendOp = D3D11_BLEND_OP_ADD;   // (the game's shaders let the fog's colour give way to the picture's own brightness: colour x (1 - brightness))
    b.SrcBlendAlpha = D3D11_BLEND_ZERO; b.DestBlendAlpha = D3D11_BLEND_ONE; b.BlendOpAlpha = D3D11_BLEND_OP_ADD; b.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    D3D11_BUFFER_DESC cd = {}; cd.ByteWidth = 192; cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(hr = g.device11->CreatePixelShader(fogl.blob->GetBufferPointer(), fogl.blob->GetBufferSize(), nullptr, &fogl.ps)) || (step = 2, FAILED(hr = g.device11->CreateBlendState(&bl, &fogl.blend))) || (step = 3, FAILED(hr = g.device11->CreateBuffer(&cd, nullptr, &fogl.cb)))) {
        Log("fog light: Direct3D 11 objects -> 0x%08lx (step %d); the game's fog stays", hr, step); fogl.failed = true; return false; }
    fogl.blob.Reset(); fogl.err.Reset(); return fogl.objects = true;
}
// F4RHI_SunGodrays, stage 1: the scene is drawn, blended things and all. a, b: the renderer's data and the render target manager.
static void FogLightApply(const void* a, const void* b)
{
    fogl.stageAt = g_presentIndex + 1;
    const bool held = fogl.rowsAt == g_presentIndex + 1, bare = fogl.emptyAt == g_presentIndex + 1;
    if (!(held || bare) || !a || !b || !FogLightObjects()) return;   // the game's own fog is in the picture
    fogl.rowsAt = fogl.emptyAt = 0;   // once a frame
    const game::RendererData* rd = static_cast<const game::RendererData*>(a);
    const UINT ds = reinterpret_cast<const UINT*>(static_cast<const char*>(b) + game::kDepthStencilTargetIds)[game::DS_MAIN], main = reinterpret_cast<const UINT*>(static_cast<const char*>(b) + game::kRenderTargetIds)[game::RT_MAIN];
    if (!(ds < 13 && main < 101 && rd->depthStencilTargets[ds].texture && rd->renderTargets[main].rtView)) return;
    ID3D11Texture2D* depth = rd->depthStencilTargets[ds].texture;
    if (dv.src != depth || !dv.srcSrv) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1;
        dv.srcSrv.Reset(); dv.src = depth; if (FAILED(g.device11->CreateShaderResourceView(depth, &v, &dv.srcSrv))) return;
    }
    float v[48] = {}; float up = 0; const bool traced = fogl.tracedAt == g_presentIndex + 1;
    if (rn.preparedAt == g_presentIndex + 1) { memcpy(v, rn.kept.c.clipToWorld, 64); up = rn.posAdjustNow[2]; }
    else { CameraRead cam = {}; CameraPick pick = {}; if (!ReadCameraCache(&cam, &pick) || !ClipToWorld(cam.viewProj, cam.viewDir, v, nullptr)) return; up = cam.posAdjust[2]; }
    if (held) { float rows[6][4]; rtp::FogRows(fogl.rows, up, rows); memcpy(&v[16], rows, 96); }   // (not: a cell without fog, whose background was held back all the same: zeros, no fog)
    v[40] = (float)RenderW(); v[41] = (float)RenderH(); v[42] = GameDepthMin(); v[43] = traced ? 1.0f : 0.0f;
    if (bare) { memcpy(&v[44], fogl.empty, 12); v[47] = 1; }
    ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT vp = { 0, 0, v[40], v[41], 0, 1 }; ID3D11RenderTargetView* target = rd->renderTargets[main].rtView;
    ID3D11ShaderResourceView* sr[2] = { fogl.litSrv.Get(), dv.srcSrv.Get() }; ID3D11Buffer* cb = fogl.cb.Get(); const float factor[4] = { 1, 1, 1, 1 };
    c->UpdateSubresource(cb, 0, nullptr, v, 0, 0);
    c->OMSetRenderTargets(1, &target, nullptr); c->OMSetBlendState(fogl.blend.Get(), factor, ~0u); c->RSSetViewports(1, &vp); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(fogl.ps.Get(), nullptr, 0); c->PSSetShaderResources(0, 2, sr); c->PSSetConstantBuffers(0, 1, &cb); c->Draw(3, 0);
    ComPtr<ID3D11CommandList> cl; if (FAILED(c->FinishCommandList(FALSE, &cl))) return;
    g.context11->ExecuteCommandList(cl.Get(), TRUE);   // TRUE: the game's own state is put back
    if (!traced) ++fogl.whole;
    if (++fogl.frames % 1800 == 60 && held) { const float* f = fogl.rows;
        Log("fog light: %ld frames, %ld of them with the game's fog whole (no volume); this room's fog from %.0f to %.0f units, power %.2f, limit %.2f; near %.4f %.4f %.4f, far %.4f %.4f %.4f, high part x%.2f; background %.4f %.4f %.4f%s; sky mode %d",
            fogl.frames, fogl.whole, f[2] / f[0], (1 + f[2]) / f[0], f[7], f[11], f[4], f[5], f[6], f[12], f[13], f[14], f[15], fogl.empty[0], fogl.empty[1], fogl.empty[2], v[47] > 0 ? "" : " (left as the game has it)", fogl.mode); }
}
