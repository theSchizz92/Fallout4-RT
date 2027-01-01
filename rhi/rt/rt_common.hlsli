// Shared by the ray tracing passes in this folder (checks R6, R8, R10). Compute shaders, inline ray queries (cs_6_5).
// Design: docs\port\rt_next.md. C++ side: rt_passes.h (struct names and layouts match).
//
// Inputs every pass is written against:
//   g_scene      the top-level structure, in the space the game's clipToWorld gives (f4rhi: world minus PosAdjust)
//   g_instances  one RtInstance per instance of the top-level structure, in instance order (InstanceIndex())
//   g_triAttr    per-triangle attributes of the meshes (see RtInstance.attrBase)
//   g_lights     local lights for hit shading (interiors)
//   g_matTex[]   material textures (bindless table, or one atlas at index 0 with RtInstance.uvRect picking the tile)
//   t_depth      the game's depth (target DS 1: not reversed, world drawn into depthMin..1)
//   t_normal     the game's normals (target 27: view space, Lambert azimuthal equal-area, R16G16_UNORM)
//   t_motion     the game's motion vectors (target 32: previous UV minus current UV, no jitter)
//   RtCb         the constants below
#ifndef RT_COMMON_HLSLI
#define RT_COMMON_HLSLI

cbuffer RtCb : register(b0)
{
    row_major float4x4 g_clipToWorld;      // (ndc x, ndc y, depth with depthMin taken out, 1) -> scene space; column vectors, as f4rhi's shaders
    row_major float4x4 g_worldToPrevClip;  // scene space of this frame -> last frame's clip space (unjittered); only xy/w are used
    row_major float4x4 g_viewToWorld;      // rotation (upper 3x3): view space of the normal target -> scene space
    float3 g_cameraPos;     float g_depthMin;        // camera in scene space; the game's depth range starts at depthMin (0.01)
    float3 g_prevCameraPos; uint  g_frame;           // last frame's camera, in this frame's scene space
    float3 g_toSun;         float g_sunTanRadius;    // unit vector toward the sun; tangent of its angular radius
    float3 g_sunColor;      uint  g_flags;           // RT_FLAG_*
    float4 g_ambX, g_ambY, g_ambZ, g_ambT;           // the game's directional ambient (DAT_146721c30: three rows and the translation); g_ambT.w scales it
    float2 g_size;          float2 g_invSize;        // the rendered rectangle, in pixels
    uint   g_shadowSpp;     uint  g_giSpp;  uint g_lightCount;  float g_rayBias;
    float  g_giRayLength;   float g_giClamp; float g_offscreenBounce; float g_shadowRayLength;
    float3 g_gridMin;       float g_gridInvCell;     // the light grid (g_lightGrid): its low corner in scene space, one over the cell's edge
    uint3  g_gridDim;       uint  g_tableTex;        // cells along x, y, z (0: no grid, every light is a candidate); which g_matTex is the colour table (~0: none)
    float  g_litScale;      float g_biasGrow;  float g_biasMax; float g_lightEven;   // t_b of the indirect trace times litScale = light arriving at last frame's pixel (the game's target 33 holds a third); ray origin offset = rayBias * min(1 + distance * biasGrow, biasMax)
    float2 g_jitter;        float2 g_prevJitter;     // the projection's sub-pixel shift this frame and last, in pixels of the rendered rectangle (x right, y down): a point whose unjittered position is p was drawn at p + jitter. g_clipToWorld includes it; the motion vectors and g_worldToPrevClip do not
    float  g_geoNormalReach; float g_lsFillSize;     // (g_lsFillSize, rt_lights: the source radius of lights of class "fill", F4RHI_LIGHTFILL=4; 0: as every light)  RT_FLAG_GEO_NORMAL: up to this distance from the camera (beyond it the depth buffer is too coarse and the G-buffer's normal is kept)
    float  g_thinLayers;    float g_thinTint;        // RT_FLAG_TRANSMIT: thin layers a shadow ray may cross before the next one stops it; how far the light takes a layer's hue (0: none, 1: all of it)
    // ---- local lights shaded and shadowed by rt_lights.hlsl (F4RHI_LIGHTSHADOWS; docs\port\rt_lights.md) ----
    row_major float4x4 g_fpInvProj;        // the game's inverse first-person projection (cb12 rows 24..27): (ndc x, ndc y, depth / depthMin, 1) -> view space, for pixels with depth <= depthMin
    float4 g_hairScale;     float4 g_hairShift;      // the game's hair constants (cb12 rows 28, 29)
    uint   g_lsFlags;       uint  g_lsCandidates;  float g_lsLightNear; float g_lsLightSize;   // RT_LS_*; most lights of a cell looked at a pixel; a shadow ray stops this far short of the light; radius of the light's source (soft edges), 0: a point
    float  g_lsSpatialRadius; uint g_lsMaxM;       float g_lsSnap;      float g_lsBodySize;
    float  g_pad1;          float g_contactLen; float g_contactReach; float g_pad2;   // g_pad1: free (rt_test.hlsl: its stand-in bump amount). RT_FLAG_CONTACT: the march's length in units (0: 1.25 x the ray's start offset at the pixel) and how far from the camera pixels get one. g_pad2: free
    // spatial reuse: how far a neighbour may be, in pixels; most frames a reservoir counts for; a denoised share above 1 - snap is 1; the source radius the player's own body is shadowed with (0: as everything else)
    float4 g_fog[6];                       // rt_fog.hlsl alone: the game's distance fog, rows 41 to 46 of its per-frame constants, the heights moved into scene space
};
cbuffer PassCb : register(b1) { uint p_a, p_b, p_c, p_d; }   // per dispatch; meaning in each shader
#define RT_HAND_NEAREST 0x200u   // with it, the sun's: every ray looks for the nearest occluder at once (rt_shadow.hlsl)
#define RT_HAND 0x100u   // p_d of the sun's and the indirect light's trace: this signal goes to a denoiser that wants raw samples (rtp::Settings::outside; docs\port\fsr_rayregen.md): white noise, one sample a pixel, and in alpha how far the ray went (65504: it met nothing)

