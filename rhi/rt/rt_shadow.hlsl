// Soft sun shadows (checks R4, R6, R8): from the surface the game drew at each pixel, g_shadowSpp rays (1 in the game)
// into the sun's disc. Output u_0, full resolution: rgb = the fraction of sunlight arriving, coloured where it came
// through glass or thin things (RT_FLAG_TRANSMIT: leaves, cloth; rt_common.hlsli, ThinPass); a = 1. Noisy at 1 ray a
// pixel by design: rt_denoise.hlsl (temporal, then atrous) follows.
// A pixel facing away from the sun gets 0 without a ray unless RT_FLAG_BACKSUN is set (see below).
// With RT_FLAG_OCCLUDER_DIST (an outside denoiser, rt_nrd.h): a = the penumbra's radius at the pixel from the nearest
// occluder (RtNrdPenumbraSun: 0 where the surface faces away and is not traced, 65504 where nothing is in the way).
// With RT_HAND in p_d (AMD's Ray Regeneration, rt_rayregen.h): one white-noise ray; a = the distance to what stopped it (65504: the
// light arrives). A ray through glass or a thin thing is no half-way answer there: it passes with the probability of the share let
// through (rgb: that tint at a luminance of 1), else that layer stopped it. The mean over frames is what the other paths give.
// The distance is some occluder's, the first the search came upon (three times as fast on an RX 9070 XT as the nearest one's); where it matters,
// between light and shadow, rt_rayregen_suite.hlsl looks up the nearest one. RT_HAND_NEAREST: the nearest at once, everywhere.
#include "rt_common.hlsli"
#include "rt_nrd_pack.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint2 px = id.xy; if (px.x >= (uint)g_size.x || px.y >= (uint)g_size.y) return;
    float3 pos;
    const bool hand = (p_d & RT_HAND) != 0, wantT = hand || (g_flags & RT_FLAG_OCCLUDER_DIST) != 0; if (hand) g_white = true;
    if (!SurfaceAt(px, pos)) { u_0[px] = float4(1, 1, 1, wantT ? kRtNoOccluder : 1); return; }
    float3 n = ShadingNormal(px);   // (the game lights with this one: what faces away from the sun is its to say)
    // A surface facing away from the sun. The game's sun shader still lights some of them: back = albedo x albedo.a x
    // sat(-N.L) and a wrap term from target 30 (docs\lighting_model.md 297-300), which is how leaves and other thin
    // two-sided things glow against the light. Without RT_FLAG_BACKSUN they get 0 and lose that. With it they are traced,
    // from the side the pixel is seen from, and the leaf the pixel lies on does not count: cut-outs (and what
    // RT_FLAG_TRANSMIT calls thin) are passed over for the first stretch of the ray. Anything solid does count, also when it
    // is a single sheet: the game's walls are, their materials carry back-light too, and with the sun let through to their
    // backs the shaded side of a yellow wall glowed orange and that of a red one deep red (back is albedo x albedo).
    // RT_FLAG_BACK_SHEETS: the ray starts on the sunward side instead, and every single sheet passes the sun (the older way).
    bool away = dot(n, g_toSun) <= 0;
    if (away && !(g_flags & RT_FLAG_BACKSUN)) { u_0[px] = float4(0, 0, 0, wantT ? 0 : 1); return; }
    float dist = length(pos - g_cameraPos);
    // off the surface along its normal (pulling toward the eye instead gave rings next to lamps: BASELINE_CHECKS R4)
    bool leaf; const float3 from = SunRayFrom(pos, n, dist, leaf);
    uint spp = hand ? 1u : max(g_shadowSpp, 1u); float3 sum = 0; float tNear = kRtNoOccluder;
    for (uint s = 0; s < spp; ++s) {
        uint k = g_frame * spp + s;
        const float3 dir = SunRayTo(px, k, n, dist, leaf);
        if (wantT) {
            float t; float3 v;
            if (hand && !(p_d & RT_HAND_NEAREST)) v = VisibilityT(from, dir, 0, g_shadowRayLength, t, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH); else v = VisibilityT(from, dir, 0, g_shadowRayLength, t);
            if (hand && t < kRtNoOccluder) { float l = Luma(v); if (Rand(px, k, 2) < l) { v /= l; t = kRtNoOccluder; } else { v = 0; t = min(t, 60000.0); } }
            sum += v; tNear = min(tNear, t);
        }
        else sum += Visibility(from, dir, 0, g_shadowRayLength);
    }
    if (!away && any(sum > 0) && ContactShadow(px, pos, n, g_toSun, dist) == 0) { sum = 0; tNear = min(tNear, 1.0); }   // RT_FLAG_CONTACT: what the start offset skipped (an occluder a unit away)
    u_0[px] = float4(sum / spp, hand ? tNear : wantT ? RtNrdPenumbraSun(tNear, g_sunTanRadius) : 1);
}
