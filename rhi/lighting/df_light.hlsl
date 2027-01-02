// Replacement for the pixel shaders of Fallout 4's deferred light shader (family DFLight, BSDFLightShader):
// sun, point, spot, projected-texture and ambient passes, with or without shadow maps. One source, one build per original
// shader id; rhi/lighting/variants.tsv lists the ids and their defines.
//
// Same input and output signature as the originals (SV_Position in; SV_Target0 = diffuse light / 3, SV_Target1 =
// specular light) and a subset of their bindings (cb2, cb12, t0-t3, t7, s0-s3, s7), so a build can stand in for the
// original bytecode with no change on the game's side. The builds with shadow maps also read t4 / s4 or t5 / s5 as
// their originals do.
//
//   DF_MODEL            0 = the game's own model (parity build: must reproduce the original bytecode's output)
//                       1 = GGX (default)
//   DF_SUN              directional light: L = cb2[1].xyz, no attenuation, back-light and wrap terms, rain
//   DF_POINT            point light: position cb2[1].xyz, radius cb2[1].w, attenuation cb2[3]
//   DF_SPOT             DF_POINT plus the cone of cb2[5] / cb2[20].x                       (technique bit 0x400)
//   DF_SPECULAR         the light casts specular                                            (0x200)
//   DF_PROJECTED        projected texture t7 through cb2[11..14]                            (0x1000)
//   DF_IGNORE_ROUGHNESS Lambert diffuse, no rim (game model only; GGX ignores it)           (0x4000)
//   DF_IGNORE_RIM       no rim term (game model only)                                       (0x8000)
//   DF_AMBIENT          ambient cube cb2[6..8]; alone or together with DF_SUN               (0x20000)
//   DF_SHADOW, DF_SHADOW_FILTER, DF_CASCADES, DF_CASCADE_BLEND   shadow maps: see df_shadow.hlsl
//   DF_RT_INPUTS        1 = also read t9 (x = ray-traced visibility of this light, y = ray-traced ambient occlusion).
//                       Not a drop-in build: the caller must bind t9. See docs/port/lighting_ggx.md, "Wiring".
#ifndef DF_MODEL
#define DF_MODEL 1
#endif
#ifndef DF_RT_INPUTS
#define DF_RT_INPUTS 0
#endif

// Spread of the slopes of distant surfaces under the sun, as an addition to GGX alpha squared; 0: none.
#ifndef DF_FAR_SPREAD
#define DF_FAR_SPREAD 0.09
#endif
// Colour and contrast of distant surfaces, and how much of the ambient light they keep (1, 1, 1: as they are). They get
// no traced indirect light, so their shaded sides are filled too evenly, and their small textures are flat in colour.
#ifndef DF_FAR_SATURATION
#define DF_FAR_SATURATION 1.25
#endif
#ifndef DF_FAR_CONTRAST
#define DF_FAR_CONTRAST 1.2
#endif
#ifndef DF_FAR_AMBIENT
#define DF_FAR_AMBIENT 0.85
#endif
// The module's own constants (rhi\native, N11_SetTuning): y = F4RHI_FAR_COLOUR, in place of DF_FAR_SATURATION; 0: not given.
#if DF_MODEL != 0 && defined(DF_SUN)
#include "metal.hlsli"
cbuffer Tuning : register(b11) { float4 tuning; }
#endif
#define DF_FAR_NEAR 7000.0
#define DF_FAR_FAR 11000.0

#include "ggx_brdf.hlsl"

// DF_AE: the constants as 1.11.240 lays them out (found by Afterglow, https://github.com/local-ai-demon/afterglow; MIT, LICENSE-f4rhi.md)
#if defined(DF_SUN)
#if defined(DF_AE)
#define DF_CB2_ROWS 25
#else
#define DF_CB2_ROWS 28
#define DF_RATIO_ROW 27
#endif
#define DF_CB12_ROWS 31
#else
#define DF_CB2_ROWS 23
#define DF_RATIO_ROW 22
#if defined(DF_POINT)
#define DF_CB12_ROWS 30
#else
#define DF_CB12_ROWS 28
#endif
#endif
#if defined(DF_SUN) || defined(DF_POINT)
#define DF_LIGHT 1
#endif

