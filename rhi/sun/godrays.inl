// Sun shafts without the sun's shadow cascades (F4RHI_GODRAYS=1; docs\port\CHANGES.md 3.8; dev notes main_thread_cost.md 9.9). Part of f4rhi.cpp:
// included there after the ambient occlusion pass, whose plumbing it shares (TracePass, the scene's root signature).
//
// The game's own shafts (NVIDIA's GFSDK_GodraysLib behind NVGodrays) are a volume drawn from the sun's shadow cascades
// (NVGodrays::RenderVolume 0x142878fe0 hands the library depth target 6 and each cascade's matrix). A frame that leaves
// the cascades out on this DLL's word has nothing to draw that volume from. With F4RHI_GODRAYS=1 the DLL then draws the
// shafts itself:
//   stage 0  from DrawWorld::DeferredLightsImpl 0x1428529b0, on a frame whose sun volume was due and was left out with
//            the cascades: 16 floats (see kGodrayParams). The camera and the sun are read here, where the shadow mask
//            reads them.
//   stage 1  from DrawWorld::Render_PreUI 0x142857480, where the game applies its own volume (after Refraction, into
//            scene target 1): traces the lit share of each view ray on a quarter of the pixels (shaders\godrays.hlsl),
//            then adds the light the medium scatters toward the eye (rt\rt_godrays.hlsli) to the scene target.
// The medium (three scattering colours and two phase numbers, Sky::GetGodraysSettings 0x14064cb40, scaled by 0.0001 as
// NVGodrays::BeginAccumulation 0x1428785d0 scales it) and the light (diffuse x dimmer x god-ray intensity, as RenderVolume
// sets it; times PostprocessSettings.fIntensity, the blend factor of NVGodrays::ApplyLighting 0x14287a480) are the game's.
// What is NOT known: the library's own unit of length and its exposure. F4RHI_GODRAYS_UNIT (metres a game unit, default
// 0.01428) and F4RHI_GODRAYS_SCALE (default 1) are there to match its look by eye in the game; nothing here has been run
// in the game. Not done: the library's fog term (applyFog) and its sky handling; local lights' volumes (spot lights).
#include "../out/godrays_ps.h"
#include "../out/godrays_cs.h"
#include "../out/godrays_hlsli.h"
static const bool kGodraysNewDefault = false;   // what F4RHI_GODRAYS_PACK, _WARM and _DARK are when not set (see SunGodrays)
enum { kGodrayParams = 16 };   // 0-2 light intensity, 3 post-process intensity, 4-6 air, 7-9 forward, 10-12 backward scattering, 13 forward phase, 14 backward phase, 15 unused
struct SunGodrays {
    bool read = false, tried = false, ok = false;
    ComPtr<ID3D12PipelineState> pso; ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D11Texture2D> lit11; ComPtr<ID3D12Resource> lit12; ComPtr<ID3D11ShaderResourceView> litSrv, depthSrv;
    ComPtr<ID3D11PixelShader> psApply; ComPtr<ID3D11BlendState> add; ComPtr<ID3D11Buffer> cb; UINT width = 0, height = 0;
    unsigned long long paramsAt = 0;   // present index + 1 of the frame stage 0 came on
    float p[kGodrayParams] = {}; RayViewArgs ray = {};
    UINT steps = 8; float reach = 12000, scale = 1, unit = 0.01428f; bool debug = false;
    double ms = 0; long frames = 0; unsigned long long asked = 0;
    // Cost (check P12; docs\port\main_thread_cost.md 9.9.1). Each has the old behaviour behind its switch; F4RHI_GODRAYS_OLD=1 is all three off.
    //   pack  F4RHI_GODRAYS_PACK: the trace is drawn into a rectangle of half the width and height in which every pixel is
    //         traced, not into every second pixel of every second row of the full one. The same rays, the same values.
    //   warm  F4RHI_GODRAYS_WARM: the trace's pipeline state and the apply shader are compiled on two threads of their
    //         own, started as soon as they can be; until both are done a frame goes without shafts. Without it both are
    //         compiled on the game's main thread in the first frame that draws shafts.
    //   dark  F4RHI_GODRAYS_DARK: a frame whose light is zero (intensity x post-process intensity x scale) draws nothing.
    bool pack = kGodraysNewDefault, warm = kGodraysNewDefault, dark = kGodraysNewDefault;
    std::atomic<int> applyState{ 0 }, psoState{ 0 };   // 0 not started, 1 being made, 2 made, 3 failed (written last by the thread that makes it)
    ComPtr<ID3DBlob> applyBlob, applyErr; ComPtr<ID3D12PipelineState> psoMade; HRESULT applyHr = S_OK, psoHr = S_OK; double applyMs = 0, psoMs = 0;
    // F4RHI_GODRAYS_STRIDE=4 (packs too): a sixteenth of the pixels is traced, not a quarter; the filter takes the same 16 traced
    // pixels from an area twice as wide and high. F4RHI_GODRAYS_OPAQUE=1: cut-out surfaces stop the shafts' rays like solid ones.
    // Neither is the same picture; both off unless asked for (docs\port\main_thread_cost.md 9.9.2).
    UINT stride = 2; bool opaque = false;
    // Earlier frames kept (F4RHI_GODRAYS_KEEP=frames, default 16, 0: off; packed only). A beam through a gap or a row of hanging vines is finer than the few samples of
    // one frame: what came out was noise, another in each frame, and Ray Reconstruction drew it out into blotches and scratches. The traced values are averaged over the
    // frames first, each looked up where the camera's movement has taken it, so that the picture gets a haze without noise.
    struct Keep { ComPtr<ID3D11Texture2D> tex[2]; ComPtr<ID3D11RenderTargetView> rtv[2]; ComPtr<ID3D11ShaderResourceView> srv[2]; int now = 0; UINT64 at = 0; UINT w = 0, h = 0; float worldToClip[16] = {}, pos[3] = {}; } keep;
    ComPtr<ID3D11PixelShader> psKeep; ComPtr<ID3DBlob> keepBlob;
    // F4RHI_GODRAYS_CS (1 or 0; not set: 1 on every card but NVIDIA's): the trace is a compute shader, as the other ray passes of a frame are.
    // Made for a Radeon RX 9070 XT that stopped on the first frame with shafts (issue 17). What stopped it was a ray into an empty scene (RayViewEmpty, found in issue 14: it stopped with this shader too). The same rays and the same values
    // (rt\test\shafts_test.cpp); NVIDIA's cards keep the pixel shader, which has run on them since the first version.
    bool compute = false; ComPtr<ID3D12RootSignature> csRoot;
    long waited = 0; int slowSaid = 0;   // frames that went without shafts while the two were made; long calls logged
};
static SunGodrays gr;
static bool GodraysSwitch(const char* name, bool byDefault) { return EnvIs("F4RHI_GODRAYS_OLD", "1") ? false : EnvIs(name, "1") ? true : EnvIs(name, "0") ? false : byDefault; }
static bool CardIsNvidia()
{
    DXGI_ADAPTER_DESC1 d = {}; ComPtr<IDXGIFactory4> factory; ComPtr<IDXGIAdapter1> card;
    return g.device12 && SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumAdapterByLuid(g.device12->GetAdapterLuid(), IID_PPV_ARGS(&card))) && SUCCEEDED(card->GetDesc1(&d)) && d.VendorId == 0x10de;
}
static bool GodraysOn()
{
    static const bool on = EnvIs("F4RHI_GODRAYS", "1");
    if (on && !gr.read) {
        gr.read = true; char e[32];
        if (GetEnvironmentVariableA("F4RHI_GODRAYS_STEPS", e, sizeof e)) gr.steps = (UINT)atoi(e); if (gr.steps < 1 || gr.steps > 64) gr.steps = 8;
        if (GetEnvironmentVariableA("F4RHI_GODRAYS_DIST", e, sizeof e)) gr.reach = (float)atof(e); if (!(gr.reach > 0)) gr.reach = 12000;
        if (f4opt::Env("F4RHI_GODRAYS_SCALE", e, sizeof e)) gr.scale = (float)atof(e); if (!(gr.scale >= 0)) gr.scale = 1;
        if (GetEnvironmentVariableA("F4RHI_GODRAYS_UNIT", e, sizeof e)) gr.unit = (float)atof(e); if (!(gr.unit > 0)) gr.unit = 0.01428f;
        gr.debug = EnvIs("F4RHI_GODRAYS_DEBUG", "1");
        gr.pack = GodraysSwitch("F4RHI_GODRAYS_PACK", gr.pack); gr.warm = GodraysSwitch("F4RHI_GODRAYS_WARM", gr.warm); gr.dark = GodraysSwitch("F4RHI_GODRAYS_DARK", gr.dark); gr.compute = EnvIs("F4RHI_GODRAYS_CS", "1") || (!EnvIs("F4RHI_GODRAYS_CS", "0") && !CardIsNvidia());
        { const bool old = EnvIs("F4RHI_GODRAYS_OLD", "1"); if (!old && EnvIs("F4RHI_GODRAYS_STRIDE", "4")) { gr.stride = 4; gr.pack = true; } gr.opaque = !old && EnvIs("F4RHI_GODRAYS_OPAQUE", "1");
          Log("sun shafts: one pixel in %u traced (F4RHI_GODRAYS_STRIDE=%u); cut-out surfaces %s (F4RHI_GODRAYS_OPAQUE=%d)", gr.stride * gr.stride, gr.stride, gr.opaque ? "stop the rays like solid ones" : "tested against their texture", (int)gr.opaque); }
        Log("sun shafts: on (F4RHI_GODRAYS=1): %u samples a ray on a quarter of the pixels, rays %.0f units long, %.5f m a unit, intensity x%.2f%s", gr.steps, gr.reach, gr.unit, gr.scale, gr.debug ? ", debug view (the lit share)" : "");
        Log("sun shafts: traced by a %s shader (F4RHI_GODRAYS_CS=%d), %s (F4RHI_GODRAYS_PACK=%d); pipeline and apply shader made %s (F4RHI_GODRAYS_WARM=%d); frames without light %s (F4RHI_GODRAYS_DARK=%d)",
            gr.compute ? "compute" : "pixel", (int)gr.compute, gr.pack ? "packed into a rectangle of half the width and height" : "on every second pixel of every second row of the full rectangle", (int)gr.pack,
            gr.warm ? "on threads of their own, ahead of the first frame with shafts" : "on the main thread in the first frame with shafts", (int)gr.warm, gr.dark ? "skipped" : "drawn", (int)gr.dark);
    }
    return on;
}

