// HDR output: the shaders. docs\port\hdr_output.md.
// Shared by rhi\hdr\hdr_out.inl (the DLL compiles them when the game starts) and rhi\hdr\test\hdr_test.cpp.
//
// kHdrTonemap and kHdrLut take the place of three of the game's pixel shaders (HDRTonemapBlendCinematic,
// HDRTonemapBlendCinematicFade, GammaCorrectLUT), which are recognised by the hash of their bytecode. They are written
// from the arithmetic of those shaders (docs\port\hdr_output.md section 2) and bind what those bind: the same
// constant rows, textures and samplers. kHdrEncode is the pass of our own at Present.
//
// Macros (HdrMacros): HDR_PEAK = display peak over paper white; HDR_SHOULDER = the output level up to which the game's
// curve is kept; HDR_FADE = 1 for the variant with the fade row; HDR_SCENE = (paper white / interface white)^(1/2.2);
// HDR_POSITIVE = 1: nothing below 0 is written. The contrast step takes dark pixels below it; the game's R11G11B10 target
// has no sign and stores 0 there, a 16-bit float target (F4RHI_DLSS_HDR) would keep it for the blurs that follow.
// HDR_GAME_1_11 = 1: the slots of Fallout 4 1.11.240.
// HDR_PEAK and HDR_SCENE are what the shaders are compiled for; b11 z and w hold them as they are now (F4RHI_HDR_BRIGHTNESS
// changes while the game runs) and win when they are given.
#pragma once
#include <stdio.h>

static const char kHdrTonemap[] = R"f4hdr(
#if HDR_FADE
cbuffer Params : register(b2) { float4 P[6]; }
#else
cbuffer Params : register(b2) { float4 P[5]; }
#endif
// rows: 1 = exposure (x most, y least, z key value, w curve parameter E); 2 = x saturation, z contrast, w brightness;
//       3 = tint colour and amount; 4 = zw (1.11: xy) bloom texture coordinate scale; 5 = fade colour and amount
#if HDR_EXTEND
cbuffer Colour : register(b11) { float4 colour; }   // the module's own (N11_SetTuning): x = 1 + F4RHI_HDR_COLOUR / 100; 0: not given, all of it. z = peak over paper white now; 0: HDR_PEAK
#endif
#if HDR_GAME_1_11   // Fallout 4 1.11: the same arithmetic, but the picture is texture 0 and the bloom texture 1, and the bloom's scale stands in xy
#define PICTURE_S s0
#define PICTURE_T t0
#define BLOOM_S s1
#define BLOOM_T t1
#define BLOOM_SCALE P[4].xy
#else
#define PICTURE_S s1
#define PICTURE_T t1
#define BLOOM_S s0
#define BLOOM_T t0
#define BLOOM_SCALE P[4].zw
#endif
SamplerState sBloom : register(BLOOM_S); SamplerState sScene : register(PICTURE_S); SamplerState sAdapt : register(s2); SamplerState sMask : register(s3);
Texture2D<float4> tBloom : register(BLOOM_T); Texture2D<float4> tScene : register(PICTURE_T); Texture2D<float4> tAdapt : register(t2); Texture2D<float4> tMask : register(t3);

#if HDR_POSITIVE
float4 Shown(float4 v) { return float4(max(v.xyz, 0.0), v.w); }
#else
float4 Shown(float4 v) { return v; }
#endif

// the game's curve: F(2c) / F(11.2) with F(x) = (x (0.15 x + 0.05) + 0.2 E) / (x (0.15 x + 0.5) + 0.06) - E / 0.3
float3 Curve(float3 c, float E, float white)
{
    float3 x = c + c;
    float3 num = x * (c * 0.3 + 0.05) + E * 0.2;
    float3 den = x * (c * 0.3 + 0.5) + 0.060000002;
    return (num / den - E * 3.3333333) * white;
}

