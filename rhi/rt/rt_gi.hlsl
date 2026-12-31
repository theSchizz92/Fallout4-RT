// One-bounce diffuse indirect light at half resolution (check R10).
//
// trace (dispatch over the half resolution; p_a = 2, the size ratio):
//   from the surface at full-resolution pixel (2x, 2y), g_giSpp cosine-weighted rays (1 in the game). At the hit: the
//   object's colour, its own glow, the sun through a shadow ray into the sun's disc, one local light picked at random
//   with a shadow ray, and - when the hit point was on screen last frame - last frame's indirect light there, which
//   makes later frames carry further bounces. A miss returns the game's ambient for that direction (the sky outdoors,
//   the cell's ambient indoors).
//   Output u_0: rgb = the cosine-weighted mean of incoming radiance. This is the quantity the game's ambient amb(N) is:
//   surface colour times it is the reflected indirect light. a = mean hit distance (0 for all misses). With RT_HAND in
//   p_d (AMD's Ray Regeneration): white noise, and a miss is as far as a half float goes.
//   t_geo: full-resolution geometry; t_geoPrev: last frame's half-resolution geometry; t_a: last frame's result (half);
//   t_b: last frame's lit picture at full resolution (RT_FLAG_LIT; see Shade).
//
// upsample (dispatch over the full resolution): half-resolution result (t_a) with its geometry (t_geoPrev slot = this
//   frame's half-resolution geometry) to full resolution (u_0), weighting the four nearest by plane and normal.
#include "rt_common.hlsli"
#include "rt_cache.hlsli"   // the world-space radiance cache (RT_FLAG_CACHE; docs\port\rt_bounces.md)

// The colour a surface gives the light it throws back. F4RHI_GI_COLOUR: with less than 100 % the surface's colour is drawn
// towards the grey of the same luminance, so that a sunlit red wall lights the street as brightly as before but less red. The
// constant is the grey's share, 0 (as given by whoever does not know of it): the surface's own colour.
#define g_bounceGrey g_pad2
float3 Thrown(float3 albedo) { return lerp(albedo, Luma(albedo).xxx, saturate(g_bounceGrey)); }
// The same switch for the colour of the sunlight itself. The game lights whatever the sun does not reach with its ambient
// alone, outdoors a blue sky; bounced sunlight is as bright there and white, and orange-brown paint which the original shows
// as mustard yellow turns orange (measured at one wall by day: green / red 0.58 in the original, 0.37 with white light,
// 0.59 with the ambient's colour). So the sun's part of the light at a hit goes from the sun's colour towards that of the
// game's ambient from the hit's direction, at the same luminance (light that has that colour already stays as it is: this
// is applied at every bounce). share: how much of the light is the sun's, 0..1. Lamps, fires and glowing things keep theirs.
float3 SunTint(float3 light, float share, float3 d)
{
    float3 sky = Sky(d); float ls = Luma(sky);
    if (g_bounceGrey <= 0 || share <= 0 || ls <= 1e-5) return light;
    return lerp(light, sky * (Luma(light) / ls), saturate(g_bounceGrey) * saturate(share));
}

