// Replacement for the pixel shaders of Fallout 4's deferred composite (family DFComposite, BSDFCompositeShader) that
// add the environment (cube map) term: every id with technique bit 0x20 outside the decal ids (0x1000).
// One source, one build per original shader; rhi/lighting/composite_variants.tsv lists the ids and their defines.
// The plain composites (0x8 and its kin, drawn first when screen reflections or wetness are on) are built as well since metal
// is told apart (DC_PLAIN, metal.hlsli), and those with the fog and without the cube map for the place on the screen (see `view` in main): apart
// from that they are as the game has them. The decals (0x1000) need no replacement: nothing in them depends on the lighting model.
//
// Same signature as the originals (SV_Position in, SV_Target0 out) and a subset of their bindings.
//
//   DF_MODEL         0 = the game's own weighting (parity build: must reproduce the original bytecode's output)
//                    1 = GGX-consistent weighting of the environment term (default), see GGX_ENV_MODEL
//   DC_TEXCOORD      the original declares a second, unused input (TEXCOORD0)                         (bit 0x1)
//   DC_FOG           distance / height fog; material ids 2 and 3 are written as zero                 (bit 0x40)
//   DC_SSS           skin (material id 5): screen-space blur of the scene colour t10                  (0x100)
//   DC_AO            multiply by the ambient-occlusion target t9                                      (0x200)
//   DC_SSR           scene colour comes from t10; screen-space reflections t14 replace the cube map
//                    where they hit                                                                    (0x800)
//   DC_NO_ALBEDO     albedo 0.5, alpha 0.5                                                             (0x4000)
//   DC_EXTRA         second pair of light targets t11 (diffuse) and t12 (specular), the tiled lights  (0x10000)
//   DC_ALPHA_ONE     alpha 1                                                                           (0x100000)
//   DC_PLAIN         no environment term                                                               (without 0x20)
//   DC_FOG_ONLY      the fog's colour, and its amount as alpha (blended over the picture)               (0x40 without 0x8 and 0x20)
//   DC_NO_MATERIAL   material ids 2 and 3 get the fog as well                                           (0x8000)
//   DC_WET           skin (material id 5): only albedo times diffuse light, the rest comes with DC_SSS  (0x80)
//
// What the game computes (DF_MODEL 0), per pixel:
//   colour = albedo * 3 * diffuse + specular + emissive                       (or the scene colour t10)
//          + cube(R, mip) * [3 * strength * min(1, sqrt(sat(gloss - 0.3))) * envScale] * 3 * diffuse
// The cube map is weighted by material constants only (no Fresnel, no view angle) and multiplied by the diffuse
// light the pixel received: the cube acts as the colour of the surroundings, lit like the pixel itself.
//
// GGX_ENV_MODEL (DF_MODEL 1 only):
//   0  the game's weight, unchanged
//   1  (default) weight = min(envScale, GGX_ENV_SCALE_MAX) * E(n.v): the share of the light the GGX specular part
//      reflects toward the eye at this angle, the same E the light and ambient passes use. Never above the scale.
//   2  the game's weight times E(n.v) / Eavg: the game's brightness averaged over view angles, GGX's angular shape
// GGX_ENV_UNCOUPLE (default 1): the GGX light passes already scaled the diffuse light by (1 - E(n.v)) (what the
//   specular part leaves). The environment term uses the diffuse light only as a measure of how much light reaches
//   the pixel, so that factor is divided out again, with a floor of 0.25 on (1 - E) against the noise of an
//   11-bit float target at grazing angles. Without this the reflection fades exactly where Fresnel is strongest.
#ifndef DF_MODEL
#define DF_MODEL 1
#endif
#ifndef GGX_ENV_MODEL
#define GGX_ENV_MODEL 1
#endif
#ifndef GGX_ENV_SCALE_MAX
#define GGX_ENV_SCALE_MAX 1.0
#endif
#ifndef GGX_ENV_UNCOUPLE
#define GGX_ENV_UNCOUPLE 1
#endif

#include "ggx_brdf.hlsl"
#include "metal.hlsli"
#if DF_MODEL != 0
cbuffer Tuning : register(b11) { float4 tuning[3]; }   // the module's own (N11_SetTuning): [1] metal.hlsli's knobs, [2].x 1: show how much metal every pixel is (tests), y 1: the game is 1.11.240, zw: the whole view over the part of it that is drawn, 0: all of it
#endif

