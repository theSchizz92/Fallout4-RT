// Shaders of the stand-in for AMD's Ray Regeneration library (ffx_mock.cpp): NOT a denoiser worth using, only something that
// consumes exactly what rhi\rt\rt_rayregen.cpp hands over, by the rules of AMD's guide (FidelityFX\docs\techniques\denoising.md) and
// header, so that the hand-over can be tested without a Radeon RX 9000. Nothing of the project's own headers is used here: every
// convention is written down a second time, from AMD's text.
//   check     compares the motion vectors and the depth differences with the ones the matrices, the depth and the camera's step give,
//             the normals with the ones the depth gives, and counts numbers outside their ranges
//   temporal  a signal's running mean along the motion vectors, dropped where depth, normal or material do not fit
//   blur      a small filter guided by depth, normal and material
//   finish    the output as AMD's: a visibility 0..1, or radiance with the input's alpha; untouched outside the depth bounds. p_drift (float): up to that
//             share of the light is lost and found again in wide soft patches, one round in 90 frames (what AMD's does to bounced light, seen on an RX 9070 XT)
//   keep      this frame's depth, normals and material for the next
cbuffer Cb : register(b0)
{
    row_major float4x4 g_view, g_proj, g_prevView, g_prevProj;   // row vectors: v' = v M
    float3 g_mvScale; uint g_reset;
    float2 g_jitter, g_prevJitter;
    uint2 g_size; float2 g_bounds;
    float3 g_cameraDelta; float g_frames;       // previous minus current position; the most frames a mean counts
};
cbuffer Pass : register(b1) { uint p_slot, p_visibility, p_step, p_hasDiffuse, p_hasSpecular, p_encoded, p_drift, p_frame; }
#define p_blotch p_step   // (finish)
#define p_edge p_hasDiffuse   // (finish)
#define p_spark p_hasSpecular   // (finish)
Texture2D<float4> t_depth : register(t0); Texture2D<float4> t_motion : register(t1); Texture2D<float4> t_normals : register(t2);
Texture2D<float4> t_a : register(t3); Texture2D<float4> t_b : register(t4); Texture2D<float4> t_c : register(t5);
RWTexture2D<float4> u_0 : register(u0); RWByteAddressBuffer u_stats : register(u1);

void Add(uint i, uint v) { if (v) u_stats.InterlockedAdd(i * 4, v); }
void Most(uint i, uint v) { u_stats.InterlockedMax(i * 4, v); }
bool Bad(float4 v) { return any(isnan(v)) || any(isinf(v)); }
bool InBounds(float z) { return abs(z) >= g_bounds.x && abs(z) <= g_bounds.y; }
float3 Decode(float2 uv)   // the guide's OctahedronUvToNormal
{
    uv = uv * 2 - 1; float3 n = float3(uv, 1 - abs(uv.x) - abs(uv.y)); float t = saturate(-n.z); n.xy -= sign(n.xy) * t; return normalize(n);
}
// the point a pixel shows, in the camera's space, from its signed depth and the projection without the shift
float2 Uv(uint2 q) { return (float2(q) + 0.5 - g_jitter) / float2(g_size); }
float3 ViewPos(float2 uv, float z)
{
    float2 ndc = float2(uv.x * 2 - 1, 1 - uv.y * 2); float w = z * g_proj[2][3];
    return float3((ndc.x * w - z * g_proj[2][0]) / g_proj[0][0], (ndc.y * w - z * g_proj[2][1]) / g_proj[1][1], z);
}
float3 PrevView(float3 p) { float3 fromEye = mul(p, transpose((float3x3)g_view)); return mul(fromEye - g_cameraDelta, (float3x3)g_prevView); }   // world space is only turned: positions stay near the camera
float2 PrevUv(float3 p) { float4 c = mul(float4(p, 1), g_prevProj); return float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5); }