// What a hit sends back along the ray. Light arriving there, in order of preference:
//   the hit was on screen last frame and RT_FLAG_LIT: last frame's lit picture (t_b: all the diffuse light the game
//     and these passes put on that pixel - sun, every local light with the game's own shadows, indirect light), so the
//     hit costs one texture read and no ray, and every frame adds a bounce;
//   else the sun (one shadow ray into its disc) + the local lights (one shadow ray, LocalLights) + further bounces:
//     last frame's indirect light there if the hit was on screen (RT_FLAG_FEEDBACK), else the radiance cache's light
//     at the hit (RT_FLAG_CACHE, rt_cache.hlsli: every bounce, on screen or not), else a share of the ambient.
float3 Shade(uint2 px, uint k, float3 at, float3 d, RtHit h)
{
    if (h.back && (g_flags & RT_FLAG_BACK_BLACK)) return 0;
    if (h.inst != ~0u && (g_instances[h.inst].flags & RT_INST_NOGLOW)) h.emissive = 0;   // its light comes through LocalLights (and to the pixel itself through rt_lights): not twice
    float3 bounce = g_offscreenBounce * Sky(h.normal);
    bool cache = false, seen = false; if (g_flags & RT_FLAG_CACHE) cache = RcHere(at, h.normal);   // seen: the screen gave the further bounces
#ifndef RT_CACHE_UPDATE
    if ((g_flags & (RT_FLAG_FEEDBACK | RT_FLAG_LIT)) && !(cache && (c_flags & RC_ALWAYS))) {
        float4 c = mul(g_worldToPrevClip, float4(at, 1));
        float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (c.w > 0 && all(uv > 0) && all(uv < 1)) {
            int2 hp = int2(uv * g_size * 0.5); float4 gp = t_geoPrev.Load(int3(hp, 0));
            float expect = length(at - g_prevCameraPos);
            if (gp.w > 0 && abs(gp.w - expect) < 0.03 * expect + 2 && dot(gp.xyz, h.normal) > 0.5) {
                if (g_flags & RT_FLAG_LIT) {
                    float3 lit = max(t_b.Load(int3(hp * 2, 0)).rgb, 0) * g_litScale;   // (the pixel the geometry test was made for)
                    if (g_flags & RT_FLAG_SUN) lit = SunTint(lit, Luma(g_sunColor) * saturate(dot(h.normal, g_toSun)) / max(Luma(lit), 1e-4), d);   // the most the sun can have given of it (whether it does is not known here): by night a fire's light keeps its colour
                    return h.emissive + Thrown(h.albedo) * lit;
                }
                bounce = t_a.Load(int3(hp, 0)).rgb; seen = true;
            }
        }
    }
#endif
    if (cache && !seen) bounce = (c_flags & RC_ADD) ? bounce + CacheBounce(px, k, at, h.normal, 0) : CacheBounce(px, k, at, h.normal, bounce);   // the cell's light in place of the share of the ambient, or (RC_ADD) on top of it
    float3 light = 0;
    float3 from = at + h.normal * g_rayBias;
    if (g_flags & RT_FLAG_SUN) {
        float nl = dot(h.normal, g_toSun);
        if (nl > 0) { light = g_sunColor * nl * Visibility(from, SunSample(float2(Rand(px, k, 2), Rand(px, k, 3))), 0, g_shadowRayLength); light = SunTint(light, 1, d); }
    }
    light += LocalLights(at, h.normal, from, Rand(px, k, 4), Rand(px, k, 5));
    return h.emissive + Thrown(h.albedo) * (light + bounce);
}