#if defined(DC_FOG_ONLY)
#define DC_FOG 1
#define DC_PLAIN 1
#endif
#if defined(DC_SSR) || defined(DC_SSS)
#define DC_SCENE 1              // the lit colour comes from t10
#endif
#if !defined(DC_SCENE) || defined(DC_SSS)
#define DC_LIGHT_SUM 1          // reads specular t4 and emissive t6
#endif

// DF_AE: the constants as 1.11.240 lays them out (found by Afterglow, https://github.com/local-ai-demon/afterglow; MIT, LICENSE-f4rhi.md)
#if defined(DF_AE)
cbuffer PerGeometry : register(b2) { float4 c2[6]; }
#elif defined(DC_FOG)
cbuffer PerGeometry : register(b2) { float4 c2[3]; }
#else
cbuffer PerGeometry : register(b2) { float4 c2[1]; }
#endif
#if defined(DC_FOG)
cbuffer PerFrame : register(b12) { float4 c12[47]; }
#else
cbuffer PerFrame : register(b12) { float4 c12[31]; }
#endif
#if defined(DC_SSR)
cbuffer PerTechnique : register(b0) { float4 c0[3]; }
#elif defined(DC_SSS)
cbuffer PerTechnique : register(b0) { float4 c0[1]; }
#endif

#if (!defined(DC_SCENE) || DF_MODEL != 0) && !defined(DC_NO_ALBEDO)   // (the game binds it for every composite, whether its shader reads it or not)
#define DC_ALBEDO 1
Texture2D<float4> tAlbedo : register(t0);        // RT 26
SamplerState s0 : register(s0);
#endif
#if DF_MODEL != 0 && defined(DC_ALBEDO) && !(defined(DC_PLAIN) && defined(DC_FOG))
#define DC_METAL 1              // metal is told apart here
#endif
#if !defined(DC_PLAIN) || DF_MODEL != 0 || defined(DC_FOG)
Texture2D<float4> tNormal : register(t1);        // RT 27
Texture2D<float4> tDepth : register(t7);
SamplerState s1 : register(s1);
SamplerState s7 : register(s7);
#endif
#if !defined(DC_PLAIN)
Texture2D<float4> tEnvmap : register(t2);        // RT 29: y = (cube index + 1) / 255, z = sqrt(0.02 * envmap scale)
TextureCubeArray<float4> tCubes : register(t8);
SamplerState s2 : register(s2);
SamplerState s8 : register(s8);
#endif
Texture2D<float4> tMaterial : register(t3);      // RT 30: x gloss, y specular strength, w material id / 255
Texture2D<float4> tDiffuse : register(t5);       // RT 33: diffuse light / 3
SamplerState s3 : register(s3);
SamplerState s5 : register(s5);
#if defined(DC_LIGHT_SUM)
Texture2D<float4> tEmissive : register(t4);      // RT 31
Texture2D<float4> tSpecular : register(t6);      // RT 34
SamplerState s4 : register(s4);
SamplerState s6 : register(s6);
#endif
#if defined(DC_AO)
Texture2D<float4> tOcclusion : register(t9);
SamplerState s9 : register(s9);
#endif
#if defined(DC_SCENE)
Texture2D<float4> tScene : register(t10);
SamplerState s10 : register(s10);
#endif
#if defined(DC_EXTRA)
Texture2D<float4> tDiffuse2 : register(t11);
SamplerState s11 : register(s11);
#if defined(DC_LIGHT_SUM)
Texture2D<float4> tSpecular2 : register(t12);
SamplerState s12 : register(s12);
#endif
#endif
#if defined(DC_SSR)
Texture2D<float4> tReflection : register(t14);   // rgb colour, a hit weight
SamplerState s14 : register(s14);
#endif
#if defined(DC_SSS)
Texture2D<float4> tLinearDepth : register(t15);
SamplerState s15 : register(s15);
#endif

bool IsMaterial(float w, float id) { return abs(w * 255.0 - id) < 0.25; }

#if DF_MODEL != 0
// How much more of the light a pixel reflects as metal than as what the lights took it for (reflectance 0.2 x strength): the ratio of the two lobes' albedos at this angle, 1 at the grazing end.
float MetalReflects(MetalPixel metal, float4 material, float NV)
{
    GgxMaterial m = GgxMaterialFromGame(GameSpecularExponent(material.x), material.y);
    m.f0 = lerp(m.f0, max(metal.f0, m.f0), metal.amount); m.f90 = GgxF90(m.f0);
    return GgxAlbedo(m, saturate(NV));
}
float3 MetalGain(MetalPixel metal, float4 material, float NV)
{
    if (metal.amount <= 0.0) return 1.0;
    float was = GgxAlbedo(GgxMaterialFromGame(GameSpecularExponent(material.x), material.y), saturate(NV));
    return min(MetalReflects(metal, material, NV) / max(was, 1e-4), max(tuning[1].w, 1.0)) * lerp(1.0, metal.tint, metal.amount);
}
#endif

