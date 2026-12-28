// Local lights (point, hemisphere and spot lamps) shaded and shadowed by the DLL in place of the game's deferred light
// draws (F4RHI_LIGHTSHADOWS; check R11; design in docs\port\rt_lights.md).
//
// The picture a pixel gets from its lamps is   unshadowed light  x  share of it that arrives.
//   * The unshadowed light is computed exactly, with the game's own lamp shader maths (rhi\lighting\ggx_brdf.hlsl and
//     the equations of df_light.hlsl: falloff, cone, Oren-Nayar, rim, specular, hair), for every light of the pixel's
//     grid cell: no noise, every detail of the normal map kept, and nothing changes where nothing is in the way.
//   * The share is estimated with ONE shadow ray a pixel, whatever the number of lights: the light the ray goes to is
//     drawn in proportion to what each light gives the pixel, last frame's and a neighbour's choices are reused through
//     a small reservoir a pixel (resampled importance sampling, the ReSTIR scheme), and the result is denoised.
//
// The game renders into the top-left g_size pixels of its targets (its render scale; the targets may be larger and hold
// anything outside that rectangle), with a projection that may be shifted by a fraction of a pixel each frame
// (g_clipToWorld has the shift in, so positions rebuilt from the depth buffer are right). Every read of a game target
// goes through the G...() helpers below, which keep inside the rectangle; the pass's own textures have its size.
//
// trace:   t_geo / t_geoPrev (rt_prep), t_a the game's albedo (target 26), t_b its material target (30),
//          t_c last frame's reservoirs (none: no reuse), t_d last frame's denoised shares (rgb diffuse, a specular; at
//          half resolution with p_a bit 0; read only with RT_LS_CENTRE).
//          u_0 this frame's noisy shares (rgb: of the diffuse light, a: of the specular light),
//          u_1 reservoirs (x: 1 + light index, y: gain, z: frames it stands for); with RT_LS_SIGNAL the signal for SIGMA instead,
//          u_2 unshadowed diffuse light (the game's units: what its shaders write to target 33, times 3),
//          u_3 unshadowed specular light (target 34's units).
// down:    t_a this frame's one-ray shares, t_b / t_c the unshadowed diffuse / specular light; u_0 the same at half resolution (each pixel the mean of the up to four it
//          covers that lie on its surface), which is what the denoiser then works on: a quarter of the work, four
//          samples a pixel. The unshadowed light stays at full resolution, so no detail of the picture is lost; only
//          the shadows' edges are a half-resolution pixel soft.
// resolve: t_a diffuse shares (rgb), t_b the specular share (r; its rgb's luma with p_a bit 9; its alpha with bit 11),
//          both at half resolution with p_a bit 10 (t_geoPrev is then this frame's half-resolution geometry, and the
//          shares are brought up with weights that keep them on their own surface; t_own, in t_motion's slot, is then
//          the one-ray estimates at full resolution),
//          t_c unshadowed diffuse, t_d unshadowed specular.
//          u_0 what is added to target 33 (a third of the light, as the game's shaders write it), u_1 to target 34,
//          u_2 the shares at the resolution they came in (kept for the next frame's trace; may be absent).
//          p_a bits 0..7: 0 the picture, 1 the shares alone, 2 unshadowed (shares 1), 3 how many lights the cell has.
#include "rt_common.hlsli"
#include "../lighting/ggx_brdf.hlsl"

// A second source of random numbers for what need not be blue noise (reuse decisions, the point on the light).
float Hash(uint2 px, uint n, uint dim)
{
    uint s = px.x * 1973u + px.y * 9277u + n * 26699u + dim * 0x9e3779b9u;
    s = s * 747796405u + 2891336453u; s = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u; s ^= s >> 22u;
    return float(s >> 8) * (1.0 / 16777216.0);
}

// The surface at a pixel, in scene space. First-person pixels (depth <= depthMin) are drawn by the game with their own
// projection; the game's light shaders rebuild them with the inverse of it (cb12 rows 24..27), and so does this.
int2   InRect(int2 q)    { return clamp(q, 0, int2(g_size) - 1); }
float  GDepth(int2 q)    { return t_depth.Load(int3(InRect(q), 0)); }
float2 GNormal(int2 q)   { return t_normal.Load(int3(InRect(q), 0)); }
float2 GMotion(int2 q)   { return t_motion.Load(int3(InRect(q), 0)); }
float4 GAlbedo(int2 q)   { return t_a.Load(int3(InRect(q), 0)); }     // trace (and the test's reference) alone
float4 GMaterial(int2 q) { return t_b.Load(int3(InRect(q), 0)); }
#define RT_LS_FP_REACH 40.0   // how far from the camera a first-person pixel is taken to be when its projection is unknown (the arms and the weapon are 20 to 60 units away)
// Whether first-person pixels send shadow rays: asked for, and their place is known.
bool FpRays() { return (g_lsFlags & (RT_LS_FP_TRACE | RT_LS_FP_MATRIX)) == (RT_LS_FP_TRACE | RT_LS_FP_MATRIX); }
bool LampSurface(uint2 px, out float3 pos, out bool firstPerson)
{
    float raw = GDepth(px); pos = 0; firstPerson = false; g_rtBody = RT_BODY_ALL;
    if (raw >= 0.99999) return false;
    if (raw <= g_depthMin) {
        firstPerson = true; g_rtBody = RT_BODY_FP;   // rays from the arms and the weapon never meet the player's own body
        if (!(g_lsFlags & RT_LS_FP_MATRIX)) {
            // The projection is not known this frame, so neither is the pixel's exact place. It is taken to be at arm's
            // length along the pixel's line of sight: the lamps around light it as they light that spot, and no ray is
            // sent from it (FpRays). The game's own lamp draws are not made while this pass runs: a pixel left out
            // here would be black.
            pos = g_cameraPos + ViewDir(px + 0.5) * RT_LS_FP_REACH; return true;
        }
        float4 v = mul(g_fpInvProj, float4(NdcOf(px + 0.5), raw / g_depthMin, 1));
        pos = g_cameraPos + mul((float3x3)g_viewToWorld, v.xyz / v.w);
        return true;
    }
    pos = Unproject(NdcOf(px + 0.5), saturate((raw - g_depthMin) / (1 - g_depthMin)));
    return true;
}