// t_a: diffuse albedo, t_b: specular albedo. stats: see ffx_mock.h
[numthreads(8, 8, 1)]
void check(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy; if (any(q >= g_size)) return;
    float z = t_depth.Load(int3(q, 0)).r; if (Bad(z.xxxx)) { Add(6, 1); return; }
    if (!InBounds(z)) { Add(1, 1); return; }
    Add(0, 1);
    float4 m = t_motion.Load(int3(q, 0)), n = t_normals.Load(int3(q, 0));
    if (Bad(m) || Bad(n) || any(n < 0) || any(n > 1) || abs(n.a * 3 - round(n.a * 3)) > 0.01) Add(6, 1);
    float4 d = p_hasDiffuse ? t_a.Load(int3(q, 0)) : 0, s = p_hasSpecular ? t_b.Load(int3(q, 0)) : 0;
    if (Bad(d) || Bad(s) || any(d.rgb < 0) || any(s.rgb < 0) || any(d.rgb > 1) || any(s.rgb > 1)) Add(7, 1);
    float3 p = ViewPos(Uv(q), z);
    if (!g_reset) {
        float3 was = PrevView(p); float2 uv = PrevUv(was), miss = (uv - Uv(q) - m.xy * g_mvScale.xy) * float2(g_size);
        if (was.z * z > 0 && all(abs(uv - 0.5) < 0.6)) {
            float e = length(miss), dz = abs(was.z - z - m.z * g_mvScale.z) / abs(z); Add(2, 1); Add(3, uint(min(e, 1) * 255)); if (e > 0.25) Add(4, 1); if (dz > 0.01) Add(5, 1);
            Add(12, uint(min(length(m.xy * float2(g_size)), 16) * 15)); Most(13, uint(min(e, 1000) * 256));
        }
    }
    // the surface's own direction, from the depth of the pixels beside it
    if (all(q + 1 < g_size) && all(q > 0)) {
        float zr = t_depth.Load(int3(q + uint2(1, 0), 0)).r, zl = t_depth.Load(int3(q - uint2(1, 0), 0)).r, zd = t_depth.Load(int3(q + uint2(0, 1), 0)).r, zu = t_depth.Load(int3(q - uint2(0, 1), 0)).r;
        if (InBounds(zr) && InBounds(zl) && InBounds(zd) && InBounds(zu) && abs(zr + zl - 2 * z) < 0.002 * abs(z) && abs(zd + zu - 2 * z) < 0.002 * abs(z)) {
            float3 g = cross(ViewPos(Uv(q + uint2(1, 0)), zr) - ViewPos(Uv(q - uint2(1, 0)), zl), ViewPos(Uv(q + uint2(0, 1)), zd) - ViewPos(Uv(q - uint2(0, 1)), zu));
            g = normalize(dot(g, p) > 0 ? -g : g); float3 nv = mul(Decode(n.xy), (float3x3)g_view); Add(14, 1); if (dot(g, nv) > 0.95) Add(15, 1);
        }
    }
}

float Sight(float t) { return t >= 65504.0 ? 1 : 0; }   // a distance to what is in the way; the largest half float: nothing is
// t_a: the signal, t_b: last frame's mean (a: its frames), t_c: last frame's depth, normal, material (keep)
[numthreads(8, 8, 1)]
void temporal(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy; if (any(q >= g_size)) return;
    float z = t_depth.Load(int3(q, 0)).r; float4 raw = t_a.Load(int3(q, 0)); const uint at = 16 + p_slot * 4;
    if (!InBounds(z)) { u_0[q] = 0; return; }
    if (Bad(raw) || any(raw < 0) || any(raw > 65504.0)) Add(at, 1);
    if (raw[p_visibility ? 0 : 3] >= 65504.0) Add(at + 1, 1);
    float3 c = p_visibility ? Sight(raw.r).xxx : raw.rgb; float4 old = 0; float w = 0;
    if (!g_reset) {
        float3 m = t_motion.Load(int3(q, 0)).xyz * g_mvScale; float4 n = t_normals.Load(int3(q, 0)); float3 nn = Decode(n.xy);
        float2 p = (Uv(q) + m.xy) * float2(g_size) + g_prevJitter - 0.5; int2 b = int2(floor(p)); float2 f = p - b;
        for (int k = 0; k < 4; ++k) {
            int2 r = b + int2(k & 1, k >> 1); if (any(r < 0) || any(r >= int2(g_size))) continue;
            float4 g = t_c.Load(int3(r, 0)); if (abs(g.x - (z + m.z)) > 0.02 * abs(z) || dot(Decode(g.yz), nn) < 0.9 || abs(g.w - n.w) > 0.1) continue;
            float v = ((k & 1) ? f.x : 1 - f.x) * ((k >> 1) ? f.y : 1 - f.y); old += t_b.Load(int3(r, 0)) * v; w += v;
        }
    }
    float len = 0; if (w > 0.05) { old /= w; len = old.a; }
    len = min(len + 1, g_frames); u_0[q] = float4(lerp(old.rgb, c, 1 / len), len); Add(at + 2, uint(len));
}

