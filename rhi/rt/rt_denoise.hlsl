// The denoiser for both the sun shadows and the indirect light (check R6): accumulation over frames along the game's
// motion vectors, then an edge-stopping atrous filter steered by each pixel's variance (the SVGF scheme, cut down:
// the history keeps the unfiltered accumulation, so filter blur never feeds back into it).
// Works at full resolution (shadows) or half (indirect): p_a is the ratio between the game's pixels and this pass's.
//
// temporal: t_a this frame's noisy signal, t_b last frame's accumulation (rgb, a = frames accumulated), t_c last
//   frame's moments (mean and mean square of luma), t_geo / t_geoPrev this and last frame's geometry at this pass's
//   resolution, t_motion the game's motion vectors (full resolution).
//   u_0 new accumulation, u_1 new moments, u_2 the atrous filter's first input (rgb, a = variance of the accumulated value).
//   p_b most frames to accumulate (indirect light: bits 16 to 23 the frames for which the variance around counts, bits 24 to 31 times what, "young" below); p_c (float) how many standard deviations of this frame's 5x5 neighbourhood the
//   history may differ from its mean before it is clamped (0: no clamp) - this is what stops ghosting when the light
//   changes without the surface moving (a character's shadow leaving a wall). With p_d bit 1 (indirect light) p_c
//   counts standard errors of the neighbourhood's mean instead, against the history's own mean there (see below).
//   t_d the blocks of "change", if somebody keeps them.
//   With p_d bit 5 (32, indirect light and lamps) small scattered things are told apart ("scatter", below) and u_2's alpha is negative there.
//   With p_d bit 6 (64, indirect light) t_a comes from spots_take and its alpha is the sample's brightness as traced; the moments are then those of the 25 pixels around.
//   With p_d bit 4 (16) the signal is t_a's alpha (the local lights' specular share, rt_lights.hlsl). (Bit 2 is the à-trous step's "skip flat"; bit 3 is read by Passes::Dispatch alone.)
// atrous: t_a input (rgb, a = variance), u_0 output likewise. p_b step in pixels (1, 2, 4, ...), p_c (float) how many
//   standard deviations of luma difference a neighbour may have. A negative variance (p_d bit 5): the pixel is scatter; the sign is passed on.
//
// Scatter: grass, twigs, wires, rubble, railings far away. Next to no neighbour faces the way the pixel does, and with the
// projection's jitter another blade is seen there each frame: every test below for "the same surface" fails, nothing is
// averaged over space or time, and the one ray a pixel stands there raw, black to white, new every frame. The light that
// falls on such a tangle is much the same all over it, so there the tests ask for a like distance alone.
#include "rt_common.hlsli"
#include "../lighting/metal.hlsli"

#define CHANGE 8          // pixels across a block of "change"
#define CHANGE_NEW 0.25   // the share of the newest frame in it

uint2 PassSize() { return (uint2(g_size) + p_a - 1) / p_a; }
// scene-space position of this pass's pixel q, given its distance from the camera
float3 PosAt(int2 q, float dist) { return g_cameraPos + ViewDir(float2(q * p_a) + 0.5) * dist; }
float3 Signal(int2 q) { float4 v = t_a.Load(int3(q, 0)); return (p_d & 16) ? v.aaa : v.rgb; }

