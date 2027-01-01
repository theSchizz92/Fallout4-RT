// How much light reaches the fog indoors (F4RHI_FOGLIGHT; docs\port\rt_fog.md). The game blends what stands far off towards one
// fixed colour, whether the air in between is lit or not: a dark tunnel turns grey. Here the air itself is asked: a volume of
// 128 x 72 tiles by 24 slices along the view (rt_fog.hlsli), and in each cell the light that arrives there from all sides.
//   fog_light (FOG_W x FOG_H * FOG_D)  a cell's light: a ray in a random direction, shaded as the indirect light's rays are, and one
//                                      lamp and the sun with a shadow ray each, from a random point of the cell this side of what the picture
//                                      shows there; averaged over the frames, looked up where the camera's movement took the cell
//   fog_sum   (FOG_W x FOG_H)          down each column of slices: the lit share of all fog up to there
// Both run through rtp::Passes::Custom (rt_fog.cpp). p_a: 1 last frame's volume is there; 2 a ray that meets nothing meets no light
// (a room without a sky; else the cell's ambient, as the indirect light has it); 4 the sun or the moon shines in (RT_FLAG_SUN is off
// indoors: what a plain room has for a sun is a lamp without a place). p_b: most frames in the average.
#define RT_CACHE_UPDATE   // Shade(): no screen-space sources (t_a and the rest are this pass's own)
#include "rt_gi.hlsl"
#define FOG_ROW(i) g_fog[i]
#include "rt_fog.hlsli"

// What counts as full light: the light the level's designers gave the room (its ambient), or the fog's own colour when that is
// brighter: air cannot glow brighter than the light in it. In full light the fog is the game's to the last bit.
float FullLight(float d, float z)
{
    float3 a = max(0, g_ambT.xyz); if (g_flags & RT_FLAG_AMB_GAMMA) a = pow(a, 2.2);
    return max(max(Luma(a * g_ambT.w), Luma(FogColour(FogAmount(d), FogHigh(z, d)))), 1e-5);
}
// One lamp's light in the air: the mean over all directions of what comes from it, a quarter of what a surface facing it gets
// (LocalLights' way of choosing one lamp of the grid's cell; a lamp drawn without shadows gets a ray all the same: in the air
// behind a wall its light would show).
float3 AirLamp(float3 at, float u0, float u1)
{
    if (!g_lightCount || !g_gridDim.x) return 0;
    int3 c = int3(floor((at - g_gridMin) * g_gridInvCell)); if (any(c < 0) || any(c >= int3(g_gridDim))) return 0;
    uint cell = (uint(c.z) * g_gridDim.y + uint(c.y)) * g_gridDim.x + uint(c.x), first = g_lightGrid[cell], count = g_lightGrid[cell + 1] - first;
    if (!count || count > g_lightCount || first > RT_GRID_UINTS - count) return 0;
    const uint kTake = 8; uint m = min(count, kTake), pick = 0; float step = float(count) / m, sum = 0, mine = 0; float3 to; float dist;
    for (uint j = 0; j < m; ++j) {   // (one pass: each candidate takes the place of the one before with its share of the sum so far)
        uint i = min(g_lightGrid[first + min(uint((j + u0) * step), count - 1)], g_lightCount - 1);
        RtLight l = g_lights[i]; l.flags |= RT_LIGHT_FLAT; float w = Luma(LightAt(l, at, 0, to, dist)); if (w <= 0) continue;
        sum += w; float p = w / sum; if (u1 < p) { pick = i; mine = w; u1 /= p; } else u1 = (u1 - p) / (1 - p);
    }
    if (mine <= 0) return 0;
    RtLight l = g_lights[pick]; l.flags |= RT_LIGHT_FLAT; float3 light = LightAt(l, at, 0, to, dist);
    return light * (0.25 * step * sum / mine) * Visibility(at, to, 0, max(dist - min(16, 0.25 * dist), 0));
}
// The sun's or the moon's light in the air, likewise (rooms that the sky lights: it comes in by windows and broken roofs).
float3 AirSun(float3 at, float2 u)
{
    return (p_a & 4) ? g_sunColor * 0.25 * Visibility(at, SunSample(u), 0, g_shadowRayLength) : 0;
}
// What a surface the sun shines on sends back: Shade() leaves it out without RT_FLAG_SUN.
float3 SunBack(float3 at, RtHit h, float2 u)
{
    const float nl = dot(h.normal, g_toSun); if (!(p_a & 4) || (g_flags & RT_FLAG_SUN) || nl <= 0) return 0;
    return Thrown(h.albedo) * g_sunColor * nl * Visibility(at + h.normal * g_rayBias, SunSample(u), 0, g_shadowRayLength);
}
float3 AirLight(uint2 seed, uint k, float3 at, float full)
{
    uint r = Pcg(seed.x + Pcg(seed.y + Pcg(k))), r2 = Pcg(r);
    float z = 1 - 2 * ((r & 0xffff) + 0.5) / 65536, a = ((r >> 16) + 0.5) / 65536 * 6.2831853, s = sqrt(saturate(1 - z * z)); float3 d = float3(s * cos(a), s * sin(a), z);
    const uint r3 = Pcg(r2); const float2 inSun = float2((r3 & 0xffff) + 0.5, (r3 >> 16) + 0.5) / 65536;
    RtHit h; float3 c = 0;
    if (Closest(at, d, 0, g_giRayLength, h)) { if (!h.back) c = Shade(seed, k, at + d * h.t, d, h) + SunBack(at + d * h.t, h, inSun); }   // (the back of a wall: the ray looks at the room from outside)
    else if (!(p_a & 2)) c = Sky(d);
    float l = Luma(c), most = 6 * full; if (l > most) c *= most / l;   // (full light is as much as the fog takes: one very bright sample would only flicker)
    return c + AirLamp(at, ((r2 & 0xffff) + 0.5) / 65536, ((r2 >> 16) + 0.5) / 65536) + AirSun(at, inSun);
}
// Last frame's volume (t_a) at a point; a: how many frames it holds, 0: nothing there.
float4 Before(float3 at)
{
    if (!(p_a & 1)) return 0;
    float4 c = mul(g_worldToPrevClip, float4(at, 1)); if (c.w <= 0) return 0;
    float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5); if (any(uv < 0) || any(uv > 1)) return 0;
    float3 p = clamp(float3(uv * float2(FOG_W, FOG_H), FogSlice(length(at - g_prevCameraPos))) - 0.5, 0, float3(FOG_W, FOG_H, FOG_D) - 1);
    int3 b = min(int3(p), int3(FOG_W, FOG_H, FOG_D) - 2); float3 f = p - b, sum = 0; float w = 0, n = 0;
    for (int i = 0; i < 8; ++i) {
        int3 o = int3(i & 1, (i >> 1) & 1, i >> 2), q = b + o; float4 v = t_a.Load(int3(q.x, q.y + q.z * FOG_H, 0)); if (v.a <= 0) continue;
        float k = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * (o.z ? f.z : 1 - f.z); sum += v.rgb * k; n += v.a * k; w += k;
    }
    return w > 0.01 ? float4(sum / w, n / w) : 0;
}