#define RT_FLAG_SUN        1u   // the sun lights hits (off in plain interiors)
#define RT_FLAG_FEEDBACK   2u   // hits visible last frame pick up last frame's indirect light (further bounces)
#define RT_FLAG_TEX_GAMMA  4u   // material textures hold gamma-encoded colour in UNORM formats (the game's): pow 2.2 on read
#define RT_FLAG_AMB_GAMMA  8u   // the ambient rows are gamma-encoded as the game stores them: pow 2.2 after the sum
#define RT_FLAG_LIT        16u  // hits visible last frame take ALL their light from last frame's lit picture (t_b of the trace) instead of being lit again
#define RT_FLAG_BACKSUN    32u  // shadow pass: surfaces facing away from the sun are traced too, from their sunward side (thin two-sided things keep the sun the game's shader gives their back)
#define RT_FLAG_BACK_SHEETS 0x8000u // with BACKSUN: every thin sheet passes the sun to its back (the older behaviour); without it leaves and other cut-outs alone, and a wall made of one sheet keeps the sun off its back, as in the game's own shadow map
#define RT_FLAG_BACK_BLACK 64u  // a ray that meets the back of a one-sided surface sees no light (it is looking at the world from outside)
#define RT_FLAG_ALL_LIGHTS 128u // every light gets a shadow ray at every hit (reference pictures)
#define RT_FLAG_STATIC_HISTORY 256u // the denoiser's reprojection test assumes nothing moves (the older behaviour, for comparison)
#define RT_FLAG_OCCLUDER_DIST 512u // shadow pass: the NEAREST occluder is found and alpha carries its penumbra (rt_nrd_pack.hlsli), for a denoiser that needs it (rt_nrd.h)
#define RT_FLAG_GEO_NORMAL 0x1000u // rt_prep writes the surface's own normal, rebuilt from the depth buffer, into t_geo (what the denoiser's edge tests use); the passes that shade read the G-buffer's bump-mapped normal themselves (ShadingNormal)
#define RT_FLAG_JITTER_EXACT 0x2000u // history is fetched where the point was DRAWN last frame (prevJitter - jitter added to the reprojected position) rather than at the reprojected pixel
#define RT_FLAG_NO_RESCUE 0x4000u // the denoiser's 3x3 search for history when the reprojected taps all fail is off (the older behaviour, for comparison)
#define RT_LS_TEMPORAL   1u    // reservoirs of last frame are reused
#define RT_LS_SPATIAL    2u    // and those of a neighbour
#define RT_LS_GGX        4u    // the lamps use the GGX replacement (rhi\lighting, F4RHI_GGX) in place of the game's model
#define RT_LS_FP_TRACE   8u    // first-person pixels get shadow rays too (default: lit unshadowed)
#define RT_LS_FP_MATRIX  16u   // g_fpInvProj is valid
#define RT_LS_NOSHADOW   32u   // no rays at all: every light arrives (the look check against the game's own lamps)
#define RT_LS_SIGNAL     128u  // trace writes into u_1, in place of a reservoir, the signal NVIDIA's SIGMA takes (rt_lights.hlsl: rgb the light that gets through toward the chosen lamp, a the penumbra's radius from the nearest occluder)
#define RT_LS_CENTRE     64u   // the one-ray estimates are written around last frame's denoised share (no colour noise in fully lit places)
#define RT_FLAG_WHITE_NOISE 0x400u    // random numbers are an independent hash a pixel, a frame and a dimension instead of blue noise shared across the screen (DLSS Ray Reconstruction wants uncorrelated samples: docs\port\dlss_rr.md)
#define RT_FLAG_TRANSMIT  0x10000u // thin things (RT_INST_THIN: leaves, cloth, shades) let a tinted share of the light through instead of stopping it (docs\port\rt_transmission.md)
#define RT_FLAG_TRANSMIT_DEBUG 0x20000u // light that came through a thin layer is returned magenta
#define RT_FLAG_CONTACT   0x80000u // F4RHI_CONTACTSHADOWS: a short march through the depth buffer toward the light covers the stretch a shadow ray's start offset skips (ContactShadow)