static const int2 kWide[16] = { int2(5, 2), int2(-2, 5), int2(-5, -2), int2(2, -5), int2(7, -5), int2(5, 7), int2(-7, 5), int2(-5, -7), int2(10, 3), int2(-3, 10), int2(-10, -3), int2(3, -10), int2(9, -9), int2(9, 9), int2(-9, 9), int2(-9, -9) };   // "young" in Temporal
groupshared float4 s_near[144];   // temporal_sun: a group's 8 x 8 pixels and the two around them. rgb signal, a: 1 where there is a surface
void Temporal(const int2 px, const uint thread, const bool shared_)
{
    const int2 size = PassSize(); if (px.x >= size.x || px.y >= size.y) return;
    float4 geo = t_geo.Load(int3(px, 0)); float3 raw = Signal(px);
    if (geo.w <= 0) { u_0[px] = float4(raw, 0); u_1[px] = 0; u_2[px] = float4(raw, 0); return; }

    // this frame's neighbourhood: mean and spread, of the colour (for the clamp) and of the luma (variance while the history is short)
    // l1, l2: the same of the brightness before the white spots were shared out (p_d bit 6)
    const bool before = (p_d & 64) != 0; float3 m1 = 0, m2 = 0; float n = 0, alike = 0, l1 = 0, l2 = 0;   // alike: at the pixel's distance and facing the same way (the pixel itself counts)
    if (shared_) {
        const uint at = (thread / 8 + 2) * 12 + thread % 8 + 2;
        for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) { const float4 v = s_near[at + y * 12 + x]; if (v.a > 0) { m1 += v.rgb; m2 += v.rgb * v.rgb; n += 1; } }
    } else for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) {
        int2 q = px + int2(x, y); if (any(q < 0) || any(q >= size)) continue;
        float4 gq = t_geo.Load(int3(q, 0)); if (gq.w <= 0) continue;
        if (abs(gq.w - geo.w) < 0.06 * geo.w && dot(gq.xyz, geo.xyz) > 0.85) alike += 1;
        const float4 v = t_a.Load(int3(q, 0)); const float3 c = (p_d & 16) ? v.aaa : v.rgb; m1 += c; m2 += c * c; n += 1; l1 += v.a; l2 += v.a * v.a;
    }
    const bool scatter = (p_d & 32) && alike < 0.5 * n;   // (beside a straight edge it is 15 of 25)
    m1 /= n; m2 /= n; float3 sd = sqrt(max(0, m2 - m1 * m1)); l1 /= n; l2 /= n;

    // where this surface was last frame
    // The motion vector is the surface point's previous position minus its present one, both without the projection's
    // jitter. The history is fetched at pixel + motion: with nothing moving that is the same pixel, so a still picture
    // accumulates pixel by pixel and is never resampled (the jitter's sub-pixel wobble averages out in the history).
    // RT_FLAG_JITTER_EXACT fetches where the point was actually drawn last frame instead (one bilinear fetch more a
    // frame for a still picture: softer). Where the point truly was, jitter taken out, is what the moving-surface
    // test below needs.
    int2 fpx = px * p_a;
    float2 prevUv = (fpx + 0.5) * g_invSize + t_motion.Load(int3(fpx, 0));
    float2 prevUvTrue = prevUv - g_jitter * g_invSize;
    float2 pp = (prevUv * g_size - 0.5) / p_a;
    if (g_flags & RT_FLAG_JITTER_EXACT) pp += (g_prevJitter - g_jitter) / p_a;
    int2 ip = int2(floor(pp)); float2 f = pp - ip;
    float3 view = ViewDir(fpx + 0.5), pos = g_cameraPos + view * geo.w;
    float expect = length(pos - g_prevCameraPos);
    float tol = expect * (0.01 + 2.0 * p_a * g_invSize.y / max(abs(dot(geo.xyz, view)), 0.02));   // looser on surfaces seen edge-on, whose depth changes fast across a pixel
    // A surface that moves by itself (a character, a door): where a still surface at this point would have been last
    // frame differs from where the game's motion vector says this one was. The distance test above assumes it stood
    // still, and would throw its history away every frame it moves toward or away from the camera faster than the
    // tolerance; for such pixels the test only asks for last frame's surface there to be at a like distance (10 %),
    // which still rejects the background a moving thing uncovers.
    if (!(g_flags & RT_FLAG_STATIC_HISTORY)) {
        float4 sc = mul(g_worldToPrevClip, float4(pos, 1));
        if (sc.w > 0) { float2 still = float2(sc.x / sc.w * 0.5 + 0.5, 0.5 - sc.y / sc.w * 0.5);
                        if (length((prevUvTrue - still) * g_size) > 0.75) tol = max(tol, 0.1 * expect); }
    }
    if (scatter) tol = max(tol, 0.2 * expect);
    const float facing = scatter ? -2 : 0.85;   // (scatter: any way will do)
    float4 hist = 0; float2 mom = 0; float w = 0;
    for (int j = 0; j < 4 && !(p_d & 1); ++j) {   // p_d bit 0: there is no last frame (first frame, or after a cut)
        int2 o = int2(j & 1, j >> 1), q = ip + o; if (any(q < 0) || any(q >= size)) continue;
        float4 gp = t_geoPrev.Load(int3(q, 0));
        if (gp.w <= 0 || abs(gp.w - expect) > tol || dot(gp.xyz, geo.xyz) < facing) continue;
        float wj = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y);
        hist += t_b.Load(int3(q, 0)) * wj; mom += t_c.Load(int3(q, 0)).xy * wj; w += wj;
    }
    // No tap passed: with a jittered projection the pixel on a silhouette (and every pixel of foliage) shows one surface
    // this frame and another the next, so the surface seen now was drawn a pixel away last frame, not here. Its history
    // is looked for in the 3x3 pixels around the reprojected position before it is given up; without this such pixels
    // start again from one sample every time the jitter flips them and never settle.
    bool rescued = false;
    if (w <= 0.01 && !(p_d & 1) && !(g_flags & RT_FLAG_NO_RESCUE)) {
        rescued = true;
        hist = 0; mom = 0; w = 0; int2 c0 = int2(floor(pp + 0.5));
        for (int ry = -1; ry <= 1; ++ry) for (int rx = -1; rx <= 1; ++rx) {
            int2 q = c0 + int2(rx, ry); if (any(q < 0) || any(q >= size)) continue;
            float4 gp = t_geoPrev.Load(int3(q, 0));
            if (gp.w <= 0 || abs(gp.w - expect) > tol || dot(gp.xyz, geo.xyz) < facing) continue;
            float2 dq = float2(q) - pp; float wj = 1 / (0.25 + dot(dq, dq));
            hist += t_b.Load(int3(q, 0)) * wj; mom += t_c.Load(int3(q, 0)).xy * wj; w += wj;
        }
    }
    float len = 0; const float lum = (p_d & 64) ? t_a.Load(int3(px, 0)).a : Luma(raw); float2 seen = 0;   // seen: what this frame's ray brought more than the history has, and what that has
    // With the white spots shared out a pixel's light is that of the 25 around it, and so is what is known of its noise: from its own rays alone most pixels of a dark room
    // had none (they never found the light), and the rounds of the filter stopped at them.
    float3 color = raw; float2 moments = before ? float2(l1, l2) : float2(lum, lum * lum);
    if (w > 0.01) {
        hist /= w; mom /= w; len = hist.a; seen = float2(lum - Luma(hist.rgb), Luma(hist.rgb));
        // (history found a pixel away while the picture moves is a neighbour's, uncovered ground more often than not: it counts for a few frames, enough to start from, not for a settled one)
        if (rescued && length((prevUv - (fpx + 0.5) * g_invSize) * g_size) > 0.25) len = min(len, 6);
        float k = asfloat(p_c);
        if (k > 0 && (p_d & 2)) {
            // p_d bit 1 (indirect light): one ray a pixel is far too noisy for the clamp below (the spread of single
            // samples is several times the signal), so a lamp switched off would linger for the whole history. Compared
            // instead: the mean of this frame's 5x5 samples against the mean of the HISTORY over the same 5x5 (detail
            // inside the block cancels). Where they differ by more than k standard errors of the first, the light has
            // changed: the history is moved by the excess and counts for less.
            float3 hm = 0; float2 hv = 0; float hn = 0; int2 c0 = int2(floor(pp + 0.5));
            for (int y2 = -2; y2 <= 2; ++y2) for (int x2 = -2; x2 <= 2; ++x2) {
                int2 q = c0 + int2(x2, y2); if (any(q < 0) || any(q >= size)) continue;
                if (t_geoPrev.Load(int3(q, 0)).w <= 0) continue;
                hm += t_b.Load(int3(q, 0)).rgb; hv += t_c.Load(int3(q, 0)).xy; hn += 1;
            }
            if (hn > 12 && n > 12) {
                hm /= hn; hv /= hn;
                // (Once the white spots are shared out the 25 samples are no longer 25: one bright ray stands in all of them, the same everywhere, which looked like light that
                // had come on for certain. Dark rooms were covered with squares and dots that way, and 2 to 4 % too bright: issue 37, until 2.0.0. So the samples as traced are asked.)
                float3 now = m1, dev = sd; if (before) { const float3 tint = m1 / max(Luma(m1), 1e-5); now = l1 * tint; dev = sqrt(max(0, l2 - l1 * l1)) * tint; }
                float3 delta = now - hm, slack = 0.03 * (now + hm) + 0.002, band = k * dev / sqrt(n) + slack;
                float3 excess = sign(delta) * max(abs(delta) - band, 0);
                // 25 rays that all miss the few bright spots have no spread and look like a light that went out, and nothing ever makes up for what is taken away
                // then: until 29 Dec 2026 that cost a seventh of the bounced light on open ground and half of it under trees. So a change has to be seen by more
                // of them: by the 24 x 24 pixels around (t_d, "change" below), whose light went the same way over the last few frames by more than three standard
                // errors, or right here by more than the spread the history has known.
                float3 s = 0; const int2 b0 = px / CHANGE, last = (size + CHANGE - 1) / CHANGE - 1;
                for (int j2 = 0; j2 < 9; ++j2) { const int2 q = b0 + int2(j2 % 3, j2 / 3) - 1; if (all(q >= 0) && all(q <= last)) s += t_d.Load(int3(q, 0)).xyz; }
                if (s.y > 0) {   // (nothing there yet, or nobody keeps it: every excess counts)
                    const float3 spread = max(dev, sqrt(max(0, hv.y - hv.x * hv.x)) * hm / max(Luma(hm), 1e-4));
                    if (!any(abs(delta) > k * spread / sqrt(n) + slack))
                        excess = abs(s.x) > 3 * sqrt(s.z * (CHANGE_NEW / (2 - CHANGE_NEW)) / (CHANGE * CHANGE)) + 0.04 * s.y ? (s.x < 0 ? min(excess, 0) : max(excess, 0)) : 0;
                }
                // light that comes on is seldom certain from 25 single rays; where the blocks around are certain of a change, new frames count for a fifth until the history has caught up
                if (before && s.y > 0 && abs(s.x) > 4 * sqrt(s.z * (CHANGE_NEW / (2 - CHANGE_NEW)) / (CHANGE * CHANGE)) + 0.05 * s.y) len = min(len, 4);
                if (any(excess != 0)) { float3 z3 = abs(delta) / band; float z = max(z3.x, max(z3.y, z3.z)); len = min(len, max(2, len / (z * z))); hist.rgb = max(hist.rgb + excess, 0); mom = float2(Luma(hist.rgb), Luma(hist.rgb) * Luma(hist.rgb) + max(0, mom.y - mom.x * mom.x)); }
            }
        } else if (k > 0) { float3 slack = k * sd + 0.05 * (m1 + 0.2);   // (the slack: 25 one-ray samples at the faint end of a penumbra can all read "lit")
                     float3 lo = m1 - slack, hi = m1 + slack; float3 c = clamp(hist.rgb, lo, hi);
                     if (any(c != hist.rgb)) len = min(len, 3); hist.rgb = c; }   // the light changed here: start trusting new frames again
        float a = 1 / (len + 1);
        color = lerp(hist.rgb, raw, a); moments = lerp(mom, moments, a);
    }
    len = min(len + 1, float(p_b & 0xffff));
    float var = max(0, moments.y - moments.x * moments.x);
    if (len < 4) var = max(var, Luma(sd * sd));
    // Young: where little light gets in, most of the first rays find none, and 25 that found none have no spread: the filter took such a pixel for certainly black and
    // let in nothing of what the lit ones beside it share out. Newly seen walls came up as bright dots with black between them, then as blotches (issue 37). So while
    // the history is short the spread is taken from much further out, one in a dozen of the pixels up to 13 away. Times
    // 64, because the white spots were shared out before (spots_take): 25 pixels hold the same sample, and the rounds of the filter would take them for 25 samples. In effect the
    // brightness stops nothing at first, only the surfaces do. Error and grain of the first frame: a half and a quarter of what they were (rt_test -young).
    [branch] if (len < float((p_b >> 16) & 0xff)) {
        float s1 = m1.x * 0.2126 + m1.y * 0.7152 + m1.z * 0.0722, s2 = Luma(sd * sd) + s1 * s1; s1 *= n; s2 *= n;
        for (int i = 0; i < 16; ++i) { const int2 q = px + kWide[i]; if (any(q < 0) || any(q >= size) || t_geo.Load(int3(q, 0)).w <= 0) continue; const float l = Luma(Signal(q)); s1 += l; s2 += l * l; n += 1; }
        s1 /= n; var = max(var, (s2 / n - s1 * s1) * float(p_b >> 24));
    }
    u_0[px] = float4(color, len); u_1[px] = float4(moments, seen);
    u_2[px] = float4(color, scatter ? -max(var / len, 1e-6) : var / len);
}
[numthreads(8, 8, 1)]
void temporal(uint3 id : SV_DispatchThreadID) { Temporal(id.xy, 0, false); }
// The same for the sun's shadows: the pixels around are read once for the group instead of 25 times a pixel (StarMrGamer, pull request 24: a third less for this step on
// a Radeon and on an RTX 5090). The indirect light and the lamps have more to compare and keep to the plain reads: this way they were slower on both.
[numthreads(8, 8, 1)]
void temporal_sun(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const int2 corner = int2(group.xy * 8) - 2, size = PassSize();
    for (uint t = thread; t < 144; t += 64) {
        const int2 q = corner + int2(t % 12, t / 12); float4 v = 0;
        if (all(q >= 0) && all(q < size) && t_geo.Load(int3(q, 0)).w > 0) v = float4(Signal(q), 1);
        s_near[t] = v;
    }
    GroupMemoryBarrierWithGroupSync();
    Temporal(id.xy, thread, true);
}

