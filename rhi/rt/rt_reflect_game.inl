// Ray-traced reflections in the game's frame (F4RHI_RTREFLECT=1 or lite; off in the code and in the play configuration: shelved, docs\port\CHANGES.md 3.7; docs\port\rt_reflections.md; check R12).
// Part of f4rhi.cpp: included there after the rhi\rt passes' state (RtNext), whose frame it rides on.
//
// Where it sits in a frame:
//   DrawWorld::DeferredLightsImpl -> F4RHI_Ambient stage 1 (or the sun's soft mask, whichever comes first) -> RtNextRun:
//       Direct3D 11: the game's material target (30) and cube-map target (29) are copied beside the normals, motion
//                    vectors and depth the other passes already copy                               (ReflectInputs11)
//       Direct3D 12: rtp::Reflections::Run after the other passes; its result is copied to a shared texture (ReflectRun12)
//   F4RHI_Ambient stage 1, right after: two Direct3D 11 draws                                         (ReflectCompose)
//       specular light target (34) += traced radiance x what the surface reflects of it (weighted in the resolve pass)
//       cube-map target (29) blue  *= sqrt(1 - share replaced): the game's composite computes its cube-map term from
//                                     50 x blue squared, so the term fades exactly where the traced one took over
//   DrawWorld::Render_PreUI -> F4RHI_SunGodrays stage 1 (called every frame, after Forward and Refraction):
//       the lit scene (target 1, linear, before tone mapping and the interface) is copied for next frame's rays
//                                                                                                    (ReflectKeepScene)
//   with F4RHI_RTREFLECT_WATER, in the same call, after that copy: one more Direct3D 11 draw                (ReflectWater11)
//       lit scene (target 1) = mix(lit scene, what the water mirrors, share) where the pass marked water (result a < 0):
//       the game has drawn its water by then (Forward), tone mapping and Ray Reconstruction come after
// No game shader is changed. Nothing here has been run in the game.
//
//   F4RHI_RTREFLECT=lite     the cheap profile (docs\port\rt_reflections.md section 8): shiny cube-mapped surfaces only, one ray
//                            for 4 x 4 rendered pixels, short rays, the game's cube map kept where a ray meets nothing, the
//                            pass's own filter kept under Ray Reconstruction. It only changes the DEFAULTS of the switches
//                            below (lite's are in brackets); every switch still overrides.
//   F4RHI_RTREFLECT_WATER    1, with F4RHI_RTREFLECT=lite only: water mirrors what stands in and over it (docs\port\rt_reflections.md
//                            section 8.2). The water geometries the game registers are gathered (f4rhi.cpp, WaterSeen / WaterGather),
//                            one mirror ray for 4 x 4 pixels is traced off them, and the result is blended into the lit scene
//                            after the game's own water, by Fresnel. Unset: nothing of it exists or runs.
//   F4RHI_RTREFLECT_WATER_GAIN     multiplies the Fresnel share (default 1; the share is never over 0.9)
//   F4RHI_RTREFLECT_WATER_REACH    the mirror ray's length in game units (default 4096); a ray that meets nothing leaves the game's water as it is
//   F4RHI_RTREFLECT_WATER_MAXDIST  water further from the camera than this is left alone (default 12000)
//   F4RHI_RTREFLECT_WATER_DEBUG    1: the share is 1 wherever a ray met something (to see what is traced and where the water is found)
//   F4RHI_RTREFLECT_GROUND   0: ground (a surface that faces up and goes on at its own height: pavement, puddles, wet cracks, roads, floors,
//                            terrain) is not traced and keeps the game's cube map; the top of an object (a car's roof and hood, a table,
//                            a machine) is traced. 1: ground is traced like any other surface (default 1) [0]
//                            Why lite leaves them: the game's cube-map term is the cube map x the pixel's OWN diffuse light, several times
//                            brighter than what a ray off the ground really meets (a wall in shade, the player's own body, the ground
//                            beside it), so a puddle whose ray met something turned dark beside one whose ray met nothing (2026-12-25, the
//                            reported: black, colourless spots on the ground).
//   F4RHI_RTREFLECT_SHADED   with MISSKEEP: the share of the cube map's place taken by a hit the pass has to light itself (off screen: ambient,
//                            sun and one lamp, no indirect light); the rest stays the game's cube map (default 1) [0.5]
//   F4RHI_RTREFLECT_MISSKEEP 1: a ray that meets nothing in reach leaves the game's cube-map term its share (default 0) [1]
//   F4RHI_RTREFLECT_MAXDIST  surfaces further from the camera than this many units are left to the game (default 0: no limit) [8192]
//   F4RHI_RTREFLECT_RRRAW    under DLSS Ray Reconstruction: 1 the raw trace is handed over (default), 0 the pass's own
//                            accumulation and filter stay on and Ray Reconstruction gets a settled term [0]
//   F4RHI_RTREFLECT_RAYS     with F4RHI_RTREFLECT=metal, live (the menu's "Metal reflection rays"): 1 every pixel of metal
//                            gets a ray (default); 2 one in 2, another each frame; 4 one in 4: a little faster, with fine dark grain on bright metal
//   F4RHI_RTREFLECT_LIMIT    a ray is at most so many times as bright as the brightest traced pixel around it (default 2 with RAYS=4, else 0: no limit)
//   F4RHI_RTREFLECT_GLOSS    gloss (target 30 x) below which a surface is left to the game (default 0.3, where the game's
//                            own cube-map term starts; 0.7 traces only polished surfaces) [0.4]
//   F4RHI_RTREFLECT_RES      2: one ray for 2 x 2 rendered pixels (default); 1: one a pixel; 4: one for 4 x 4 [4; under Ray Regeneration 2]
//   F4RHI_RTREFLECT_REUSE    0: hits are never taken from last frame's picture (every hit is lit by the pass)
//   F4RHI_RTREFLECT_DENOISE  0: the raw trace; rayregen: AMD's FSR Ray Regeneration where it runs, for the reflections alone (F4RHI_RAYREGEN=1: for all of the traced light; rt_rayregen_game.inl)
//   F4RHI_RTREFLECT_ENVONLY  1: only surfaces the game gives a cube map are traced (closest to the game's own look) [1]
//   F4RHI_RTREFLECT_ENVGAIN  how much the game's own cube-map weight counts in the traced term's weight (default 1; 0: Fresnel alone)
//                            [with GGX lighting 0, and the weight is GGX's x min(the material's cube-map scale, 1), which is how the GGX
//                            composite weighs the cube map the traced term stands beside; with the game's lighting 1]
//   F4RHI_RTREFLECT_MODEL    0 / 1: weight for the game's lighting / for GGX (default: 1 when F4RHI_GGX is 1 or 2)
//   F4RHI_RTREFLECT_SHOW     0: traced but not shown (live: "env F4RHI_RTREFLECT_SHOW=0" in the console list)
//   F4RHI_RTREFLECT_CUBE     1: the game's cube-map term is left in as well (to tell the two apart)
//   F4RHI_RTREFLECT_RAYLEN   ray length in game units (default 16384) [4096]
//   F4RHI_RTREFLECT_HISTORY  most frames accumulated (default 24; up to 128)
//   F4RHI_RTREFLECT_STEADY   1: a one-ray sample is at most twice its brightest neighbour, while nothing moves the history is not cut by the colour clamp, rough surfaces
//                            average neighbours within their lobe, and no point ends up much brighter than those around it (default 1; 0: none of it)
//   F4RHI_RTREFLECT_SOFTGATE 1: the resolve gates by the gloss filtered over the surface around a pixel (default 0)
//   F4RHI_RTREFLECT_JITTER   multiplies the projection jitter handed to the pass (default 1; 0 or -1 to diagnose a shimmer in reused colour)
//   F4RHI_RTREFLECT_DEBUG    1: the traced radiance unweighted; 2: where each ray's colour came from (green last frame's
//                            picture, red lit by the pass, cyan sky from the picture, blue ambient); 3 lobe width;
//                            4 hit distance; 5 history length; 6 the raw trace. All are ADDED to the picture's specular light.
#include "rt_reflect.h"
#include "rt_rayregen.h"
struct RtReflect {
    bool read = false, failed = false, reuse = true, keepCube = false, colorFailed = false, denoiseAsked = true, lite = false, rrRaw = true, water = false, metal = false; float jitterScale = 1; UINT ratio = 2, rawRatio = 2;
    bool madeRaw = false; UINT madeRatio = 0; UINT64 hitAt = 0;   // what the pass was made for (Init); the frame + 1 its hit distances are of
    std::vector<float> waterTris; UINT waterNow = 0; UINT64 waterAt = 0; long waterFrames = 0, waterDrawn = 0; ComPtr<ID3D11PixelShader> psWater; ComPtr<ID3D11BlendState> mix;   // F4RHI_RTREFLECT_WATER
    const rtp::ReflectFrame* rayFrame = nullptr; bool rayReset = false, pick = false; UINT fixed = 0, gridW = 0, gridH = 0;   // AMD's Ray Regeneration (rt_rayregen_game.inl). pick: what the profile asks for. fixed: F4RHI_RTREFLECT_RES, 0 without
    rtp::Reflections pass; UINT width = 0, height = 0, inWidth = 0, inHeight = 0;
    ComPtr<ID3D11Texture2D> mat11, env11, color11, out11, alb11; ComPtr<ID3D12Resource> mat12, env12, color12, out12, alb12;
    ComPtr<ID3D11ShaderResourceView> outSrv; ComPtr<ID3D11PixelShader> psAdd, psFade; ComPtr<ID3D11BlendState> add, fade;
    DXGI_FORMAT matFormat = DXGI_FORMAT_UNKNOWN, envFormat = DXGI_FORMAT_UNKNOWN;
    UINT64 inputsAt = 0, outAt = 0, colorAt = 0, ranAt = 0;   // present index + 1 of the frame each was last made on
    long frames = 0, composed = 0, withColor = 0, noSecond = 0;
};
static RtReflect rfl;   // (named rr on branch w3-refl; rr is Ray Reconstruction's word in f4rhi.cpp)
// rt_rayregen_game.inl, included after this file:
enum : UINT { kRrgReflections = 8 };
static UINT RayRegenNow();                      // the signals AMD's Ray Regeneration denoises this frame: rtp::HAND_*, kRrgReflections
static bool RayRegenJoint();                    // the reflections go to it in one call with the indirect light
static bool RayRegenReflFits();                 // by themselves: what was made for them has this frame's size
static bool RayRegenOpen(ID3D12Resource* r);    // this target's copy is readable already
static bool RayRegenReflections(ID3D12GraphicsCommandList4* list, const rtp::ReflectFrame& f, const rtp::ReflectSignal& s, bool reset);
// F4RHI_RTREFLECT_RAYS (live): one of metal's pixels in how many gets a ray this frame.
static UINT ReflectRays()
{
    static UINT v = 0; static UINT64 at = 0; if (v && g_presentIndex - at < 15) return v;
    char e[16]; at = g_presentIndex; const int now = f4opt::Env("F4RHI_RTREFLECT_RAYS", e, sizeof e) ? atoi(e) : 1; const UINT n = now == 2 || now == 4 ? (UINT)now : 1u;
    if (n != v) Log("rt reflections: metal gets a ray for %s (F4RHI_RTREFLECT_RAYS)", n == 1 ? "every pixel" : n == 2 ? "one pixel in 2" : "one pixel in 4"); return v = n;
}
// How many pixels, across and down, share a ray where Ray Reconstruction does not run: metal by its own setting (1 in 2 is 1 in 4 here: these filters work on a plain grid).
static UINT ReflectGrid(bool amd) { return rfl.fixed ? rfl.fixed : rfl.metal ? (ReflectRays() == 1 ? 1u : 2u) : amd ? 2u : rfl.ratio; }
static UINT RayRegenRatio() { return ReflectGrid(true); }