// saturation, tint, brightness, contrast about the adapted luminance (and the fade): the game's own, on linear values
float4 Grade(float3 tm, float adapted)
{
    float lum = dot(tm, float3(0.2125, 0.7154, 0.0721));
    float4 v = float4(tm, 0.0) - lum;
    v = P[2].x * v + lum;
    float4 tinted = lum * P[3] - v;
    v = P[3].w * tinted + v;
    v = P[2].w * v - adapted;
    v = P[2].z * v + adapted;
#if HDR_FADE
    v = P[5].w * (P[5] - v) + v;
#endif
    return v;
}

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target0
{
    float3 scene = tScene.Sample(sScene, uv).xyz;
    float mask = tMask.Sample(sMask, uv).w;
    float3 bloom = tBloom.Sample(sBloom, uv * BLOOM_SCALE).xyz;
    if (abs(mask * 255.0 - 4.0) < 0.25) return Shown(float4(scene, 1.0));   // pixels the game leaves as they are
    float adapted = tAdapt.Sample(sAdapt, uv).x;
    float exposure = P[1].z / (adapted + 0.001);
    exposure = exposure < P[1].y ? P[1].y : exposure;
    exposure = P[1].x < exposure ? P[1].x : exposure;
    float3 c = (scene + bloom) * exposure;
    float E = P[1].w;
    float white = 1.0 / ((E * 0.2 + 19.376) * 0.04085635 - E * 3.3333333);
    float3 tm = Curve(c, E, white);
#if HDR_EXTEND
    // Above the output level s the same curve, enlarged about the point where it reaches s by k = (peak - s) / (1 - s):
    // the slope at s is the game's, and the display's peak is reached where the game's curve, so enlarged, reaches 1.
    const float s = HDR_SHOULDER, k = ((colour.z > 0.0 ? max(colour.z, 1.0) : HDR_PEAK) - s) / (1.0 - s);
    float q = s / white + E * 3.3333333;
    float qa = 0.15 * (1.0 - q), qb = 0.5 * (0.1 - q), qc = 0.2 * (E - q * 0.3);
    if (qa > 1e-4) {
        float cs = 0.5 * (-qb + sqrt(max(qb * qb - 4.0 * qa * qc, 0.0))) / (2.0 * qa);
        float3 wide = s + k * (Curve(cs + (c - cs) / k, E, white) - s);
        // The game's curve flattens the channels towards each other and its picture clips at 1: a bright orange is shown
        // yellow, a bright red paler. The enlarged curve does neither, so those colours would lean to orange and deep
        // red (docs\port\hdr_output.md 3.3). So the picture the game would have shown gives the colour, and the enlarged
        // curve its luminance; F4RHI_HDR_COLOUR says how much of that is done.
        const float keep = colour.x >= 1.0 ? saturate(colour.x - 1.0) : 1.0;
        if (any(c > cs)) {
            const float3 weights = float3(0.2126, 0.7152, 0.0722);
            float4 v = Grade(c > cs ? wide : tm, adapted);
            float3 game = saturate(Grade(tm, adapted).xyz);
            float3 match = game * (dot(max(v.xyz, 0.0), weights) / max(dot(game, weights), 1e-4));
            return Shown(float4(lerp(v.xyz, match, keep), v.w));
        }
    }
#endif
    return Shown(Grade(tm, adapted));
}
)f4hdr";

static const char kHdrLut[] = R"f4hdr(
cbuffer Params : register(b2) { float4 P[2]; }   // row 1: the weights of the four tables
#if HDR_EXTEND
cbuffer Colour : register(b11) { float4 colour; }   // z = peak over paper white now, w = HDR_SCENE now; 0: as compiled
#define PEAK (colour.z > 0.0 ? max(colour.z, 1.0) : HDR_PEAK)
#define SCENE (colour.w > 0.0 ? colour.w : HDR_SCENE)
#else
#define PEAK HDR_PEAK
#define SCENE HDR_SCENE
#endif
SamplerState s0 : register(s0); SamplerState s3 : register(s3); SamplerState s4 : register(s4); SamplerState s5 : register(s5); SamplerState s6 : register(s6);
Texture2D<float4> tColour : register(t0);
Texture3D<float4> tLut0 : register(t3); Texture3D<float4> tLut1 : register(t4); Texture3D<float4> tLut2 : register(t5); Texture3D<float4> tLut3 : register(t6);
float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 c = tColour.Sample(s0, uv);
    // No channel can be shown above the display's peak. Up to 1 the game's arithmetic as it is. Above: the colour is
    // brought to "largest channel = 1", graded there, and given its level back: the tables decide the hue of a
    // highlight as they do for the brightest colours of the 8-bit picture, and the level is not clipped.
    float3 lin = min(c.xyz, PEAK);
