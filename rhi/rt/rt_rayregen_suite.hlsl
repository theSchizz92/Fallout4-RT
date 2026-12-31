// What AMD's FSR Ray Regeneration reads and writes for the sun's shadows, the indirect light, the reflections beside it and the
// lamps (rt_rayregen.h, docs\port\fsr_rayregen.md). Run through rtp::Passes::Custom, so with the passes' own constants and the
// game's depth, normals and motion vectors bound. A pixel of a job's grid is the game's pixel q x RATIO (the lower corner of its
// block, as rt_gi.hlsl and rt_reflect.hlsl trace it).
//   p_a: the ratio (bits 0..3) and RRG_* below   p_b: float, metres in a scene unit (AMD's defaults are made for metres)
//   p_c: float, how much the game's own cube-map weight counts (ReflWeight's envGain)
// Metres are view depth's, the hit distances' and the camera's; radiance is taken as it is.
#include "rt_common.hlsli"
#include "rt_reflect_weight.hlsli"

#define RATIO        (p_a & 15u)
#define RRG_SRGB     0x10u    // the albedo is gamma-encoded (its texture is read without the conversion)
#define RRG_REFL     0x20u    // t_geo is the reflections' geometry on this grid: its lobe is the one the rays were drawn from, and a pixel without one gets no specular light
#define RRG_MATERIAL 0x40u    // the game's gloss and specular strength (target 30) are bound; without: rough, 4 % specular
#define RRG_ALBEDO   0x80u    // its albedo (target 26) is; without: middle grey
#define RRG_METAL    0x100u   // the reflections trace whole surfaces by their mark: those are a material of their own
#define RRG_ENV      0x200u   // the game's cube-map weights (target 29) are bound
#define RRG_GGX      0x400u   // the GGX replacement's weights
#define RRG_NOTHING  0x800u   // this signal was not traced this frame: hand over darkness (a context wants all its signals in every call)
#define RRG_NEAREST  0x1000u  // the sun's distances are the nearest occluder's already (RT_HAND_NEAREST)
static const float kAlbedoFloor = 1e-3;   // the lamps' highlights are divided by the specular albedo and multiplied by it afterwards
static const float kFar = 65504.0;        // AMD's "met nothing": the largest half float
static const float kSkyDepth = 2e5;       // the sky's depth: past the last one it filters (rt_rayregen.cpp linearDepthBounds), so behind everything. It was 0
                                          // once, which is also outside but in front of everything: outlines against the sky came back as raw single rays

float  Metres() { return asfloat(p_b); }
bool   Outside(uint2 q, out uint2 px) { px = q * RATIO; return any(px >= uint2(g_size)); }
float3 Finite(float3 c) { c = max(c, 0); return all(c < 65504.0) ? c : 0; }   // (NaN becomes 0)
float  Reach(float t) { return t >= 65000.0 ? kFar : min(max(t, 0) * Metres(), kFar); }
float  ReflLobe(float4 g) { return g.z - 2.0 * floor(g.z * 0.5); }            // rt_reflect.hlsl PackGeo: the lobe's alpha
bool   Hair(float4 m) { return abs(m.w * 255.0 - 1.0) < 0.25; }               // (its target 30 holds a direction, no gloss)
// The view's axis: at right angles to every plane of one depth. From the matrix the picture was drawn with.
float3 Forward()
{
    float3 a = Unproject(float2(-1, -1), 1), b = Unproject(float2(1, -1), 1), c = Unproject(float2(-1, 1), 1), f = normalize(cross(b - a, c - a));
    return dot(f, a - g_cameraPos) < 0 ? -f : f;
}
// AMD's own encoding of a normal, their guide's NormalToOctahedronUv
float2 OctUv(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z); float2 e = n.xy;
    if (n.z < 0) e = (1 - abs(e.yx)) * float2(e.x >= 0 ? 1 : -1, e.y >= 0 ? 1 : -1);
    return e * 0.5 + 0.5;
}
float3 SpecularAlbedo(uint2 px, float3 pos, float4 m, bool env)
{
    if (!(p_a & RRG_MATERIAL) || Hair(m)) return 0.04;
    float nv = dot(DecodeNormal(t_normal.Load(int3(px, 0))), normalize(g_cameraPos - pos));
    return max(ReflWeight((p_a & RRG_GGX) ? 1u : 0u, m.x, m.y, nv, env ? ReflGameEnvWeight(m.x, m.y, t_c.Load(int3(px, 0)).xyz) : 0, asfloat(p_c)), kAlbedoFloor);
}