// White spots. One ray in a hundred of the indirect light finds something very bright, and that sample is a white spot for as long as the history is short.
// What a sample has above so many times the mean of its neighbours on the same surface (p_b, in quarters) is taken off it and shared out in equal parts over
// them and itself. The light stays: each pixel gets from a neighbour exactly what that one gives away. Cutting it off would darken the picture.
// The idea is StarMrGamer's (pull request 13).
// spots_give: t_a the rays' light. u_0 (32 bits a channel) what the pixel gives to each receiver, a: who they are, a bit for each of the 24 places around it.
// spots_take: t_a the same, t_b spots_give's. u_0 the light after the exchange, a: the sample's brightness before it (what the filter calls noise is that one's).
float2 Spot(int i) { return float2(i % 5, i / 5) - 2; }   // 0 .. 24, 12 the pixel itself
[numthreads(8, 8, 1)]
void spots_give(uint3 id : SV_DispatchThreadID)
{
    const int2 px = id.xy, size = PassSize(); if (any(px >= size)) return;
    u_0[px] = 0; const float4 geo = t_geo.Load(int3(px, 0)); const float3 raw = t_a.Load(int3(px, 0)).rgb; const float lum = Luma(raw); if (geo.w <= 0 || lum <= 1e-4) return;
    const float slope = max(abs(dot(geo.xyz, ViewDir(float2(px * p_a) + 0.5))), 0.05), tol = geo.w * (0.01 + 6.0 * p_a * g_invSize.y / slope);
    float sum = 0, cnt = 0, sumAll = 0, cntAll = 0; uint to = 0, toAll = 0, bit = 1;
    for (int i = 0; i < 25; ++i) {
        if (i == 12) continue;
        const int2 q = px + int2(Spot(i)); const float4 gq = all(q >= 0) && all(q < size) ? t_geo.Load(int3(q, 0)) : 0;
        if (gq.w > 0) {
            const float l = Luma(t_a.Load(int3(q, 0)).rgb); toAll |= bit; sumAll += l; cntAll += 1;
            if (dot(gq.xyz, geo.xyz) >= 0.8 && abs(gq.w - geo.w) <= tol) { to |= bit; sum += l; cnt += 1; }
        }
        bit <<= 1;
    }
    if (cnt < 6) { to = toAll; sum = sumAll; cnt = cntAll; }   // (a blade of grass, a twig: hardly any neighbours of its own, so whatever is around it)
    const float limit = p_b * 0.25 * sum / max(cnt, 1) + 1e-4; if (cnt < 3 || lum <= limit) return;
    u_0[px] = float4(raw * ((1 - limit / lum) / (cnt + 1)), float(to));   // (24 bits: a float holds them all)
}
[numthreads(8, 8, 1)]
void spots_take(uint3 id : SV_DispatchThreadID)
{
    const int2 px = id.xy, size = PassSize(); if (any(px >= size)) return;
    const float3 raw = t_a.Load(int3(px, 0)).rgb; const float4 own = t_b.Load(int3(px, 0)); float3 sum = raw - own.rgb * countbits(uint(own.a)); uint bit = 1u << 23;
    for (int i = 0; i < 25; ++i) {   // (the neighbour at place i sees this pixel at place 24 - i)
        if (i == 12) continue;
        const int2 q = px + int2(Spot(i)); const float4 g = all(q >= 0) && all(q < size) ? t_b.Load(int3(q, 0)) : 0;
        if (uint(g.a) & bit) sum += g.rgb;
        bit >>= 1;
    }
    u_0[px] = float4(max(sum, 0), Luma(raw));
}