// Instance masks (D3D12_RAYTRACING_INSTANCE_DESC::InstanceMask). Shadow rays take OPAQUE|CUTOUT|GLASS, indirect and
// occlusion rays OPAQUE|CUTOUT. Nothing traces PARTICLE today; the bit keeps them tellable if they ever enter the scene.
#define RT_MASK_OPAQUE   0x01
#define RT_MASK_CUTOUT   0x02
#define RT_MASK_GLASS    0x04
#define RT_MASK_PARTICLE 0x08
// The player's own (third-person) body while the game shows first person (F4RHI_PLAYERSHADOW): it is in the scene only to
// cast its shadow on the world. A ray that starts on a first-person pixel (the arms, the weapon: depth <= depthMin) must
// not meet it, or the hands would stand in the shadow of a body they are inside of. g_rtBody is OR-ed into every ray's
// mask; SurfaceAt (and rt_lights' LampSurface) clear it for a first-person pixel.
#define RT_MASK_PLAYERBODY 0x10
// Distant-LOD stand-in shapes (F4RHI_LODCASTERS, sun\lodcasters.inl): met by shadow rays (Visibility, VisibilityT) and by nothing else,
// so no indirect or reflection ray ever shades one. No instance carries the bit unless the switch is on.
#define RT_MASK_LOD 0x20
// Everything that hangs under the player's own nodes (the first-person arms and weapon, the third-person body and what it
// wears) while the player's own light is in the lamp pass with F4RHI_PIPBOYSHADOW / F4RHI_PIPBOYLIGHT_MODE: every ray meets
// it as before (the bit is in g_rtBody for first-person pixels too) except the shadow rays toward that one light, which
// starts inside it (rt_lights.hlsl). No instance carries the bit unless that switch is on and the light is lit.
#define RT_MASK_PLAYER 0x40
#define RT_BODY_ALL (RT_MASK_PLAYERBODY | RT_MASK_PLAYER)   // g_rtBody for a ray from a world pixel
#define RT_BODY_FP  RT_MASK_PLAYER                          // ... from a first-person pixel
static uint g_rtBody = RT_BODY_ALL;

#define RT_INST_CUTOUT   1u   // alpha-tested: a triangle stops a ray only where texture alpha >= alphaRef
#define RT_INST_GLASS    2u   // lets light through, tinted; never stops a ray. alphaRef holds its opacity
#define RT_INST_UV       4u   // triAttr holds 4 uints a triangle (three texture coordinates, then the normal); else 1 (the normal)
#define RT_INST_TWOSIDED 8u   // drawn from both sides by the game (shader flag 36): its back is a surface like its front
#define RT_INST_THIN    16u   // a thin sheet (with RT_FLAG_TRANSMIT): where it is solid, a shadow ray is dimmed by `thin` and tinted, not stopped. Besides, what the flags above say (a cut-out's holes stay holes)
#define RT_INST_THIN_TRI 32u  // with RT_INST_THIN and RT_INST_UV: only the triangles whose normal word in triAttr has bit 0 set are thin; the others stop the ray (a trunk drawn with the leaves' material: rt_thin.h)
#define RT_INST_NOGLOW  64u  // its glow is in the lights' lists as lights of its own (F4RHI_EMISSIVE_LIGHTS, rt_emissive.h): the indirect light's hits leave its emissive out (reflections still show it)
#define RT_INST_VALPHA 128u  // with RT_INST_CUTOUT: the alpha test takes the texture's alpha times the vertices' (three bytes a triangle, triangle t at g_triAttr[attrBase - 1 - t]): skirts that fade out over solid texture
struct RtInstance {
    uint   attrBase;   // where the mesh's triangles start in g_triAttr, ~0: none
    uint   tex;        // index into g_matTex, ~0: none (albedo alone)
    float  alphaRef;
    uint   flags;      // RT_INST_*
    float4 uvRect;     // texture coordinate = uvRect.xy + frac(uv) * uvRect.zw (an atlas tile; 0,0,1,1 for a whole texture)
    float3 albedo;     float thin;   // multiplies the texture; the whole colour without one. Linear. Glass: its tint. thin: RT_INST_THIN: the share of the light one crossing lets through
    float3 emissive;   uint  glow;   // radiance the surface gives off, linear; glow: 0, or 1 + (x | y << 8) of a colour-table texel that multiplies it (the glow map's mean)
};
#define RT_LIGHT_SPOT  1u   // a cone around axis: min(1, sat(1 - (1 - c) / (1 - cosOuter))^exponent), c = cosine to the axis (the game's)
#define RT_LIGHT_HEMI  2u   // only the half space axis points into
#define RT_LIGHT_FLAT  4u   // no N.L (the game's attenuation-only lights)
#define RT_LIGHT_NOSHADOW 8u // no shadow ray (as the game draws its unshadowed lights)
#define RT_LIGHT_SPECULAR 16u // rt_lights: the light casts specular (the game's technique bit 0x200)
#define RT_LIGHT_NOROUGH  32u // rt_lights: Lambert diffuse and no rim (0x4000)
#define RT_LIGHT_NORIM    64u // rt_lights: no rim (0x8000)
#define RT_LIGHT_BOX      128u // rt_lights: a point light that lights only inside a box (the game's box lights). `exponent` is the index
                               // in g_lights of the box's record: pos its centre, color its half extents, and the three axes the point's
                               // offset is measured along in axis, atten and (radius, cosOuter, exponent)
// rt_lights, bits 8..9: the light's class (rt_lightclass.h); bits 10..15: in units of 4, how far from the light its shadow rays stop (LampStop)
// rt_lights, bits 16..31 of entry i: 1 + this frame's index of the light that had index i LAST frame (0: it is gone)
struct RtLight {            // 64 bytes. Falloff as the game's deferred shader: (1 - sat(a0 + a1 sat(d / radius)^a2))^2.2
    float3 pos;   float radius;
    float3 color; uint  flags;
    float3 axis;  float cosOuter;
    float3 atten; float exponent;
};

