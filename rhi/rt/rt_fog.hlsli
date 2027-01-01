// The game's distance fog, and how much light reaches it (F4RHI_FOGLIGHT; docs\port\rt_fog.md). One text for two places: the
// passes of rt_fog.hlsl (dxc) and the pixel shader that puts the fog into the picture (rt_fog_game.inl, compiled at run time as
// ps_5_0). Define before including:
//   FOG_ROW(i)    float4: row 41 + i of the game's per-frame constants, i = 0..5, with the heights of row 46 moved into scene space
//   FOG_LIT(p)    float: the volume's result at texel p (only where FogLit is used)
// The fog (the game's composite, rhi\lighting\df_composite.hlsl Fog(): every shader of the game has the same):
//   t = distance x row41.x - row41.z; amount = min(limit, t^row42.w), limit row43.w up to t = 0.75 and from there on rising to 1;
//   colour from near (rows 42 low, 43 high) to far (44, 45) with the amount; the high part's density x row44.w.
#ifndef RT_FOG_HLSLI
#define RT_FOG_HLSLI
// The volume: FOG_W x FOG_H tiles of the picture, FOG_D slices from where the fog begins to where it is complete, one under the
// other in a texture of FOG_W x (FOG_H x FOG_D). rt_fog.h has the same numbers.
#define FOG_W 128
#define FOG_H 72
#define FOG_D 24

float FogT(float d) { return d * FOG_ROW(0).x - FOG_ROW(0).z; }
float FogAmount(float d)   // without the height's part
{
    float t = FogT(d), ts = saturate(t), limit = FOG_ROW(2).w; if (ts <= 0) return 0;
    if (t > 0.75) limit = min((ts - 0.75) * 4 * (1 - limit) + limit, 1);
    return min(limit, pow(ts, FOG_ROW(1).w));
}
float FogNear(float d) { float t = FogT(d); return t < 0.015 ? saturate(t) * 66.666672 : 1; }   // (the game eases the first bit in)
float FogHigh(float z, float d) { float2 h = saturate(z * FOG_ROW(5).xy - FOG_ROW(5).zw); return lerp(h.x, h.y, saturate(FogT(d))); }   // z: height in scene space
float3 FogColour(float amount, float high) { return lerp(lerp(FOG_ROW(1).xyz, FOG_ROW(3).xyz, amount), lerp(FOG_ROW(2).xyz, FOG_ROW(4).xyz, amount), high); }
// What the game adds at a point d away and z high: its fog colour x how much fog there is.
float3 FogAdded(float d, float z)
{
    float a = FogAmount(d), h = FogHigh(z, d);
    return FogColour(a, h) * (a * FogNear(d) * ((1 - h) + h * FOG_ROW(3).w));
}

// Where the slices lie: closer together near the eye, where the fog's curve is steepest (its power is usually under 1).
float2 FogSpan()
{
    float x = max(FOG_ROW(0).x, 1e-7), from = max(FOG_ROW(0).z / x, 0);
    return float2(from, clamp((1 + FOG_ROW(0).z) / x, from + 64, from + 16384));
}
float FogAt(float s) { float2 r = FogSpan(); float q = saturate(s / FOG_D); return r.x + (r.y - r.x) * q * q; }   // s: 0 (the fog begins) .. FOG_D
float FogSlice(float d) { float2 r = FogSpan(); return sqrt(saturate((d - r.x) / (r.y - r.x))) * FOG_D; }        // the inverse
#ifdef FOG_LIT
// The lit share of the fog between the eye and a point d away, at uv (0..1) of the picture. Texel k of a column holds the mean
// over the fog up to the far edge of slice k.
float FogLit(float2 uv, float d)
{
    float s = clamp(FogSlice(d) - 1, 0, FOG_D - 1); float2 p = clamp(uv * float2(FOG_W, FOG_H) - 0.5, 0, float2(FOG_W, FOG_H) - 1);
    int2 b = min(int2(p), int2(FOG_W, FOG_H) - 2); int k = min(int(s), FOG_D - 2); float2 f = p - b; float g = s - k, sum = 0;
    for (int i = 0; i < 8; ++i) {
        int3 o = int3(i & 1, (i >> 1) & 1, i >> 2);
        sum += FOG_LIT(int2(b.x + o.x, b.y + o.y + (k + o.z) * FOG_H)) * (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * (o.z ? g : 1 - g);
    }
    return saturate(sum);
}
#endif
#endif