cbuffer PerGeometry : register(b2) { float4 c2[DF_CB2_ROWS]; }
cbuffer PerFrame : register(b12) { float4 c12[DF_CB12_ROWS]; }

Texture2D<float4> tAlbedo : register(t0);     // RT 26
Texture2D<float4> tNormal : register(t1);     // RT 27
Texture2D<float4> tMaterial : register(t2);   // RT 30
Texture2D<float4> tDepth : register(t3);      // depth-stencil 1
#if defined(DF_SHADOW)
#include "df_shadow.hlsl"
#endif
SamplerState s0 : register(s0);
SamplerState s1 : register(s1);
SamplerState s2 : register(s2);
SamplerState s3 : register(s3);
#if defined(DF_PROJECTED)
Texture2D<float4> tProjected : register(t7);
SamplerState s7 : register(s7);
#endif
#if DF_RT_INPUTS
Texture2D<float4> tRayTraced : register(t9);
#endif

struct PsOut
{
    float4 diffuse : SV_Target0;
    float4 specular : SV_Target1;
};

float3 AmbientCube(float3 n)
{
    float4 v = float4(n, 1.0);
    float3 gammaSpace = float3(dot(c2[6], v), dot(c2[7], v), dot(c2[8], v));
#if DF_MODEL == 0
    return pow(gammaSpace, 2.2);                 // as the game: undefined for a negative value
#else
    return pow(max(gammaSpace, 0.0), 2.2);
#endif
}