RaytracingAccelerationStructure g_scene     : register(t0);
StructuredBuffer<RtInstance>    g_instances : register(t1);
StructuredBuffer<uint>          g_triAttr   : register(t2);
StructuredBuffer<RtLight>       g_lights    : register(t3);
#define RT_GRID_UINTS (1u << 20)   // hitch-s1d: the grid buffer's size in every program that makes one (f4rhi.cpp kRtGridUints): no offset read from it may lead past it
StructuredBuffer<uint>          g_lightGrid : register(t14);  // cells + 1 offsets (from the buffer's start), then light indices cell by cell (rtp::BuildLightGrid)
Texture2D<float>  t_blue   : register(t4);   // 64 x 64 blue noise
Texture2D<float>  t_depth  : register(t5);
Texture2D<float2> t_normal : register(t6);
Texture2D<float2> t_motion : register(t7);
Texture2D<float4> t_geo    : register(t8);   // rt_prep's output: scene-space normal, distance from the camera (0: sky)
Texture2D<float4> t_geoPrev: register(t9);
Texture2D<float4> t_a      : register(t10);  // per pass
Texture2D<float4> t_b      : register(t11);
Texture2D<float4> t_c      : register(t12);
Texture2D<float4> t_d      : register(t13);
RWTexture2D<float4> u_0 : register(u0);
RWTexture2D<float4> u_1 : register(u1);
RWTexture2D<float4> u_2 : register(u2);
RWTexture2D<float4> u_3 : register(u3);
Texture2D<float4> g_matTex[] : register(t0, space1);
SamplerState g_clampSampler : register(s0);

float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// ---- position ---------------------------------------------------------------------------------------------------
float3 Unproject(float2 ndc, float d) { float4 p = mul(g_clipToWorld, float4(ndc, d, 1)); return p.xyz / p.w; }
float2 NdcOf(float2 pixelCentre) { return float2(pixelCentre.x * g_invSize.x * 2 - 1, 1 - pixelCentre.y * g_invSize.y * 2); }
// The direction from the camera through a full-resolution pixel centre.
float3 ViewDir(float2 pixelCentre) { return normalize(Unproject(NdcOf(pixelCentre), 1) - g_cameraPos); }
// The surface the game drew at a full-resolution pixel. False for sky.
bool SurfaceAt(uint2 px, out float3 pos)
{
    float raw = t_depth.Load(int3(px, 0)); pos = 0;
    if (raw >= 0.99999) return false;
    g_rtBody = raw <= g_depthMin ? RT_BODY_FP : RT_BODY_ALL;
    pos = Unproject(NdcOf(px + 0.5), saturate((raw - g_depthMin) / (1 - g_depthMin)));
    return true;
}
// The game's two-channel normal (docs\lighting_model.md, section 3) to scene space.
float3 DecodeNormal(float2 enc)
{
    float2 e = enc * 4 - 2; float f = dot(e, e);
    float3 n = float3(e * sqrt(saturate(1 - f / 4)), f / 2 - 1);
    return normalize(mul((float3x3)g_viewToWorld, n));
}

// The normal a pass shades with at a full-resolution pixel: t_geo's when that holds the G-buffer's, else the G-buffer's read again.
float3 ShadingNormal(uint2 px) { return (g_flags & RT_FLAG_GEO_NORMAL) ? DecodeNormal(t_normal.Load(int3(px, 0))) : t_geo.Load(int3(px, 0)).xyz; }

// ---- random numbers ---------------------------------------------------------------------------------------------
// Blue noise in space (each dimension reads the 64 x 64 texture at its own offset), a low-discrepancy sequence in time
// and across samples: sample n of dimension dim at a pixel.
static const float kAlpha[6] = { 0.7548776662, 0.5698402910, 0.8191725134, 0.6710436067, 0.5497004779, 0.3819660113 };
uint Pcg(uint v) { v = v * 747796405u + 2891336453u; uint w = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u; return (w >> 22u) ^ w; }
static bool g_white = false;   // as RT_FLAG_WHITE_NOISE, for one dispatch (RT_HAND)
float Rand(uint2 px, uint n, uint dim)
{
    if (g_white || (g_flags & RT_FLAG_WHITE_NOISE)) return float(Pcg(px.x + Pcg(px.y + Pcg(n + Pcg(dim)))) >> 8) * (1.0 / 16777216.0);
    uint2 at = (px + uint2(dim * 17, dim * 29)) & 63;
    return frac(t_blue.Load(int3(at, 0)) * (255.0 / 256.0) + float(n & 0xffff) * kAlpha[dim]);
}
void Basis(float3 n, out float3 t, out float3 b)
{
    t = normalize(abs(n.z) < 0.9 ? cross(n, float3(0, 0, 1)) : cross(n, float3(1, 0, 0))); b = cross(n, t);
}
// A direction inside the sun's disc.
float3 SunSample(float2 u)
{
    float3 t, b; Basis(g_toSun, t, b);
    float r = sqrt(u.x) * g_sunTanRadius, a = u.y * 6.2831853;
    return normalize(g_toSun + t * (r * cos(a)) + b * (r * sin(a)));
}
float3 CosineSample(float3 n, float2 u)
{
    float3 t, b; Basis(n, t, b);
    float r = sqrt(u.x), a = u.y * 6.2831853;
    return normalize(t * (r * cos(a)) + b * (r * sin(a)) + n * sqrt(max(0, 1 - u.x)));
}