struct Surface { float3 pos, N, V; float NV; float4 material; float4 albedo; bool hair; };

// What lamp l adds at a surface before any shadow, as the game's light pixel shader computes it (df_light.hlsl with
// DF_POINT, and DF_SPOT / DF_SPECULAR / DF_IGNORE_ROUGHNESS / DF_IGNORE_RIM by the light's flags; technique bit 0x800,
// attenuation only, as docs\lighting_model.md section 5 has it). d: diffuse light (target 33 gets a third of it),
// s: specular light. False when the light gives the pixel nothing.
// A torch (the Pip-Boy light's flashlight mode; docs\port\rt_pipboy.md): RT_LIGHT_SPOT and RT_LIGHT_HEMI together, which
// no light of the game has. `exponent` holds floor(cosInner x 1024) + spill: full inside the inner cone, a smooth step
// down to the spill level at cosOuter, and the spill - a dim light over the half space ahead, so that the ground at the
// feet is not black - fades to nothing at the side (c: cosine of the angle from the axis; the HEMI test has already cut
// everything behind). rtp::PipboyCone (rt_pipboy.h) is the same on the CPU.
bool  Torch(RtLight l) { return (l.flags & (RT_LIGHT_SPOT | RT_LIGHT_HEMI)) == (RT_LIGHT_SPOT | RT_LIGHT_HEMI); }
float TorchCone(RtLight l, float c)
{
    float cosInner = floor(l.exponent) / 1024.0, spill = frac(l.exponent);
    float beam = smoothstep(l.cosOuter, max(cosInner, l.cosOuter + 1e-4), c);
    return lerp(spill * smoothstep(0.0, 0.3, c), 1.0, beam);
}
// A beam with a weak glow all round it (rhi\classic\armlight.inl): RT_LIGHT_SPOT with an exponent below 0. Minus the exponent is the cosine of the
// full middle in 1/1024 and, behind the point, the glow; cosOuter is where the edge ends.
float CarriedBeam(RtLight l, float c) { float inner = floor(-l.exponent) / 1024.0, glow = frac(-l.exponent); return lerp(glow, 1.0, smoothstep(l.cosOuter, max(inner, l.cosOuter + 1e-4), c)); }
// ... it falls off by (1 - distance / radius)^2.2, and its atten says where the opening in a house before the player is in the picture (cut.hlsli, F4CutEgg):
// xy its middle in tangents of the view, z floor: 8192 x half its width, fraction: how far it is open, 0: there is none. The light fades towards its edge
// over half the radius: beyond it stand the house's own unlit outer parts, and a lit room would end there in a line.
float CarriedEgg(RtLight l, float3 V)
{
    if (l.atten.z < 1) return 1; float3 d = mul(-V, (float3x3)g_viewToWorld); float2 q = (d.xy / max(d.z, 1e-3) - l.atten.xy) * float2(1, 1 / 0.61) * 8192 / floor(l.atten.z);   // 0.61: cutplan::kEggHigh
    return lerp(1, smoothstep(0, 0.5, 1 - length(q)), frac(l.atten.z));
}
// The player's own light (F4RHI_PIPBOYSHADOW / F4RHI_PIPBOYLIGHT_MODE). g_pad2 = 1 + its index in g_lights + its source
// radius / 64 (0: there is none this frame). Its shadow rays leave out everything that carries RT_MASK_PLAYER or
// RT_MASK_PLAYERBODY - the light starts inside the player - and go to a disc of its own radius.
bool  PlayerLamp(uint idx) { return g_pad2 >= 1.0 && idx + 1u == uint(g_pad2); }
float PlayerLampSize() { return frac(g_pad2) * 64.0; }
// g_pad1 (rtp::PipboyOptions; 0 when there is no such light, and in the tests that do not set it): how the light is taken.
//   bits 0..1  first-person pixels (the arms, the weapon, a power armour's frame): 0 lit by the light where the pass has
//              put it (12.8 units from the eye: white at arm's length, the fault of 2026-12-25), 1 not lit by it at all,
//              2 lit by the record at bits 4.. - the light where and as the GAME has it, which is what the game's own
//              draw gave them
//   bit 3      his own body is in its way as anything else is (a light held out from him: rhi\classic\armlight.inl)
//   bit 2      not 0: where this light gives a pixel most of its lamp light, the pixel's ray is sent every other frame
//              (a chequerboard that swaps each frame) and last frame's share at that surface is handed on between (trace)
//   bits 4..   index in g_lights of the game's own record (beyond g_lightCount; no cell's list holds it)
uint PlayerFp()      { return uint(g_pad1) & 3u; }
bool PlayerHalf()    { return g_pad2 >= 1.0 && ((uint(g_pad1) >> 2) & 1u) != 0u; }
bool PlayerBodyStops(){ return (uint(g_pad1) & 8u) != 0u; }
uint PlayerFpRecord(){ return uint(g_pad1) >> 4; }
bool Lamp(RtLight l, Surface sf, out float3 d3, out float3 s3, out float3 L, out float dist, out float NL)
{
    d3 = 0; s3 = 0; NL = 0;
    float3 to = l.pos - sf.pos; float d2 = dot(to, to); dist = sqrt(d2); L = to * rsqrt(max(d2, 1e-12));
    if (dist >= l.radius) return false;                       // the game draws the light's volume: nothing outside it
    float x = saturate(dist / l.radius);
    const bool carried = (l.flags & RT_LIGHT_SPOT) && l.exponent < 0;
    float att = pow(1.0 - (carried ? x : saturate(l.atten.y * pow(x, l.atten.z) + l.atten.x)), 2.2);
    if (l.flags & RT_LIGHT_HEMI) { if (dot(-L, l.axis) <= 0) return false; }   // the hemisphere's volume
    if (l.flags & RT_LIGHT_BOX) {                              // the box's volume (the game draws a box light as a point light through a box-shaped stencil volume)
        RtLight b = g_lights[uint(l.exponent)]; float3 q = sf.pos - b.pos;
        if (any(abs(float3(dot(q, b.axis), dot(q, b.atten), dot(q, float3(b.radius, b.cosOuter, b.exponent)))) > b.color)) return false;
    }
    if (Torch(l)) att *= TorchCone(l, dot(-L, l.axis));
    else if (carried) att *= CarriedBeam(l, dot(-L, l.axis)) * CarriedEgg(l, sf.V);
    else if (l.flags & RT_LIGHT_SPOT) {
        float cone = saturate(1.0 - (1.0 - saturate(dot(-L, l.axis))) / (1.0 - l.cosOuter));
        att *= min(pow(cone, l.exponent), 1.0);
    }
    if (!(att > 0.001)) return false;
    if (l.flags & RT_LIGHT_FLAT) { d3 = l.color * att; NL = 1; return true; }
    NL = dot(sf.N, L); float nl = saturate(NL);
    if (NL <= 0 && !sf.hair) return false;                    // (every term of the game's shader is zero there)
    float gloss = sf.material.x, strength = sf.material.y; bool spec = (l.flags & RT_LIGHT_SPECULAR) != 0;
    float exponent = GameSpecularExponent(gloss);
    float d = 0, s = 0;
    if (sf.hair) {
        // (target 30 holds the hair's direction in VIEW space there: the model is evaluated in that space, as the game does)
        VanillaHair(sf.material.xyz, mul(sf.V, (float3x3)g_viewToWorld), mul(L, (float3x3)g_viewToWorld), NL, sf.albedo.w, g_hairScale, g_hairShift, d, s);
        s = spec ? s * nl : 0;
        if (!(l.flags & (RT_LIGHT_NOROUGH | RT_LIGHT_NORIM))) d += VanillaRim(sf.V, L, nl, sf.NV, 1.0 - gloss);
    } else if (g_lsFlags & RT_LS_GGX) {
        GgxMaterial m = GgxMaterialFromGame(exponent, strength);
        GgxLight(m, sf.N, sf.V, L, spec, d, s);
    } else {
        d = (l.flags & RT_LIGHT_NOROUGH) ? max(NL, 0.0) : VanillaDiffuse(sf.N, sf.V, L, NL, sf.NV, 1.0 - gloss);
        if (spec) s = VanillaSpecular(sf.N, sf.V, L, nl, sf.NV, exponent, exponent) * strength * 3.141593 * nl;
        if (!(l.flags & (RT_LIGHT_NOROUGH | RT_LIGHT_NORIM))) d += VanillaRim(sf.V, L, nl, sf.NV, 1.0 - gloss);
    }
    if (!(d >= 0)) d = 0; if (!(s >= 0)) s = 0;               // (the game's own terms divide by n.v: no NaN leaves here)
    d3 = l.color * (d * att); s3 = l.color * (s * att);
    return any(d3 > 0) || any(s3 > 0);
}
// Light idx at a pixel: Lamp(), but the player's own light at a first-person pixel as PlayerFp() says.
bool LampAt(uint idx, bool firstPerson, Surface sf, out float3 d3, out float3 s3, out float3 L, out float dist, out float NL)
{
    RtLight l = g_lights[idx];
    if (firstPerson && PlayerLamp(idx)) {
        uint m = PlayerFp();
        if (m == 1u) { d3 = 0; s3 = 0; L = float3(0, 0, 1); dist = l.radius; NL = 0; return false; }
        if (m == 2u) l = g_lights[PlayerFpRecord()];
    }
    return Lamp(l, sf, d3, s3, L, dist, NL);
}
// How far short of the lamp a shadow ray toward it stops: g_lsLightNear (a quarter of the way at most), or, for a lamp that
// sits inside something of its own (flags bits 10..15, in units of 4: a bulb in its shade, rhi\f4rhi.cpp LightClassOf), as
// far as takes the ray out of that - half the way at most, so that what stands close to the lamp still shadows what is far.
// A fill in the mode that shadows fills softly (g_lsFillSize > 0, F4RHI_LIGHTFILL=4): such a light was placed anywhere - inside
// furniture, a wall, a ceiling - so its stop may be up to 0.8 of the way, and its source is large (LampSize): what stands
// near the pixel still shadows it, broadly, as bounce light would be shadowed.
bool  SoftFill(RtLight l) { return g_lsFillSize > 0 && ((l.flags >> 8) & 3u) == 3u; }
float LampSize(RtLight l) { return SoftFill(l) ? max(g_lsLightSize, g_lsFillSize) : g_lsLightSize; }
float LampStop(RtLight l, float len) { return max(min(g_lsLightNear, 0.25 * len), min(float((l.flags >> 10) & 63u) * 4.0 + (SoftFill(l) ? g_lsFillSize : 0.0), (SoftFill(l) ? 0.8 : 0.5) * len)); }
// How much a lamp's light counts at a pixel: what it adds to the final picture (the composite shows albedo x diffuse + specular).
float LampWeight(Surface sf, float3 d3, float3 s3) { return Luma(sf.albedo.rgb * d3 + s3) + 1e-6 * Luma(d3 + s3); }