static void ReflectRead()
{
    if (rfl.read) return; rfl.read = true;
    rtp::ReflectSettings& s = rfl.pass.settings; char e[32];
    const bool lite = rfl.lite = EnvIs("F4RHI_RTREFLECT", "lite");   // the cheap profile: other defaults, nothing else
    const bool ggx = EnvIs("F4RHI_GGX", "1") || EnvIs("F4RHI_GGX", "2");
    if (lite) { s.glossMin = 0.4f; rfl.ratio = 4; s.rayLength = 4096.0f; s.maxDist = 8192.0f; s.missKeep = true; s.pick = true; s.wideMoments = true; s.ground = false; s.shadedKeep = 0.5f; rfl.rrRaw = false; if (ggx) { s.envGain = 0; s.envScaleWeight = true; } }
    // Metal alone, whole surfaces (rt_reflect.hlsl REFL_METAL): the cheap profile's rays with the surfaces chosen by F4RHI_METAL's marks; metal floors as well (a pavement has no mark).
    rfl.metal = s.metal = EnvIs("F4RHI_RTREFLECT", "metal");
    if (rfl.metal) { s.glossMin = 0.1f; s.glossFade = 0.25f; rfl.ratio = 4; s.rayLength = 4096.0f; s.maxDist = 8192.0f; s.missKeep = true; s.pick = true; s.wideMoments = true; s.shadedKeep = 0.5f; s.history = 64; if (ggx) { s.envGain = 0; s.envScaleWeight = true; }
        if (!EnvIs("F4RHI_METAL", "1")) Log("rt reflections: F4RHI_RTREFLECT=metal without F4RHI_METAL=1: no surface is marked, nothing will be traced"); }
    rfl.rawRatio = rfl.metal ? 1 : rfl.ratio;   // under Ray Reconstruction: a ray for every pixel, no filter of our own. (One ray for 4 x 4 pixels, filtered, was handed over before: the model took
                                                // what was left of the noise, soft spots four pixels wide, for detail of the surface and kept it: dots along every edge and groove, blinking.)
    const float glossDefault = s.glossMin, rayDefault = s.rayLength, gainDefault = s.envGain;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_GLOSS", e, sizeof e)) s.glossMin = (float)atof(e); if (!(s.glossMin >= 0 && s.glossMin <= 1)) s.glossMin = glossDefault;
    if (EnvIs("F4RHI_RTREFLECT_RES", "1")) rfl.ratio = 1; else if (EnvIs("F4RHI_RTREFLECT_RES", "2")) rfl.ratio = 2; else if (EnvIs("F4RHI_RTREFLECT_RES", "4")) rfl.ratio = 4;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_RES", e, sizeof e) && (e[0] == '1' || e[0] == '2' || e[0] == '4')) rfl.rawRatio = rfl.fixed = rfl.ratio;
    rfl.pick = s.pick;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_MISSKEEP", e, sizeof e)) s.missKeep = e[0] == '1';
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_GROUND", e, sizeof e)) s.ground = e[0] != '0';
    s.steady = !EnvIs("F4RHI_RTREFLECT_STEADY", "0");   // fewer soft dots and less boil on dark metal while standing (rt_reflect.hlsl REFL_STEADY)
    s.softGate = EnvIs("F4RHI_RTREFLECT_SOFTGATE", "1");   // default off: a chipped gloss mask gets one smooth weight instead of flipping chip by chip (dark flecks in Mass Fusion's wall trim)
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_SHADED", e, sizeof e)) { const float k = (float)atof(e); if (k >= 0 && k <= 1) s.shadedKeep = k; }
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_MAXDIST", e, sizeof e)) { s.maxDist = (float)atof(e); if (!(s.maxDist >= 0 && s.maxDist <= 1e6f)) s.maxDist = 0; }
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_RRRAW", e, sizeof e)) rfl.rrRaw = e[0] != '0';
    rfl.reuse = !EnvIs("F4RHI_RTREFLECT_REUSE", "0"); s.reuse = rfl.reuse;
    rfl.denoiseAsked = !EnvIs("F4RHI_RTREFLECT_DENOISE", "0"); s.denoise = rfl.denoiseAsked; s.envOnly = lite ? !EnvIs("F4RHI_RTREFLECT_ENVONLY", "0") : EnvIs("F4RHI_RTREFLECT_ENVONLY", "1"); rfl.keepCube = EnvIs("F4RHI_RTREFLECT_CUBE", "1");
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_ENVGAIN", e, sizeof e)) s.envGain = (float)atof(e); if (!(s.envGain >= 0 && s.envGain <= 100)) s.envGain = gainDefault;
    s.weight = ggx ? 2u : 1u;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_MODEL", e, sizeof e)) s.weight = e[0] == '1' ? 2u : 1u;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_RAYLEN", e, sizeof e)) s.rayLength = (float)atof(e); if (!(s.rayLength >= 16 && s.rayLength <= 1e6f)) s.rayLength = rayDefault;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_HISTORY", e, sizeof e)) s.history = (UINT)atoi(e); if (s.history < 1 || s.history > 128) s.history = rfl.metal ? 64 : 24;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_JITTER", e, sizeof e)) rfl.jitterScale = (float)atof(e); if (!(rfl.jitterScale >= -1 && rfl.jitterScale <= 1)) rfl.jitterScale = 1;
    if (GetEnvironmentVariableA("F4RHI_RTREFLECT_DEBUG", e, sizeof e)) s.debug = (UINT)atoi(e); if (s.debug > 6) s.debug = 0;
    if (s.steady || s.softGate || s.history != 24) Log("rt reflections: F4RHI_RTREFLECT_STEADY=%d (hit limit before the filter, history kept while standing and across lobe-width changes), F4RHI_RTREFLECT_SOFTGATE=%d (gloss gate filtered over the surface), history %u frames", (int)s.steady, (int)s.softGate, s.history);
    rfl.water = s.water = lite && EnvIs("F4RHI_RTREFLECT_WATER", "1");
    if (rfl.water) {
        if (GetEnvironmentVariableA("F4RHI_RTREFLECT_WATER_GAIN", e, sizeof e)) { s.waterGain = (float)atof(e); if (!(s.waterGain >= 0 && s.waterGain <= 100)) s.waterGain = 1; }
        if (GetEnvironmentVariableA("F4RHI_RTREFLECT_WATER_REACH", e, sizeof e)) { s.waterReach = (float)atof(e); if (!(s.waterReach >= 16 && s.waterReach <= 1e6f)) s.waterReach = 4096; }
        if (GetEnvironmentVariableA("F4RHI_RTREFLECT_WATER_MAXDIST", e, sizeof e)) { s.waterMaxDist = (float)atof(e); if (!(s.waterMaxDist >= 16 && s.waterMaxDist <= 1e6f)) s.waterMaxDist = 12000; }
        if (EnvIs("F4RHI_RTREFLECT_WATER_DEBUG", "1")) { s.waterGain = 1e6f; s.waterCap = 1; }
    }
}