// t_geo: the reflections' geometry (RRG_REFL). t_b: target 30.
// u_0 view depth (kSkyDepth: sky, which the denoiser leaves alone). u_1 previous uv minus current uv, both without the projection's shift,
// and the same difference of the view depth (of a point that stood still: the game keeps no depth motion). u_2 the bump-mapped
// normal, linear roughness, the material's number / 3.
[numthreads(8, 8, 1)]
void rayregen_guides(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    float3 pos; if (!SurfaceAt(px, pos)) { u_0[q] = kSkyDepth; u_1[q] = 0; u_2[q] = float4(0.5, 0.5, 1, 0); return; }
    float z = dot(pos - g_cameraPos, Forward()), before = mul(g_worldToPrevClip, float4(pos, 1)).w / length(g_worldToPrevClip[3].xyz);
    if (t_depth.Load(int3(px, 0)) <= g_depthMin) before = z;   // first person: drawn with another projection, and it goes where the camera goes
    float4 m = t_b.Load(int3(px, 0)); float rough = 1, kind = 0;
    if (p_a & RRG_MATERIAL) rough = Hair(m) ? 0.6 : sqrt(ReflAlpha(m.x));
    if (p_a & RRG_REFL) { float4 g = t_geo.Load(int3(q, 0)); if (g.a > 0) { rough = sqrt(ReflLobe(g)); if (p_a & RRG_METAL) kind = 1; } }
    u_0[q] = z * Metres(); u_1[q] = float4(t_motion.Load(int3(px, 0)), (before - z) * Metres(), 0);
    u_2[q] = float4(OctUv(DecodeNormal(t_normal.Load(int3(px, 0)))), rough, kind / 3.0);
}

// t_geo: the reflections' geometry (RRG_REFL). t_a: target 26. t_b: target 30. t_c: target 29 (RRG_ENV).
// u_0 the diffuse albedo, u_1 the specular one, both as their square roots (AMD's default encoding)
[numthreads(8, 8, 1)]
void rayregen_albedos(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    float3 pos; if (!SurfaceAt(px, pos)) { u_0[q] = 0; u_1[q] = 0; return; }
    float3 d = 0.5;
    if (p_a & RRG_ALBEDO) { d = saturate(t_a.Load(int3(px, 0)).rgb); if (p_a & RRG_SRGB) d = lerp(pow((d + 0.055) / 1.055, 2.4), d / 12.92, step(d, 0.04045)); }
    float3 s = SpecularAlbedo(px, pos, t_b.Load(int3(px, 0)), (p_a & RRG_ENV) != 0);
    if ((p_a & RRG_REFL) && t_geo.Load(int3(q, 0)).a <= 0) s = 0;
    u_0[q] = float4(sqrt(d), 1); u_1[q] = float4(sqrt(saturate(s)), 1);
}

// Sky at a pixel of the job's grid; and the pixel beside a sky pixel whose light it is given, so that no filter draws the sky's own number into the outline
// in front of it (the sky pixel itself shows nothing of it). False: only sky around.
bool SkyAt(int2 q) { return t_depth.Load(int3(q * (int)RATIO, 0)) >= 0.99999; }
static const int2 kAround[8] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1), int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1) };
bool Beside(uint2 q, out int2 at)
{
    const int2 last = int2((uint2(g_size) - 1) / RATIO);
    [loop] for (int k = 0; k < 8; ++k) { at = int2(q) + kAround[k]; if (all(at >= 0) && all(at <= last) && !SkyAt(at)) return true; }
    at = q; return false;
}