#if !defined(DC_PLAIN)
// The weight of the environment colour (before "times 3 * diffuse light").
float EnvWeight(float4 material, float scale, float NV)
{
    float game = material.y * 3.0 * min(sqrt(saturate(material.x - 0.3)), 1.0) * scale;
#if DF_MODEL == 0 || GGX_ENV_MODEL == 0
    return game;
#else
    if (IsMaterial(material.w, 1.0)) return game;      // hair: RT 30 holds a direction there; the game's weight stays
    GgxMaterial m = GgxMaterialFromGame(GameSpecularExponent(material.x), material.y);
    float e = GgxAlbedo(m, saturate(NV));
#if GGX_ENV_MODEL == 2
    float w = game * e / max(GgxAlbedoAverage(m), 1e-3);
#else
    float w = min(scale, GGX_ENV_SCALE_MAX) * e;
#endif
#if GGX_ENV_UNCOUPLE
    w /= max(1.0 - e, 0.25);
#endif
    return w;
#endif
}
#if DF_MODEL != 0
float3 MetalEnvWeight(MetalPixel metal, float4 material, float scale, float NV)   // of a pixel that is metal: what it mirrors has its colour
{
    float was = GgxAlbedo(GgxMaterialFromGame(GameSpecularExponent(material.x), material.y), saturate(NV));
    float w = min(scale, GGX_ENV_SCALE_MAX) * MetalReflects(metal, material, NV) / (GGX_ENV_UNCOUPLE ? max(1.0 - was, 0.25) : 1.0);
    return w * lerp(1.0, metal.tint, metal.amount);
}
#endif
#endif

#if defined(DC_FOG)
// The game's fog, blended over `lit`. P = view-space position.
float4 FogOf(float3 lit, float3 P)   // the fog's colour and how much of it there is
{
    float height = dot(c12[14], float4(P, 1.0)) + c12[35].z;
    float distanceSquared = dot(P, P);
    float t = sqrt(distanceSquared) * c12[41].x - c12[41].z;
    float ts = saturate(t);
    float2 hh = saturate(height * c12[46].xy - c12[46].zw);
    float hf = lerp(hh.x, hh.y, ts);
    float farLimit = (0.75 < t) ? min((ts - 0.75) * 4.0 * (1.0 - c12[43].w) + c12[43].w, 1.0) : c12[43].w;
    float nearFade = (t < 0.015) ? ts * 66.666672 : 1.0;
    float amount = min(farLimit, pow(ts, c12[42].w));
    float heightScale = (1.0 - hf) + hf * c12[44].w;
    float3 low = lerp(c12[42].xyz, c12[44].xyz, amount);
    float3 high = lerp(c12[43].xyz, c12[45].xyz, amount);
    float3 colour = lerp(low, high, hf);
    float fog = heightScale * amount * nearFade;
    float sun = pow(max(dot(P * rsqrt(distanceSquared), c2[1].xyz), 0.0), c2[2].w) * c2[1].w;
    colour = lerp(colour, c2[2].xyz, sun);
    if (fog < c12[43].w)
    {
        float lum = dot(lit, 0.333333);
        colour = lerp(colour, lum, lum);
    }
    return float4(colour, fog);
}
float3 Fog(float3 lit, float3 P) { const float4 f = FogOf(lit, P); return lerp(lit, f.xyz, f.w); }
#endif

#if defined(DC_SSS)
static const float kSssOffset[10] = { -2.0, -1.28, -0.72, -0.32, -0.08, 0.08, 0.32, 0.72, 1.28, 2.0 };
static const float3 kSssWeight[5] = {
    float3(0.004717, 0.000185, 0.000051), float3(0.019283, 0.002820, 0.000842), float3(0.036390, 0.013100, 0.006437),
    float3(0.082190, 0.035861, 0.020926), float3(0.077180, 0.113491, 0.079380) };
static const float3 kSssCentre = float3(0.560479, 0.669086, 0.784728);