// Has the bounced light changed? Over blocks of CHANGE pixels, a running mean of what the new rays bring more than the history has (x), of what that has (y)
// and of the variance of single rays (z). t_a: this frame's moments (z, w: "seen" above), t_b: last frame's blocks. p_d bit 0: there are none.
[numthreads(8, 8, 1)]
void change(uint3 id : SV_DispatchThreadID)
{
    const int2 size = PassSize(), at = int2(id.xy) * CHANGE; if (any(at >= size)) return;
    float3 s = 0;
    for (int y = 0; y < CHANGE; ++y) for (int x = 0; x < CHANGE; ++x) {
        const int2 q = at + int2(x, y); if (any(q >= size) || t_geo.Load(int3(q, 0)).w <= 0) continue;
        const float4 m = t_a.Load(int3(q, 0)); if (m.w > 0) s += float3(m.z, m.w, max(0, m.y - m.x * m.x));
    }
    s /= CHANGE * CHANGE; u_0[id.xy] = float4((p_d & 1) ? s : lerp(t_b.Load(int3(id.xy, 0)).xyz, s, CHANGE_NEW), 0);
}

static const float kTap[3] = { 3.0 / 8, 1.0 / 4, 1.0 / 16 };   // the B3 spline's 5 taps
struct Round { int2 px, size; float4 geo; float3 pos, ray0, rayX, rayY; float lum, lumScale; bool scatter; float3 sum; float varSum, wSum; };   // atrous: the pixel, and what its taps have brought
void Tap(inout Round r, int dx, int dy)
{
    if (!dx && !dy) return;
    int2 q = r.px + int2(dx, dy) * (int)p_b; if (any(q < 0) || any(q >= r.size)) return;
    float4 gq = t_geo.Load(int3(q, 0)); if (gq.w <= 0) return;
    float4 cq = t_a.Load(int3(q, 0)); const bool tangle = cq.a < 0; cq.a = abs(cq.a);
    float3 off = normalize(r.ray0 + r.rayX * q.x + r.rayY * q.y) * gq.w - r.pos;
    // same plane: the neighbour lies in the surface's plane (to within a slope, since the normals may be bump-mapped ones)
    float nn = saturate(dot(r.geo.xyz, gq.xyz)); nn *= nn; nn *= nn; nn *= nn; nn *= nn; nn *= nn;   // to the 32nd power
    float w = kTap[abs(dx)] * kTap[abs(dy)], apart = abs(Luma(cq.rgb) - r.lum) * r.lumScale;
    // scatter: like distance; other scatter in full, a plain surface behind or below it a little unless it faces the same way. The first two rounds
    // average whatever they find (the spread of single rays says nothing yet), the wider ones keep to the like in brightness.
    if (r.scatter) w *= max(tangle ? 1 : 0.15, nn) * exp(-abs(gq.w - r.geo.w) / (0.12 * r.geo.w) - (p_b >= 4 ? apart : 0));   // (from the eye, blades side by side in a tuft are a tenth or two of the way apart)
    else w *= nn * exp(-abs(dot(r.geo.xyz, off)) / (0.25 * length(off) + 0.001 * r.geo.w) - apart);
    r.sum += cq.rgb * w; r.varSum += cq.a * w * w; r.wSum += w;
}
[numthreads(8, 8, 1)]
void atrous(uint3 id : SV_DispatchThreadID)
{
    int2 px = id.xy; int2 size = PassSize(); if (px.x >= size.x || px.y >= size.y) return;
    float4 c = t_a.Load(int3(px, 0)); float4 geo = t_geo.Load(int3(px, 0));
    if (geo.w <= 0) { u_0[px] = c; return; }
    const bool scatter = c.a < 0; c.a = abs(c.a);
    // the variance itself is noisy: a 3x3 Gaussian of it steers the luma weight
    float var = 0, vw = 0;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        int2 q = px + int2(x, y); if (any(q < 0) || any(q >= size)) continue;
        float k = (x ? 1 : 2) * (y ? 1 : 2); var += abs(t_a.Load(int3(q, 0)).a) * k; vw += k;
    }
    // p_d bit 2: where nothing around is uncertain (fully lit, fully dark: most of a shadow picture) the luma weight
    // below lets no differing neighbour in anyway; the pixel is passed through and the 24 taps are saved.
    if ((p_d & 4) && var <= 0) { u_0[px] = c; return; }
    float lumScale = 1 / (asfloat(p_c) * sqrt(max(var / vw, 0)) + 1e-3);
    // the direction through a pixel is linear in the pixel before it is normalised (the far plane is a plane): three
    // unprojections here instead of one a tap
    float3 ray0 = Unproject(NdcOf(0.5), 1) - g_cameraPos, rayX = (Unproject(NdcOf(float2(1.5, 0.5)), 1) - g_cameraPos - ray0) * p_a, rayY = (Unproject(NdcOf(float2(0.5, 1.5)), 1) - g_cameraPos - ray0) * p_a;
    float3 pos = normalize(ray0 + rayX * px.x + rayY * px.y) * geo.w; float lum = Luma(c.rgb);   // (relative to the camera)
    Round r; r.px = px; r.size = size; r.geo = geo; r.pos = pos; r.ray0 = ray0; r.rayX = rayX; r.rayY = rayY; r.lum = lum; r.lumScale = lumScale; r.scatter = scatter;
    r.sum = c.rgb * (kTap[0] * kTap[0]); r.varSum = c.a * (kTap[0] * kTap[0]) * (kTap[0] * kTap[0]); r.wSum = kTap[0] * kTap[0];
    // The rounds after the first take 3 x 3 taps instead of 5 x 5, 8 instead of 24, with next to no difference in the picture: each of them starts from what the
    // round before it has averaged (StarMrGamer, pull request 30). Not the sun's shadow (p_d bit 2), most of whose pixels have left above.
    // Two loops of fixed size: one loop whose size is looked up costs the first round a tenth.
    [branch] if (!(p_d & 4) && p_b >= 2) { for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) Tap(r, dx, dy); }
    else { for (int dy = -2; dy <= 2; ++dy) for (int dx = -2; dx <= 2; ++dx) Tap(r, dx, dy); }
    float v = r.varSum / (r.wSum * r.wSum);
    u_0[px] = float4(r.sum / r.wSum, scatter ? -max(v, 1e-6) : v);
}