// ---- the game's ambient as sky light ----------------------------------------------------------------------------
float3 Sky(float3 d)
{
    float3 c = max(0, g_ambT.xyz + d.x * g_ambX.xyz + d.y * g_ambY.xyz + d.z * g_ambZ.xyz);
    if (g_flags & RT_FLAG_AMB_GAMMA) c = pow(c, 2.2);
    return c * g_ambT.w;
}

// ---- materials at a hit -----------------------------------------------------------------------------------------
float2 HalfUv(uint v) { return float2(f16tof32(v & 0xffff), f16tof32(v >> 16)); }
float3 OctDecode(uint v)
{
    float2 e = float2(v & 0xffff, v >> 16) / 65535.0 * 2 - 1;
    float3 n = float3(e, 1 - abs(e.x) - abs(e.y));
    float t = saturate(-n.z); n.x += n.x >= 0 ? -t : t; n.y += n.y >= 0 ? -t : t;
    return normalize(n);
}
float2 HitUv(RtInstance i, uint prim, float2 bary)
{
    if (i.attrBase == ~0u || !(i.flags & RT_INST_UV)) return 0;
    uint at = i.attrBase + prim * 4;
    float2 a = HalfUv(g_triAttr[at]), b = HalfUv(g_triAttr[at + 1]), c = HalfUv(g_triAttr[at + 2]);
    return a + (b - a) * bary.x + (c - a) * bary.y;
}
// The mesh's own (object-space) triangle normal; zero when the instance has no attributes.
float3 HitNormalObject(RtInstance i, uint prim)
{
    if (i.attrBase == ~0u) return 0;
    return OctDecode(g_triAttr[i.attrBase + ((i.flags & RT_INST_UV) ? prim * 4 + 3 : prim)]);
}
// Colour (texture times albedo, linear) and alpha at a hit.
float4 Material(RtInstance i, float2 uv)
{
    float4 c = float4(i.albedo, 1);
    if (i.tex != ~0u) {
        float4 t = g_matTex[NonUniformResourceIndex(i.tex)].SampleLevel(g_clampSampler, i.uvRect.xy + frac(uv) * i.uvRect.zw, 0);
        if (g_flags & RT_FLAG_TEX_GAMMA) t.rgb = pow(t.rgb, 2.2);
        c *= t;
    }
    return c;
}

// The share of the texture's alpha the vertices leave at a point of a triangle: 1 without RT_INST_VALPHA.
float CornerAlpha(RtInstance i, uint prim, float2 bary)
{
    if (!(i.flags & RT_INST_VALPHA)) return 1;
    uint w = g_triAttr[i.attrBase - 1 - prim];
    return dot(float3(w & 255, (w >> 8) & 255, (w >> 16) & 255), float3(1 - bary.x - bary.y, bary.x, bary.y)) * (1.0 / 255.0);
}

// ---- rays -------------------------------------------------------------------------------------------------------
// RT_QUERY declares the query `q` a function traces with. A RayQuery is traversal state plus a stack, and these functions
// are inlined at every call: with a query each, the indirect trace held 13. Mesa's driver for AMD (RADV) gives every query
// its own stack, in the group's fast shared memory while they fit there and in scratch memory when they do not. Rays of a
// shader never overlap (no candidate loop starts another ray), so with RT_ONE_QUERY they all share one. RX 7800 XT,
// 1707 x 960: indirect trace 15.7 -> 5.5 ms indoors, 8.0 -> 2.5 in Boston. RTX 5090: the same time and the same
// picture either way (rt_test.exe, 2560 x 1440). The builds define it for the shaders that trace
// (one_query.ps1); one that traces nothing must not hold a query (dxc refuses it), and without it everything still works.
// Two tidier forms (one shared trace function with a static query) hung vkd3d-proton's shader converter: test there.
#ifdef RT_ONE_QUERY
static RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
#define RT_QUERY
#else
#define RT_QUERY RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q
#endif
// Thin things (RT_FLAG_TRANSMIT, RT_INST_THIN): a ray has met the solid part of triangle prim of instance i, whose material there is m.
// True: the ray goes on, `through` dimmed by the layer's share and pulled toward its hue (the colour over its
// largest channel: a green leaf passes green light at full strength and less of the rest). False: the surface stops
// the ray as any other (not thin, the switch off, or more layers than g_thinLayers: a canopy that deep is taken as closed).
bool ThinPass(RtInstance i, uint prim, float4 m, inout float3 through, inout uint layers)
{
    if (!(g_flags & RT_FLAG_TRANSMIT) || !(i.flags & RT_INST_THIN)) return false;
    if ((i.flags & RT_INST_THIN_TRI) && !(g_triAttr[i.attrBase + prim * 4 + 3] & 1u)) return false;
    if (float(layers) >= g_thinLayers) return false;
    ++layers;
    float3 hue = m.rgb / max(max(m.r, max(m.g, m.b)), 1e-3);
    through *= saturate(i.thin) * lerp(1, hue, saturate(g_thinTint));
    return max(through.r, max(through.g, through.b)) >= 0.004;
}
float3 ThinShown(float3 through, uint layers) { return (layers && (g_flags & RT_FLAG_TRANSMIT_DEBUG)) ? float3(1, 0, 1) : through; }