// A shared copy of one of the game's targets, made again when the target's size or format changes. False: no copy.
static bool ReflectShared(ID3D11Texture2D* src, ComPtr<ID3D11Texture2D>& t11, ComPtr<ID3D12Resource>& t12, const char* what)
{
    D3D11_TEXTURE2D_DESC sd = {}, have = {}; src->GetDesc(&sd); if (t11) t11->GetDesc(&have);
    if (sd.Width != dv.width || sd.Height != dv.height || sd.SampleDesc.Count != 1 || sd.MipLevels != 1 || sd.ArraySize != 1) return false;
    if (t11 && t12 && have.Format == sd.Format && have.Width == sd.Width && have.Height == sd.Height) return true;
    WaitForD3D12(dv.lastSubmitted); t11.Reset(); t12.Reset();
    D3D11_TEXTURE2D_DESC s = sd; s.Usage = D3D11_USAGE_DEFAULT; s.CPUAccessFlags = 0; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    const HRESULT hr = ShareAs(s, t11, t12);
    Log("rt reflections: copy of the %s target %ux%u format %d -> 0x%08lx", what, sd.Width, sd.Height, (int)sd.Format, hr);
    if (FAILED(hr)) { t11.Reset(); t12.Reset(); return false; }
    return true;
}

// Only the rendered rectangle of a target is ever read (rt_gbuf.hlsli) or written (the resolve pass), so only that corner
// is copied: under DLSS quality at 3840x2160 that is 44 % of the bytes of a whole-target copy.
static void ReflectCopy11(ID3D11Texture2D* dst, ID3D11Texture2D* src)
{
    const UINT w = (std::min)((UINT)RenderW(), dv.width), h = (std::min)((UINT)RenderH(), dv.height);
    if (w >= dv.width && h >= dv.height) { g.context11->CopyResource(dst, src); return; }
    const D3D11_BOX box = { 0, 0, 0, w, h, 1 }; g.context11->CopySubresourceRegion(dst, 0, 0, 0, 0, src, 0, &box);
}