#if defined(DF_AE)
PsOut main(float4 svPosition : SV_Position, float4 unusedPosition : POSITION14)
#else
PsOut main(float4 svPosition : SV_Position)
#endif
{
    PsOut o;
#if defined(DF_AE)
    float2 uv = svPosition.xy * c2[0].xy;   // the ratio is multiplied in, the plain scale follows in zw
#else
    float2 uv = svPosition.xy * c2[DF_RATIO_ROW].xy * c2[0].xy;
#endif

    // view-space position from the split depth range (first person 0..0.01, world 0.01..1)
    float depth = tDepth.SampleLevel(s3, uv, 0).x;
    float4 ndc;
#if defined(DF_AE)
    ndc.x = svPosition.x * c2[0].z * 2.0 - 1.0;
    ndc.y = (1.0 - svPosition.y * c2[0].w) * 2.0 - 1.0;
#else
    ndc.x = svPosition.x * c2[0].x * 2.0 - 1.0;
    ndc.y = (1.0 - svPosition.y * c2[0].y) * 2.0 - 1.0;
#endif
    ndc.w = 1.0;
    float4 m0, m1, m2, m3;
    if (depth <= 0.01) { ndc.z = depth * 100.0; m0 = c12[24]; m1 = c12[25]; m2 = c12[26]; m3 = c12[27]; }
    else { ndc.z = depth * 1.01 - 0.01; m0 = c12[20]; m1 = c12[21]; m2 = c12[22]; m3 = c12[23]; }
    float3 P = float3(dot(m0, ndc), dot(m1, ndc), dot(m2, ndc)) / dot(m3, ndc);

    float att = 1.0;
#if defined(DF_POINT)
    float3 toLight = c2[1].xyz - P;
    float distanceSquared = dot(toLight, toLight);
    float x = saturate(sqrt(distanceSquared) / c2[1].w);
    att = pow(1.0 - saturate(c2[3].y * pow(x, c2[3].z) + c2[3].x), 2.2);
    float3 L = toLight * rsqrt(distanceSquared);
#if defined(DF_SPOT)
    float cone = saturate(1.0 - (1.0 - saturate(dot(-L, c2[5].xyz))) / (1.0 - c2[5].w));
    att *= min(pow(cone, c2[20].x), 1.0);
#endif
#elif defined(DF_SUN)
    float3 L = c2[1].xyz;
#endif

    float4 material = tMaterial.SampleLevel(s2, uv, 0);
    float4 albedo = tAlbedo.SampleLevel(s0, uv, 0);
    float2 enc = tNormal.SampleLevel(s1, uv, 0).xy;

    float3 projected = 1.0;
#if defined(DF_PROJECTED) || (defined(DF_SHADOW) && defined(DF_POINT))
    float4 Q = float4(dot(c2[11], float4(P, 1.0)), dot(c2[12], float4(P, 1.0)), dot(c2[13], float4(P, 1.0)), dot(c2[14], float4(P, 1.0)));
#endif
#if defined(DF_PROJECTED)
    {
#if defined(DF_SHADOW) && DF_SHADOW == 1
        // a shadowed spot light: the part of the frustum the cone covers (centre cb2[20].y, half width cb2[20].z)
        float2 t = (Q.xy / Q.w - (c2[20].y - 0.5) * float2(2.0, -2.0)) / (c2[20].z + c2[20].z) * 0.5 + 0.5;
#elif defined(DF_SHADOW) && DF_SHADOW == 2
        // a shadowed hemisphere light: the paraboloid of its shadow map
        float3 h = normalize(normalize(Q.xyz / Q.w) + float3(0.0, 0.0, 1.0));
        float2 t = h.xy / h.z * 0.5 + 0.5;
#elif defined(DF_SPOT)
        float2 t = Q.xy / Q.w * 0.5 + 0.5;                       // a spot light projects through its frustum
#else
        bool back = Q.z * 0.5 + 0.5 < 0.0;                       // a point light through two paraboloid halves of one texture
        float3 q = normalize(Q.xyz / Q.w);
        float3 h = normalize(q + float3(0.0, 0.0, back ? -1.0 : 1.0));
        float2 t = h.xy / h.z * 0.5 + 0.5;
        t.y = back ? (1.0 - t.y) * 0.5 + 0.5 : t.y * 0.5;
#endif
        projected = tProjected.Sample(s7, t).xyz;
    }
#endif

#if defined(DF_POINT)
    if (att <= 0.001)
    {
        o.diffuse = 0.0;
        o.specular = 0.0;
        return o;
    }
#endif
#if defined(DF_SHADOW)
#if DF_SHADOW == 4
    att *= SunShadow(P, ndc.z);
#else
    att *= LocalShadow(P, Q);
#endif
#endif

    // normal: Lambert azimuthal equal-area, view space
    float2 e = enc * 4.0 - 2.0;
    float f = dot(e, e);
    float3 N = float3(e * sqrt(1.0 - f * 0.25), f * 0.5 - 1.0);
    float3 V = normalize(-P);
    float NV = dot(N, V);

    float gloss = material.x;
    float strength = material.y;
    bool hair = abs(material.w * 255.0 - 1.0) < 0.25;

    float3 diffuseSum = 0.0;      // times albedo in the composite
    float3 specularSum = 0.0;

#if DF_RT_INPUTS
    float4 rayTraced = tRayTraced.Load(int3(svPosition.xy, 0));
    att *= rayTraced.x;
#endif

#if defined(DF_LIGHT)
    float3 C = c2[2].xyz;
    float NL = dot(N, L);
    float nl = saturate(max(NL, 0.0));
    float exponent = GameSpecularExponent(gloss);
    float specularScale = 1.0;
#if defined(DF_SUN)
    float rain = 1.0 - saturate(c12[30].y);
    float wet = 1.0 - rain * (rain * rain) * (rain * rain);
    float rainExponentScale = 1.0 - 0.98 * wet;
    specularScale = 1.0 - 0.5 * wet;
#else
    float rainExponentScale = 1.0;
#endif

    float d = 0.0, s = 0.0;
    if (hair)
    {
        // hair keeps the game's model in every build: RT 30 holds a direction there, not gloss and strength
        VanillaHair(material.xyz, V, L, NL, albedo.w, c12[28], c12[29], d, s);
#if defined(DF_SPECULAR)
        s *= nl;
#else
        s = 0.0;
#endif
    }
    else
    {
#if DF_MODEL == 0
#if defined(DF_IGNORE_ROUGHNESS)
        d = max(NL, 0.0);
#else
        d = VanillaDiffuse(N, V, L, NL, NV, 1.0 - gloss);
#endif
#if defined(DF_SPECULAR)
        s = VanillaSpecular(N, V, L, nl, NV, exponent * rainExponentScale, exponent * rainExponentScale) * strength * 3.141593 * nl;
#endif
#else
        GgxMaterial m = GgxMaterialFromGame(exponent * rainExponentScale, strength);
#if defined(DF_SUN)
        // The distant stand-in buildings have flat roofs and walls: at the mirror angle a whole roof turns white at once. Real
        // ones are never that even, so from DF_FAR_NEAR to DF_FAR_FAR units the sun's lobe is widened by the spread of their
        // slopes (added to alpha squared, as for a normal map seen from afar). The full models end near 10,000 units.
        m.alpha = sqrt(m.alpha * m.alpha + DF_FAR_SPREAD * smoothstep(DF_FAR_NEAR, DF_FAR_FAR, length(P)));
#endif
#if defined(DF_SPECULAR)
        GgxLight(m, N, V, L, true, d, s);
#else
        GgxLight(m, N, V, L, false, d, s);
#endif
#endif
    }
#if DF_MODEL == 0
#if !defined(DF_IGNORE_ROUGHNESS) && !defined(DF_IGNORE_RIM)
    d += VanillaRim(V, L, nl, NV, 1.0 - gloss);
#endif
#else
    // GGX build: hair pixels keep the rim term of the game's model, other pixels have none
#if !defined(DF_IGNORE_ROUGHNESS) && !defined(DF_IGNORE_RIM)
    if (hair) d += VanillaRim(V, L, nl, NV, 1.0 - gloss);
#endif
#endif

    diffuseSum = C * d;
    specularSum = C * s * specularScale;
#if defined(DF_SUN)
    // the game's translucency stand-ins, kept as they are: back-light (albedo alpha) and subsurface wrap (RT 30 z)
    float k = hair ? 0.0 : material.z * 100.0;
    float behind = albedo.w;
#if DF_MODEL != 0
    if (MetalMarked(behind)) behind = 0.0;      // a mark (metal.hlsli), not light from behind
#endif
    diffuseSum += C * (albedo.xyz * behind) * saturate(-NL);
    diffuseSum += C * max(saturate((k + NL) / (k + 1.0)) - nl, 0.0) * albedo.xyz;
#endif
    diffuseSum *= projected * att;
    specularSum *= projected * att;
#endif

#if defined(DF_AMBIENT)
    {
        float3 ambientDiffuse = AmbientCube(N);
        float3 ambientSpecular;
#if DF_MODEL == 0
        float3 R = (NV + NV) * N - V;
#if defined(DF_IGNORE_ROUGHNESS)
        float edge = (1.0 - saturate(NV)) * (1.0 - saturate(NV));       // as with gloss 1
#else
        float edge = pow(1.0 - saturate(NV), 3.0 - gloss);
#endif
        ambientSpecular = AmbientCube(R) * (0.25 * edge) * (hair ? 0.0 : strength);
#else
        if (hair) ambientSpecular = 0.0;
        else
        {
            GgxMaterial m = GgxMaterialFromGame(GameSpecularExponent(gloss), strength);
            float ad, as;
            GgxAmbient(m, N, V, ad, as);
            ambientSpecular = AmbientCube(GgxAmbientDirection(m, N, V)) * as;
            ambientDiffuse *= ad;
#if DF_RT_INPUTS
            ambientSpecular *= GgxSpecularOcclusion(NV, rayTraced.y, m.alpha);
#endif
        }
#if DF_RT_INPUTS
        ambientDiffuse *= rayTraced.y;
#endif
#endif
#if DF_MODEL != 0
        ambientDiffuse *= lerp(1.0, DF_FAR_AMBIENT, smoothstep(DF_FAR_NEAR, DF_FAR_FAR, length(P)));
#endif
        diffuseSum += ambientDiffuse;
        specularSum += ambientSpecular;
    }
#endif

#if DF_MODEL != 0 && defined(DF_SUN)   // (the ambient light alone is drawn without the albedo bound)
    {   // the composite multiplies this by the albedo: the light carries the ratio of the wanted albedo to the stored one
        float farAway = smoothstep(DF_FAR_NEAR, DF_FAR_FAR, length(P));
        float3 a = max(albedo.xyz, 0.004);
        float lum = dot(a, float3(0.2126, 0.7152, 0.0722));
        float3 wanted = max(lerp(lum.xxx, a, tuning.y > 0.0 ? tuning.y : DF_FAR_SATURATION), 0.0) * pow(lum / 0.15, DF_FAR_CONTRAST - 1.0);
        diffuseSum *= lerp(1.0, min(wanted / a, 3.0), farAway);
    }
#endif
    o.diffuse = float4(diffuseSum / 3.0, 0.0);
    o.specular = float4(specularSum, 1.0);
    return o;
}