// How much light gets from `o` along `d` to tMax: 0 behind an opaque surface or the solid part of a cut-out; tinted by
// each glass surface on the way, and by each thin one (ThinPass). Neither may be counted twice: their bottom-level
// geometry carries D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION.
// The local lights' shadow rays (LightShadow) and the sun at hits of the indirect light come through here too.
static float g_ownSheet = 0;   // rt_shadow.hlsl alone: up to this distance along the ray cut-outs and thin things do not count (the leaf the pixel itself lies on)
bool OwnSheet(RtInstance i, float t) { return t < g_ownSheet && ((i.flags & RT_INST_CUTOUT) || ((g_flags & RT_FLAG_TRANSMIT) && (i.flags & RT_INST_THIN))); }
float3 Visibility(float3 o, float3 d, float tMin, float tMax)
{
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = tMin; r.TMax = tMax;
    RT_QUERY;
    q.TraceRayInline(g_scene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, RT_MASK_OPAQUE | RT_MASK_CUTOUT | RT_MASK_GLASS | RT_MASK_LOD | g_rtBody, r);
    float3 through = 1; uint layers = 0;
    while (q.Proceed()) {
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        RtInstance i = g_instances[q.CandidateInstanceIndex()]; if (OwnSheet(i, q.CandidateTriangleRayT())) continue;
        const float corner = CornerAlpha(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()); if ((i.flags & RT_INST_CUTOUT) && corner < i.alphaRef) continue;   // faded out whatever the texture holds: no read
        float4 m = Material(i, HitUv(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics())); m.a *= corner;
        if (i.flags & RT_INST_GLASS) {
            through *= lerp(1, m.rgb, saturate(i.alphaRef * m.a));
            if (max(through.r, max(through.g, through.b)) < 0.004) { q.Abort(); return 0; }
        } else if ((!(i.flags & RT_INST_CUTOUT) || m.a >= i.alphaRef) && !ThinPass(i, q.CandidatePrimitiveIndex(), m, through, layers)) q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0 : ThinShown(through, layers);
}

// As Visibility, for a denoiser that needs the distance to the occluder (RT_FLAG_OCCLUDER_DIST): the search does not
// end at the first surface met but at the nearest (a far occluder found first would give a penumbra far too wide).
// t: distance to the nearest opaque surface; with nothing opaque in the way, to the nearest glass or thin layer that
// tinted the light; kRtNoOccluder when the light arrives untouched.
// flags RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH: whether anything is in the way, as quick as Visibility; t is then only some occluder's.
static const float kRtNoOccluder = 65504.0;   // the largest half float
float3 VisibilityT(float3 o, float3 d, float tMin, float tMax, out float t, const uint flags = 0)
{
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = tMin; r.TMax = tMax;
    RT_QUERY;
    q.TraceRayInline(g_scene, flags, RT_MASK_OPAQUE | RT_MASK_CUTOUT | RT_MASK_GLASS | RT_MASK_LOD | g_rtBody, r);
    float3 through = 1; float tGlass = kRtNoOccluder; uint layers = 0;
    while (q.Proceed()) {
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        RtInstance i = g_instances[q.CandidateInstanceIndex()]; if (OwnSheet(i, q.CandidateTriangleRayT())) continue;
        const float corner = CornerAlpha(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()); if ((i.flags & RT_INST_CUTOUT) && corner < i.alphaRef) continue;   // faded out whatever the texture holds: no read
        float4 m = Material(i, HitUv(i, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics())); m.a *= corner;
        if (i.flags & RT_INST_GLASS) { through *= lerp(1, m.rgb, saturate(i.alphaRef * m.a)); tGlass = min(tGlass, q.CandidateTriangleRayT()); }
        else if (!(i.flags & RT_INST_CUTOUT) || m.a >= i.alphaRef) {
            if (ThinPass(i, q.CandidatePrimitiveIndex(), m, through, layers)) tGlass = min(tGlass, q.CandidateTriangleRayT()); else q.CommitNonOpaqueTriangleHit();
        }
    }
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) { t = q.CommittedRayT(); return 0; }
    t = any(through < 0.999) ? tGlass : kRtNoOccluder;
    return ThinShown(through, layers);
}

