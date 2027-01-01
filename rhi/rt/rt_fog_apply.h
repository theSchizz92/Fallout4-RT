// The pixel shader that puts the fog of a room into the picture (F4RHI_FOGLIGHT; rt_fog_game.inl, docs\port\rt_fog.md): kFogApply, the
// text of rt_fog.hlsli, kFogApplyMain, compiled as ps_5_0 at run time. Blended with INV_DEST_COLOR, ONE: the game lets the fog's colour
// give way to the picture's own brightness.
#pragma once
static const char kFogApply[] =
    "Texture2D<float4> volume : register(t0); Texture2D<float> depthTex : register(t1);\n"
    "cbuffer c : register(b0) { row_major float4x4 clipToWorld; float4 rows[6]; float4 view; float4 empty; }\n"   // view: width, height, depthMin, 1: the volume holds this frame; empty: the background's colour, 1: it was held back
    "#define FOG_ROW(i) rows[i]\n#define FOG_LIT(p) volume.Load(int3(p, 0)).x\n";
static const char kFogApplyMain[] =
    "\nfloat3 Unproject(float2 ndc, float d) { float4 p = mul(clipToWorld, float4(ndc, d, 1)); return p.xyz / p.w; }\n"
    "float4 ps(float4 pos : SV_Position) : SV_Target {\n"
    "  float raw = depthTex.Load(int3(pos.xy, 0)); if (raw <= view.z) discard;\n"   // the weapon and the hands
    "  float2 uv = pos.xy / view.xy, ndc = float2(uv.x * 2 - 1, 1 - uv.y * 2);\n"
    "  if (raw >= 0.99999) { if (empty.w <= 0) discard; return float4(empty.rgb * (view.w > 0 ? FogLit(uv, 1e9) : 1), 0); }\n"
    "  float3 at = Unproject(ndc, saturate((raw - view.z) / (1 - view.z))); float3 eye = float3(clipToWorld._m02, clipToWorld._m12, clipToWorld._m22) / clipToWorld._m32;   float d = length(at - eye);\n"   // (the eye: where every depth's ray meets, the third column over its last component)
    "  return float4(FogAdded(d, at.z) * (view.w > 0 ? FogLit(uv, d) : 1), 0); }\n";