// Skin: the scene colour blurred along one diagonal, each tap pulled back to the centre colour by its depth difference.
float3 SkinBlur(float2 uv, float3 centre, bool firstPerson)
{
    float k = (firstPerson ? 1.0 : 0.0) * c0[0].z + 1.0;
    float d0 = tLinearDepth.SampleLevel(s15, uv, 0).x * k;
    float2 step = c0[0].x * float2(0.078125, 0.138890) / d0;
    float3 sum = 0.0;
    [unroll] for (int i = 0; i < 10; ++i)
    {
        float2 at = uv + step * kSssOffset[i];
#if defined(DF_AE) && DF_MODEL != 0
        at = min(at, rcp(c2[0].zw) - 0.5 * c2[0].xy);      // not past the part of the targets in use
#endif
        float3 tap = centre;
        if (IsMaterial(tMaterial.SampleLevel(s3, at, 0).w, 5.0))
        {
            float3 c = tScene.SampleLevel(s10, at, 0).xyz;
            float d = tLinearDepth.SampleLevel(s15, at, 0).x;
            float s = min(abs(d0 - d * k) * (c0[0].y * 0.1), 1.0);
            tap = lerp(c, centre, s);
        }
        sum += tap * kSssWeight[i < 5 ? i : 9 - i];
        if (i == 0) sum += centre * kSssCentre;
    }
    return sum;
}
#endif