bool CellOf(float3 at, out uint first, out uint count)
{
    first = 0; count = g_lightCount;
    if (!g_lightCount) return false;
    if (g_gridDim.x == 0) return true;
    int3 c = int3(floor((at - g_gridMin) * g_gridInvCell));
    if (any(c < 0) || any(c >= int3(g_gridDim))) { count = 0; return false; }
    uint cell = (uint(c.z) * g_gridDim.y + uint(c.y)) * g_gridDim.x + uint(c.x);
    first = g_lightGrid[cell]; count = g_lightGrid[cell + 1] - first;
    if (count > g_lightCount || first > RT_GRID_UINTS - count) { count = 0; return false; }   // hitch-s1d: no cell lists a light twice, so a larger count is not a grid of this frame; no loop may take its end from the buffer's content
    return count != 0;
}

Texture2D<float4> t_own : register(t7);   // resolve with half-resolution shares: this frame's one-ray estimates at full resolution (in t_motion's place, which resolve does not read)
#define LS_MAX_CANDIDATES 128u
// ---- the signal for NVIDIA's SIGMA shadow denoiser (RT_LS_SIGNAL; docs\port\rt_lights.md, "NRD") -------------------------
// One RGBA16F texel a pixel, as rt_nrd_pack.hlsli of branch w3-nrd defines it for the sun: rgb = the light that gets
// through toward the ONE lamp the pixel chose (1, 0, or the tint of glass), a = the penumbra's radius in scene units
// from that ray's NEAREST occluder: kRtNoOccluder when nothing is in the way, 0 where no lamp lights the pixel (it
// faces away from them). The radius is RtNrdPenumbraLocal's (rt_nrd_pack.hlsli), "nothing" its kRtNoOccluder.
#include "rt_nrd_pack.hlsli"
// As Visibility (rt_common.hlsli), but the NEAREST opaque surface is found (no "first hit ends the search"), which
// costs more: t = its distance; with glass alone in the way the nearest glass; kRtNoOccluder with nothing.
float3 VisibilityNearest(float3 o, float3 d, float tMax, out float t)
{
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0; r.TMax = tMax;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(g_scene, 0, RT_MASK_OPAQUE | RT_MASK_CUTOUT | RT_MASK_GLASS | g_rtBody, r);
    float3 through = 1; float tGlass = kRtNoOccluder; uint layers = 0;
    while (q.Proceed()) {
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        RtInstance i = g_instances[q.CandidateInstanceIndex()];
        const float corner = CornerAlpha(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()); if ((i.flags & RT_INST_CUTOUT) && corner < i.alphaRef) continue;   // faded out whatever the texture holds: no read
        float4 m = Material(i, HitUv(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics())); m.a *= corner;
        if (i.flags & RT_INST_GLASS) { through *= lerp(1, m.rgb, saturate(i.alphaRef * m.a)); tGlass = min(tGlass, q.CandidateTriangleRayT()); }
        else if (!(i.flags & RT_INST_CUTOUT) || m.a >= i.alphaRef) {   // thin things as in VisibilityT (RT_FLAG_TRANSMIT; docs\port\rt_transmission.md)
            if (ThinPass(i, q.CandidatePrimitiveIndex(), m, through, layers)) tGlass = min(tGlass, q.CandidateTriangleRayT()); else q.CommitNonOpaqueTriangleHit();
        }
    }
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) { t = q.CommittedRayT(); return 0; }
    t = any(through < 0.999) ? tGlass : kRtNoOccluder; return ThinShown(through, layers);
}
// ---- the player's own body as a caster (g_lsBodySize; docs\port\rt_lights.md 2.8) ------------------------------------------
// In first person the body stands AT the camera: every lamp behind the player throws its shadow, large, onto whatever
// the player looks at, and with a point for a source its edge is a hard line across the picture. The body is therefore
// shadowed with a source of its own radius whenever the lamps' is smaller: the pixel's ray leaves the body out, and a
// second ray, which can meet the body alone, goes to a point of a disc of that radius around the lamp.
bool BodySoft(bool firstPerson, float lampSize) { return g_lsBodySize > lampSize && !firstPerson && !(g_lsFlags & RT_LS_SIGNAL); }
// 0 when the body stands between `from` and a point (chosen by u) of the disc around the lamp, 1 otherwise.
float BodyLets(float3 from, float3 lamp, float3 L, float dist, float2 u)
{
    float3 t, b; Basis(L, t, b); float a = u.x * 6.2831853, rr = sqrt(u.y) * min(g_lsBodySize, 0.25 * dist);
    float3 dir = lamp + t * (rr * cos(a)) + b * (rr * sin(a)) - from; float len = length(dir); dir /= max(len, 1e-3);
    RayDesc r; r.Origin = from; r.Direction = dir; r.TMin = 0; r.TMax = max(len - min(g_lsLightNear, 0.25 * len), 0);
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(g_scene, 0, RT_MASK_PLAYERBODY, r);
    while (q.Proceed()) {
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        RtInstance i = g_instances[q.CandidateInstanceIndex()];
        if (i.flags & RT_INST_GLASS) continue;
        if (!(i.flags & RT_INST_CUTOUT) || Material(i, HitUv(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics())).a * CornerAlpha(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()) >= i.alphaRef) q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}
// Last frame's denoised shares at a pixel of last frame (trace; they are kept at the resolution they were denoised at).
float4 PrevShares(int2 at) { if (p_a & 1) at = min(at >> 1, (int2(g_size) - 1) >> 1); return saturate(t_d.Load(int3(at, 0))); }

[numthreads(8, 8, 1)]
void trace(uint3 id : SV_DispatchThreadID)
{
    uint2 px = id.xy; if (px.x >= (uint)g_size.x || px.y >= (uint)g_size.y) return;
    u_0[px] = float4(1, 1, 1, 1); u_1[px] = 0; u_2[px] = 0; u_3[px] = 0;
    Surface sf; bool firstPerson;
    if (!LampSurface(px, sf.pos, firstPerson)) return;
    uint first, count;
    if (!CellOf(sf.pos, first, count)) return;
    float4 geo = t_geo.Load(int3(px, 0));
    // (the normal from the game's own target, not from the geometry texture: that one holds half floats, whose rounding
    //  shortens the vector by a few parts in ten thousand - 5 to 15 % of a tight highlight)
    sf.N = DecodeNormal(GNormal(px)); sf.V = normalize(g_cameraPos - sf.pos); sf.NV = dot(sf.N, sf.V);
    sf.material = GMaterial(px); sf.albedo = GAlbedo(px);
    sf.hair = abs(sf.material.w * 255.0 - 1.0) < 0.25;
    bool grid = g_gridDim.x != 0;

    // Every light of the cell when there are no more than g_lsCandidates of them (the unshadowed light is then exact).
    // Otherwise the first three quarters of that number from the head of the cell's list, each for itself (the grid's
    // builder puts the lights that can give the cell most first), and for the rest of the list one light from each
    // of as many equal stretches as remain, each standing for its stretch.
    uint K = clamp(g_lsCandidates, 1u, LS_MAX_CANDIDATES); bool exact = count <= K;
    uint top = exact ? count : K - max(K / 4, 1u), strata = exact ? 0 : K - top, tail = count - top; float step = exact ? 1 : float(tail) / strata;
    float u0 = Rand(px, g_frame, 0), r = Rand(px, g_frame, 1);
    float3 Ud = 0, Us = 0; float wSum = 0, wOwn = 0;         // wOwn: the player's own light's part of wSum
    uint pick = ~0u; float3 pd = 0, ps = 0, pL = 0; float pw = 0, pDist = 0, pNL = 0;
    uint nearest = ~0u; float nearestX = 1;                   // the light the pixel is deepest inside the reach of, whether or not it lights it
    for (uint j = 0; j < top + strata; ++j) {
        uint k = j < top ? j : top + min(uint((j - top + u0) * step), tail - 1); float each = j < top ? 1 : step;
        uint idx = grid ? min(g_lightGrid[first + k], g_lightCount - 1) : k;   // hitch-s1d: min
        float3 d3, s3, L; float dist, NL;
        if (!LampAt(idx, firstPerson, sf, d3, s3, L, dist, NL)) { float x = dist / g_lights[idx].radius; if (x < nearestX) { nearestX = x; nearest = idx; } continue; }
        Ud += d3 * each; Us += s3 * each;
        float w = LampWeight(sf, d3, s3) * each;
        wSum += w; if (PlayerLamp(idx)) wOwn = w;
        float p = w / wSum;                                   // one light drawn in proportion to the weights, with one random number
        if (r < p) { pick = idx; pd = d3; ps = s3; pw = w / each; pL = L; pDist = dist; pNL = NL; r = r / p; }
        else r = (r - p) / (1 - p);
    }
    u_2[px] = float4(Ud, exact ? 0 : 1); u_3[px] = float4(Us, 0);
    bool rays = !(g_lsFlags & RT_LS_NOSHADOW) && (!firstPerson || FpRays());
    if (pick == ~0u || !(wSum > 0)) {
        // No lamp lights this pixel (it faces away from them, or lies outside their cones), so its share multiplies
        // nothing; but the denoiser spreads it to neighbours that are lit. It is given the share a lit neighbour
        // would have: what a ray to the nearest lamp finds, or last frame's value where no lamp reaches at all.
        float3 v = 1;
        if (g_lsFlags & RT_LS_SIGNAL) return;                // (u_1 stays 0: "faces away")
        // (not toward the player's own light: outside its cone that would be a ray from every pixel within its radius -
        //  it covers the whole view - for a share that multiplies nothing)
        if (rays && nearest != ~0u && !(g_lights[nearest].flags & RT_LIGHT_NOSHADOW) && !PlayerLamp(nearest)) {
            float3 from = sf.pos + sf.N * Bias(length(sf.pos - g_cameraPos)), dir = g_lights[nearest].pos - from; float len = length(dir); dir /= max(len, 1e-3);
            if (dot(dir, sf.N) < 0) from -= 2 * sf.N * Bias(length(sf.pos - g_cameraPos));
            uint keep = g_rtBody; if (PlayerLamp(nearest)) g_rtBody = 0;
            v = Visibility(from, dir, 0, max(len - LampStop(g_lights[nearest], len), 0)); g_rtBody = keep;
            u_0[px] = float4(v, Luma(v));
        } else if (rays && !(p_d & 1) && (g_lsFlags & RT_LS_CENTRE)) {
            int2 q = int2(floor(((px + 0.5) * g_invSize + GMotion(px)) * g_size));
            if (all(q >= 0) && all(q < int2(g_size)) && t_geoPrev.Load(int3(q, 0)).w > 0) u_0[px] = PrevShares(q);
        }
        return;
    }

    // The reservoir: the chosen light, its weight W (what its light must be multiplied by to stand for all of them:
    // W x its own weight estimates the pixel's whole unshadowed weight) and how many frames it stands for.
    // When the cell's every light was looked at the draw above is already exact and nothing is reused. Otherwise last
    // frame's choice at this surface and a neighbour's are merged in (resampled importance sampling over time and
    // space), which is what finds the lights that matter among hundreds with a fixed number of looks a frame.
    // Visibility is deliberately NOT part of a reservoir's weight: with one ray a pixel a reused "it was visible" cannot
    // be checked, and a shadow would lag its caster by the reservoir's length (docs\port\rt_lights.md 3.3).
    float W = wSum / pw, M = 1;
    float3 prevD = 0; float prevS = 0; bool prevHad = false;     // last frame's denoised shares at this surface (0 when there are none)
    if (!(p_d & 1)) {
        float expect = length(sf.pos - g_prevCameraPos);
        float2 prevUv = (px + 0.5) * g_invSize + GMotion(px);
        int2 q = int2(floor(prevUv * g_size));
        float total = wSum;
        for (int pass = 0; pass < 2; ++pass) {
            int2 at = q;
            if (pass == 1) {
                if (exact || !(g_lsFlags & RT_LS_SPATIAL)) break;
                float a = Hash(px, g_frame, 3) * 6.2831853, rad = sqrt(Hash(px, g_frame, 4)) * g_lsSpatialRadius;
                at = q + int2(round(float2(cos(a), sin(a)) * max(rad, 1.5)));
            }
            if (any(at < 0) || any(at >= int2(g_size))) continue;
            float4 gp = t_geoPrev.Load(int3(at, 0));
            // the same surface: at a like distance from last frame's camera (first-person pixels: the normal alone), facing a like way
            float tol = expect * (pass == 0 ? 0.03 : 0.06) + 2;
            if (gp.w <= 0 || (!firstPerson && abs(gp.w - expect) > tol) || dot(gp.xyz, sf.N) < (pass == 0 ? 0.9 : 0.95)) continue;
            if (pass == 0 && (g_lsFlags & RT_LS_CENTRE)) { float4 sh = PrevShares(at); prevD = sh.rgb; prevS = sh.a; prevHad = true; }
            if (exact || (pass == 0 && !(g_lsFlags & RT_LS_TEMPORAL))) continue;
            float4 res = t_c.Load(int3(at, 0));
            if (res.x < 0.5 || res.z < 0.5 || !(res.y > 0)) continue;
            uint was = uint(res.x + 0.5) - 1; if (was >= 4096) continue;
            uint now = g_lights[was].flags >> 16; if (!now || now > g_lightCount) continue;   // the light is gone
            now -= 1;
            float3 d3, s3, L; float dist, NL;
            if (!LampAt(now, firstPerson, sf, d3, s3, L, dist, NL)) continue;                  // it does not reach this pixel
            float Mq = min(res.z, float(max(g_lsMaxM, 1u))), wq = LampWeight(sf, d3, s3);
            float w = wq * res.y * Mq; total += w; M += Mq;
            if (Hash(px, g_frame, 5 + pass) * total < w) { pick = now; pd = d3; ps = s3; pw = wq; pL = L; pDist = dist; pNL = NL; }
        }
        W = total / (M * pw);
    }

    // One ray, toward the chosen light (a point of its source when it has a size).
    float3 vis = 1;
    RtLight l = g_lights[pick];
    const bool own = PlayerLamp(pick);                        // the player's own light: its own source radius, and nothing of the player in the way
    if (own && firstPerson && PlayerFp() == 2u) l = g_lights[PlayerFpRecord()];
    // The player's light reaches every pixel of the view, so in a dark room every pixel sends a ray where few did
    // without it (+0.22 ms at Mass Fusion, 2026-12-25). PlayerHalf(): where that light gives the pixel most of its lamp
    // light (a test that does not look at this frame's draw, so the mean stays right) the ray is sent every other frame,
    // on a chequerboard that swaps each frame, and between them the pixel hands on last frame's share at this surface:
    // the denoised one, or - raw, for Ray Reconstruction; p_b bit 0: t_d holds last frame's one-ray estimates - the
    // estimate itself. Only from a pixel that sent its ray last frame (the same chequerboard, a frame back): nothing is
    // ever handed on twice, so nothing is older than one frame.
    bool held = false; float3 heldD = 0; float heldS = 0;
    if (PlayerHalf() && rays && wOwn > 0.5 * wSum && !(g_lsFlags & RT_LS_SIGNAL) && ((px.x + px.y + g_frame) & 1u) != 0u) {
        int2 q = int2(floor(((px + 0.5) * g_invSize + GMotion(px)) * g_size));
        if (all(q >= 0) && all(q < int2(g_size)) && ((uint(q.x + q.y) + g_frame) & 1u) != 0u) {
            if (prevHad) { held = true; heldD = prevD; heldS = prevS; }
            else if ((p_d & 1) && (p_b & 1)) {
                float4 gp = t_geoPrev.Load(int3(q, 0)); float expect = length(sf.pos - g_prevCameraPos);
                if (gp.w > 0 && abs(gp.w - expect) <= expect * 0.03 + 2 && dot(gp.xyz, sf.N) >= 0.9) { float4 was = t_d.Load(int3(q, 0)); held = true; heldD = was.rgb; heldS = was.a; }
            }
        }
    }
    if (held) vis = 1;
    else if (rays && !(l.flags & RT_LIGHT_NOSHADOW)) {
        float3 target = l.pos;
        float size = own ? PlayerLampSize() : LampSize(l);
        uint keepBody = g_rtBody; if (own && !PlayerBodyStops()) g_rtBody = 0;
        if (size > 0) { float3 t, b; Basis(pL, t, b); float a = Hash(px, g_frame, 7) * 6.2831853, rr = sqrt(Hash(px, g_frame, 8)) * min(size, 0.25 * pDist);
                                 target += t * (rr * cos(a)) + b * (rr * sin(a)); }
        float3 from = sf.pos + (pNL < 0 ? -sf.N : sf.N) * Bias(length(sf.pos - g_cameraPos));   // (hair lit from behind: from its far side, as the sun's pass does)
        float3 dir = target - from; float len = length(dir); dir /= max(len, 1e-3);
        // RT_FLAG_CONTACT: the stretch the start offset skips, through the depth buffer toward the lamp (not for first-person pixels)
        const bool contact = (g_flags & RT_FLAG_CONTACT) && !firstPerson && pNL > 0 && ContactShadow(px, sf.pos, sf.N, pL, length(sf.pos - g_cameraPos)) == 0;
        if (g_lsFlags & RT_LS_SIGNAL) {
            float tOcc; vis = VisibilityNearest(from, dir, max(len - LampStop(l, len), 0), tOcc);
            if (contact) { vis = 0; tOcc = min(tOcc, 1.0); }
            u_1[px] = float4(vis, RtNrdPenumbraLocal(tOcc, len, 2 * size));
        } else if (!own && BodySoft(firstPerson, size)) {
            g_rtBody = RT_MASK_PLAYER; vis = Visibility(from, dir, 0, max(len - LampStop(l, len), 0)); g_rtBody = RT_BODY_ALL;
            if (any(vis > 0)) vis *= BodyLets(from, l.pos, pL, pDist, float2(Hash(px, g_frame, 9), Hash(px, g_frame, 10)));
        } else vis = Visibility(from, dir, 0, max(len - LampStop(l, len), 0));
        if (contact) vis = 0;
        g_rtBody = keepBody;
    } else if (g_lsFlags & RT_LS_SIGNAL) u_1[px] = float4(1, 1, 1, kRtNoOccluder);
    if (!(g_lsFlags & RT_LS_SIGNAL)) u_1[px] = float4(float(pick) + 1, min(W, 60000.0), M, 0);

    // The estimates of the shares. The chosen light speaks for all of them, so its colour and its balance of diffuse
    // and specular are scaled to the pixel's totals: chroma has mean 1 over the draws, and is exactly 1 when every
    // light has the same colour and balance.
    float3 chromaD = float3(Ud.r > 1e-7 ? pd.r / Ud.r : 1, Ud.g > 1e-7 ? pd.g / Ud.g : 1, Ud.b > 1e-7 ? pd.b / Ud.b : 1) * W;
    if (Ud.r <= 1e-7) chromaD.r = 1; if (Ud.g <= 1e-7) chromaD.g = 1; if (Ud.b <= 1e-7) chromaD.b = 1;
    float lumUs = Luma(Us), chromaS = lumUs > 1e-7 ? Luma(ps) / lumUs * W : 1;
    float visL = Luma(vis);
    // The estimate is written around last frame's denoised share c:  c + (vis - c) x chroma.  The mean of chroma is 1,
    // so any c that does not depend on this frame's draw leaves the mean where it was; with c near the truth the
    // colour noise all but goes: where everything arrived (c = 1) a visible draw gives exactly 1 whatever its colour,
    // in full shadow (c = 0) a blocked draw gives exactly 0, and only what changed since last frame makes noise.
    bool centre = (g_lsFlags & RT_LS_CENTRE) != 0;
    float3 cD = centre ? prevD : 0; float cS = centre ? prevS : 0;
    float3 xD = cD + (vis - cD) * chromaD;
    float xS = cS + (visL - cS) * chromaS;
    if (held) { xD = heldD; xS = heldS; }
    if (!rays) { xD = 1; xS = 1; }    u_0[px] = float4(clamp(xD, -4, 4), clamp(xS, -4, 4));
}

// Only when some cell holds more lights than are looked at a pixel: there the unshadowed light is an estimate that
// changes from frame to frame, and it is averaged over frames along the motion vectors (up to p_b of them). Pixels whose
// light is exact pass through. t_a / t_b this frame's unshadowed diffuse (a: 1 = an estimate) / specular, t_c / t_d last
// frame's averages (t_d's a: frames averaged). u_0 / u_1 the new averages.
[numthreads(8, 8, 1)]
void accumulate(uint3 id : SV_DispatchThreadID)
{
    uint2 px = id.xy; if (px.x >= (uint)g_size.x || px.y >= (uint)g_size.y) return;
    float4 d = t_a.Load(int3(px, 0)); float3 s = t_b.Load(int3(px, 0)).rgb; float len = 0;
    float4 geo = t_geo.Load(int3(px, 0));
    if (d.a > 0.5 && geo.w > 0 && !(p_d & 1)) {
        float3 pos = g_cameraPos + ViewDir(px + 0.5) * geo.w; float expect = length(pos - g_prevCameraPos);
        int2 q = int2(floor(((px + 0.5) * g_invSize + GMotion(px)) * g_size));
        if (all(q >= 0) && all(q < int2(g_size))) {
            float4 gp = t_geoPrev.Load(int3(q, 0)); float4 pd = t_c.Load(int3(q, 0)), ps = t_d.Load(int3(q, 0));
            if (gp.w > 0 && abs(gp.w - expect) < expect * 0.03 + 2 && dot(gp.xyz, geo.xyz) > 0.9 && pd.a > 0.5 && ps.a > 0) {
                len = min(ps.a, float(p_b) - 1); float k = 1 / (len + 1);
                d.rgb = lerp(pd.rgb, d.rgb, k); s = lerp(ps.rgb, s, k);
            }
        }
    }
    u_0[px] = d; u_1[px] = float4(s, len + 1);
}
// The one-ray shares at half resolution: half-resolution pixel h sits on full-resolution pixel 2h (as rt_prep's
// half-resolution geometry does) and takes that pixel's estimate and those of its three neighbours that lie on its surface.
[numthreads(8, 8, 1)]
void down(uint3 id : SV_DispatchThreadID)
{
    int2 h = id.xy, size = int2(g_size); if (any(h >= (size + 1) / 2)) return;
    int2 b = h * 2; float4 g = t_geo.Load(int3(b, 0));
    if (g.w <= 0) { u_0[h] = float4(1, 1, 1, 1); return; }
    float3 pos = g_cameraPos + ViewDir(b + 0.5) * g.w;
    // Each estimate counts by the light it is the share of (t_b, t_c: the unshadowed diffuse and specular light): a
    // pixel no lamp lights has a share that multiplies nothing, and must not speak for a neighbour that is lit.
    float w = Luma(t_b.Load(int3(b, 0)).rgb + t_c.Load(int3(b, 0)).rgb) + 1e-5; float4 sum = t_a.Load(int3(b, 0)) * w;
    for (int j = 1; j < 4; ++j) {
        int2 q = b + int2(j & 1, j >> 1); if (any(q >= size)) continue;
        float4 gq = t_geo.Load(int3(q, 0)); if (gq.w <= 0) continue;
        float3 off = g_cameraPos + ViewDir(q + 0.5) * gq.w - pos;
        float wq = exp(-abs(dot(g.xyz, off)) / (0.25 * length(off) + 0.001 * g.w)) * pow(saturate(dot(g.xyz, gq.xyz)), 8);
        wq *= Luma(t_b.Load(int3(q, 0)).rgb + t_c.Load(int3(q, 0)).rgb) + 1e-5;
        sum += t_a.Load(int3(q, 0)) * wq; w += wq;
    }
    u_0[h] = sum / w;
}
// rgb: the diffuse light's share, a: the specular light's, at a pixel of the textures they come in
float4 ShareAt(int2 q)
{
    float4 a = t_a.Load(int3(q, 0)), b = t_b.Load(int3(q, 0));
    float4 s = float4(a.rgb, (p_a & 512) ? Luma(b.rgb) : (p_a & 2048) ? b.a : b.r);
    if (p_c == 0) return clamp(s, 0, 4);                 // one-ray estimates applied as they are: their mean is the share, a single one may exceed 1
    return saturate(s / max(1 - asfloat(p_c), 0.5));     // (a denoised share above 1 - snap is 1: open floor is exactly the unshadowed light)
}
[numthreads(8, 8, 1)]
void resolve(uint3 id : SV_DispatchThreadID)
{
    uint2 px = id.xy; if (px.x >= (uint)g_size.x || px.y >= (uint)g_size.y) return;
    uint mode = p_a & 255;
    float4 share;
    if (p_a & 1024) {
        // half-resolution shares: the four around the pixel, each counted by its place and by how well it lies on this pixel's surface
        float4 g = t_geo.Load(int3(px, 0)); int2 base = int2(px >> 1), last = (int2(g_size) - 1) >> 1; float2 f = float2(px & 1) * 0.5;
        float3 at = g_cameraPos + ViewDir(px + 0.5) * g.w;
        float4 sum = 0, best = 1; float wSum = 0, wBest = -1;
        for (int j = 0; j < 4 && g.w > 0; ++j) {
            int2 o = int2(j & 1, j >> 1), q = min(base + o, last);
            float4 gq = t_geoPrev.Load(int3(q, 0)); if (gq.w <= 0) continue;
            float3 off = g_cameraPos + ViewDir(q * 2 + 0.5) * gq.w - at;
            float w = ((o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) + 0.01)
                    * exp(-abs(dot(g.xyz, off)) / (0.25 * length(off) + 0.001 * g.w)) * pow(saturate(dot(g.xyz, gq.xyz)), 8);
            float4 c = ShareAt(q);
            if (w > wBest) { wBest = w; best = c; }
            sum += c * w; wSum += w;
        }
        share = wSum > 1e-4 ? sum / wSum : best;
        // A pixel none of the four lies on the surface of (a thin thing: a table's leg far away, a wire) would take the
        // share of what is behind it. It takes its own one-ray estimate instead, for the part the four cannot vouch for:
        // noisy, but of the right surface.
        if (g.w > 0) share = lerp(saturate(t_own.Load(int3(px, 0))), share, saturate(wSum * 4));
        if (!((px.x | px.y) & 1)) u_2[px >> 1] = ShareAt(px >> 1);
    } else { share = ShareAt(px); u_2[px] = share; }
    float3 shareD = share.rgb; float shareS = share.a;
    float3 Ud = t_c.Load(int3(px, 0)).rgb, Us = t_d.Load(int3(px, 0)).rgb;
    if (mode == 2) { shareD = 1; shareS = 1; }
    float3 d = Ud * shareD, s = Us * shareS;
    if (mode == 1) { d = shareD; s = 0; }
    if (mode == 3) { float3 pos; bool fp; uint first, count = 0; if (LampSurface(px, pos, fp)) CellOf(pos, first, count); d = float3(count, count > g_lsCandidates ? count : 0, 0) / 16.0; s = 0; }
    if (mode == 4) {
        // the class of the light that gives the pixel most (its diffuse light on a matt white surface; rt_lightclass.h):
        // fixture green, effect blue, fill red, unknown grey; black where no lamp lights it. Brighter where that light gives more.
        Surface sf; bool fp; uint first, count = 0; d = 0; s = 0;
        if (LampSurface(px, sf.pos, fp) && CellOf(sf.pos, first, count)) {
            sf.N = DecodeNormal(GNormal(px)); sf.V = normalize(g_cameraPos - sf.pos); sf.NV = dot(sf.N, sf.V); sf.material = 0; sf.albedo = 1; sf.hair = false;
            float best = 0; uint cls = 0; bool any = false;
            for (uint j = 0; j < min(count, 256u); ++j) {
                uint idx = g_gridDim.x != 0 ? min(g_lightGrid[first + j], g_lightCount - 1) : j; float3 d3, s3, L; float dist, NL;   // hitch-s1d: min
                if (!Lamp(g_lights[idx], sf, d3, s3, L, dist, NL)) continue;
                float w = Luma(d3); if (w > best || !any) { best = w; cls = (g_lights[idx].flags >> 8) & 3; any = true; }
            }
            if (any) d = (cls == 1 ? float3(0.1, 1, 0.1) : cls == 2 ? float3(0.1, 0.3, 1) : cls == 3 ? float3(1, 0.1, 0.1) : float3(0.5, 0.5, 0.5)) * (0.25 + 0.75 * saturate(best * 4)) * 1.5;
        }
    }
    u_0[px] = float4(d / 3, 0);
    u_1[px] = float4(s, 0);
}

// The census (Passes::LightsCensus; docs\port\rt_lights.md section 8): what each light gives the picture, unshadowed.
// One thread a light (id.x) and a row of sample points (id.y of p_b rows, p_a points in each, spread over the rendered
// rectangle): u_0 = (sum over the row's points of Luma(albedo x diffuse + specular) of this light, points it lights).
// The lights are read straight from the list (no grid), so lights the grid would leave out are counted too.
[numthreads(8, 8, 1)]
void census(uint3 id : SV_DispatchThreadID)
{
    if (id.y >= p_b) return;
    if (id.x >= g_lightCount) { u_0[id.xy] = 0; return; }
    RtLight l = g_lights[id.x]; float sum = 0, lit = 0;
    for (uint cx = 0; cx < p_a; ++cx) {
        uint2 px = min(uint2((float2(cx, id.y) + 0.5) / float2(p_a, p_b) * g_size), uint2(g_size) - 1);
        Surface sf; bool firstPerson;
        if (!LampSurface(px, sf.pos, firstPerson)) continue;
        sf.N = DecodeNormal(GNormal(px)); sf.V = normalize(g_cameraPos - sf.pos); sf.NV = dot(sf.N, sf.V);
        sf.material = GMaterial(px); sf.albedo = GAlbedo(px); sf.hair = abs(sf.material.w * 255.0 - 1.0) < 0.25;
        float3 d3, s3, L; float dist, NL;
        if (!Lamp(l, sf, d3, s3, L, dist, NL)) continue;
        float w = Luma(sf.albedo.rgb * d3 + s3); sum += w; if (w > 1e-5) lit += 1;
    }
    // How shut in the light is: one ray a row from the light itself, the rows' directions spread evenly over the sphere;
    // z = how far it gets before it meets anything (65504: nothing within the light's radius). A light inside a
    // piece of furniture or a wall meets something a few units away in every direction.
    float z = 1.0 - 2.0 * (id.y + 0.5) / p_b, rad = sqrt(max(1.0 - z * z, 0.0)), phi = id.y * 2.39996323;
    RtHit h; g_rtBody = 0; float reach = Closest(l.pos, float3(rad * cos(phi), rad * sin(phi), z), 0, max(l.radius, 1.0), h) ? h.t : 65504.0;
    u_0[id.xy] = float4(sum, lit, reach, 0);
}