#if HDR_POSITIVE
    lin = max(lin, 0.0);
#endif
    float level = max(max(lin.x, lin.y), max(lin.z, 1.0));
    float3 g = exp2(log2(lin / level) * 0.45454547);
    g = g * 0.9375 + 0.03125;
    float3 o = tLut1.Sample(s4, g).xyz * P[1].y;
    o = tLut0.Sample(s3, g).xyz * P[1].x + o;
    o = tLut2.Sample(s5, g).xyz * P[1].z + o;
    o = tLut3.Sample(s6, g).xyz * P[1].w + o;
    return float4(o * (exp2(log2(level) * 0.45454547) * SCENE), c.w);
}
)f4hdr";

// The pass at Present: the float back buffer (2.2-encoded values relative to interface white, not clipped at 1) into
// the swap chain's encoding. Also the debug views, and the 8-bit picture for screenshots.
static const char kHdrEncode[] = R"f4hdr(
cbuffer Args : register(b0) {
    float uiNits, peakNits, paperNits, gamut;   // gamut: 0 = BT.709 colours as they are, up to 1 = read as BT.2020
    int mode, view, srgb, uiClamp;              // mode: 1 HDR10, 2 scRGB, 3 the 8-bit picture; view: F4RHI_HDR_DEBUG; uiClamp: tBefore holds this frame's picture
};
Texture2D<float4> tBack : register(t0); Texture2D<float4> tBefore : register(t1);   // tBefore: the picture before the menus were drawn
struct V { float4 pos : SV_Position; };
V vs(uint id : SV_VertexID) { V o; float2 uv = float2((id << 1) & 2, id & 2); o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }
float3 Decode(float3 v) { v = max(v, 0.0); return srgb ? (v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4)) : pow(v, 2.2); }
float3 Pq(float3 nits)
{
    float3 p = pow(saturate(nits / 10000.0), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), 78.84375);
}
float3 Bands(float nits)   // luminance in steps: the legend is in docs\port\hdr_output.md
{
    if (nits < 0.1) return float3(0, 0, 0);          if (nits < 1) return float3(0.02, 0.02, 0.10);
    if (nits < 10) return float3(0.0, 0.05, 0.45);    if (nits < 50) return float3(0.0, 0.35, 0.55);
    if (nits < 100) return float3(0.0, 0.5, 0.15);    if (nits < paperNits) return float3(0.35, 0.6, 0.1);
    if (nits < 2 * paperNits) return float3(0.8, 0.8, 0.0);  if (nits < 1000) return float3(0.9, 0.45, 0.0);
    if (nits < 2000) return float3(0.9, 0.05, 0.0);   if (nits < 4000) return float3(0.9, 0.0, 0.7);
    return float3(1, 1, 1);
}
float4 ps(V i) : SV_Target
{
    int3 at = int3(i.pos.xy, 0);
    float3 v = tBack.Load(at).xyz;
    if (mode == 3) return float4(saturate(v), 1);   // screenshots: what an 8-bit back buffer would have held
    if (uiClamp) {
        // What the menus drew cannot lift a pixel above interface white, or above what the scene had there: an 8-bit
        // back buffer clips an additive HUD element over a bright background at white, and so does this.
        float3 was = tBefore.Load(at).xyz; v = min(v, max(was, 1.0));
        if (view == 3) { float3 d = abs(v - was); if (max(d.x, max(d.y, d.z)) < 0.002) v = 0; }   // interface only
    }
    float3 nits = Decode(v) * uiNits;                // BT.709 primaries
    float y = dot(nits, float3(0.2126, 0.7152, 0.0722));
    if (view == 1) nits = Bands(y) * 200.0;
    else if (view == 2) {                            // grey picture; over paper white orange, at the display's peak magenta
        float grey = min(y, paperNits) * 0.5; bool top = max(nits.x, max(nits.y, nits.z)) >= peakNits * 0.98;
        nits = top ? float3(1, 0, 1) * 300.0 : y > paperNits ? float3(1, 0.5, 0) * (100.0 + 200.0 * saturate((y - paperNits) / max(peakNits - paperNits, 1.0))) : grey.xxx;
    }
    else if (view == 4) nits = min(nits, uiNits);   // nothing above white: the 8-bit picture in the HDR signal
    if (mode == 2) return float4(min(nits, peakNits) / 80.0, 1);
    float3 wide = float3(dot(nits, float3(0.6274038959, 0.3292830384, 0.0433130657)), dot(nits, float3(0.0690972894, 0.9195403951, 0.0113623156)), dot(nits, float3(0.0163914389, 0.0880133079, 0.8955952532)));
    wide = lerp(wide, nits, gamut);
    return float4(Pq(min(max(wide, 0.0), peakNits)), 1);
}
)f4hdr";