float4 main(float4 svPosition : SV_Position
#if defined(DC_TEXCOORD)
            , float3 unusedTexcoord : TEXCOORD0
#endif
            ) : SV_Target
{
    float2 uv = svPosition.xy * c2[0].xy;
#if defined(DF_AE) && (defined(DC_SSR) || defined(DC_AO))
    const float2 uvInside = min(uv, c2[5].xy);   // the targets read with a filter: not past the part in use
#else
    const float2 uvInside = uv;
#endif
    float4 material = tMaterial.SampleLevel(s3, uv, 0);
    float3 diffuse = tDiffuse.SampleLevel(s5, uv, 0).xyz;
#if defined(DC_EXTRA)
    diffuse += tDiffuse2.SampleLevel(s11, uv, 0).xyz;
#endif
    diffuse *= 3.0;

#if !defined(DC_PLAIN) || DF_MODEL != 0 || defined(DC_FOG)
    // view-space position from the split depth range (first person 0..0.01, world 0.01..1)
    float depth = tDepth.SampleLevel(s7, uv, 0).x;
    bool firstPerson = depth <= 0.01;
    float4 ndc;
#if defined(DF_AE)
    ndc.x = uv.x * c2[0].z * 2.0 - 1.0;   // 1.11.240: uv is in the part of the targets in use, zw takes it back to the whole view
    ndc.y = (1.0 - uv.y * c2[0].w) * 2.0 - 1.0;
#else
#if defined(DC_PLAIN) && DF_MODEL != 0
    const float2 view = tuning[2].y > 0.0 ? uv * c2[0].zw : svPosition.xy * c2[0].xy * max(tuning[2].zw, 1.0);   // (one build for both versions: see DF_AE)
#elif DF_MODEL != 0
    // 1.10.163 takes the place on the screen from the whole target, also when only a part of it is drawn (an upscaler): every view direction, and with it the
    // part of the cube map a surface reflects and the distance the fog is given, was wrong, the more so the further right and down. (1.11.240 has this right.)
    const float2 view = svPosition.xy * c2[0].xy * max(tuning[2].zw, 1.0);
#else
    const float2 view = svPosition.xy * c2[0].xy;
#endif
    ndc.x = view.x * 2.0 - 1.0;
    ndc.y = (1.0 - view.y) * 2.0 - 1.0;
#endif
    ndc.w = 1.0;
    float4 m0, m1, m2, m3;
    if (firstPerson) { ndc.z = depth * 100.0; m0 = c12[24]; m1 = c12[25]; m2 = c12[26]; m3 = c12[27]; }
    else { ndc.z = depth * 1.01 - 0.01; m0 = c12[20]; m1 = c12[21]; m2 = c12[22]; m3 = c12[23]; }
    float3 P = float3(dot(m0, ndc), dot(m1, ndc), dot(m2, ndc)) / dot(m3, ndc);
    float NV = 1.0;
#endif

#if !defined(DC_PLAIN)
    // environment: the cube map of the pixel's reflection probe, blurrier with lower gloss and with distance
    float4 envmap = tEnvmap.SampleLevel(s2, uv, 0);
    float scale = envmap.z * envmap.z * 50.0;
    float3 env = 0.0;
#endif
#if DF_MODEL != 0
    {
        float2 e0 = tNormal.SampleLevel(s1, uv, 0).xy * 4.0 - 2.0;
        float f0 = dot(e0, e0);
        NV = dot(float3(e0 * sqrt(1.0 - f0 * 0.25), f0 * 0.5 - 1.0), normalize(-P));
    }
#endif
#if defined(DC_METAL)
    float4 albedo = tAlbedo.SampleLevel(s0, uv, 0);
    MetalPixel metal = MetalOf(albedo, material.x, material.y, tuning[1]);
    albedo.xyz *= MetalKept(metal, tuning[1]);
    if (MetalMarked(albedo.w)) albedo.w = 0.0;      // the mark has done its work: metal has no light from behind
#elif defined(DC_ALBEDO)
    float4 albedo = tAlbedo.SampleLevel(s0, uv, 0);
#endif
#if !defined(DC_PLAIN)
    if (envmap.y > 0.5 / 255.0)
    {
        float2 e = tNormal.SampleLevel(s1, uv, 0).xy * 4.0 - 2.0;
        float f = dot(e, e);
        float3 N = float3(e * sqrt(1.0 - f * 0.25), f * 0.5 - 1.0);
        float3 V = normalize(-P);
        float3 R = V - 2.0 * dot(V, N) * N;
        float3 Rw = float3(dot(c12[12].xyz, R), dot(c12[13].xyz, R), dot(c12[14].xyz, R));
        float mip = (1.0 - material.x) * 6.0 + P.z * 0.001953125;
        float slice = floor(envmap.y * 255.0 - 1.0);
        env = tCubes.SampleLevel(s8, float4(Rw, slice), mip).xyz;
        float lum = dot(env, float3(0.299, 0.587, 0.114));
        env = lerp(env, lum, c12[30].y * 0.9);
    }
#if defined(DC_SSR)
    {
        float4 hit = tReflection.Sample(s14, uvInside);
        env = lerp(env, hit.xyz * c0[1].x, min(hit.w * c0[2].z, 1.0));
    }
#endif
    float3 envWeight = EnvWeight(material, scale, NV);
#if defined(DC_METAL)
    if (metal.amount > 0.0) envWeight = MetalEnvWeight(metal, material, scale, NV);
#endif
    float3 reflection = env * envWeight * diffuse;
#endif

#if defined(DC_FOG) && !defined(DC_NO_MATERIAL)
    if (IsMaterial(material.w, 2.0) || IsMaterial(material.w, 3.0))
    {
#if defined(DC_ALPHA_ONE)
        return float4(0.0, 0.0, 0.0, 1.0);
#else
        return 0.0;
#endif
    }
#endif

    float alpha = 1.0;
#if defined(DC_LIGHT_SUM)
#if defined(DC_FOG_ONLY)
    float3 shine = 0.0;
#else
    float3 shine = tSpecular.SampleLevel(s6, uv, 0).xyz;
#endif
#if defined(DC_EXTRA) && !defined(DC_FOG_ONLY)
    shine += tSpecular2.SampleLevel(s12, uv, 0).xyz;
#endif
#if defined(DC_METAL)
    shine *= MetalGain(metal, material, NV);
#endif
    float3 added = tEmissive.Sample(s4, uv).xyz + shine;
#if defined(DC_WET)
    if (IsMaterial(material.w, 5.0)) added = 0.0;
#endif
#endif
#if defined(DC_SCENE)
    float3 lit = tScene.SampleLevel(s10, uv, 0).xyz;
#if defined(DC_SSS)
    if (IsMaterial(material.w, 5.0)) lit = added + SkinBlur(uv, lit, firstPerson);
#endif
#elif defined(DC_NO_ALBEDO)
    float3 lit = diffuse * 0.5 + added;
    alpha = 0.5;
#else
    float3 lit = diffuse * albedo.xyz + added;
    alpha = albedo.w;
#endif
#if defined(DC_ALPHA_ONE)
    alpha = 1.0;
#endif
#if !defined(DC_PLAIN)
    lit += reflection;
#endif
#if defined(DC_AO)
    lit *= tOcclusion.Sample(s9, uvInside).x;
#endif
#if defined(DC_FOG_ONLY)
    return FogOf(lit, P);
#elif defined(DC_FOG)
    lit = Fog(lit, P);
#endif
#if defined(DC_METAL)
    if (tuning[2].x > 0.0) lit = float3(metal.amount, metal.amount > 0.0 ? metal.amount * metal.tint.y : 0.02, metal.amount > 0.0 ? metal.amount * metal.tint.z : 0.05);
#endif
    return float4(lit, alpha);
}