// Direct3D 11, before the passes' fence: the material target and the cube-map target as the G-buffer pass left them.
static bool ReflectInputs11(const game::RendererData* rd, const UINT* rtIds)
{
    ReflectRead();
    if (rfl.failed || EnvIs("F4RHI_RTREFLECT_SHOW", "0")) return false;   // (SHOW=0, read every frame: neither traced nor shown, so that one launch can show and time the same view with and without: tests)
    rfl.pass.settings.steady = !EnvIs("F4RHI_RTREFLECT_STEADY", "0");   // (read every frame as well, so that one launch can show both)
    const UINT m = rtIds[30], e = rtIds[29];
    ID3D11Texture2D* mat = m < 101 ? rd->renderTargets[m].texture : nullptr; ID3D11Texture2D* env = e < 101 ? rd->renderTargets[e].texture : nullptr;
    if (!mat || !env) return false;
    ID3D11Texture2D* alb = rfl.metal && rtIds[26] < 101 ? rd->renderTargets[rtIds[26]].texture : nullptr;
    if (rfl.metal && (!alb || !ReflectShared(alb, rfl.alb11, rfl.alb12, "albedo (26)"))) { static int said = 0; if (said++ < 3) Log("rt reflections: no shared copy of the albedo target; not run"); return false; }
    if (!ReflectShared(mat, rfl.mat11, rfl.mat12, "material (30)") || !ReflectShared(env, rfl.env11, rfl.env12, "cube-map (29)")) {
        static int said = 0; if (said++ < 3) Log("rt reflections: no shared copy of the material or cube-map target; not run"); return false; }
    if (!rfl.psAdd) {
        // the result's rgb is already weighted (rt_reflect.hlsl, resolve); its alpha is the share of the cube-map term it replaces
        // (a below 0 marks water, F4RHI_RTREFLECT_WATER: not for the specular light; ReflectWater11 blends it into the lit scene later)
        static const char kAdd[] = "Texture2D<float4> t : register(t0);\nfloat4 ps(float4 pos : SV_Position) : SV_Target { float4 c = t.Load(int3(pos.xy, 0)); return float4(c.a < 0 ? float3(0, 0, 0) : max(c.rgb, 0), 0); }\n";
        static const char kFade[] = "Texture2D<float4> t : register(t0);\nfloat4 ps(float4 pos : SV_Position) : SV_Target { return float4(1, 1, sqrt(1 - saturate(t.Load(int3(pos.xy, 0)).a)), 1); }\n";
        ComPtr<ID3DBlob> p1, p2, err; HRESULT hr;
        D3D11_BLEND_DESC add = {}; add.RenderTarget[0].BlendEnable = TRUE; add.RenderTarget[0].SrcBlend = add.RenderTarget[0].DestBlend = D3D11_BLEND_ONE; add.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        add.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; add.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; add.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        add.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        D3D11_BLEND_DESC fade = add; fade.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR; fade.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO; fade.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (FAILED(hr = D3DCompile(kAdd, sizeof kAdd - 1, "rtrefladd", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p1, &err)) || FAILED(hr = D3DCompile(kFade, sizeof kFade - 1, "rtreflfade", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p2, &err)) ||
            FAILED(hr = g.device11->CreatePixelShader(p1->GetBufferPointer(), p1->GetBufferSize(), nullptr, &rfl.psAdd)) || FAILED(hr = g.device11->CreatePixelShader(p2->GetBufferPointer(), p2->GetBufferSize(), nullptr, &rfl.psFade)) ||
            FAILED(hr = g.device11->CreateBlendState(&add, &rfl.add)) || FAILED(hr = g.device11->CreateBlendState(&fade, &rfl.fade))) {
            Log("rt reflections: Direct3D 11 shaders -> 0x%08lx %s; off", hr, err ? (const char*)err->GetBufferPointer() : ""); rfl.psAdd.Reset(); rfl.failed = true; return false;
        }
    }
    if (rfl.water && !rfl.psWater) {
        static const char kMix[] = "Texture2D<float4> t : register(t0);\nfloat4 ps(float4 pos : SV_Position) : SV_Target { float4 c = t.Load(int3(pos.xy, 0)); if (!(c.a < 0)) discard; return float4(max(c.rgb, 0), saturate(-c.a)); }\n";
        ComPtr<ID3DBlob> p, err; HRESULT hr;
        D3D11_BLEND_DESC mix = {}; mix.RenderTarget[0].BlendEnable = TRUE; mix.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; mix.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; mix.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        mix.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; mix.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; mix.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        mix.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (FAILED(hr = D3DCompile(kMix, sizeof kMix - 1, "rtreflwater", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p, &err)) || FAILED(hr = g.device11->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &rfl.psWater)) ||
            FAILED(hr = g.device11->CreateBlendState(&mix, &rfl.mix))) {
            Log("rt reflections: the water draw's Direct3D 11 shader -> 0x%08lx %s; water off", hr, err ? (const char*)err->GetBufferPointer() : ""); rfl.psWater.Reset(); rfl.water = false; rfl.pass.settings.water = false; }
    }
    if (rfl.inWidth != dv.width || rfl.inHeight != dv.height || !rfl.out11) {
        WaitForD3D12(dv.lastSubmitted); rfl.out11.Reset(); rfl.out12.Reset(); rfl.outSrv.Reset();
        D3D11_TEXTURE2D_DESC s = {}; s.Width = dv.width; s.Height = dv.height; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT;
        s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE; s.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; s.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr;
        if (FAILED(hr = ShareAs(s, rfl.out11, rfl.out12)) || FAILED(hr = g.device11->CreateShaderResourceView(rfl.out11.Get(), nullptr, &rfl.outSrv))) { Log("rt reflections: shared result texture -> 0x%08lx; off", hr); rfl.failed = true; return false; }
        rfl.inWidth = dv.width; rfl.inHeight = dv.height;
    }
    ReflectCopy11(rfl.mat11.Get(), mat); ReflectCopy11(rfl.env11.Get(), env); if (alb) ReflectCopy11(rfl.alb11.Get(), alb);
    rfl.inputsAt = g_presentIndex + 1;
    return true;
}