// ---- the sun -------------------------------------------------------------------------------------------------------
// t_a: rt_shadow.hlsl's trace with RT_HAND. u_0: how far off what stopped the ray is; 65504: nothing did; 0: the surface faces away
// How wide a shadow's edge is follows from the nearest thing in the way, and the trace names any. Where the rays around all say the same the distance
// does not matter; between light and shadow the same ray is traced once more, no further than to what it met, for the nearest.
bool Arrived(int2 q) { return t_a.Load(int3(q, 0)).a >= 65000.0; }
[numthreads(8, 8, 1)]
void rayregen_sun_in(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    int2 at = q; if (SkyAt(q)) Beside(q, at);
    float t = t_a.Load(int3(at, 0)).a;
    if (t > 1 && t < 65000.0 && !(p_a & RRG_NEAREST)) {
        const int2 last = int2(g_size) - 1; bool between = false; float3 pos;
        [loop] for (int k = 0; k < 24 && !between; ++k) { const int2 r = at + kAround[k & 7] * (k < 8 ? 1 : k < 16 ? 3 : 8); between = all(r >= 0) && all(r <= last) && Arrived(r); }
        if (between && SurfaceAt(uint2(at), pos)) {
            g_white = true; const float3 n = DecodeNormal(t_normal.Load(int3(at, 0))); const float dist = length(pos - g_cameraPos);   // (ShadingNormal, as the game runs the passes: RT_FLAG_GEO_NORMAL)
            bool leaf; const float3 from = SunRayFrom(pos, n, dist, leaf), dir = SunRayTo(uint2(at), g_frame, n, dist, leaf);
            float near; VisibilityT(from, dir, 0, min(t * 1.001 + 0.1, g_shadowRayLength), near); t = min(t, near);
        }
    }
    u_0[q] = Reach(t);
}
// t_a: the trace again. t_b: the denoised share of the light. u_0: with the colour of the glass and leaves it came through (the
// denoiser knows one number a pixel): the mean over the nine pixels around of the rays that arrived, whose luminance is 1.
// Where the filter's answer is not the pixel's own ray's, but the rays of the same surface around it all say what that one says, theirs is the answer: it
// returns outlines all but raw, or with the light of what lies behind them, and those flicker. (In a soft shadow's edge 25 rays are next to never of one mind;
// there the filter's answer is kept within what their share allows.)
static const int2 kNear[24] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1), int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1), int2(-2, 0), int2(2, 0), int2(0, -2), int2(0, 2),
    int2(-2, -1), int2(-2, 1), int2(2, -1), int2(2, 1), int2(-1, -2), int2(1, -2), int2(-1, 2), int2(1, 2), int2(-2, -2), int2(2, -2), int2(-2, 2), int2(2, 2) };
[numthreads(8, 8, 1)]
void rayregen_sun_out(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    float v = t_b.Load(int3(q, 0)).r; v = v >= 0 ? min(v, 1) : 0;   // (NaN: 0)
    float4 tint = 0; const int2 last = int2(g_size) - 1; float3 pos, p; const bool lit = Arrived(q); const float says = lit ? 1 : 0, off = abs(v - says);
    if (off > 0.1 && SurfaceAt(px, pos)) {
        const float3 n = DecodeNormal(t_normal.Load(int3(px, 0))); const float near = 0.02 * length(pos - g_cameraPos); float same = 1, against = 0;
        for (int k = 0; k < 24; ++k) {
            const int2 r = int2(q) + kNear[k]; if (any(r < 0) || any(r > last) || !SurfaceAt(uint2(r), p)) continue;
            if (abs(dot(p - pos, n)) > near || dot(DecodeNormal(t_normal.Load(int3(r, 0))), n) < 0.8) continue;
            if (Arrived(r) == lit) same += 1; else against += 1;
        }
        const float all_ = same + against, share = (lit ? same : against) / all_, band = 0.1 + 2.5 * sqrt(share * (1 - share) / all_);
        if (against > 0) v = clamp(v, share - band, share + band);
        else if (same >= 3) v = lerp(v, says, smoothstep(0.1, 0.3, off) * saturate(0.25 * (same - 1)));
    }
    if (v > 0) for (int k = 0; k < 9; ++k) { float4 s = t_a.Load(int3(clamp(int2(q) + int2(k % 3, k / 3) - 1, 0, last), 0)); if (s.a >= 65000.0) tint += float4(s.rgb, 1); }
    u_0[q] = float4(tint.w > 0 ? v * tint.rgb / max(Luma(tint.rgb), 1e-4) : v.xxx, 1);
}