// The apply pass: the traced share, averaged over the 4 x 4 traced pixels around this one whose depth is like its own, and
// the light scattered from it. Direct3D 11 (ps_5_0), compiled from this text at run time.
static std::string GodraysApplyText(bool pack)
{
    std::string apply =
        "Texture2D<float4> traced : register(t0); Texture2D<float> depthTex : register(t1); Texture2D<float4> before : register(t2);\n"
        "cbuffer c : register(b0) { row_major float4x4 clipToWorld; float4 intensity; float4 air; float4 fwd; float4 back; float4 toSun; float4 misc; float4 air0; float4 air1; float4 air2; float4 fog[6]; row_major float4x4 worldToClipBefore; float4 moved; }\n";
    apply += pack && gr.stride == 4 ? "#define GODRAY_SHIFT 2\n#define GODRAY_TRACED4(c) traced.Load(int3(c, 0))\n#define GODRAY_TRACED(q) traced.Load(int3((q) >> 2, 0)).r\n#define GODRAY_TRACED3(q) traced.Load(int3((q) >> 2, 0)).rgb\n"
           : pack ? "#define GODRAY_TRACED(q) traced.Load(int3((q) >> 1, 0)).r\n#define GODRAY_TRACED3(q) traced.Load(int3((q) >> 1, 0)).rgb\n"   // packed: the traced pixel of the full-resolution pixel 2i, 2j is at i, j
                  : "#define GODRAY_TRACED(q) traced.Load(int3(q, 0)).r\n#define GODRAY_TRACED3(q) traced.Load(int3(q, 0)).rgb\n";
    apply += "#define GODRAY_DEPTH(q) depthTex.Load(int3(q, 0))\n";
    apply += kGodraysHlsli;
    apply +=
        "\nfloat3 Unproject(float2 ndc, float d) { float4 p = mul(clipToWorld, float4(ndc, d, 1)); return p.xyz / p.w; }\n"
        "float4 ps(float4 pos : SV_Position) : SV_Target { int2 p = int2(pos.xy);\n"
        "  float2 ndc = float2(pos.x / misc.x * 2 - 1, 1 - pos.y / misc.y * 2);\n"
        "  float3 eye = Unproject(ndc, 0), dir = normalize(Unproject(ndc, 1) - eye);\n"
        "  float raw = depthTex.Load(int3(p, 0)), len = toSun.w;\n"
        "  if (raw < 0.99999) len = min(len, length(Unproject(ndc, saturate((raw - misc.z) / (1 - misc.z))) - eye));\n"
        "  float3 seen; [branch] if (air0.w > 0) {\n"
        "#ifdef GODRAY_TRACED4\n seen = GodRayFilterLen(p, min(len, AirWater(air0.x + eye.z, dir.z, air0.y)));\n#else\n seen = GodRayFilter3(p);\n#endif\n"
        "  } else {\n"
        "#ifdef GODRAY_TRACED4\n seen = GodRayFilterLen(p, len);\n#else\n seen = GodRayFilter(p);\n#endif\n"
        "  } float lit = seen.x;\n"
        // F4RHI_AIR. air0: the eye's height, the haze's base and scale height, density a game unit; air1: how far the weather's fog
        // reaches, the light in shadow, how much more the sun gives, the share of the haze that the sky keeps; air2: the sun's colour (its brightest channel 1) and the glow toward the sun; fog: the weather's six rows
        "  float3 hazeLight = 0; float hazeAmount = 0;\n"
        "  if (air0.w > 0) {\n"
        "    float water = AirWater(air0.x + eye.z, dir.z, air0.y); len = min(len, water);\n"
        "    float all = raw < 0.99999 ? length(Unproject(ndc, saturate((raw - misc.z) / (1 - misc.z))) - eye) : 1e9; all = min(min(all, water), air1.x);\n"
        "    float deep = seen.y * seen.y * 2 * min(all, len), z0 = air0.x + eye.z;\n"
        "    if (all > len && raw < 0.99999) { float tail = 0; for (int i = 0; i < 6; ++i) tail += AirHeight(z0 + dir.z * lerp(len, all, (i + 0.5) / 6), air0.y, air0.z); deep += tail / 6 * (all - len); }\n"
        "    hazeAmount = min(1 - exp(-deep * air0.w), max(fog[2].w, 0.6));\n"
        "    float away = saturate((all - 6000) / 24000); hazeAmount *= raw >= 0.99999 ? air1.w : lerp(1, air1.w, away * (2 - away));\n"   // the sky is what the weather made it: beams cross it, but the haze does not bleach it, and what stands far off fades toward it
        "    float2 hh = saturate((z0 + dir.z * min(all, 20000)) * fog[5].xy - fog[5].zw); float hf = lerp(hh.x, hh.y, saturate(all / air1.x));\n"
        "    float far = lerp(0.6, 1, hazeAmount); float3 colour = lerp(lerp(fog[1].xyz, fog[3].xyz, far), lerp(fog[2].xyz, fog[4].xyz, far), hf);\n"
        "    float c = dot(dir, toSun.xyz), glow = min(12.5663706 * GodRayHg(0.6, c), 6) * air2.w + 1 - air2.w;\n"
        // in shadow the haze has the weather's fog colour (sky light); where the sun reaches it, mostly the sun's colour at the same brightness
        // F4RHI_AIR_WARM (fog[0].y): the sunlit part takes the hue the game's own medium has at this angle to the sun (amber toward it, white elsewhere), its brightness unchanged
        "    float3 lum = float3(0.2126, 0.7152, 0.0722), sun = air2.xyz; { float3 hue = air.rgb * (0.0596831037 * (1 + c * c)) + fwd.rgb * GodRayHg(air.w, c) + back.rgb * GodRayHg(-fwd.w, c); sun *= lerp(1, hue / max(dot(hue, lum), 1e-6), fog[0].y); }\n"
        "    colour = lerp(dot(colour, lum), colour, fog[0].x); sun *= dot(colour, lum) / max(dot(sun, lum), 1e-3);\n"
        "    hazeLight = colour * air1.y + lerp(colour, sun, 0.6) * (air1.z * seen.z * glow);\n"
        "  }\n"
        "  if (misc.w > 0) return float4(lit, lit, lit, 0) * 0.25;\n"
        "  return float4(GodRayScatter(intensity.rgb, air.rgb, fwd.rgb, back.rgb, air.w, fwd.w, dot(dir, toSun.xyz), lit, len * back.w) + hazeLight * hazeAmount, hazeAmount); }\n"
        // F4RHI_GODRAYS_KEEP: one traced pixel's average over the frames. moved: xyz from this frame's origin to the last one's, w this frame's share (0: nothing to look up).
        "float KeepAlike(float a, float b) { return saturate((0.15 - abs(a / b - 1)) / 0.1); }\n"
        "float4 keep(float4 pos : SV_Position) : SV_Target { int2 c = int2(pos.xy); float s = float(1u << (uint)GODRAY_SHIFT); float2 at = float2(c) * s + 0.5; float4 now = traced.Load(int3(c, 0)); float len = max(now.a, 1);\n"
        "  int2 top = int2(ceil(misc.xy / s)) - 1; float3 mean = 0, square = 0, wide = 0; float n = 0, like = 0, all = 0;\n"
        "  for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) { int2 q = c + int2(x, y); if (any(q < 0) || any(q > top)) continue; float4 v = traced.Load(int3(q, 0)); float g = GodRayWindow(x) * GodRayWindow(y), k = KeepAlike(v.a, len), w = g * max(k, 0.001); mean += v.rgb * w; square += v.rgb * v.rgb * w; n += w; like += g * k; wide += v.rgb * g; all += g; }\n"
        "  mean /= n; float3 spread = sqrt(max(square / n - mean * mean, 0));\n"
        // F4RHI_GODRAYS_LONE (fog[0].w: 1 = the older way). A lamp post, a wire or a gap down the street has one traced ray, or none, in the whole neighbourhood, and which of the two
        // changes with the camera's movement within a pixel. Alone at its distance it was its own mean and its own limit: what one ray met in one frame, all sun or all shade, was
        // shown as it was, and the thing flashed. The fewer there are like it, the more it takes from what is around it and from what was here before, at whatever distance.
        "  const bool older = fog[0].w > 0; float trust = older ? 1 : saturate((like - 1.5) / 4.5); mean = lerp(wide / all, mean, trust);\n"
        "  if (moved.w <= 0) return float4(mean, now.a);\n"
        "  float2 ndc = float2(at.x / misc.x * 2 - 1, 1 - at.y / misc.y * 2); float3 eye = Unproject(ndc, 0), dir = normalize(Unproject(ndc, 1) - eye);\n"
        "  float4 h = mul(worldToClipBefore, float4(eye + dir * (len * 0.5) + moved.xyz, 1)); if (h.w <= 0) return float4(mean, now.a);\n"   // half way along the ray: the beams lie anywhere between the eye and the surface
        "  float2 u = (float2(h.x / h.w * 0.5 + 0.5, 0.5 - h.y / h.w * 0.5) * misc.xy - 0.5) / s; if (any(u < -0.5) || any(u > float2(top) + 0.5)) return float4(mean, now.a);\n"
        "  int2 b = int2(floor(u)); float2 f = u - floor(u); float3 old = 0; float have = 0;\n"
        "  for (int j = 0; j < 4; ++j) { int2 o = int2(j & 1, j >> 1), q = clamp(b + o, 0, top); float4 v = before.Load(int3(q, 0)); float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * KeepAlike(v.a, len); old += v.rgb * w; have += w; }\n"
        "  if (have < 0.05 && older) return float4(mean, now.a);\n"   // seen for the first time: the average of its neighbours
        "  [branch] if (have < 0.05) { int2 r = int2(floor(u + 0.5)); float3 any = 0; float m = 0; old = 0; have = 0;\n"   // the same thing one traced pixel further: it is still there, the ray met something else last time
        "    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) { float4 v = before.Load(int3(clamp(r + int2(i, j), 0, top), 0)); float k = KeepAlike(v.a, len); old += v.rgb * k; have += k; any += v.rgb; m += 1; }\n"
        "    if (have < 0.05) { old = lerp(any / m, mean, trust); have = 1; } }\n"
        // How far the average may be from what this one frame's neighbours met. In a frame whose few samples all pass beside a narrow beam they agree (no spread at all) that there is none:
        // with next to nothing allowed beyond the spread the average was thrown away in that frame and came back over the next 16, four or five times a second. One frame's 16 x 4 samples
        // are off by up to 0.06 (one standard deviation) of the lit share: three of those are let through.
        "  old /= have; float3 band = 1.25 * spread + (older ? 0.004 : float3(0.2, 0.05, 0.2)); old = lerp(old, clamp(old, mean - band, mean + band), trust); return float4(lerp(old, now.rgb, moved.w), now.a); }\n";
    return apply;
}
static void GodraysTraceDesc(D3D12_GRAPHICS_PIPELINE_STATE_DESC& p, ID3D12RootSignature* root)
{
    p.pRootSignature = root; p.VS = { kRayViewVs, sizeof kRayViewVs }; p.PS = { kGodraysPs, sizeof kGodraysPs };
    p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; p.SampleMask = ~0u;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; p.NumRenderTargets = 1; p.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; p.SampleDesc.Count = 1;
}
// The cheap rest, on the main thread: the target's descriptor heap and the Direct3D 11 objects of the apply pass.
// The compute shader's root signature: the scene's five parameters (RayViewReady), and u0 in the table.
static HRESULT GodraysRoot(ID3D12Device* device, ComPtr<ID3D12RootSignature>& out)
{
    D3D12_DESCRIPTOR_RANGE range[3] = {}; D3D12_ROOT_PARAMETER param[5] = {}; ComPtr<ID3DBlob> sig, err; HRESULT hr;
    param[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; param[1].Descriptor.ShaderRegister = 1;
    param[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; param[2].Constants.Num32BitValues = 32;
    CutoutRoot(range, &param[0], &param[3]);
    range[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; range[2].NumDescriptors = 1; range[2].OffsetInDescriptorsFromTableStart = 4; param[0].DescriptorTable.NumDescriptorRanges = 3;
    D3D12_ROOT_SIGNATURE_DESC rs = {}; rs.NumParameters = 5; rs.pParameters = param;
    if (FAILED(hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) return hr;
    return device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&out));
}
// The trace's pipeline state; `root`: the scene's root signature, for the pixel shader. A compute pipeline that cannot be made: no shafts.
static HRESULT GodraysTracePso(ID3D12Device* device, ID3D12RootSignature* root, ComPtr<ID3D12PipelineState>& out)
{
    if (gr.compute) {
        HRESULT hr = GodraysRoot(device, gr.csRoot);
        if (SUCCEEDED(hr)) { D3D12_COMPUTE_PIPELINE_STATE_DESC p = {}; p.pRootSignature = gr.csRoot.Get(); p.CS = { kGodraysCs, sizeof kGodraysCs }; hr = device->CreateComputePipelineState(&p, IID_PPV_ARGS(&out)); }
        return hr;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {}; GodraysTraceDesc(p, root); return device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&out));
}
static HRESULT GodraysObjects(ID3DBlob* ps, ID3DBlob* keep, int* step)
{
    HRESULT hr;
    *step = 3; D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.NumDescriptors = 1; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; if (FAILED(hr = g.device12->CreateDescriptorHeap(&h, IID_PPV_ARGS(&gr.rtvHeap)))) return hr;
    *step = 5; if (FAILED(hr = g.device11->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &gr.psApply))) return hr;
    if (keep && FAILED(g.device11->CreatePixelShader(keep->GetBufferPointer(), keep->GetBufferSize(), nullptr, &gr.psKeep))) gr.psKeep.Reset();   // (without it the haze is as traced)
    *step = 6; D3D11_BLEND_DESC bl = {}; bl.RenderTarget[0].BlendEnable = TRUE; bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;   // alpha: how much of the scene the haze hides (0 without F4RHI_AIR: the light is added)
               bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
               bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
               bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;   // the scene's alpha is left as it is
               if (FAILED(hr = g.device11->CreateBlendState(&bl, &gr.add))) return hr;
    *step = 7; D3D11_BUFFER_DESC cd = {}; cd.ByteWidth = 384; cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(hr = g.device11->CreateBuffer(&cd, nullptr, &gr.cb))) return hr;
    return S_OK;
}
// F4RHI_GODRAYS_WARM: starts what can be started. Called on every stage 1 (the game calls it every frame, shafts or not),
// so the apply shader is being compiled from the first frame the game draws, and the pipeline state from the first frame
// after the ray tracing scene's root signature exists (RayViewReady: made by whichever ray-traced pass runs first).
// D3DCompile needs no device; ID3D12Device is free-threaded. Each thread writes its results and then its state.
static void GodraysWarm()
{
    if (!gr.warm || gr.tried) return;
    if (gr.applyState.load() == 0) {
        gr.applyState.store(1);
        std::thread([] {
            const double t0 = NowMs(); const std::string text = GodraysApplyText(gr.pack);
            gr.applyHr = D3DCompile(text.data(), text.size(), "sunshafts", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &gr.applyBlob, &gr.applyErr);
            { ComPtr<ID3DBlob> err; const HRESULT kr = D3DCompile(text.data(), text.size(), "sunshafts", nullptr, nullptr, "keep", "ps_5_0", 0, 0, &gr.keepBlob, &err); if (FAILED(kr)) Log("sun shafts: the pass that keeps earlier frames -> 0x%08lx %s", kr, err ? (const char*)err->GetBufferPointer() : ""); }
            gr.applyMs = NowMs() - t0; gr.applyState.store(SUCCEEDED(gr.applyHr) && gr.applyBlob ? 2 : 3);
        }).detach();
    }
    if (gr.psoState.load() == 0 && scene.tried && scene.ok && scene.root && g.device12) {
        gr.psoState.store(1);
        ComPtr<ID3D12RootSignature> root = scene.root; ComPtr<ID3D12Device> device = g.device12;   // both held by the thread while it works
        std::thread([root, device] {
            const double t0 = NowMs(); gr.psoHr = GodraysTracePso(device.Get(), root.Get(), gr.psoMade);
            gr.psoMs = NowMs() - t0; gr.psoState.store(SUCCEEDED(gr.psoHr) && gr.psoMade ? 2 : 3);
        }).detach();
    }
}

