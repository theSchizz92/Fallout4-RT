// Parts of one mesh lit in the g-buffer: the aimed shot (docs\classic\notes_aimed.md, section 3). In the third set of g-buffer shaders only
// (devtools\shaders\cut.py), which the layer takes for the draws of such a mesh; everything else in the picture is drawn as ever.
//
// A body's mesh is sorted by its segments, the same division its limbs come off by: the number of the triangle says which part it is.
// Register b2 of space 1. C++: rhi\classic\tint.inl, struct Block.
#ifndef F4TINT_HLSLI
#define F4TINT_HLSLI
cbuffer F4TintCb : register(b2, space1)
{
    float4 f4tint_low;                      // xyz: the low corner of the box the target stands in, units from the player's feet (another one with the same mesh is not in it); w: how many runs are used
    float4 f4tint_high;                     // xyz: the high corner; w: the first triangle of this draw, counted from the mesh's first
    uint4 f4tint_run[32];                   // x: first triangle, y: one past the last, z: the colour's number
    float4 f4tint_colour[20];               // rgb: light the surface gives off by itself; w: how much of its own colour this one takes the place of
    float4 f4tint_paint[20];                // rgb: the same colour as paint: in the sun it is this that shows, in the dark the light
    float4 f4tint_twin[4];                  // a machine's three eyes are one mesh drawn three times: the middles of the parts it stands for, from the player's feet; w: the colour's number, below 0: none
};
// normal: as the g-buffer keeps it, xy / sqrt(8 - 8 z) + 0.5, z towards the eye negative. The glow is stronger where the surface faces the eye and where it
// is bright by itself: its folds and its texture stay to be seen in it.
void F4Tint(float4 position, uint number, float2 normal, inout float4 albedo, inout float4 glow)
{
    float4 h = mul(f4cut_toLocal, float4(position.xyz, 1.0)); float3 p = h.xyz / h.w; if (any(p < f4tint_low.xyz) || any(p > f4tint_high.xyz)) return;
    number += (uint)f4tint_high.w; const uint n = (uint)f4tint_low.w;
    for (uint i = 0u; i < n; ++i) if (number >= f4tint_run[i].x && number < f4tint_run[i].y) {
        uint which = f4tint_run[i].z; float near = 1e9; for (uint k = 0u; k < 4u; ++k) if (f4tint_twin[k].w >= 0.0) { const float3 d = p - f4tint_twin[k].xyz; if (dot(d, d) < near) { near = dot(d, d); which = (uint)f4tint_twin[k].w; } }
        const float4 c = f4tint_colour[which]; const float2 f = normal - 0.5; const float facing = saturate(1.0 - 8.0 * dot(f, f)), own = saturate(dot(albedo.xyz, float3(0.2126, 0.7152, 0.0722))), light = sqrt(own);
        glow.xyz += c.xyz * (0.3 + 0.7 * facing) * (0.4 + 1.3 * light); albedo.xyz = lerp(albedo.xyz, f4tint_paint[which].xyz * (0.08 + 1.4 * own), c.w); return; }
}
#endif