// ---- indirect light and reflections --------------------------------------------------------------------------------
// t_a: rt_gi.hlsl's trace with RT_HAND. u_0: radiance (the surface's colour not in it) and the ray's length
[numthreads(8, 8, 1)]
void rayregen_gi_in(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    int2 at = q; if (SkyAt(q)) Beside(q, at);
    float4 s = t_a.Load(int3(at, 0)); u_0[q] = (p_a & RRG_NOTHING) ? float4(0, 0, 0, kFar) : float4(Finite(s.rgb), Reach(s.a));
}
// t_geo: the reflections' geometry. t_a: their trace (a: the ray's length, 0: it met nothing, -1: no ray).
// A pixel without a ray (matt, or ground) shows none of the result; it is given what its neighbours met, so that no dark rim is
// drawn into the surfaces beside it.
[numthreads(8, 8, 1)]
void rayregen_reflection_in(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    if (p_a & RRG_NOTHING) { u_0[q] = float4(0, 0, 0, kFar); return; }
    float4 s = t_a.Load(int3(q, 0));
    if (t_geo.Load(int3(q, 0)).a > 0) { u_0[q] = float4(Finite(s.rgb), s.a > 0 ? Reach(s.a) : kFar); return; }
    float4 sum = 0; float n = 0; const int2 last = int2((uint2(g_size) - 1) / RATIO);
    for (int k = 0; k < 9; ++k) {
        int2 p = clamp(int2(q) + int2(k % 3, k / 3) - 1, 0, last); if (t_geo.Load(int3(p, 0)).a <= 0) continue;
        float4 t = t_a.Load(int3(p, 0)); sum += float4(Finite(t.rgb), t.a > 0 ? Reach(t.a) : kFar); n += 1;
    }
    u_0[q] = n > 0 ? sum / n : float4(0, 0, 0, kFar);
}

// ---- the lamps -----------------------------------------------------------------------------------------------------
// t_a, t_b: what they add to the game's targets 33 (a third of the diffuse light) and 34 (the light the surface sends to the eye,
// its specular colour in it). t_c: rayregen_albedos' u_1. u_0, u_1: both without the surface's colour.
[numthreads(8, 8, 1)]
void rayregen_lights_in(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    float3 a = t_c.Load(int3(q, 0)).rgb; a *= a;
    u_0[q] = float4(Finite(t_a.Load(int3(q, 0)).rgb * 3), 1); u_1[q] = float4(Finite(t_b.Load(int3(q, 0)).rgb / max(a, kAlbedoFloor * 0.5)), 1);
}
// and back
[numthreads(8, 8, 1)]
void rayregen_lights_out(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy, px; if (Outside(q, px)) return;
    float3 a = t_c.Load(int3(q, 0)).rgb; a *= a;
    u_0[q] = float4(Finite(t_a.Load(int3(q, 0)).rgb) / 3, 0); u_1[q] = float4(Finite(t_b.Load(int3(q, 0)).rgb) * max(a, kAlbedoFloor * 0.5), 0);
}