static float WorldWaterLevel()   // TES::pWorldSpace->fLODWaterHeight (src\f4staging\f4blk_1400f0000_a_o2.cpp); 0 when it cannot be read
{
    __try {
        const char* tes = *reinterpret_cast<const char* const*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + 0x5aa4288);
        const char* world = tes ? *reinterpret_cast<const char* const*>(tes + 0xd8) : nullptr; const float z = world ? *reinterpret_cast<const float*>(world + 0x1a8) : 0;
        return z > -200000 && z < 200000 ? z : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
extern "C" __declspec(dllexport) int __cdecl F4RHI_SunGodrays(int stage, void* a, void* b)
{
    if (stage == 1) N11_GpuProfStage("post");   // [gpu4k] F4RHI_GPUPROF: the scene is drawn, the image-space effects follow (nothing unless that switch is on)
    if (stage == 1) FogLightApply(a, b);      // the fog of a room, in the light that reaches it (rt\rt_fog_game.inl): before the picture is kept for the reflections
    if (stage == 1) ReflectKeepScene(a, b);   // ray-traced reflections (rt\rt_reflect_game.inl): this is the one call the game makes after the scene is lit and before the interface
    if (!Bridged() || dv.failed || !GodraysOn()) return 0;
    if (stage == 0) {
        if (!a || !scene.ok) return 0;
        RayViewArgs ray = {}; ray.fromGame = true; ray.depthMin = GameDepthMin(); ray.bias = 1.0f;
        CameraRead cam = {}; CameraPick pick = {};
        if (!ReadCameraCache(&cam, &pick) || !ClipToWorld(cam.viewProj, cam.viewDir, ray.clipToWorld, nullptr) || !ReadSun(ray.toSun)) return 0;
        memcpy(ray.posAdjust, cam.posAdjust, sizeof ray.posAdjust);
        memcpy(gr.p, a, sizeof gr.p); gr.ray = ray; gr.paramsAt = g_presentIndex + 1;
        for (int i = 0; i < kGodrayParams; ++i) { const float v = gr.p[i], low = i == 13 || i == 14 ? -1.0f : 0.0f; if (!(v >= low) || v > 1e6f) { gr.paramsAt = 0; return 0; } }   // not numbers a medium or a light can have
        return 1;
    }
    if (stage != 1) return 0;
    GodraysWarm();
    const float waterLevel = g_air > 0 ? WorldWaterLevel() : 0;
    const bool air = g_air > 0 && g_airFogAt && g_presentIndex + 1 - g_airFogAt <= 1;   // F4RHI_AIR: outdoors (FogConstants keeps the weather's rows there only), shafts due or not
    if (air && a && b && gr.paramsAt != g_presentIndex + 1 && scene.ok) {   // no shafts this frame (overcast, night): the haze is drawn all the same
        RayViewArgs ray = {}; ray.fromGame = true; ray.depthMin = GameDepthMin(); ray.bias = 1.0f; CameraRead cam = {}; CameraPick pick = {};
        if (!ReadCameraCache(&cam, &pick) || !ClipToWorld(cam.viewProj, cam.viewDir, ray.clipToWorld, nullptr) || !ReadSun(ray.toSun)) return 0;
        memcpy(ray.posAdjust, cam.posAdjust, sizeof ray.posAdjust); memset(gr.p, 0, sizeof gr.p); gr.ray = ray; gr.paramsAt = g_presentIndex + 1;
    }
    if (gr.paramsAt != g_presentIndex + 1 || !a || !b) return 0;
    gr.paramsAt = 0;
    if (classic::NoHaze()) return 0;   // the classic mode: no haze between the camera and the player
    const float* m = gr.p + 4;   // air 0-2, forward 3-5, backward 6-8, the two phase numbers 9, 10
    const float lightScale = gr.p[3] * gr.scale;
    if (gr.dark && !gr.debug && !air && !(gr.p[0] * lightScale > 0 || gr.p[1] * lightScale > 0 || gr.p[2] * lightScale > 0)) return 0;   // the apply pass would add zero
    hitch::Scope hsPass(hitch::kRtPass);   // hitch: this call was in no bucket (it showed as the game's own time)
    const double tCall = NowMs(); double tMade = 0, tTextures = 0, tTrace = 0;   // where a long call went (logged below)
    const game::RendererData* rd = static_cast<const game::RendererData*>(a);
    const UINT* rtIds = reinterpret_cast<const UINT*>(static_cast<const char*>(b) + game::kRenderTargetIds);
    const UINT* dsIds = reinterpret_cast<const UINT*>(static_cast<const char*>(b) + game::kDepthStencilTargetIds);
    const UINT ds = dsIds[game::DS_MAIN], main = rtIds[game::RT_MAIN];   // the targets NVGodrays::ApplyLighting takes: FUN_141d33110(1) and FUN_141d33130(1)
    if (!(ds < 13 && main < 101 && rd->depthStencilTargets[ds].texture && rd->renderTargets[main].rtView && rd->renderTargets[main].texture)) return 0;
    ID3D11Texture2D* depth = rd->depthStencilTargets[ds].texture;
    if (!DepthViewPrepare(depth, rd->renderTargets[main].texture, true)) return 0;
    const double tPrepared = NowMs();
    HRESULT hr = S_OK; int step = 0;
    if (!gr.tried && gr.warm) {
        // Made on threads of their own (GodraysWarm). Until both are done this frame has no shafts: nothing here waits.
        if (!RayViewReady()) { gr.tried = true; Log("sun shafts: pipeline -> 0x%08lx (step 1): no ray tracing scene", (unsigned long)E_FAIL); return 0; }
        GodraysWarm();   // (the scene's root signature may have been made by the line above)
        const int sa = gr.applyState.load(), sp = gr.psoState.load();
        if (sa < 2 || sp < 2) { ++gr.waited; return 0; }
        gr.tried = true;
        if (sp != 2) { hr = gr.psoHr; step = 2; } else if (sa != 2) { hr = FAILED(gr.applyHr) ? gr.applyHr : E_FAIL; step = 4; }
        else { gr.pso = gr.psoMade; if (SUCCEEDED(hr = GodraysObjects(gr.applyBlob.Get(), gr.keepBlob.Get(), &step))) gr.ok = true; }
        tMade = NowMs() - tPrepared;
        Log("sun shafts: pipeline -> 0x%08lx (step %d) %s; made on threads of their own: trace pipeline %.1f ms, apply shader %.1f ms; %ld frames went without shafts meanwhile; the rest on this thread %.2f ms",
            hr, step, gr.applyErr ? (const char*)gr.applyErr->GetBufferPointer() : "", gr.psoMs, gr.applyMs, gr.waited, tMade);
        gr.psoMade.Reset(); gr.applyBlob.Reset(); gr.applyErr.Reset(); gr.keepBlob.Reset();
    }
    if (!gr.tried) {
        gr.tried = true; ComPtr<ID3DBlob> ps, err; double tPso = 0, tCompile = 0;
        const std::string apply = GodraysApplyText(gr.pack);
        do {
            step = 1; if (!RayViewReady()) { hr = E_FAIL; break; }
            step = 2; { const double t0 = NowMs(); hr = GodraysTracePso(g.device12.Get(), scene.root.Get(), gr.pso); tPso = NowMs() - t0; } if (FAILED(hr)) break;
            step = 4; { const double t0 = NowMs(); hr = D3DCompile(apply.data(), apply.size(), "sunshafts", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err); tCompile = NowMs() - t0; } if (FAILED(hr)) break;
            { ComPtr<ID3DBlob> keep; D3DCompile(apply.data(), apply.size(), "sunshafts", nullptr, nullptr, "keep", "ps_5_0", 0, 0, &keep, nullptr); if (FAILED(hr = GodraysObjects(ps.Get(), keep.Get(), &step))) break; }
            gr.ok = true;
        } while (false);
        tMade = NowMs() - tPrepared;
        Log("sun shafts: pipeline -> 0x%08lx (step %d) %s; made on the main thread in %.1f ms: trace pipeline %.1f, apply shader %.1f", hr, step, err ? (const char*)err->GetBufferPointer() : "", tMade, tPso, tCompile);
    }
    if (!gr.ok) return 0;
    if (gr.width != dv.width || gr.height != dv.height) {
        const double t0 = NowMs();
        if (!gr.warm || gr.lit12) WaitForD3D12(dv.lastSubmitted);   // a list of ours may still be drawing into the old target; with none there is nothing to wait for
        gr.lit11.Reset(); gr.lit12.Reset(); gr.litSrv.Reset(); gr.depthSrv.Reset();
        D3D11_TEXTURE2D_DESC s = {}; s.Width = gr.pack ? (dv.width + gr.stride - 1) / gr.stride : dv.width; s.Height = gr.pack ? (dv.height + gr.stride - 1) / gr.stride : dv.height; s.MipLevels = 1; s.ArraySize = 1; s.SampleDesc.Count = 1; s.Usage = D3D11_USAGE_DEFAULT;
        s.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE; s.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; s.BindFlags = (gr.compute ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_RENDER_TARGET) | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(hr = ShareAs(s, gr.lit11, gr.lit12)) || FAILED(hr = g.device11->CreateShaderResourceView(gr.lit11.Get(), nullptr, &gr.litSrv)) ||
            FAILED(hr = g.device11->CreateShaderResourceView(dv.depth11.Get(), nullptr, &gr.depthSrv))) { Log("sun shafts: textures -> 0x%08lx", hr); gr.ok = false; return 0; }
        if (gr.compute) { D3D12_CPU_DESCRIPTOR_HANDLE at = dv.srvHeap->GetCPUDescriptorHandleForHeapStart(); at.ptr += (SIZE_T)g.device12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) * 4; g.device12->CreateUnorderedAccessView(gr.lit12.Get(), nullptr, nullptr, at); }
        else g.device12->CreateRenderTargetView(gr.lit12.Get(), nullptr, gr.rtvHeap->GetCPUDescriptorHandleForHeapStart());
        gr.width = dv.width; gr.height = dv.height; tTextures = NowMs() - t0;
    }
    static struct { float height, base, drift[2], sigma, far_, shade, glow, sun, sky, hue, warm; } haze;
    if (air) {
        static UINT64 readAt = 0; static float tune[8] = {}; if (!readAt || g_presentIndex - readAt >= 30) { readAt = g_presentIndex;
            const char* const name[8] = { "F4RHI_AIR_HEIGHT", "F4RHI_AIR_SUN", "F4RHI_AIR_SHADE", "F4RHI_AIR_GLOW", "F4RHI_AIR_WIND", "F4RHI_AIR_LEAST", "F4RHI_AIR_SKY", "F4RHI_AIR_WARM" }; const float usual[8] = { 3000, 1.7f, 0.15f, 0.4f, 40, 0.6f, 0.4f, 0 };
            for (int i = 0; i < 8; ++i) { char e[32]; tune[i] = f4opt::Env(name[i], e, sizeof e) ? (float)atof(e) : usual[i]; } }
        const double s = fmod(NowMs() * 0.001 * tune[4], 2600.0 * 4096); haze.height = tune[0] > 1 ? tune[0] : 1; haze.base = waterLevel; haze.shade = tune[2]; haze.glow = tune[3]; haze.sun = GetEnvironmentVariableA("F4RHI_AIR_SUN", nullptr, 0) ? tune[1] : tune[1] / (g_air >= 1 ? 1.0f : g_air > 0.4f ? g_air : 0.4f);   /* less haze, the same beams: under 1 the sun gives it as much more as there is less of it */ haze.sky = tune[6]; haze.warm = tune[7] > 0 ? (tune[7] < 1 ? tune[7] : 1) : 0;
        haze.drift[0] = (float)s; haze.drift[1] = (float)(s * 0.35); {   // thickness: what the weather's own fog hides at 10,000 units, spread evenly (its curve rises steeply near the eye and is flat beyond)
            const float at = 10000 * g_airFog[0] - g_airFog[2]; float hides = at > 0 ? powf(at, g_airFog[7]) : 0; if (!(hides >= 0)) hides = 0; { const float own = (hides - 0.35f) / 0.4f; haze.hue = 0.15f + 0.85f * (own < 0 ? 0 : own > 1 ? 1 : own); }   // a clear day's fog colour is the blue of the sky: near haze is grey (the original game's street haze: red 112, green 116, blue 119). Weather with a fog of its own keeps its colour
            if (hides < tune[5]) hides = tune[5]; if (hides > 0.95f) hides = 0.95f;   // never less than F4RHI_AIR_LEAST: a clear day's own fog is nothing over the length of a street, and beams need air to show in
            haze.sigma = gr.ray.posAdjust[2] < waterLevel ? 0 : g_air * -logf(1 - hides) / 10000; haze.far_ = 60000;   // (under water: the game's own fog alone)
        }
        static UINT64 said = 0; if (!said || g_presentIndex - said >= 600) { said = g_presentIndex; const float* f = g_airFog;
            Log("outdoor haze: water level %.0f; weather's fog reaches %.0f units (offset %.3f, power %.2f, limit %.2f); near low %.3f %.3f %.3f, near high %.3f %.3f %.3f, far low %.3f %.3f %.3f, far high %.3f %.3f %.3f; high part x%.2f, heights %.6f %.6f %.3f %.3f; shafts' light %.2f %.2f %.2f",
                haze.base, 1 / f[0], f[2], f[7], f[11], f[4], f[5], f[6], f[8], f[9], f[10], f[12], f[13], f[14], f[16], f[17], f[18], f[15], f[20], f[21], f[22], f[23], gr.p[0], gr.p[1], gr.p[2]); }
    }
    const bool dull = air && !((gr.p[0] > 0 || gr.p[1] > 0 || gr.p[2] > 0) && gr.p[3] > 0);   // night, or a sky the game gives no shafts: the haze has the weather's own light and no ray is traced
    const bool buildsScene = scene.builtForPresent != g_presentIndex + 1;   // no pass before this one built the ray tracing scene this frame: TracePass does, and its time is in this call
    const double t0 = NowMs();
    {
        float c[32] = {}; memcpy(c, gr.ray.clipToWorld, 64);
        if (air) { memcpy(&c[24], gr.ray.posAdjust, 12); c[27] = haze.height; c[28] = haze.drift[0]; c[29] = haze.drift[1]; c[30] = haze.base; c[31] = haze.sigma; }
        static UINT64 askedAt = 0; static bool jitter = true, edges = true; if (!askedAt || g_presentIndex - askedAt >= 30) { askedAt = g_presentIndex; jitter = !EnvIs("F4RHI_GODRAYS_JITTER", "0"); edges = !EnvIs("F4RHI_GODRAYS_EDGES", "0"); char e[16]; if (GetEnvironmentVariableA("F4RHI_GODRAYS_STEPS", e, sizeof e) && atoi(e) > 0 && atoi(e) <= 64) gr.steps = (UINT)atoi(e); else gr.steps = jitter && gr.pack && gr.psKeep && !(GetEnvironmentVariableA("F4RHI_GODRAYS_KEEP", e, sizeof e) && atoi(e) < 2) ? 4 : 8; }   // four are enough where 16 frames are averaged: 4 looked like 8 under the highway, 3 and 2 did not (docs\port\water.md)
        const UINT size = (RenderW() & 0xffff) | (RenderH() << 16), stepsWord = gr.steps | (gr.pack ? 0x10000u : 0u) | (gr.pack && gr.stride == 4 ? 0x20000u : 0u) | (gr.opaque ? 0x80000u : 0u) | (dull ? 0x100000u : 0u) | (edges ? 0x200000u : 0u) | (jitter ? ((UINT)(g_presentIndex * 159) & 255) << 24 : 0u);   // (159 of 256: the golden ratio)
        memcpy(&c[16], &size, 4); memcpy(&c[17], &stepsWord, 4); c[18] = gr.reach;
        c[19] = (m[0] + m[1] + m[2] + m[3] + m[4] + m[5] + m[6] + m[7] + m[8]) / 3 * 0.0001f * gr.unit;   // mean extinction a game unit: weights the samples by what reaches the eye
        memcpy(&c[20], gr.ray.toSun, 12); c[23] = gr.ray.depthMin;
        const D3D12_RECT packed = { 0, 0, (LONG)((RenderW() + gr.stride - 1) / gr.stride), (LONG)((RenderH() + gr.stride - 1) / gr.stride) };   // one traced pixel for every 2 x 2 of the rendered rectangle
        const TraceCompute cs = { gr.csRoot.Get(), { ((gr.pack ? (UINT)packed.right : RenderW()) + 7) / 8, ((gr.pack ? (UINT)packed.bottom : RenderH()) + 7) / 8 } };
        if (!TracePass(depth, gr.ray, gr.pso.Get(), gr.lit12.Get(), gr.rtvHeap->GetCPUDescriptorHandleForHeapStart(), c, "god rays", gr.pack ? &packed : nullptr, 32, gr.compute ? &cs : nullptr)) return 0;
    }
    tTrace = NowMs() - t0; gr.ms += tTrace;
    {
        const float k = lightScale, s = 0.0001f;
        float v[96] = {}; memcpy(v, gr.ray.clipToWorld, 64);
        if (air) {
            v[40] = gr.ray.posAdjust[2]; v[41] = haze.base; v[42] = haze.height; v[43] = haze.sigma; v[44] = haze.far_; v[45] = dull ? 0.7f : haze.shade; v[46] = haze.sun; v[47] = haze.sky;
            const float top = gr.p[0] > gr.p[1] ? (gr.p[0] > gr.p[2] ? gr.p[0] : gr.p[2]) : (gr.p[1] > gr.p[2] ? gr.p[1] : gr.p[2]);
            for (int i = 0; i < 3; ++i) v[48 + i] = top > 0 ? gr.p[i] / top : 1.0f; v[51] = haze.glow; memcpy(&v[52], g_airFog, sizeof g_airFog); v[52] = haze.hue; v[53] = haze.warm; v[55] = 0;   // (the shader has no use for the fog's reach)
        }
        v[16] = gr.p[0] * k; v[17] = gr.p[1] * k; v[18] = gr.p[2] * k; v[19] = 0;
        v[20] = m[0] * s; v[21] = m[1] * s; v[22] = m[2] * s; v[23] = m[9] > 0.999f ? 0.999f : m[9];
        v[24] = m[3] * s; v[25] = m[4] * s; v[26] = m[5] * s; v[27] = m[10] > 0.999f ? 0.999f : m[10];
        v[28] = m[6] * s; v[29] = m[7] * s; v[30] = m[8] * s; v[31] = gr.unit;
        memcpy(&v[32], gr.ray.toSun, 12); v[35] = gr.reach;
        v[36] = (float)RenderW(); v[37] = (float)RenderH(); v[38] = gr.ray.depthMin; v[39] = gr.debug ? 1.0f : 0.0f;
        { static bool lone = true; static UINT64 loneAt = 0; if (!loneAt || g_presentIndex - loneAt >= 30) { loneAt = g_presentIndex; lone = !EnvIs("F4RHI_GODRAYS_LONE", "0"); } v[55] = lone ? 0.0f : 1.0f; }   // F4RHI_GODRAYS_LONE (on unless 0, live)
        ID3D11DeviceContext* c = dv.deferred.Get(); D3D11_VIEWPORT vp = { 0, 0, (float)RenderW(), (float)RenderH(), 0, 1 };
        SunGodrays::Keep& kp = gr.keep; bool keeping = false; static int frames = 16; static UINT64 keepReadAt = 0;
        if (!keepReadAt || g_presentIndex - keepReadAt >= 30) { keepReadAt = g_presentIndex; char e[16]; frames = GetEnvironmentVariableA("F4RHI_GODRAYS_KEEP", e, sizeof e) ? atoi(e) : 16; }
        if (gr.pack && gr.psKeep && frames > 1) {
            const UINT kw = (dv.width + gr.stride - 1) / gr.stride, kh = (dv.height + gr.stride - 1) / gr.stride; keeping = true;
            if (kp.w != kw || kp.h != kh) { kp = {};
                D3D11_TEXTURE2D_DESC d = {}; d.Width = kw; d.Height = kh; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                for (int i = 0; i < 2 && keeping; ++i) keeping = SUCCEEDED(g.device11->CreateTexture2D(&d, nullptr, &kp.tex[i])) && SUCCEEDED(g.device11->CreateRenderTargetView(kp.tex[i].Get(), nullptr, &kp.rtv[i])) && SUCCEEDED(g.device11->CreateShaderResourceView(kp.tex[i].Get(), nullptr, &kp.srv[i]));
                if (keeping) { kp.w = kw; kp.h = kh; } else { kp = {}; gr.psKeep.Reset(); Log("sun shafts: no textures for earlier frames"); }
            }
            if (keeping) {
                double m44[16], inv[16]; for (int i = 0; i < 16; ++i) m44[i] = gr.ray.clipToWorld[i]; const bool known = Invert4(m44, inv);
                if (known && kp.at && g_presentIndex + 1 - kp.at == 1) { memcpy(&v[76], kp.worldToClip, 64); for (int i = 0; i < 3; ++i) v[92 + i] = gr.ray.posAdjust[i] - kp.pos[i]; v[95] = 1.0f / (float)frames; }   // else: nothing to look up, this frame starts anew
                if (known) for (int i = 0; i < 16; ++i) kp.worldToClip[i] = (float)inv[i]; memcpy(kp.pos, gr.ray.posAdjust, 12); kp.at = known ? g_presentIndex + 1 : 0;
            }
        }
        ID3D11ShaderResourceView* sr[3] = { gr.litSrv.Get(), gr.depthSrv.Get(), nullptr }; const float factor[4] = { 1, 1, 1, 1 }; ID3D11Buffer* cb = gr.cb.Get();
        ID3D11RenderTargetView* target = rd->renderTargets[main].rtView;
        c->UpdateSubresource(cb, 0, nullptr, v, 0, 0);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c->PSSetConstantBuffers(0, 1, &cb);
        if (keeping) {
            D3D11_VIEWPORT packedVp = { 0, 0, (float)((RenderW() + gr.stride - 1) / gr.stride), (float)((RenderH() + gr.stride - 1) / gr.stride), 0, 1 }; ID3D11RenderTargetView* to = kp.rtv[kp.now ^ 1].Get(); sr[2] = kp.srv[kp.now].Get();
            c->OMSetRenderTargets(1, &to, nullptr); c->RSSetViewports(1, &packedVp); c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(gr.psKeep.Get(), nullptr, 0); c->PSSetShaderResources(0, 3, sr); c->Draw(3, 0);
            kp.now ^= 1; c->OMSetRenderTargets(1, &target, nullptr); sr[0] = kp.srv[kp.now].Get(); sr[2] = nullptr; c->PSSetShaderResources(0, 3, sr);
        }
        c->OMSetRenderTargets(1, &target, nullptr); c->OMSetBlendState(gr.add.Get(), factor, ~0u);
        c->RSSetViewports(1, &vp);
        c->VSSetShader(dv.vs11.Get(), nullptr, 0); c->PSSetShader(gr.psApply.Get(), nullptr, 0); c->PSSetShaderResources(0, 2, sr); c->PSSetConstantBuffers(0, 1, &cb); c->Draw(3, 0);
        ComPtr<ID3D11CommandList> cl;
        if (FAILED(c->FinishCommandList(FALSE, &cl))) return 0;
        g.context11->ExecuteCommandList(cl.Get(), TRUE);   // TRUE: the game's own state is put back
    }
    {   // a long call says where it went (the first 16 of a run): this is how the 60 ms first frame is to be read in the game
        const double tEnd = NowMs(), all = tEnd - tCall;
        if (all > 5.0 && gr.slowSaid < 16) { ++gr.slowSaid;
            Log("sun shafts: a call of %.1f ms on the game's main thread (frame %ld with shafts): depth view %.2f, pipeline and shader %.2f, textures %.2f, trace pass %.2f%s, apply pass %.2f",
                all, gr.frames, tPrepared - tCall, tMade, tTextures, tTrace, buildsScene ? " (with this frame's ray tracing scene build: no pass before this one built it)" : "", tEnd - t0 - tTrace); }
    }
    if (++gr.frames % 600 == 30) {
        Log("sun shafts: trace pass %.2f ms a frame (%ld frames); light %.3f %.3f %.3f x %.2f, air %.2f %.2f %.2f, forward %.2f %.2f %.2f (phase %.2f), backward %.2f %.2f %.2f (phase %.2f), to the sun %.3f %.3f %.3f",
            gr.ms / (gr.frames < 600 ? 30 : 600), gr.frames, gr.p[0], gr.p[1], gr.p[2], gr.p[3], m[0], m[1], m[2], m[3], m[4], m[5], m[9], m[6], m[7], m[8], m[10], gr.ray.toSun[0], gr.ray.toSun[1], gr.ray.toSun[2]);
        gr.ms = 0;
    }
    return 1;
}