// Another denoiser's picture (AMD's Ray Regeneration) at this filter's brightness. Over there a stretch of ground loses up to a tenth of its
// bounced light while the camera stands, and finds it again within a tenth of a second once it moves: the ground pulses. Its fine detail is
// good, though, and how bright a stretch is as a whole this filter keeps steady. So both pictures are averaged over blocks of LEVEL pixels, and
// the other one is scaled by what this one has around a pixel over what it has there itself, smoothly from block to block.
// level_blocks (over the blocks): t_a this filter's result (a < 0: scatter), t_b the other's. u_0, u_1: their means, a the share of the block that counted.
// level: t_a, t_b the same, t_c, t_d the blocks. u_0 the other's, scaled (p_b 0: as it is); this filter's own for scatter, which over there stays as raw as
// it came, and for what lies between it: a patch of three or four points in a tuft that happen to face one way is no better than the rest.
// p_b: LEVEL_SCALE scale it; LEVEL_METAL the game's albedo target is in t_geoPrev and metal bears its mark there (lighting/metal.hlsli): metal is this
// filter's as well. It has little colour of its own and stands in the shade of its own roofs, so what the other one leaves of blotches in the bounced
// light, and along an outline, is what one sees of it; its reflections come from their own filter beside it either way.
// Every pixel, last: no channel further from this filter's own than LEVEL_ROOM times the least and the most it has on the same surface around. The other one lets
// single bright rays through on plain walls (an RX 9070 XT again), as dots that flicker; and what warm light it loses beyond the blocks' reach comes back so.
#define LEVEL 8
#define LEVEL_ROOM 1.35
#define LEVEL_STEP 0.03   // an outline before another surface: the depth jumps by this share, and not along the surface
#define LEVEL_SCALE 1u
#define LEVEL_METAL 2u
static const int2 kRing[8] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1), int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1) };
bool Mine(int2 q, float a) { return a < 0 || ((p_b & LEVEL_METAL) && MetalMarked(t_geoPrev.Load(int3(q * (int)p_a, 0)).a)); }
[numthreads(8, 8, 1)]
void level_blocks(uint3 id : SV_DispatchThreadID)
{
    const int2 size = PassSize(), at = int2(id.xy) * LEVEL; if (any(at >= size)) return;
    float4 a = 0, b = 0;
    for (int y = 0; y < LEVEL; ++y) for (int x = 0; x < LEVEL; ++x) {
        const int2 q = at + int2(x, y); if (any(q >= size) || t_geo.Load(int3(q, 0)).w <= 0) continue;
        const float4 m = t_a.Load(int3(q, 0)); const float3 o = t_b.Load(int3(q, 0)).rgb; if (Mine(q, m.a) || !all(o < 65504.0)) continue;
        a += float4(m.rgb, 1); b += float4(clamp(o, 0, m.rgb * 2 + 1e-4), 1);   // (the rare single ray does not count for what it is: it is cut below, and all around it would be darker for it)
    }
    const float n = max(a.a, 1); u_0[id.xy] = float4(a.rgb / n, a.a / (LEVEL * LEVEL)); u_1[id.xy] = float4(b.rgb / n, a.a / (LEVEL * LEVEL));
}
[numthreads(8, 8, 1)]
void level(uint3 id : SV_DispatchThreadID)
{
    const int2 px = id.xy, size = PassSize(); if (px.x >= size.x || px.y >= size.y) return;
    const float4 own = t_a.Load(int3(px, 0)), geo = t_geo.Load(int3(px, 0)); if (geo.w <= 0) { u_0[px] = own; return; }
    float mine = Mine(px, own.a) ? 1 : 0, beside = 0; float3 least = own.rgb, most = own.rgb;
    // Outlines are this filter's too, against the sky, before another surface and along the picture's border: the other one hands them back all but raw
    // (seen on an RX 9070 XT: a lit beam dark, with bright dots; its last column single rays)
    const float3 ray0 = Unproject(NdcOf(0.5), 1) - g_cameraPos, rayX = (Unproject(NdcOf(float2(1.5, 0.5)), 1) - g_cameraPos - ray0) * p_a, rayY = (Unproject(NdcOf(float2(0.5, 1.5)), 1) - g_cameraPos - ray0) * p_a;   // (as atrous)
    const float3 pos = normalize(ray0 + rayX * px.x + rayY * px.y) * geo.w;
    [loop] for (int e = 0; e < 16 && mine < 1; ++e) {
        const int2 q = px + kRing[e & 7] * (e < 8 ? 1 : 2); const float edge = e < 8 ? 1.0 : 0.5; const bool in_ = all(q >= 0) && all(q < size); const float4 gq = in_ ? t_geo.Load(int3(q, 0)) : 0;
        if (gq.w <= 0) { mine = max(mine, edge); continue; }
        const float4 cq = t_a.Load(int3(q, 0)); if (e >= 8 && Mine(q, cq.a)) { beside += 1.0 / 3; continue; }
        const float3 off = normalize(ray0 + rayX * q.x + rayY * q.y) * gq.w - pos;
        if (abs(gq.w - geo.w) > LEVEL_STEP * min(gq.w, geo.w) && abs(dot(geo.xyz, off)) > 0.3 * length(off)) { mine = max(mine, edge); continue; }
        least = min(least, cq.rgb); most = max(most, cq.rgb);
    }
    mine = max(mine, beside); if (mine >= 1) { u_0[px] = own; return; }
    float3 other = t_b.Load(int3(px, 0)).rgb; other = all(other < 65504.0) ? max(other, 0) : own.rgb;
    if (p_b & LEVEL_SCALE) {
        const float2 t = (px + 0.5) / LEVEL - 0.5; const int2 i = int2(floor(t)), last = (size + LEVEL - 1) / LEVEL - 1; const float2 f = t - i, g = 1 - f;
        const float2 k[4] = { g * g * g / 6, (4 - 6 * f * f + 3 * f * f * f) / 6, (4 - 6 * g * g + 3 * g * g * g) / 6, f * f * f / 6 };   // the cubic B-spline: no edges between blocks
        float3 a = 0, b = 0;
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) { const int3 q = int3(clamp(i + int2(x, y) - 1, 0, last), 0); const float4 qa = t_c.Load(q); const float w = k[x].x * k[y].y * qa.a; a += qa.rgb * w; b += t_d.Load(q).rgb * w; }
        other *= clamp((a + 1e-5) / (b + 1e-5), 0.25, 4);   // (as far as the other's brightness may wander, or it lose a colour: firelight came back a quarter weaker on an RX 9070 XT)
        other = clamp(other, least / LEVEL_ROOM, most * LEVEL_ROOM);
    }
    u_0[px] = float4(lerp(other, own.rgb, mine), own.a);
}