[numthreads(8, 8, 1)]
void fog_light(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= FOG_W || id.y >= FOG_H * FOG_D) return;
    const uint3 cell = uint3(id.x, id.y % FOG_H, id.y / FOG_H); const float2 tiles = float2(FOG_W, FOG_H);
    const float from = FogAt(cell.z), to = FogAt(cell.z + 1);
    uint r = Pcg(id.x + Pcg(id.y + Pcg(g_frame * 2 + 1)));
    const uint2 px = min(uint2((cell.xy + float2((r & 0xffff), r >> 16) / 65536.0) / tiles * g_size), uint2(g_size) - 1);
    const float3 dir = ViewDir(px + 0.5); const float raw = t_depth.Load(int3(px, 0)); float seen = 1e9;
    if (raw > g_depthMin) { if (raw < 0.99999) seen = length(Unproject(NdcOf(px + 0.5), saturate((raw - g_depthMin) / (1 - g_depthMin))) - g_cameraPos); }
    else { g_rtBody = 0; RtHit h; if (Closest(g_cameraPos, dir, 0, to, h)) seen = h.t; }   // behind the weapon and the hands: what the picture does not say a ray does
    const float3 mid = g_cameraPos + ViewDir((cell.xy + 0.5) / tiles * g_size) * FogAt(cell.z + 0.5);
    const float4 old = Before(mid);
    const float end = min(to, seen - min(4, 0.05 * seen));   // the air of this cell ends at the surface
    if (end <= from) { u_0[id.xy] = float4(old.rgb, min(old.a, 8)); return; }   // all of it is behind something: what was known of it is kept, for when it comes into view
    const uint rays = old.a > 0 ? 2 : 4; float3 sum = 0;
    for (uint s = 0; s < rays; ++s) {
        r = Pcg(r); const float d = lerp(from, end, (r >> 8) / 16777216.0); const float3 at = g_cameraPos + dir * d;
        g_rtBody = d > 150 ? RT_BODY_ALL : 0;   // (close to the eye the point may lie inside his own body or arms)
        sum += AirLight(id.xy, g_frame * 4 + s, at, FullLight(d, at.z));
    }
    sum /= rays; if (!(all(sum >= 0) && all(sum < 1e6))) sum = 0;
    const float n = min(old.a + (old.a > 0 ? 1 : 2), max(float(p_b), 1)); float3 light = old.a > 0 ? lerp(old.rgb, sum, 1 / n) : sum;
    const float most = 1.5 * FullLight(FogAt(cell.z + 0.5), mid.z), l = Luma(light); if (l > most) light *= most / l;   // (beside a lamp the air has twenty times what it can show: kept, it would glow on for seconds after the lamp is out)
    u_0[id.xy] = float4(light, n);
}

// t_a: this frame's light. u_0: x the lit share of the fog up to the far edge of the slice, y that of the slice alone.
[numthreads(8, 8, 1)]
void fog_sum(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= FOG_W || id.y >= FOG_H) return;
    const float3 dir = ViewDir((id.xy + 0.5) / float2(FOG_W, FOG_H) * g_size); float sum = 0, all = 0, before = 0, own = 0;
    for (int k = 0; k < FOG_D; ++k) {
        float3 light = 0; float w = 0;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            const int2 q = int2(id.xy) + int2(x, y); if (q.x < 0 || q.y < 0 || q.x >= FOG_W || q.y >= FOG_H) continue;
            const float4 v = t_a.Load(int3(q.x, q.y + k * FOG_H, 0)); const float g = (x ? 1 : 2) * (y ? 1 : 2) * min(v.a, 8); light += v.rgb * g; w += g;
        }
        const float d = FogAt(k + 0.5); if (w > 0) own = saturate(Luma(light / w) / FullLight(d, (g_cameraPos + dir * d).z));   // (nothing known here: as the slice before)
        const float edge = FogAt(k + 1), now = FogAmount(edge) * FogNear(edge), part = max(now - before, 0); before = max(before, now);
        sum += own * part; all += part;
        u_0[uint2(id.x, id.y + k * FOG_H)] = float4(all > 1e-6 ? sum / all : own, own, 0, 1);
    }
}