// t_a: what is to be blurred (a: its frames)
[numthreads(8, 8, 1)]
void blur(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy; if (any(q >= g_size)) return;
    float z = t_depth.Load(int3(q, 0)).r; float4 c = t_a.Load(int3(q, 0)); if (!InBounds(z) || p_step > max(24 / c.a, 1)) { u_0[q] = c; return; }
    float4 n = t_normals.Load(int3(q, 0)); float3 nn = Decode(n.xy), nv = mul(nn, (float3x3)g_view), p = ViewPos(Uv(q), z), sum = 0; float w = 0;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        int2 r = int2(q) + int2(x, y) * int(p_step); if (any(r < 0) || any(r >= int2(g_size))) continue;
        float zr = t_depth.Load(int3(r, 0)).r; if (!InBounds(zr)) continue; float4 nr = t_normals.Load(int3(r, 0)); if (abs(nr.w - n.w) > 0.1) continue;
        float k = (x ? 0.5 : 1) * (y ? 0.5 : 1) * pow(saturate(dot(Decode(nr.xy), nn)), 64) * exp(-abs(dot(nv, ViewPos(Uv(r), zr) - p)) / (0.002 * abs(z)));
        sum += t_a.Load(int3(r, 0)).rgb * k; w += k;
    }
    u_0[q] = float4(w > 0 ? sum / w : c.rgb, c.a);
}

// t_a: the result, t_b: the signal as it came
[numthreads(8, 8, 1)]
void finish(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy; if (any(q >= g_size)) return;
    float4 raw = t_b.Load(int3(q, 0)); float3 c = t_a.Load(int3(q, 0)).rgb; const bool in_ = InBounds(t_depth.Load(int3(q, 0)).r);
    // FFX_MOCK_EDGE: outlines against what lies outside the bounds come back raw, as an RX 9070 XT showed them. 1: where that lies in front of them; 2: always
    if (p_edge && in_) for (int e = 0; e < 9; ++e) { const int2 r = clamp(int2(q) + int2(e % 3, e / 3) - 1, 0, int2(g_size) - 1); const float zr = abs(t_depth.Load(int3(r, 0)).r);
        if (!InBounds(zr) && (p_edge > 1 || zr < g_bounds.x)) { c = p_visibility ? Sight(raw.r).xxx : raw.rgb; break; }
        // 3: before another surface too (the depth jumps by over 3 %): the sun's with that one's light in it, radiance raw; and the picture's last column raw
        const float z0 = abs(t_depth.Load(int3(q, 0)).r); if (p_edge > 2 && InBounds(zr) && abs(zr - z0) > 0.03 * min(zr, z0)) { c = p_visibility ? Sight(t_b.Load(int3(r, 0)).r).xxx : raw.rgb; break; } }
    if (p_edge > 2 && in_ && q.x + 1 == g_size.x) c = p_visibility ? Sight(raw.r).xxx : raw.rgb;
    // FFX_MOCK_SPARK, the share of the pixels: single rays brighter than their surroundings come through as they are, anywhere
    if (p_spark && in_ && !p_visibility) { uint s = q.x * 0x9E3779B1u ^ q.y * 0x85EBCA77u ^ p_frame * 0xC2B2AE3Du; s = (s ^ s >> 15) * 0x2C1B3C6Du; s = (s ^ s >> 12) * 0x297A2D39u; s ^= s >> 15; if ((s & 0xffff) / 65536.0 < asfloat(p_spark) && dot(raw.rgb, 1) > 1.5 * dot(c, 1)) c = raw.rgb; }
    if (p_drift) c *= 1 - asfloat(p_drift) * (0.5 + 0.5 * sin(p_frame * (6.2832 / 90) + 5 * q.x / g_size.x + 3 * q.y / g_size.y));
    if (p_blotch) {   // blotches of six pixels that come and go within six frames
        const float3 p = float3(q / 6.0, p_frame / 6.0), i = floor(p), w = smoothstep(0, 1, p - i); float n = 0;
        for (uint k = 0; k < 8; ++k) { const float3 o = float3(k & 1, k >> 1 & 1, k >> 2); const float3 e = lerp(1 - w, w, o); const uint3 a = uint3(i + o); uint s = a.x * 0x9E3779B1u ^ a.y * 0x85EBCA77u ^ a.z * 0xC2B2AE3Du; s = (s ^ s >> 15) * 0x2C1B3C6Du; s = (s ^ s >> 12) * 0x297A2D39u; s ^= s >> 15; n += (s & 0xffff) / 65535.0 * e.x * e.y * e.z; }
        c *= max(0, 1 + asfloat(p_blotch) * (2 * n - 1)); }
    u_0[q] = p_visibility ? float4(in_ ? c.r : Sight(raw.r), 0, 0, 0) : in_ ? float4(c, raw.a) : raw;
}

[numthreads(8, 8, 1)]
void keep(uint3 id : SV_DispatchThreadID)
{
    uint2 q = id.xy; if (any(q >= g_size)) return;
    float4 n = t_normals.Load(int3(q, 0)); u_0[q] = float4(t_depth.Load(int3(q, 0)).r, n.xy, n.w);
}