// What the other one adds is fine detail, which stays where it is; what comes and goes in it from frame to frame is noise. So of its picture only the detail counts, as
// a factor on this filter's light, averaged over the last frames along the motion: this filter's light changes at once, and the picture is as steady as with it alone.
// t_a this filter's result, t_b level's, t_c last frame's factors less 1 (a: their frames), u_0 the light, u_1 the factors less 1. (Less 1: a half float is cut
// off, not rounded, when it is written, and 32 frames of that took a hundredth of the light away.) p_b: the most frames. p_d bit 0: there is no last frame.
#define DETAIL 1.5   // and no factor beyond this, or below its inverse
[numthreads(8, 8, 1)]
void level_steady(uint3 id : SV_DispatchThreadID)
{
    const int2 px = id.xy, size = PassSize(); if (any(px >= size)) return;
    const float4 own = t_a.Load(int3(px, 0)), geo = t_geo.Load(int3(px, 0)); if (geo.w <= 0) { u_0[px] = own; u_1[px] = 0; return; }
    const float3 now = clamp((t_b.Load(int3(px, 0)).rgb + 1e-4) / (own.rgb + 1e-4), 1 / DETAIL, DETAIL); float4 was = 0; float w = 0;
    if (!(p_d & 1)) {   // where this was last frame: as temporal does it
        const int2 fpx = px * p_a; const float2 prevUv = (fpx + 0.5) * g_invSize + t_motion.Load(int3(fpx, 0));
        float2 pp = (prevUv * g_size - 0.5) / p_a; if (g_flags & RT_FLAG_JITTER_EXACT) pp += (g_prevJitter - g_jitter) / p_a;
        const int2 ip = int2(floor(pp)); const float2 f = pp - ip; const float3 view = ViewDir(fpx + 0.5);
        const float expect = length(g_cameraPos + view * geo.w - g_prevCameraPos), tol = expect * (0.02 + 2.0 * p_a * g_invSize.y / max(abs(dot(geo.xyz, view)), 0.02));
        for (int j = 0; j < 4; ++j) {
            const int2 o = int2(j & 1, j >> 1), q = ip + o; if (any(q < 0) || any(q >= size)) continue;
            const float4 gp = t_geoPrev.Load(int3(q, 0)); if (gp.w <= 0 || abs(gp.w - expect) > tol || dot(gp.xyz, geo.xyz) < 0.85) continue;
            const float wj = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y); was += t_c.Load(int3(q, 0)) * wj; w += wj;
        }
    }
    const float seen = w > 0.01 ? was.a / w : 0, len = min(seen + 1, float(p_b)); const float3 k = seen > 0 ? lerp(was.rgb / w, now - 1, 1 / len) : now - 1;
    u_0[px] = float4(own.rgb * (1 + k * saturate(len / 8)), own.a); u_1[px] = float4(k, len);   // (ground that has just come into view: this filter's alone at first)
}