// What the rays of half-resolution pixel hp bring (a: the mean hit distance); 0 where there is no surface.
float4 Traced(uint2 hp)
{
    uint2 px = hp * p_a;
    if (px.x >= (uint)g_size.x || px.y >= (uint)g_size.y) return 0;
    float3 pos;
    if (!SurfaceAt(px, pos)) return 0;
    const bool hand = (p_d & RT_HAND) != 0; if (hand) g_white = true;
    float3 n = ShadingNormal(px);
    if ((g_flags & RT_FLAG_CACHE) && c_debug) { float3 e; return CacheLight(pos, n, 0x80038000u, e) ? float4(e, 1) : float4(0.25, 0, 0.25, 0); }   // (debug: the cache at the visible surface; magenta where it has no answer)
    float3 from = pos + n * Bias(length(pos - g_cameraPos));
    uint spp = max(g_giSpp, 1u); float3 sum = 0; float tSum = 0;
    for (uint s = 0; s < spp; ++s) {
        uint k = ((p_b & 1) && p_a == 2 ? g_frame >> 1 : g_frame) * spp + s;   // (a pixel traced every other frame still gets every member of its sequence)
        float3 d = CosineSample(n, float2(Rand(hp, k, 0), Rand(hp, k, 1)));
        RtHit h; float3 c;
        if (Closest(from, d, 0, g_giRayLength, h)) { c = Shade(hp, k, from + d * h.t, d, h); tSum += h.t; }
        else { c = Sky(d); if (hand) tSum += 65504.0; else if (g_flags & RT_FLAG_OCCLUDER_DIST) tSum += min(g_giRayLength, 60000.0); }   // (for NRD a miss is a far hit, not "no distance")
        float l = Luma(c); if (l > g_giClamp) c *= g_giClamp / l;   // one very bright sample would take seconds to fade
        sum += c;
    }
    return float4(sum / spp, p_a == 1 ? 1 : tSum / spp);   // at full resolution (Settings::giFull) this is the result itself: a = 1 marks a traced surface, as the upsample does
}
// p_b bit 0 (Settings::giChecker): half the pixels a frame, in a checkerboard that swaps every frame. A thread has two pixels side by side:
// it traces one, and fills the other from the traced ones left, right, above and below (those its group has) by plane and normal. So every
// thread has a ray to trace; with every other pixel skipped in place half of each wave would stand idle.
groupshared float4 s_lit[64], s_at[64];
[numthreads(8, 8, 1)]
void trace(uint3 id : SV_DispatchThreadID, uint3 t : SV_GroupThreadID, uint slot : SV_GroupIndex)
{
    if (!(p_b & 1)) { if (all(id.xy * p_a < uint2(g_size))) u_0[id.xy] = Traced(id.xy); return; }
    const uint odd = (id.y + g_frame) & 1; const uint2 hp = uint2(id.x * 2 + odd, id.y), gap = uint2(id.x * 2 + 1 - odd, id.y);
    const bool in0 = all(hp * p_a < uint2(g_size)), in1 = all(gap * p_a < uint2(g_size));
    float4 mine = in0 ? Traced(hp) : 0; s_lit[slot] = mine; s_at[slot] = in0 ? t_geo.Load(int3(hp * p_a, 0)) : 0;
    if (in0) u_0[hp] = mine;
    GroupMemoryBarrierWithGroupSync();
    if (!in1) return;
    float4 g = t_geo.Load(int3(gap * p_a, 0)); if (g.w <= 0) { u_0[gap] = 0; return; }
    const int side = odd ? -1 : 1; float4 sum = 0; float w = 0;
    const int2 at[4] = { int2(t.xy), int2(t.xy) + int2(side, 0), int2(t.xy) + int2(0, -1), int2(t.xy) + int2(0, 1) };
    for (uint j = 0; j < 4; ++j) {
        if (any(at[j] < 0) || any(at[j] > 7)) continue;
        const uint q = at[j].y * 8 + at[j].x; const float4 gq = s_at[q]; if (gq.w <= 0) continue;
        const float k = pow(saturate(dot(gq.xyz, g.xyz)), 8) * exp(-abs(gq.w - g.w) / (0.02 * g.w + 1)); sum += s_lit[q] * k; w += k;
    }
    u_0[gap] = w > 0.05 ? sum / w : Traced(gap);   // nothing of its surface around it: a ray of its own
}
// Outlier split (rtp::Settings::giHalfSplit; F4RHI_RR_GIHALF=2; dispatch of the upsample's shader over the HALF
// resolution with p_b = 0x100, p_c = the factor k as a float). The raw half-resolution trace goes to Ray Reconstruction
// through the upsample, which turns every sample into a tent of 3 x 3 full-resolution pixels. Ordinary noise survives
// that; one rare bright sample on a dark surface becomes a bright 3 x 3 spot, which the model keeps as detail (the
// "stars" of dark rooms). Here a sample brighter than k times the brightest of its neighbours on the same surface is
// cut down to that, and what was cut is kept beside it: rgb = the sample after the cut, a = (what was cut) / (what is
// left). The upsample then spreads rgb as before and puts the cut part back on single pixels (see there): the
// four pixels' share in all, so the mean is what it was; a lone bright pixel is noise to the model, as at full
// resolution. Measured with the model: rhi\rt\test\rr_test_specks.inl. t_a: the raw trace; t_geoPrev: this frame's half-resolution geometry.
void OutlierSplit(uint2 hp)
{
    int2 last = int2((uint2(g_size) - 1) / 2); if (any(int2(hp) > last)) return;
    float4 c = t_a.Load(int3(hp, 0)), g = t_geoPrev.Load(int3(hp, 0));
    float l = Luma(c.rgb), v[8]; uint n = 0;
    if (g.w > 0 && l > 0) for (int j = 0; j < 9; ++j) {
        if (j == 4) continue;
        int2 q = int2(hp) + int2(j % 3 - 1, j / 3 - 1); if (any(q < 0) || any(q > last)) continue;
        float4 gq = t_geoPrev.Load(int3(q, 0)); if (gq.w <= 0 || dot(gq.xyz, g.xyz) < 0.8 || abs(gq.w - g.w) > 0.1 * g.w + 2) continue;
        float lq = Luma(t_a.Load(int3(q, 0)).rgb); uint i = n++; for (; i > 0 && v[i - 1] < lq; --i) v[i] = v[i - 1]; v[i] = lq;   // brightest first
    }
    float m = n ? v[min((p_b >> 9) & 7, n - 1)] : 0, lim = max(asfloat(p_c) * m, 1e-3), e = 0;   // (bits 9..11 of p_b: which neighbour, counted from the brightest)
    if (n >= 3 && l > lim) { e = min(l / lim - 1, 60000.0); c.rgb *= lim / l; }   // (fewer than three neighbours on the surface: nothing to judge it by)
    u_0[hp] = float4(c.rgb, e);
}
[numthreads(8, 8, 1)]
void upsample(uint3 id : SV_DispatchThreadID)
{
    if (p_b & 0x100) { OutlierSplit(id.xy); return; }
    uint2 px = id.xy; if (px.x >= (uint)g_size.x || px.y >= (uint)g_size.y) return;
    float4 g = t_geo.Load(int3(px, 0));
    if (g.w <= 0) { u_0[px] = 0; return; }
    float3 at = g_cameraPos + ViewDir(px + 0.5) * g.w;
    float2 h = (float2(px) - 0.0) * 0.5; int2 base = int2(floor(h)); float2 f = h - base;   // half-resolution pixel hx sits on full-resolution pixel 2 hx
    int2 last = int2((uint2(g_size) - 1) / 2);
    float3 sum = 0, best = 0; float wSum = 0, wBest = -1;
    for (int j = 0; j < 4; ++j) {
        int2 o = int2(j & 1, j >> 1), q = min(base + o, last);
        float4 gq = t_geoPrev.Load(int3(q, 0)); if (gq.w <= 0) continue;
        float3 atQ = g_cameraPos + ViewDir(q * 2 + 0.5) * gq.w;
        float3 off = atQ - at;
        float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) + 0.01;
        w *= exp(-abs(dot(g.xyz, off)) / (0.25 * length(off) + 0.001 * g.w)) * pow(saturate(dot(g.xyz, gq.xyz)), 8);
        float3 c = t_a.Load(int3(q, 0)).rgb;
        if (w > wBest) { wBest = w; best = c; }
        sum += c * w; wSum += w;
    }
    float3 r = wSum > 1e-4 ? sum / wSum : best;
    uint gain = p_b & 0xff;   // (not 0: t_a is OutlierSplit's result)
    if (gain) {
        // The cut part of a ray: once on the pixel it was traced at (so that pixel holds its whole sample, which is what
        // next frame's hits read of the lit picture: Shade, t_b at 2 hp), and gain - 1 times on ONE other pixel of its
        // 2 x 2 (bit 12 of p_b: 0 the diagonal one, 1 one of the three picked at random each frame), if that pixel is on
        // the same surface.
        uint2 o = px & 1, q = px >> 1; float share = 0;
        if (!any(o)) share = 1;
        else if (gain > 1) { uint pick = (p_b & 0x1000) ? Pcg(q.x + Pcg(q.y + Pcg(g_frame))) % 3u : 2u; if (o.x + o.y * 2 - 1 == pick) share = gain - 1; }
        if (share > 0) { float4 own = t_a.Load(int3(q, 0)), gq = t_geoPrev.Load(int3(q, 0));
            if (!any(o) || (gq.w > 0 && dot(g.xyz, gq.xyz) > 0.8 && abs(gq.w - g.w) < 0.1 * g.w + 2)) r += own.rgb * own.a * share; }
    }
    u_0[px] = float4(r, 1);
}
// downsample (dispatch over the half resolution; only with rtp::Settings::giFull, where the trace ran at full resolution
// with p_a = 1): the full-resolution raw trace (t_a) to the half-resolution texture next frame's hits read for their
// further bounces (Shade: t_a of the trace). The mean of the 2 x 2 traced pixels that lie on the surface of the first.
[numthreads(8, 8, 1)]
void downsample(uint3 id : SV_DispatchThreadID)
{
    uint2 hp = id.xy; uint2 last = uint2(g_size) - 1; if (any(hp * 2 > last)) return;
    float4 g = t_geo.Load(int3(hp * 2, 0));
    if (g.w <= 0) { u_0[hp] = 0; return; }
    float4 sum = 0; float n = 0;
    for (uint j = 0; j < 4; ++j) {
        uint2 q = min(hp * 2 + uint2(j & 1, j >> 1), last); float4 gq = t_geo.Load(int3(q, 0));
        if (gq.w <= 0 || dot(gq.xyz, g.xyz) < 0.9 || abs(gq.w - g.w) > 0.05 * g.w + 2) continue;
        sum += t_a.Load(int3(q, 0)); n += 1;
    }
    u_0[hp] = sum / max(n, 1);
}
