// The sun on water and light lost in it, for the game's water pixel shaders rebuilt as DXIL (docs\port\water.md).
// Included after fwd_rt.hlsli by the sources `devtools\shaders\fwd.py --water` writes. Space 0 is the game's own:
//   cb0[F4FWD_WATER_SUN] xyz direction to the sun, view space, w its strength; the row after it xyz sun colour (rows 1 and 2; 2 and 3 in 1.11.240: fwd.py)
//   cb1[0] xyz shallow colour, cb1[8].x power of the game's highlight, cb1[10].w depth range
//   cb12[0..2] world -> view
// Everything answers what the game's shader had while F4FWD_FLAG_WATER is not set (switch off, interior, menus).
#ifndef F4FWD_WATER_HLSLI
#define F4FWD_WATER_HLSLI

static float3 f4w_normal = float3(0.0, 0.0, 1.0);   // the rippled surface, world space
static float3 f4w_view = float3(0.0, 0.0, 1.0);     // camera -> surface, view space
static float  f4w_path = 0.0;                       // units of water the eye looks through

#ifdef F4FWD_OFF
float3 F4WaterSun(float4 svPosition, float3 own) { return own; }
float3 F4WaterBed(float3 bed) { return bed; }
float  F4WaterBend(float4 svPosition, float3 toSurface, float3 n) { return 1.0; }
#else

// One GGX lobe in place of the game's Phong lobe and of its "sparkle", which stood round a fixed direction that is not
// the sun's. The game's light is irradiance / pi, so pi cancels against the lobe's.
float3 F4WaterSun(float4 svPosition, float3 own)
{
    // Ripples smaller than a pixel widen the lobe instead of flashing (Kaplanyan and Hill, "Filtering distributions of normals").
    float3 dx = ddx(f4w_normal), dy = ddy(f4w_normal);
    if (!(f4fwd_flags & F4FWD_FLAG_WATER) || f4fwd_water.x <= 0.0) return own * F4FwdScale(svPosition);      // the game's own highlight and sparkle
    float spread = min(0.5 * (dot(dx, dx) + dot(dy, dy)), 0.18);
    float a2 = min(max(1.0 / (2.0 * max(cb1[8].x, 1.0) + 1.0), f4fwd_water.w * f4fwd_water.w) + spread, 1.0);   // Phong power p: Blinn 4p
    float4 n4 = float4(f4w_normal, 0.0);
    float3 n = normalize(float3(dot(cb12[0], n4), dot(cb12[1], n4), dot(cb12[2], n4)));
    float3 v = -normalize(f4w_view), l = cb0[F4FWD_WATER_SUN].xyz, h = normalize(v + l);
    float nl = saturate(dot(n, l)), nv = max(abs(dot(n, v)), 0.02), nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float vis = 0.5 / max(nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2), 1e-4);
    float lobe = min(a2 / (d * d) * vis * nl * (0.02 + 0.98 * pow(1.0 - vh, 5.0)) * f4fwd_water.x, f4fwd_water.y);
    if (lobe < 0.002) return float3(0.0, 0.0, 0.0);      // no ray for a pixel with no glint
    return cb0[F4FWD_WATER_SUN].w * cb0[F4FWD_WATER_SUN + 1].xyz * lobe * F4FwdScale(svPosition);
}

// Light from the bed, by the way it goes through the water: after one depth range it has the hue of the shallow colour.
float3 F4WaterBed(float3 bed)
{
    if (!(f4fwd_flags & F4FWD_FLAG_WATER) || f4fwd_water.z <= 0.0) return bed;
    float3 hue = cb1[0].xyz / max(max(cb1[0].x, max(cb1[0].y, cb1[0].z)), 1e-4);
    float ranges = min(f4w_path / max(cb1[10].w, 1.0), 4.0);
    return bed * pow(clamp(hue, 0.05, 1.0), ranges * f4fwd_water.z);
}

// How far the bed is shifted by a ripple. The game: ripple x 1/16 of the screen, for a puddle as for a lake. A ray that enters
// water through a surface tilted by n turns by about n / 4, so it meets the bed path / 4 x n away, seen from path + distance.
// The way through the water is taken where the shifted ray lands as well, and the shorter of the two counts: beside a weed or
// a wreck close under the surface the deep bed would otherwise be shifted across its edge.
#ifdef F4FWD_WATER_BED
float F4WaterBend(float4 svPosition, float3 toSurface, float3 n)
{
    if (f4fwd_waterBend <= 0.0) return 1.0;
    float away = length(toSurface), k = f4fwd_waterBend * 2.4;       // 2.4 = 16 / 4 x 0.6, half the screen in units of its distance
    float bend = min(k * f4w_path / max(away + f4w_path, 1.0), 1.0);
    float2 uv = (svPosition.xy + f4wave_pixels) * cb0[0].xy + n.xy * float2(-1.0, 1.0) * (n.z * 0.0625 * bend);
    float d = t7.SampleLevel(s7, uv, 0.0).x;                         // near depth range (the hands) below 0.01, as in the game's shader
    bool hands = d <= 0.01;
    float4 p = float4(uv * cb0[0].zw * float2(2.0, -2.0) + float2(-1.0, 1.0), hands ? d * 100.0 : d * 1.01 - 0.01, 1.0);
    float4 q = hands ? float4(dot(cb12[24], p), dot(cb12[25], p), dot(cb12[26], p), dot(cb12[27], p))
                     : float4(dot(cb12[20], p), dot(cb12[21], p), dot(cb12[22], p), dot(cb12[23], p));
    float path = clamp(length(q.xyz / q.w) - away, 0.0, f4w_path);
    return min(k * path / max(away + path, 1.0), 1.0);
}
#endif
#endif
#endif
