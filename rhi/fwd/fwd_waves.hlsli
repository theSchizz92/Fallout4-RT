// Waves (`F4RHI_WAVES`, docs\port\water.md). The game's water is a flat sheet: the pixel's line of sight is followed on from the
// sheet to a moving surface that hangs below it, so crests hide troughs and everything the shader works out afterwards (depth,
// fog, ripples, reflection) starts from there. Nothing is drawn above the sheet: the crests touch it.
#ifndef F4WAVES_HLSLI
#define F4WAVES_HLSLI

static float  f4wave_drop = 0.0;                    // how far the surface is below the sheet here
static float2 f4wave_slope = float2(0.0, 0.0);      // of the wave surface, world space
static float2 f4wave_pixels = float2(0.0, 0.0);     // where what lies under the pixel was carried from

#ifdef F4FWD_OFF
void F4Wave(float4 svPosition, inout float4 surface, inout float4 uvA, inout float4 uvB, inout float4 view) { }
float3 F4WaveNormal(float3 n) { return n; }
float3 F4WaterTop(float4 svPosition, float3 water) { return water; }
#else

#include "fwd_river.hlsli"

// Distance from the eye to what lies under the water at a pixel (the game's own way from depth to position).
float F4SceneLength(float2 uv)
{
    float d = t7.SampleLevel(s7, uv, 0.0).x;
    bool hands = d <= 0.01;                          // the near depth range, first-person models
    float4 p = float4(uv * cb0[0].zw * float2(2.0, -2.0) + float2(-1.0, 1.0), hands ? d * 100.0 : d * 1.01 - 0.01, 1.0);
    float4 q = hands ? float4(dot(cb12[24], p), dot(cb12[25], p), dot(cb12[26], p), dot(cb12[27], p))
                     : float4(dot(cb12[20], p), dot(cb12[21], p), dot(cb12[22], p), dot(cb12[23], p));
    return length(q.xyz / q.w);
}

// Height 0..1 and its slope (per unit). exp(sin - 1): broad troughs, narrow crests. Each wave leans on the ones before it and
// runs at the speed of a deep-water wave of its length (gravity 687 units / s^2, a unit is 1.428 cm). `blur`: waves shorter
// than about twice this are left out.
float3 F4WaveTrain(float2 p, int count, float blur, float angle, float turn)
{
    float k = 6.2831853 / f4fwd_wave.z, a = 1.0, sum = 0.0, all = 0.0;
    float2 slope = float2(0.0, 0.0);
    for (int i = 0; i < count; ++i) {
        float2 d; sincos(angle, d.y, d.x);
        float x = dot(d, p) * k - sqrt(687.0 * k) * f4fwd_wave.x + 1.7 * i;
        float s, c; sincos(x, s, c);
        float e = exp(s - 1.0), keep = a * saturate(3.1415927 / (k * max(blur, 0.01)) - 1.0);
        sum += keep * e + (a - keep) * 0.466; all += a;       // 0.466: the mean of exp(sin - 1)
        slope += d * (keep * e * c * k);
        p -= d * (0.35 * a * e * c / k);
        k *= 1.37; a *= 0.74; angle += turn * ((i & 1) ? -1.31 : 0.93);
    }
    return float3(slope, sum) / all;
}

// Two waters: the open one, whose waves run by the set heading, and a river's, whose waves run up it from the sea. Taken once for a pixel;
// around that place the river is straight.
static float2 f4wave_base, f4wave_place, f4wave_along = float2(1.0, 0.0);
static float  f4wave_open = 1.0;

void F4WavePlace(float2 p)
{
    f4wave_base = p;
    if (!(f4fwd_flags & F4FWD_FLAG_RIVER)) return;
    float away; F4RiverPlace(p, f4wave_place, f4wave_along, away);
    f4wave_open = smoothstep(5000.0, 9000.0, away);
}

float3 F4WaveSurface(float2 p, int count, float blur)
{
    float3 w = float3(0.0, 0.0, 0.0);
    if (f4wave_open > 0.0) w = f4wave_open * F4WaveTrain(p, count, blur, f4fwd_wave.w, 1.0);
    if (f4wave_open < 1.0) {
        float2 r = p - f4wave_base, across = float2(-f4wave_along.y, f4wave_along.x);
        float3 v = F4WaveTrain(f4wave_place + float2(dot(r, f4wave_along), dot(r, across)), count, blur, 3.1415927, 0.6);      // against the count: in from the sea
        w += (1.0 - f4wave_open) * float3(v.x * f4wave_along + v.y * across, v.z);
    }
    return w;
}

// What lies under the water is looked up where the waves have carried it from (f4wave_pixels, added to the pixel's place in the
// shader's own depth and colour lookups): round with the wave, as a floating thing goes, up and toward the crest, down and back.
// Algae mats: the DLL has sunk them to 2 to 8 units under the sheet (AlgaeMat in f4rhi.cpp); they are put over the finished water
// again at the place they are carried to, lit by the wave's slope.
static float  f4wave_mat = 0.0;                     // how much of the pixel is a mat
static float2 f4wave_matSlope = float2(0.0, 0.0);