// AMD's Ray Regeneration denoises this frame if it is to and runs here (looked at every frame, so the console list can compare).
static void ReflectRayRegen(rtp::ReflectFrame& f, bool reset)
{
    rtp::Reflections& p = rfl.pass; p.external = nullptr; if (!p.settings.denoise || !(RayRegenNow() & kRrgReflections)) return;
    if (!RayRegenJoint() && !RayRegenReflFits()) WaitForD3D12(dv.lastSubmitted);   // its textures are made again for the new size
    f.scene.c.flags |= rtp::FLAG_WHITE_NOISE;   // (what AMD's guide asks for: section 5.1.3)
    rfl.rayFrame = &f; rfl.rayReset = reset;
    p.external = [](ID3D12GraphicsCommandList4* l, const rtp::ReflectSignal& s) { return RayRegenReflections(l, *rfl.rayFrame, s, rfl.rayReset); };
}

// Direct3D 12, on the passes' list after their own work: the trace, its filter, and the copy the Direct3D 11 side reads.
// frame: what the other passes got, its constants' jitter and prevJitter included (pixels of the rendered rectangle,
// y down: RtNextRun measures them from the game's two matrices). reset: the passes' history could not be continued (first frame, or the scene's origin jumped).
static bool ReflectRun12(const rtp::Frame& frame, bool reset)
{
    if (rfl.failed || rfl.inputsAt != g_presentIndex + 1) return false;
    // Ray Reconstruction denoises the whole picture: the pass hands over its raw rays and how far they went (RrNative). Without it, the pass's own filter on its coarser grid.
    // (F4RHI_RTREFLECT_RRRAW and _RES are read again here, so that one launch can show the arrangements after each other: tests)
    { char e[8]; if (GetEnvironmentVariableA("F4RHI_RTREFLECT_RRRAW", e, sizeof e)) rfl.rrRaw = e[0] != '0'; if (GetEnvironmentVariableA("F4RHI_RTREFLECT_RES", e, sizeof e) && (e[0] == '1' || e[0] == '2' || e[0] == '4')) rfl.ratio = rfl.rawRatio = rfl.fixed = e[0] - '0';
      const UINT rays = rfl.metal ? ReflectRays() : 1u; rfl.pass.settings.sparse = rays;
      rfl.pass.settings.limit = GetEnvironmentVariableA("F4RHI_RTREFLECT_LIMIT", e, sizeof e) ? (float)atof(e) : rays == 4 ? 2.0f : 0.0f; }
    const bool raw = rfl.rrRaw && RrActive(); const bool amd = !raw && (RayRegenNow() & kRrgReflections); const UINT ratio = raw ? rfl.rawRatio : ReflectGrid(amd);
    rfl.pass.settings.pick = rfl.pick && !(amd && RayRegenJoint());   // (one call with the indirect light: both have to stand for the same pixel)
    // (the traced grid's textures are made for the rendered rectangle: with a ray for every pixel nine of them at a 4K picture's size took 570 MB. They grow with it, never shrink)
    const bool larger = rfl.gridW < (UINT)RenderW() || rfl.gridH < (UINT)RenderH();
    if (rfl.width != dv.width || rfl.height != dv.height || rfl.madeRaw != raw || rfl.madeRatio != ratio || larger) {
        if (rfl.width) WaitForD3D12((std::max)(dv.lastSubmitted, g.fenceValue));   // (the textures go away: last frame's lists, Ray Reconstruction's too, have to be through)
        rfl.width = rfl.height = 0; rfl.pass.settings.ratio = rfl.madeRatio = ratio; rfl.pass.settings.gridWidth = rfl.gridW = raw ? dv.width : (UINT)RenderW(); rfl.pass.settings.gridHeight = rfl.gridH = raw ? dv.height : (UINT)RenderH(); rfl.pass.settings.rawOut = rfl.madeRaw = raw; rfl.pass.settings.denoise = rfl.denoiseAsked && !raw;
        if (!rfl.pass.Init(rt.device.Get(), dv.width, dv.height, 16)) { Log("rt reflections: Init failed (%s); off", rfl.pass.Error()); rfl.failed = true; return false; }
        rfl.pass.mark = [](ID3D12GraphicsCommandList4* l, const char* name) { Crumb(l, name); g_gpuTime.Mark(l, !strcmp(name, "reflect trace") ? "reflections trace" : !strcmp(name, "reflect water") ? "reflections water" : !strcmp(name, "reflect resolve") ? "reflections resolve" : !strcmp(name, "reflect rayregen") ? "rayregen reflections" : !strncmp(name, "reflect rayregen", 16) ? "rayregen inputs" : "reflections filter"); };   // the "gpu time:" line
        rfl.pass.SetMaterialTexture(0, scene.atlas12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);
        if (scene.table12) rfl.pass.SetMaterialTexture(1, scene.table12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);
        rfl.width = dv.width; rfl.height = dv.height; reset = true;
        const rtp::ReflectSettings& s = rfl.pass.settings;
        if (rfl.lite || s.missKeep || s.maxDist > 0 || !rfl.rrRaw || !s.ground) Log("rt reflections: profile %s: surfaces within %.0f units (0: any); rays that meet nothing %s; under Ray Reconstruction %s; weight x cube-map scale %d; ground %s; hits lit by the pass take %.2f of the cube map's place",
            rfl.lite ? "lite" : rfl.metal ? "metal" : "full, changed by switches", s.maxDist, s.missKeep ? "leave the game's cube map its share" : "take the ambient", rfl.rrRaw ? "the raw trace and its hit distance" : "the pass's own filter stays on", (int)s.envScaleWeight, s.ground ? "traced" : "left to the game's cube map, tops of objects traced (F4RHI_RTREFLECT_GROUND=0)", s.shadedKeep);
        Log("rt reflections: ready at %ux%u (one ray for %ux%u pixels; gloss from %.2f; weight for %s lighting, cube-map gain %.2f%s; reuse of last frame's picture %d; denoiser %d, %u frames; rays %.0f units; debug %u; %.0f MB of textures)",
            dv.width, dv.height, ratio, ratio, s.glossMin, s.weight == 2 ? "GGX" : "the game's", s.envGain, s.envOnly ? ", cube-mapped surfaces only" : "", (int)rfl.reuse, (int)s.denoise, s.history, s.rayLength, s.debug, rfl.pass.TextureBytes() / 1048576.0);
        if (rfl.water) Log("rt reflections: water on: mirror rays of %.0f units off water within %.0f units, Fresnel x %.2f, at most %.2f of the water's colour replaced", s.waterReach, s.waterMaxDist, s.waterGain, s.waterCap);
    }
    if (reset || rfl.ranAt != g_presentIndex) rfl.pass.ResetHistory();
    rtp::ReflectFrame f; f.scene = frame; f.scene.lit = nullptr;
    rfl.waterNow = 0;
    if (rfl.water) {   // the water the game registered for this frame, in the scene's space (the same PosAdjust the instances were given)
        WaterGather(rn.posAdjustNow, frame.c.cameraPos, rfl.pass.settings.waterMaxDist, rtp::Reflections::kWaterTriangles, rfl.waterTris);
        rfl.waterNow = (UINT)(rfl.waterTris.size() / 9);
        if (rfl.waterNow) { f.water = rfl.waterTris.data(); f.waterTriangles = rfl.waterNow; rfl.waterAt = g_presentIndex + 1; ++rfl.waterFrames; }
    }
    f.material = rfl.mat12.Get(); f.envmap = rfl.env12.Get(); if (rfl.metal) f.albedo = rfl.alb12.Get();
    const bool color = rfl.reuse && rfl.color12 && rfl.colorAt == g_presentIndex && rfl.ranAt == g_presentIndex && !reset;   // the copy made in the frame just before this one
    f.prevColor = color ? rfl.color12.Get() : nullptr;
    // (this pass takes size x scale rounded down. 1.11.240's own ratio ends just below the pixels it draws, see Drawn in game.h: with it the last column and row got no reflections and stood out as a line)
    auto scaleOf = [](UINT size, float ratio) { return GameNew() && ratio < 1 && size ? (std::min)(1.0f, (Drawn(size, ratio) + 0.01f) / size) : ratio; };
    f.scale[0] = scaleOf(dv.width, g_renderRatio[0]); f.scale[1] = scaleOf(dv.height, g_renderRatio[1]);
    // The projection's jitter: rtp::Constants' (pixels of the rendered rectangle, x right, y down, a point drawn at p + jitter)
    // as the NDC offset ReflectFrame wants (y up, the whole rectangle is 2): one measurement feeds every pass.
    { const float toNdc[2] = { 2.0f / RenderW(), -2.0f / RenderH() };
      for (int i = 0; i < 2; ++i) { f.jitter[i] = frame.c.jitter[i] * toNdc[i] * rfl.jitterScale; f.prevJitter[i] = frame.c.prevJitter[i] * toNdc[i] * rfl.jitterScale; }
      static bool said = false; if (!said) { said = true; Log("rt reflections: first frame: jitter %.6f %.6f (NDC; half a pixel is %.6f %.6f), render scale %.3f %.3f", f.jitter[0], f.jitter[1], 1.0f / RenderW(), 1.0f / RenderH(), f.scale[0], f.scale[1]); } }
    const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ID3D12Resource* in[4] = { rfl.mat12.Get(), rfl.env12.Get(), f.prevColor, f.albedo };
    for (ID3D12Resource*& r : in) if (r && RayRegenOpen(r)) r = nullptr;   // (Ray Regeneration has made these readable for the whole list)
    for (ID3D12Resource* r : in) if (r) Transition(r, D3D12_RESOURCE_STATE_COMMON, kRead);
    ReflectRayRegen(f, reset || rfl.ranAt != g_presentIndex);
    rfl.pass.Run(rt.list.Get(), f);
    for (ID3D12Resource* r : in) if (r) Transition(r, kRead, D3D12_RESOURCE_STATE_COMMON);
    Transition(rfl.pass.Result(), kRead, D3D12_RESOURCE_STATE_COPY_SOURCE); Transition(rfl.out12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    { const UINT w = (std::min)((UINT)RenderW(), dv.width), h = (std::min)((UINT)RenderH(), dv.height);   // (the resolve pass writes the rendered rectangle alone, ReflectCompose draws it alone)
      D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {}; dst.pResource = rfl.out12.Get(); src.pResource = rfl.pass.Result(); dst.Type = src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      const D3D12_BOX box = { 0, 0, 0, w, h, 1 }; g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box); }
    Transition(rfl.out12.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON); Transition(rfl.pass.Result(), D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
    rfl.ranAt = rfl.outAt = g_presentIndex + 1; if (raw) rfl.hitAt = g_presentIndex + 1; ++rfl.frames; if (color) ++rfl.withColor;
    if (rfl.frames % 600 == 30) { Log("rt reflections: %ld frames (%ld with last frame's picture, %ld composed, %ld without a specular target); traced grid %ux%u",
        rfl.frames, rfl.withColor, rfl.composed, rfl.noSecond, rfl.pass.TracedWidth(), rfl.pass.TracedHeight()); rfl.withColor = 0; rfl.composed = 0;
        if (rfl.water) { Log("rt reflections: water: %u triangles this frame; frames with water %ld, blended into the scene %ld; water geometries registered %ld (refused %ld)", rfl.waterNow, rfl.waterFrames, rfl.waterDrawn, g_waterSeen.exchange(0), g_waterRefused.load()); rfl.waterFrames = rfl.waterDrawn = 0; } }
    return true;
}

// Direct3D 11, while the game's light targets are being filled: the traced term into the specular light, the game's
// cube-map term out where it was replaced. Without the game's separate specular target there is nowhere to add to.
static void ReflectCompose(const game::RendererData* rd, const UINT* rtIds, int secondTarget)
{
    if (rfl.failed || rfl.outAt != g_presentIndex + 1 || !rfl.outSrv) return;
    const UINT s = rtIds[34], e = rtIds[29];
    ID3D11RenderTargetView* spec = secondTarget && s < 101 ? rd->renderTargets[s].rtView : nullptr; ID3D11RenderTargetView* env = e < 101 ? rd->renderTargets[e].rtView : nullptr;
    if (!spec) { ++rfl.noSecond; return; }
    ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)RenderW(), (float)RenderH(), 0, 1 };
    ID3D11ShaderResourceView* sr = rfl.outSrv.Get(); const float factor[4] = { 1, 1, 1, 1 };
    c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr);
    c->OMSetRenderTargets(1, &spec, nullptr); c->OMSetBlendState(rfl.add.Get(), factor, ~0u); c->PSSetShader(rfl.psAdd.Get(), nullptr, 0); c->Draw(3, 0);
    if (env && !rfl.keepCube && rfl.pass.settings.debug == 0) {
        c->OMSetRenderTargets(1, &env, nullptr); c->OMSetBlendState(rfl.fade.Get(), factor, ~0u); c->PSSetShader(rfl.psFade.Get(), nullptr, 0); c->Draw(3, 0);
    }
    ComPtr<ID3D11CommandList> cl;
    if (SUCCEEDED(c->FinishCommandList(FALSE, &cl))) { g.context11->ExecuteCommandList(cl.Get(), TRUE); ++rfl.composed; }
}