struct RtHit { float t; float3 normal; float3 albedo; float3 emissive; uint inst; bool back; };   // back: the ray met the back of a one-sided surface
// The nearest surface along a ray (glass is passed through unseen: the mask leaves it out).
bool Closest(float3 o, float3 d, float tMin, float tMax, out RtHit h)
{
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = tMin; r.TMax = tMax;
    RT_QUERY;
    q.TraceRayInline(g_scene, 0, RT_MASK_OPAQUE | RT_MASK_CUTOUT | g_rtBody, r);
    while (q.Proceed()) {
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        RtInstance c = g_instances[q.CandidateInstanceIndex()];
        if (!(c.flags & RT_INST_CUTOUT) || Material(c, HitUv(c, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics())).a * CornerAlpha(c, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()) >= c.alphaRef)
            q.CommitNonOpaqueTriangleHit();
    }
    h.t = 0; h.normal = -d; h.albedo = 0; h.emissive = 0; h.inst = ~0u; h.back = false;
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return false;
    RtInstance i = g_instances[q.CommittedInstanceIndex()];
    h.t = q.CommittedRayT();
    float3 n = HitNormalObject(i, q.CommittedPrimitiveIndex());
    bool have = dot(n, n) > 0;
    if (have) n = normalize(mul((float3x3)q.CommittedObjectToWorld3x4(), n)); else n = -d;   // (the game's transforms are a rotation and one scale)
    h.inst = q.CommittedInstanceIndex();
    if (dot(n, d) > 0) { h.back = have && !(i.flags & RT_INST_TWOSIDED); n = -n; }
    h.normal = n;
    h.albedo = Material(i, HitUv(i, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics())).rgb;
    h.emissive = i.emissive;
    if (i.glow && g_tableTex != ~0u) { float3 m = g_matTex[NonUniformResourceIndex(g_tableTex)].Load(int3((i.glow - 1) & 255, ((i.glow - 1) >> 8) & 255, 0)).rgb; h.emissive *= (g_flags & RT_FLAG_TEX_GAMMA) ? pow(m, 2.2) : m; }
    return true;
}
// ---- local lights ---------------------------------------------------------------------------------------------------
// How far off the surface a ray starts (the depth buffer's position is less exact far away; the growth is capped so
// that the start never crosses a thin wall).
float Bias(float dist) { return g_rayBias * min(1 + dist * g_biasGrow, g_biasMax); }
// The sun ray of a pixel (rt_shadow.hlsl; again in rt_rayregen_suite.hlsl, for the nearest occluder): where it starts, and sample k's direction.
// leaf: the surface faces away and the leaf the pixel lies on does not count (rt_shadow.hlsl, RT_FLAG_BACKSUN).
float3 SunRayFrom(float3 pos, float3 n, float dist, out bool leaf)
{
    const bool away = dot(n, g_toSun) <= 0, sheets = away && (g_flags & RT_FLAG_BACK_SHEETS); leaf = away && !sheets;
    return pos + (sheets ? -n : n) * Bias(dist);
}
float3 SunRayTo(uint2 px, uint k, float3 n, float dist, bool leaf)
{
    const float3 dir = SunSample(float2(Rand(px, k, 0), Rand(px, k, 1)));
    if (leaf) g_ownSheet = 2 * Bias(dist) / max(-dot(n, dir), 0.25);   // the sheet itself is met at half of this
    return dir;
}
// What light l gives a surface at `at` facing n, before any shadow: the game's colour x falloff x cone x N.L.
// `to`: unit vector to the light, `dist` its distance.
float3 LightAt(RtLight l, float3 at, float3 n, out float3 to, out float dist)
{
    to = l.pos - at; dist = length(to); to /= max(dist, 1e-3);
    if (dist >= l.radius) return 0;
    float nl = (l.flags & RT_LIGHT_FLAT) ? 1 : dot(n, to); if (nl <= 0) return 0;
    float x = dist / l.radius, xp = l.atten.z > 0 ? pow(x, l.atten.z) : 1;
    float att = pow(1 - saturate(l.atten.x + l.atten.y * xp), 2.2); if (att <= 0.001) return 0;
    if (l.flags & (RT_LIGHT_SPOT | RT_LIGHT_HEMI)) {
        float c = dot(-to, l.axis); if (c <= 0) return 0;
        if (l.flags & RT_LIGHT_SPOT) att *= min(1, pow(saturate(1 - (1 - c) / max(1 - l.cosOuter, 1e-4)), l.exponent));
    }
    return l.color * (att * nl);
}
float3 LightShadow(RtLight l, float3 from, float3 to, float dist)
{
    if (l.flags & RT_LIGHT_NOSHADOW) return 1;
    return Visibility(from, to, 0, max(dist - min(16, 0.25 * dist), 0));   // stops short of the lamp the light sits in
}
// The local lights' light at a hit with ONE shadow ray, whatever the number of lights: the candidates are the lights
// of the hit's grid cell (those whose sphere reaches it); up to 8 of them (one from each of 8 equal stretches of the
// cell's list) are weighed by what they would give unshadowed, one is drawn, and its shadowed light is divided by
// the chance it had (resampled importance sampling: unbiased whatever the number of lights).
float3 LocalLights(float3 at, float3 n, float3 from, float u0, float u1, bool all = false)   // all: every light of the cell, each with its shadow ray
{
    if (g_flags & RT_FLAG_ALL_LIGHTS) all = true;
    if (!g_lightCount) return 0;
    uint first = 0, count = g_lightCount; bool grid = g_gridDim.x != 0;
    if (grid) {
        int3 c = int3(floor((at - g_gridMin) * g_gridInvCell));
        if (any(c < 0) || any(c >= int3(g_gridDim))) return 0;
        uint cell = (uint(c.z) * g_gridDim.y + uint(c.y)) * g_gridDim.x + uint(c.x);
        first = g_lightGrid[cell]; count = g_lightGrid[cell + 1] - first;
        if (!count || count > g_lightCount || first > RT_GRID_UINTS - count) return 0;   // hitch-s1d: (no cell lists a light twice: a larger count is not a grid of this frame, and the loop below must not take its end from it)
    }
    float3 to; float dist;
    if (all) {
        float3 sum = 0;
        for (uint j = 0; j < count; ++j) { RtLight l = g_lights[grid ? min(g_lightGrid[first + j], g_lightCount - 1) : j]; float3 c = LightAt(l, at, n, to, dist); if (any(c > 0)) sum += c * LightShadow(l, from, to, dist); }
        return sum;
    }
    const uint kTake = 8; uint m = min(count, kTake); float step = float(count) / m;
    uint cand[kTake]; float w[kTake]; float wSum = 0;
    for (uint j = 0; j < kTake; ++j) {
        cand[j] = 0; w[j] = 0; if (j >= m) continue;
        uint k = min(uint((j + u0) * step), count - 1);
        cand[j] = grid ? min(g_lightGrid[first + k], g_lightCount - 1) : k;   // hitch-s1d: min
        w[j] = Luma(LightAt(g_lights[cand[j]], at, n, to, dist)); wSum += w[j];
    }
    if (wSum <= 0) return 0;
    // drawn in proportion to the weights, but for a share g_lightEven evenly among those that give anything: the
    // brightest candidate may be the one behind a wall, and a draw by weight alone would then spend nearly every ray on it
    float live = 0; for (uint j1 = 0; j1 < m; ++j1) live += w[j1] > 0 ? 1 : 0;
    float run = 0, p = 0; uint pick = 0;
    for (uint j2 = 0; j2 < m; ++j2) { if (w[j2] <= 0) continue; pick = j2; p = (1 - g_lightEven) * w[j2] / wSum + g_lightEven / live; run += p; if (run > u1) break; }
    RtLight l = g_lights[cand[pick]]; float3 c = LightAt(l, at, n, to, dist);
    return c * (step / p) * LightShadow(l, from, to, dist);
}
// ---- contact shadows (RT_FLAG_CONTACT) ---------------------------------------------------------------------------------
// A shadow ray starts Bias(dist) off the surface, so what stands nearer than that casts nothing: a collar on a neck, a
// strap on a chest, a hand on a weapon. This covers that stretch alone with a march through the depth buffer from the
// surface toward the light: 0 when a step lies behind what the game drew there (by no more than the stretch's own
// length and a unit: what is further in front says nothing about this ray), 1 otherwise. For every world pixel within
// g_contactReach of the camera (the G-buffer has no mark for characters); first-person pixels (depth <= depthMin) are
// left alone, as pixel and as occluder (their depths are another projection's). The steps are jittered: one noisy
// sample a pixel, as the rays are.
float ContactShadow(uint2 px, float3 pos, float3 n, float3 dir, float dist)
{
    if (!(g_flags & RT_FLAG_CONTACT) || dist > g_contactReach) return 1;
    float len = g_contactLen > 0 ? g_contactLen : 1.25 * Bias(dist);
    float2 ndc = NdcOf(px + 0.5); float raw = t_depth.Load(int3(px, 0)); if (raw <= g_depthMin) return 1; float d0 = saturate((raw - g_depthMin) / (1 - g_depthMin));
    // where the ray's end is on screen: the projection taken as linear around the pixel (the stretch is short against the distance)
    float3 ex = Unproject(ndc + float2(2 * g_invSize.x, 0), d0) - pos, ey = Unproject(ndc + float2(0, -2 * g_invSize.y), d0) - pos;   // one pixel right, one pixel down
    float3 e = dir * len, V = (pos - g_cameraPos) / max(dist, 1e-3);   // e = a ex + b ey + c V: along V the pixel stays the same
    float3 cx = cross(ey, V), cy = cross(V, ex); float det = dot(ex, cx); if (abs(det) < 1e-20) return 1;
    float2 span = float2(dot(e, cx), dot(e, cy)) / det;              // pixels the whole stretch covers
    const uint kSteps = 8; float pixels = max(abs(span.x), abs(span.y)); if (pixels < 0.75) return 1;
    float nv = abs(dot(n, V));
    // a step is compared with the depth at a pixel's centre, up to half a pixel beside it: on a surface seen at a slant that is a step in depth
    // ... by the normal it is n's to say how large, and n is the SHADING normal: on bump-mapped ground seen at a low angle
    // (pavement 600 to 1000 units ahead of a standing camera) a texel whose bump faces the camera said "hardly any", the
    // real step was three times the slack, and the first steps of the march found the ground in front of themselves: dark
    // texels in the pattern of the normal map, only inside g_contactReach. So the step is also MEASURED in the depth buffer:
    // the change of distance to the next pixel, in x and in y, each the smaller of its two sides (at the edge of a
    // real occluder one side is the occluder, the other the surface).
    float measured = 0;
    {
        float o[4];
        for (int k = 0; k < 4; ++k) {
            int2 q = int2(px) + int2(k == 0 ? 1 : k == 1 ? -1 : 0, k == 2 ? 1 : k == 3 ? -1 : 0); o[k] = 1e30;
            if (any(q < 0) || any(q >= int2(g_size))) continue;
            float rq = t_depth.Load(int3(q, 0)); if (rq <= g_depthMin || rq >= 0.99999) continue;
            o[k] = abs(length(Unproject(NdcOf(q + 0.5), saturate((rq - g_depthMin) / (1 - g_depthMin))) - g_cameraPos) - dist);
        }
        float sx = min(o[0], o[1]), sy = min(o[2], o[3]); measured = (sx < 1e29 ? sx : 0) + (sy < 1e29 ? sy : 0);
    }
    float jit = Rand(px, g_frame, 5), slack = 0.02 + 0.0004 * dist + 0.75 * max(length(ex) * sqrt(saturate(1 - nv * nv)) / max(nv, 0.1), measured), thick = len + 1;
    for (uint s = 0; s < kSteps; ++s) {
        float f = (s + jit) / kSteps; int2 q = int2(floor(float2(px) + 0.5 + span * f));
        if (all(q == int2(px)) || any(q < 0) || any(q >= int2(g_size))) continue;
        float rq = t_depth.Load(int3(q, 0)); if (rq <= g_depthMin || rq >= 0.99999) continue;
        float3 at = pos + e * f, seen = Unproject(NdcOf(q + 0.5), saturate((rq - g_depthMin) / (1 - g_depthMin)));
        float behind = length(at - g_cameraPos) - length(seen - g_cameraPos);
        if (behind > slack && behind < thick) return 0;
    }
    return 1;
}
#endif