void F4WaveCarry(float4 svPosition, float3 surface, float3 ray, float2 world, float under, float blur, float4 grid)
{
    float away = length(surface), ride = 0.5 * f4fwd_wave.y * (1.0 - smoothstep(4000.0, 9000.0, away)), at = under;
    if (under < 0.5) return;                        // something that stands out of the water
    if (ride > 0.05) {
        float3 w = F4WaveSurface(world, 4, blur); f4wave_matSlope = w.xy * ride;
        float2 from = ray.xy * (ride * (1.0 - w.z) / max(-ray.z, 0.05)) - w.xy * (ride * 0.24 * f4fwd_wave.z);
        float det = grid.x * grid.w - grid.y * grid.z;
        if (abs(det) > 1e-6) {
            float2 px = float2(from.x * grid.w - from.y * grid.z, from.y * grid.x - from.x * grid.y) / det;
            px *= min(1.0, 80.0 / max(length(px), 1e-3));
            float2 room = min(svPosition.xy, 1.0 / (cb0[0].xy * cb0[0].zw) - svPosition.xy);      // to the edge of what was drawn: the targets are larger
            px *= saturate((room - 2.0) / 120.0);
            float2 uv = (svPosition.xy + px) * cb0[0].xy;
            float2 gone = px.x * grid.xy + px.y * grid.zw;      // on the sheet
            float there = F4SceneLength(uv) * -normalize(surface + float3(gone, 0.0)).z - cb2[4].w;
            if (there > 0.5) { f4wave_pixels = px; at = there; }
        }
    }
    f4wave_mat = smoothstep(1.0, 1.8, at) * (1.0 - smoothstep(7.6, 9.0, at));
}

float3 F4WaterTop(float4 svPosition, float3 water)
{
    if (f4wave_mat <= 0.0) return water;
    float3 mat = t1.SampleLevel(s1, (svPosition.xy + f4wave_pixels) * cb0[0].xy, 0.0).xyz;      // the lit scene without the water
    float3 sun = cb0[F4FWD_WATER_SUN].x * cb12[0].xyz + cb0[F4FWD_WATER_SUN].y * cb12[1].xyz + cb0[F4FWD_WATER_SUN].z * cb12[2].xyz;
    float light = dot(normalize(float3(-f4wave_matSlope, 1.0)), sun) / max(sun.z, 0.15);
    return lerp(water, mat * clamp(lerp(1.0, light, 0.6), 0.6, 1.5), f4wave_mat * 0.92);
}
void F4Wave(float4 svPosition, inout float4 surface, inout float4 uvA, inout float4 uvB, inout float4 view)
{
    float2 sheet = surface.xy;
    float4 pixel = float4(ddx(sheet), ddy(sheet)); float grid = max(length(pixel.xz), 1e-3);
    float3 scale = float3(length(float2(ddx(uvA.x), ddy(uvA.x))), length(float2(ddx(uvA.z), ddy(uvA.z))), length(float2(ddx(uvB.x), ddy(uvB.x)))) / grid;
    float away = length(surface.xyz);
    float3 ray = surface.xyz / max(away, 1.0);
    if (!(f4fwd_flags & F4FWD_FLAG_WAVES) || ray.z > -0.004) return;      // from below, or along the sheet

    float under = F4SceneLength(svPosition.xy * cb0[0].xy) * -ray.z - cb2[4].w;      // depth of the bed below the sheet
    float tall = f4fwd_wave.y * saturate(under / (3.0 * f4fwd_wave.y)) * (1.0 - smoothstep(5000.0, 11000.0, away));
    float2 world = sheet + cb12[35].xy;
    float blur = away * 0.0009 / -ray.z;                     // a pixel's length on the sheet
    F4WavePlace(world);
    F4WaveCarry(svPosition, surface.xyz, ray, world, under, blur, pixel);
    if (tall < 0.05) return;

    // forward until the ray is under the surface, then a secant
    const int steps = 18;
    float full = tall / -ray.z, was = 0.0, wasGap = tall * (1.0 - F4WaveSurface(world, 4, blur).z), at = full;
    for (int i = 1; i <= steps; ++i) {
        float t = full * i / steps;
        float gap = tall * (1.0 - F4WaveSurface(world + ray.xy * t, 4, blur).z) + ray.z * t;      // the ray above the surface
        if (gap <= 0.0) {
            for (int r = 0; r < 3; ++r) {
                float m = was + (t - was) * saturate(wasGap / max(wasGap - gap, 1e-4));
                float g = tall * (1.0 - F4WaveSurface(world + ray.xy * m, 6, blur).z) + ray.z * m;
                if (g > 0.0) { was = m; wasGap = g; } else { t = m; gap = g; }
            }
            at = was + (t - was) * saturate(wasGap / max(wasGap - gap, 1e-4));
            break;
        }
        was = t; wasGap = gap;
    }
    float2 moved = ray.xy * at;
    f4wave_slope = F4WaveSurface(world + moved, 8, blur).xy * tall;
    f4wave_drop = -ray.z * at;
    float longer = (away + at) / max(away, 1.0);
    surface *= longer; view.xyz *= longer;
    uvA += float4(moved * scale.x, moved * scale.y); uvB.xy += moved * scale.z;
}

float3 F4WaveNormal(float3 n)      // the ripples, on the wave's slope
{
    return normalize(float3(n.xy / max(n.z, 0.1) - f4wave_slope, 1.0));
}

#endif
#endif