static void ReflectKeepScene1(void* rendererData, void* renderTargetManager);
// Direct3D 11, after the game's forward pass has drawn its water into the lit scene: where the pass marked water (result
// a < 0), the scene becomes mix(scene, what the water mirrors, -a). Only on frames the pass ran with water in view.
static void ReflectWater11(const game::RendererData* rd, UINT main)
{
    if (!rfl.water || rfl.failed || rfl.waterAt != g_presentIndex + 1 || rfl.outAt != g_presentIndex + 1 || !rfl.outSrv || !rfl.psWater) return;
    ID3D11RenderTargetView* target = main < 101 ? rd->renderTargets[main].rtView : nullptr; if (!target) return;
    ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT v = { 0, 0, (float)RenderW(), (float)RenderH(), 0, 1 };
    ID3D11ShaderResourceView* sr = rfl.outSrv.Get(); const float factor[4] = { 1, 1, 1, 1 };
    c->RSSetViewports(1, &v); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShaderResources(0, 1, &sr);
    c->OMSetRenderTargets(1, &target, nullptr); c->OMSetBlendState(rfl.mix.Get(), factor, ~0u); c->PSSetShader(rfl.psWater.Get(), nullptr, 0); c->Draw(3, 0);
    ComPtr<ID3D11CommandList> cl;
    if (SUCCEEDED(c->FinishCommandList(FALSE, &cl))) { g.context11->ExecuteCommandList(cl.Get(), TRUE); ++rfl.waterDrawn; }   // TRUE: the game's own state is put back
}