// The game's three pixel shaders that are replaced: FNV-1a of the bytecode and its length (ShadersFX\Shaders011.fxp of 1.10.163).
static const struct { unsigned long long hash; size_t size; const char* name; } kHdrGameShaders[3] = {
    { 0xd017c42271805785ull, 1772, "HDRTonemapBlendCinematic" }, { 0x58afb48e5e4d13d4ull, 1848, "HDRTonemapBlendCinematicFade" }, { 0x05840cb639a564c6ull, 928, "GammaCorrectLUT" } };
// The same three in 1.11.240 (the colour tables' shader is the same one).
static const struct { unsigned long long hash; size_t size; const char* name; } kHdrGameShaders240[3] = {
    { 0x5e4cffe66ada6e18ull, 1772, "HDRTonemapBlendCinematic" }, { 0x0ebb3a08e56b6980ull, 1848, "HDRTonemapBlendCinematicFade" }, { 0x05840cb639a564c6ull, 928, "GammaCorrectLUT" } };
static unsigned long long HdrFnv(const void* p, size_t n) { unsigned long long h = 14695981039346656037ull; const unsigned char* b = static_cast<const unsigned char*>(p); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; } return h; }

struct HdrMacroText { char peak[32], shoulder[32], scene[32]; };
// Fills `m` (seven entries and the terminator) for D3DCompile. extend: the highlight extension is compiled in. game111: for Fallout 4 1.11.
#ifdef D3D_COMPILE_STANDARD_FILE_INCLUDE
inline void HdrMacros(D3D_SHADER_MACRO* m, HdrMacroText* t, double peakOverPaper, double shoulder, double sceneScale, bool fade, bool extend, bool positive, bool game111 = false)
{
    snprintf(t->peak, sizeof t->peak, "%.9f", peakOverPaper); snprintf(t->shoulder, sizeof t->shoulder, "%.9f", shoulder); snprintf(t->scene, sizeof t->scene, "%.9f", sceneScale);
    m[0] = { "HDR_PEAK", t->peak }; m[1] = { "HDR_SHOULDER", t->shoulder }; m[2] = { "HDR_SCENE", t->scene }; m[3] = { "HDR_FADE", fade ? "1" : "0" }; m[4] = { "HDR_EXTEND", extend ? "1" : "0" }; m[5] = { "HDR_POSITIVE", positive ? "1" : "0" }; m[6] = { "HDR_GAME_1_11", game111 ? "1" : "0" }; m[7] = { nullptr, nullptr };
}
#endif