// Render_PreUI, after the forward and refraction passes: this frame's lit scene for next frame's rays.
static void ReflectKeepScene(void* rendererData, void* renderTargetManager)
{
    if (!(RtNextFlags() & 16) || !rendererData || !renderTargetManager || !Bridged() || dv.failed || !dv.width) return;
    ReflectKeepScene1(rendererData, renderTargetManager);
    if (rfl.water) ReflectWater11(static_cast<const game::RendererData*>(rendererData), (reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds))[game::RT_MAIN]);   // (after the copy: next frame's rays see the scene without it)
}
static void ReflectKeepScene1(void* rendererData, void* renderTargetManager)
{
    if (rfl.failed || !rfl.reuse || rfl.colorFailed || rfl.ranAt != g_presentIndex + 1) return;   // (only on frames the pass ran)
    const game::RendererData* rd = static_cast<const game::RendererData*>(rendererData);
    const UINT main = (reinterpret_cast<const UINT*>(static_cast<const char*>(renderTargetManager) + game::kRenderTargetIds))[game::RT_MAIN];
    ID3D11Texture2D* src = main < 101 ? rd->renderTargets[main].texture : nullptr; if (!src) return;
    D3D11_TEXTURE2D_DESC sd = {}; src->GetDesc(&sd);
    if (sd.Width != dv.width || sd.Height != dv.height || sd.SampleDesc.Count != 1 || sd.MipLevels != 1 || sd.ArraySize != 1) { static int said = 0; if (said++ < 2) Log("rt reflections: the scene target is %ux%u, %u samples: not usable as last frame's picture", sd.Width, sd.Height, sd.SampleDesc.Count); return; }
    if (!ReflectShared(src, rfl.color11, rfl.color12, "scene (1)")) { rfl.colorFailed = true; Log("rt reflections: no copy of the scene target; every hit is lit by the pass"); return; }
    ReflectCopy11(rfl.color11.Get(), src); rfl.colorAt = g_presentIndex + 1;
}
