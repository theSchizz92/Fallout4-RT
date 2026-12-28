// What is cut open between a high camera and the player (docs\classic\DESIGN.md). One test at the start of every pixel shader
// that draws the world (devtools\shaders\cut.py puts it there), and of the one that depth-only draws get (cut_depth.hlsl): the same
// constants and the same SV_Position in every pass give the same answer in every pass.
//
// Register b1 of space 1. The layer binds zeros wherever nothing is to be cut (another depth target than the world's own:
// shadow maps, menus, the map), and then nothing is. C++: rhi\classic\cutaway.inl, struct CutConstants.
#ifndef F4CUT_HLSLI
#define F4CUT_HLSLI
cbuffer F4CutCb : register(b1, space1)
{
    row_major float4x4 f4cut_toLocal;       // (SV_Position.xyz, 1) -> units from the player's feet, homogeneous
    uint  f4cut_flags; float f4cut_level; float f4cut_soft; float f4cut_floor;      // flags: 1 on, 2 the map below, 4 indoors, 8 people, 16 the map is one of sections (kinds in its lowest three bits), 32 its heights lean with the line of sight. level: everything higher than this goes; with a map: how far from the player the ground is that has to be seen (cutplan.h, kPlay). soft: units over which it thins out; with a map: outside it the line of sight passes this far under the player's feet, carried back to him (0: it begins at the distance in level). floor: nothing at or under this height is ever cut
    float4 f4cut_toEye;                     // xyz: towards the camera, a unit vector; w: how many openings below are used
    float4 f4cut_hole[8];                   // openings: xyz the middle of a body, w the radius. Everything between it and the camera goes
    float4 f4cut_over[2];                   // of each opening: what is lower than this over the floor stays (the maps in use). With sections there are no openings, and x, y, z: half the width of what is cut, 1 / the camera's distance, its middle's place beside the player
    float4 f4cut_map;                       // x: units a cell; y: height 0 of the two maps, over the player's feet; z, w: the player's place from the maps' corner, units
    uint4 f4cut_heights[2048];              // 128 x 128 cells, half as wide, of 16 bits, height + 32768: everything higher goes (65535: nothing does)
    uint4 f4cut_floors[512];                // the same of the floors: an opening takes nothing that is part of one
    float4 f4cut_fill;                        // light from everywhere: x: on bare ground under a building that is gone (with flag 65536, for tests, in rooms opened outdoors too: the odd heights), y: on people; z, w: which way the map's second axis points in the world (0, 1: north; with sections: towards the camera)
    float4 f4cut_ground;                    // flag 512: x: 1 / units a cell of the map below, y, z: the player's place from its corner, units (east, north); w: up to this height over his feet what lies flat is darkened as the ground is (up to 40 on the building's own place: the highest bit of a cell below)
    uint4 f4cut_under[256];                 // 64 x 64 cells, 8 bits each, [north][east]: how much of a removed building stood there
    float4 f4cut_lean;                      // what stays of a removed wall may stand higher behind the player: by x * east + y * north + z, 0 to w
    uint4 f4cut_walls;                      // x: how many of the following are used; y: how many rows of f4cut_crop, z: how many from its fifth on
    float4 f4cut_wall[16];                  // walls that stay although their object is cut through there (state bit 13), two rows each, from his feet: x, y: level, one long, towards the camera; z: along that, where the slab begins on his side; w: so thick behind it; x, y: from and to along (-y, x); z: so much higher than the rest of the thing
    float4 f4cut_crop[8];                   // planes through the camera and the ground lines of a house he stands before (rhi\classic\crop.h): what has state bit 15 stays as far as it is under all of them: x * east + y * north + z, units from his feet. The last four: of the line it glides from, of which there is [0].w left
    uint4 f4cut_line[800];                  // the walls of buildings that are judged one by one (rhi\classic\wallrows.h packs them; F4CutLine): headers, one an object, at 160 the valley straight before him, then the walls
#ifdef F4WATER   // (at the end and only here: the other shaders stay as they are, byte for byte)
    float4 f4cut_water;                     // the water he is in: x: its surface over his feet, y: how much of the water's look is left where it lies well over him (0: he is in none)
#endif
};
// Flag 256 (`classic cut 5`): what goes is asked of the placed object a pixel belongs to, not of a map. The layer draws a mesh in pieces, each a stretch of triangles
// whose objects do the same, and says with each piece what that is: one number of the root signature. (Asking the triangle's own number, SV_PrimitiveID, costs 0.2 ms at 4K for
// the whole world, whatever is removed: classic\objid.) C++: rhi\classic\objects_gpu.inl; the layer: Context::ObjPieces.
#ifndef F4CUT_MAPONLY   // for a package without this
#define F4OBJ 1
#ifndef F4OBJ_STATE
cbuffer F4ObjCb : register(b3, space1) { uint f4obj_state; };   // bits 0 to 7 how much of it is gone, 8 it is known (else the map of heights answers), 9 the backs of its walls are drawn, dark, 10 below a height it stays: bits 16 to 31, + 32768, counted from height 0 of the maps, 12 the map of heights counts for it as well (true interiors), 13 the walls that stay (f4cut_wall) count for it, 14 its walls are judged one by one (F4CutLine), 15 it stays up to a line of the picture (F4CutBelow), whatever the others say
#define F4OBJ_STATE f4obj_state
#endif
#endif
float F4CutNoise(float2 p) { return frac(52.9829189 * frac(dot(floor(p), float2(0.06711056, 0.00583715)))); }
float F4CutFloor(int2 c) { c = clamp(c, 0, 63); uint i = (uint)c.y * 64u + (uint)c.x; return (float)((f4cut_floors[i >> 3][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 0xffffu) - 32768.0; }
// People: of somebody on a floor that stays nothing goes, however low the walls round them are cut. Where the map has only the floor over his (nobody can stand at his height there) and that one is cut away, they go with it: slices of them hung over his floor
float F4CutPeople(float level, float2 at) { const float on = F4CutFloor((int2)floor(at)) + f4cut_map.y; return on > max(level + 24.0, 128.0) ? level : max(level, on + 200.0); }
static bool f4cut_rim = false;   // the pixel is less than 24 units under the height its place is cut at: the back of a wall seen there is the wall's own inside, and drawn as its solid top (the second set of g-buffer shaders, devtools\shaders\cut.py)
static bool f4cut_room = false;  // the pixel is in a room outdoors whose roof is cut away
static uint f4cut_kind = 0u;     // sections: the pixel is in a house that is nothing but a shell: 1 the backs of its walls are black, 2 what lies flat in it as well, 3 everything. The house looks solid where it is cut
static float f4cut_dark = 0.0;   // ... up to this height
static float3 f4cut_at = 0.0;
static bool f4cut_flat = false; // the surface lies about level
static float f4cut_share = 1.0;  // how much of the light for opened rooms the place gets
#ifdef F4BACK
static float f4cut_plain = 0.0;  // the back of something that stays, outdoors, flag 32768: a plain wall instead of the dark. Not the solid top of what is cut (24 units), nor a low rest, nor what lies flat (a ceiling from above)
#endif
static float f4cut_end = 1e9;    // the height the place is cut at, units over his feet
static float2 f4cut_on = 0.0;    // the place on the maps, in cells of 64
static uint f4cut_cell = 65535u; // what the map of heights has at the place (F4CutSoft); 65535: nothing
static float3 f4cut_top = 0.0;   // the colour of a wall's inside: black, dark grey where the edge is soft
// Flag 64: houses are not cut along planes but thin out: in an egg round the player, in the picture (flag 128 not set), or by whole pieces. A cell is then: bit 0: a room the player is in; bits 1 to 4: 0 stays, and the backs of its walls are drawn, 1 as far as it is in an egg, 2 to 15 how much of it is gone; the rest: height / 8 + 1024.
// f4cut_hole: the eggs' middles and half widths. f4cut_over[0]: the noise's step of this frame, 1 / the camera's distance, height by width, the share of the radius over which the edge thins out; [1]: so far behind the middle they reach, the camera's height over the feet less that of what it is turned to, how far they are open, the light of a room he is in by that of the ground under a house
float F4CutEgg(float3 p)
{
    const float flat = max(length(f4cut_toEye.xy), 1e-3); const float2 to = f4cut_toEye.xy / flat; const float3 side = float3(to.y, -to.x, 0.0), up = float3(-f4cut_toEye.z * to, flat); float most = 0.0; const uint n = (uint)f4cut_toEye.w; const float3 eye = f4cut_toEye.xyz / f4cut_over[0].y + float3(0.0, 0.0, f4cut_over[1].y), v = p - eye; const float deep = min(-1.0, dot(v, f4cut_toEye.xyz));
    for (uint k = 0u; k < n; ++k) {
        const float r = f4cut_hole[k].w; if (dot(p - f4cut_hole[k].xyz, f4cut_toEye.xyz) < -f4cut_over[1].x || r < 1.0) continue; const float3 m = f4cut_hole[k].xyz - eye, d = v * (dot(m, f4cut_toEye.xyz) / deep) - m;   // where the line from the camera through the place passes the egg's middle
        const float2 q = float2(dot(d, side), dot(d, up) / f4cut_over[0].z) / r; most = max(most, saturate((1.0 - length(q)) / f4cut_over[0].w));
    }
    return most;
}
// Indoors, an odd height: the edge of a wall that follows a flight of stairs. Evened out with the odd cells beside it, but not over a step to another wall (inplan.h, At, does the same)
static float f4cut_edge = 24.0;   // so far under the cut the backs of walls are drawn as the wall's solid top: half as much on a slope, which runs past his legs
float F4CutSlope(float2 at, uint own)
{
    float2 f = at - 0.5; const int2 c = (int2)floor(f); f -= c; float h = 0.0;
    for (int k = 0; k < 4; ++k) {
        const int2 o = c + int2(k & 1, k >> 1); float e = (float)own;
        if (all(o >= 0) && all(o < 128)) { const uint i = (uint)o.y * 128u + (uint)o.x, v = (f4cut_heights[i >> 3][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 0xffffu; if ((v & 1u) != 0u && abs((float)v - e) < 44.0) e = (float)v; }
        h += e * ((k & 1) != 0 ? f.x : 1.0 - f.x) * ((k >> 1) != 0 ? f.y : 1.0 - f.y);
    }
    return h - 32768.0;
}
float F4CutLightAt(int2 c) { c = clamp(c, 0, 63); const uint i = (uint)c.y * 64u + (uint)c.x; return (float)((f4cut_floors[i >> 3][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 15u) / 15.0; }
float F4CutLight(float2 at) { float2 f = at - 0.5; const int2 c = (int2)floor(f); f -= c; return lerp(lerp(F4CutLightAt(c), F4CutLightAt(c + int2(1, 0)), f.x), lerp(F4CutLightAt(c + int2(0, 1)), F4CutLightAt(c + int2(1, 1)), f.x), f.y); }   // the lowest four bits of the floors, evened out
float F4CutGlow(float3 glow, float less) { return (f4cut_flags & 8u) == 0u && max(glow.x, max(glow.y, glow.z)) > 0.25 ? less : 0.0; }   // so much lower goes what shines by itself and every effect: the bright sheets behind windows reach over the wall before them. Not people and what they hold: a flash at the muzzle stays as high as the gun
bool F4CutSoft(float2 pixel, float3 glow, float3 p, float2 at)
{
    const int2 c = (int2)floor(at * 2.0); float level = 60.0, share = 0.0; f4cut_top = 0.05; uint v = 0u;
    if (all(c >= 0) && all(c < 128)) {
        const uint i = (uint)c.y * 128u + (uint)c.x; v = (f4cut_heights[i >> 3][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 0xffffu; f4cut_cell = v; if (v == 65535u) return false; const uint f = (v >> 1) & 15u;
        if (f == 0u) { f4cut_rim = f4cut_toEye.w > 0.5 && F4CutEgg(p) <= 0.0; return false; }
        level = (float)((int)(v >> 5) - 1024) * 8.0 + f4cut_map.y; share = f == 1u ? F4CutEgg(p) : (float)(f - 1u) / 14.0;
    } else if (dot(p.xy, f4cut_toEye.xy) > 0.0) share = (f4cut_flags & 128u) == 0u ? F4CutEgg(p) : f4cut_over[1].z;   // nothing is known of the houses out there: whole pieces go, all of them
    if (share <= 0.0) return false; f4cut_share = share * ((v & 1u) != 0u ? f4cut_over[1].w : F4CutLight(at)); f4cut_room = f4cut_share > 0.0; share = 1.0 - (1.0 - share) * (1.0 - share);   // (what is bright still shows when little of it is left)
#ifdef F4LAND
    return false;   // the ground itself always stays: a cut below it would be a hole
#else
    if ((f4cut_flags & 8u) != 0u) level = F4CutPeople(level, at);
    if (f4cut_flat && p.z < level + 160.0 && (f4cut_flags & 8u) == 0u) { const int2 g = clamp((int2)floor(at), 0, 63); const uint i = (uint)g.y * 64u + (uint)g.x; if (((f4cut_floors[i >> 3][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 16u) != 0u) return false; }   // the ground of an empty house
    if (p.z > level - F4CutGlow(glow, 44.0)) return share > 0.01 + 0.98 * frac(F4CutNoise(pixel) + f4cut_over[0].x);
    f4cut_rim = share > 0.5 && p.z > level - 24.0 && p.z > f4cut_floor + 8.0; return false;
#endif
}
#ifdef F4OBJ
float F4CutWalls(float2 p)
{
    float high = 0.0; for (uint k = 0u; k < min(f4cut_walls.x, 8u); ++k) { const float4 a = f4cut_wall[2u * k], b = f4cut_wall[2u * k + 1u]; const float d = a.z - dot(p, a.xy), s = p.y * a.x - p.x * a.y; if (d >= 0.0 && d <= a.w && s >= b.x && s <= b.y) high = max(high, b.z); }
    return high;
}
// How high an object whose walls are judged one by one (state bit 14: its upper 16 bits are the number of its header) stands at a place: the highest of the walls it lies in; else as high as its rest or, if that counts for it, the valley before him.
// Heights over the maps' own zero. Word for word wallrows::Look, and tested against it (rhi\classic\objid\rows_test.cpp)
float F4CutLine(float2 p, uint head)
{
    const uint4 a = f4cut_line[min(head, 159u)]; float wall = -1e30, other = asfloat(a.y);
    if (a.w != 0u) { const uint4 v = f4cut_line[160], w = f4cut_line[161]; const float2 n = asfloat(v.xy); const float across = dot(n, p) - asfloat(v.z), along = n.x * p.y - n.y * p.x; other = max(other, min(max(asfloat(w.z), asfloat(w.w) + asfloat(w.y) * (along - asfloat(w.x))) + max(0.0, abs(across) - asfloat(v.w)), asfloat(a.w)) - asfloat(a.z)); }
    uint r = a.x & 0xffffu; const uint many = min(a.x >> 16, 32u);
    [loop] for (uint k = 0u; k < many; ++k)
    {
        const uint4 v = f4cut_line[r], w = f4cut_line[r + 1u]; const bool whole = (w.z & 256u) != 0u; const float2 n = asfloat(v.xy); const float last = (float)(w.z & 255u), each = asfloat(w.y), across = dot(n, p) - asfloat(v.z), u = (n.x * p.y - n.y * p.x - asfloat(w.x)) * each;
        if (abs(across) <= asfloat(v.w) && u >= -2.0 * each && u <= last + 2.0 * each)
        {
            if (whole) return 1e6;   // (those come first)
            else { const float e = clamp(u, 0.0, last); const uint i = (uint)min(e, last - 1.0), j = i + 1u; const float g = (float)((f4cut_line[r + 2u + (i >> 3)][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 0xffffu) - 32768.0, h = (float)((f4cut_line[r + 2u + (j >> 3)][(j >> 1) & 3u] >> ((j & 1u) * 16u)) & 0xffffu) - 32768.0; wall = max(wall, lerp(g, h, e - (float)i)); }
        }
        r += whole ? 2u : 4u;
    }
    return wall > -1e29 ? wall : other;
}
// How high a thing with bit 10 stands at a place, over the maps' own zero: its rest, and what stays behind him. That stays also of a house whose walls are judged one by one: they only add to it
float F4CutStands(float2 p, uint state)
{
    const float rise = (state & 2048u) != 0u ? max(clamp(dot(p, f4cut_lean.xy) + f4cut_lean.z, 0.0, f4cut_lean.w), (state & 8192u) != 0u ? F4CutWalls(p) : 0.0) : 0.0; if ((state & 16384u) == 0u) return (float)(state >> 16) - 32768.0 + rise;
    const float wall = F4CutLine(p, state >> 16); return rise > 0.0 ? max(wall, asfloat(f4cut_line[min(state >> 16, 159u)].y) + rise) : wall;
}
// A house he stands before is drawn up to the ground line of the wall nearest to him: under that line the picture is the one of the whole house. Word for word objplan::Below
float F4CutCrop(float2 p, uint first, uint n) { float h = 1e9; for (uint k = 0u; k < n; ++k) h = min(h, f4cut_crop[first + k].x * p.x + f4cut_crop[first + k].y * p.y + f4cut_crop[first + k].z); return h; }
bool F4CutBelow(float3 p) { const uint n = min(f4cut_walls.y, 4u), m = min(f4cut_walls.z, 4u); if (n == 0u) return false; float h = F4CutCrop(p.xy, 0u, n); if (m != 0u) h += (F4CutCrop(p.xy, 4u, m) - h) * f4cut_crop[0].w; return p.z <= h; }
bool F4CutObject(float2 pixel, float3 glow, float3 p, float2 at, uint state)
{
    const float gone = (float)(state & 255u) / 255.0, low = (state & 1024u) == 0u ? -1e9 : F4CutStands(p.xy, state) + f4cut_map.y - (max(glow.x, max(glow.y, glow.z)) > 0.25 ? 44.0 : 0.0);
    if (gone > 0.0 && p.z > low && 1.0 - (1.0 - gone) * (1.0 - gone) > 0.01 + 0.98 * frac(F4CutNoise(pixel) + f4cut_over[0].x)) return true;   // the same fade as F4CutSoft's
    if ((f4cut_flags & 64u) != 0u) F4CutSoft(pixel, glow, p, at);   // for the light of what is opened, and whether something round here goes: the map knows
#ifdef F4BACK
    if ((f4cut_flags & 32772u) == 32768u && !f4cut_flat) f4cut_plain = gone <= 0.0 ? 1.0 : p.z < low - 24.0 ? saturate((low - 90.0) / 60.0) : 0.0;
#endif
    f4cut_top = 0.05; f4cut_kind = 0u; f4cut_rim = gone > 0.0 ? gone > 0.5 && low > -1e8 && (p.z > low - 24.0 || (state & 512u) != 0u) && !(f4cut_flat && (f4cut_flags & 131076u) == 0u) : (state & 512u) != 0u || (f4cut_cell != 65535u && f4cut_toEye.w > 0.5 && !(f4cut_flat && p.z <= f4cut_floor + 8.0)); return false;   // (of what stays not the backs of what lies flat at or under his feet: the lamp boxes in the ceiling below would come through his floor as black bars; of what is cut outdoors none that lies flat: a house or a trailer that is one closed shell has no floor of its own, and its underside, seen from above through the opening, was a black sheet over the ground; with flag 131072 they are drawn, `classic objunder 1`)
}
#endif
// The ground a removed building stood on: bare earth, or nothing at all. It is drawn as a dark grey that keeps its grain, with a soft edge (the standard), or very dark, as the inside of a cut wall is (`classic objdark 1`).
static float f4cut_shade = 0.0;   // above 0 with flag 1024 (the standard, `classic objdark 2`): a grey that keeps the grain of the ground, with a light of its own (F4Fill)
static bool f4cut_bare = false;   // it is the building's own place (the highest bit of a cell), not the edge of the ground under a pavement beside it
uint F4CutUnderAt(int2 c) { if (any(c < 0) || any(c > 63)) return 0u; const uint i = (uint)c.y * 64u + (uint)c.x; return (f4cut_under[i >> 4][(i >> 2) & 3u] >> ((i & 3u) * 8u)) & 0xffu; }
float F4CutUnder(float3 p)
{
    if ((f4cut_flags & 520u) != 512u) return 0.0; float2 f = (p.xy + f4cut_ground.yz) * f4cut_ground.x - 0.5; const int2 c = (int2)floor(f); f -= c;
    const uint4 v = uint4(F4CutUnderAt(c), F4CutUnderAt(c + int2(1, 0)), F4CutUnderAt(c + int2(0, 1)), F4CutUnderAt(c + int2(1, 1))); f4cut_bare = any((v & 128u) != 0u); const float4 s = (float4)(v & 127u) / 255.0;
    return smoothstep(0.0, 1.0, lerp(lerp(s.x, s.y, f.x), lerp(s.z, s.w, f.x), f.y));
}
void F4Ground(inout float4 albedo, inout float4 surface, inout float4 glow)   // in the g-buffer, before F4Fill
{
#ifndef F4LAND
    if (!f4cut_flat || f4cut_at.z > max(f4cut_ground.w, 40.0)) return;
#endif
    f4cut_shade = F4CutUnder(f4cut_at);
#ifndef F4LAND
    if (f4cut_at.z > f4cut_ground.w && !f4cut_bare) f4cut_shade = 0.0;   // a floor beside the building's place, over the ground: it stays as it is
#endif
    if (f4cut_shade <= 0.0) return; albedo.xyz = lerp(albedo.xyz, (f4cut_flags & 1024u) != 0u ? 0.03 + 0.25 * dot(albedo.xyz, float3(0.3, 0.59, 0.11)) : 0.02, f4cut_shade); surface.xy *= 1.0 - f4cut_shade; glow.xyz *= 1.0 - f4cut_shade;
}
bool F4CutLit(float4 position, float3 glow)   // glow: the light the surface gives off by itself. The bright sheets behind the windows reach past the wall in front of them: they go a little lower
{
    if (f4cut_flags == 0u) return false;
    float4 h = mul(f4cut_toLocal, float4(position.xyz, 1.0)); float3 p = h.xyz / h.w;
    float thin = (f4cut_flags & 2u) != 0u ? 0.0 : f4cut_soft * (F4CutNoise(position.xy) - 0.5);
    float level = f4cut_level, low = f4cut_floor; const float2 turned = float2(p.x * f4cut_fill.w - p.y * f4cut_fill.z, dot(p.xy, f4cut_fill.zw)); float2 at = (turned + f4cut_map.zw) / f4cut_map.x; bool mapped = (f4cut_flags & 2u) != 0u;
    f4cut_at = p; { const float3 n = cross(ddx(p), ddy(p)); f4cut_flat = abs(n.z) > 0.72 * length(n); }
#if defined(F4OBJ) && !defined(F4LAND)
    if ((f4cut_flags & 256u) != 0u) { const uint state = F4OBJ_STATE;
        if ((state & 32768u) != 0u && F4CutBelow(p)) return false;   // (no backs, no dark top: nobody sees that it is cut)
        if ((state & 4352u) == 256u) return F4CutObject(position.xy, glow, p, at, state);
        const float gone = (state & 256u) != 0u ? (float)(state & 255u) / 255.0 : 0.0;   // bit 12, in true interiors: this thing goes for itself (all of it, or with bit 10 what is over its own height), and what stays of it obeys the map like everything else
        if (gone > 0.0 && ((state & 1024u) == 0u || p.z > (float)(state >> 16) - 32768.0 + f4cut_map.y) && 1.0 - (1.0 - gone) * (1.0 - gone) > 0.01 + 0.98 * F4CutNoise(position.xy)) return true; }
#endif
    if ((f4cut_flags & 64u) != 0u) return F4CutSoft(position.xy, glow, p, at);
    if (mapped) {
        const int2 c = (int2)floor(at * 2.0); const float flat = max(length(f4cut_toEye.xy), 1e-3), rise = f4cut_toEye.z / flat, reach = f4cut_level; level = 1e9;
        const bool inside = all(c >= 0) && all(c < 128); uint v = 65535u; if (inside) { const uint i = (uint)c.y * 128u + (uint)c.x; v = (f4cut_heights[i >> 3][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 0xffffu; }
        if (!inside && (f4cut_flags & 4u) != 0u) return true;   // indoors nothing is left outside the maps
        if (!inside || ((f4cut_flags & 16u) != 0u && v == 65534u)) {   // outdoors what lies outside them, or where nothing is known of the houses, stays, but for what reaches over the line of sight to the player's surroundings. What is beside those stays whole
            const float2 to = f4cut_toEye.xy / flat; const float along = dot(p.xy, to);
            if (along > 0.0 && ((f4cut_flags & 16u) != 0u || abs(p.x * to.y - p.y * to.x) < reach)) { level = max(f4cut_soft > 0.0 ? along * rise - f4cut_soft : (along - reach) * rise, 60.0); if (f4cut_soft > 0.0) { f4cut_kind = 1u; f4cut_dark = level; } }
        } else if (v != 65535u) {
            if ((f4cut_flags & 16u) != 0u) {   // kinds: 0 a cut, 1 a room, 2 to 4 a cut through a shell, 5 to 7 a shell beside one, which stays whole
                const uint k = v & 7u; level = (float)(v & ~7u) - 32768.0 + f4cut_map.y; f4cut_room = k == 1u; if ((f4cut_flags & 32u) != 0u && k < 5u) level += (frac(at.y * 2.0) - 0.5) * 32.0 * rise;
                if (k > 1u) { f4cut_kind = k > 4u ? k - 4u : k - 1u; f4cut_dark = level; if (k > 4u) level = 1e9; }
            } else if ((v & 1u) != 0u && (f4cut_flags & 4u) != 0u) { level = F4CutSlope(at * 2.0, v) + f4cut_map.y; f4cut_edge = 12.0; }
            else { f4cut_room = (v & 1u) != 0u; level = (float)v - 32768.0 + f4cut_map.y; }
            if ((f4cut_flags & 8u) != 0u) { level = F4CutPeople(level, at); f4cut_kind = 0u; }
        }
        if ((f4cut_flags & 16u) != 0u && f4cut_kind < 4u && level < 1e8 && abs(turned.x - f4cut_over[0].z) > f4cut_over[0].x * (1.0 - turned.y * f4cut_over[0].y)) { level = 1e9; f4cut_kind = 0u; f4cut_room = false; }   // the sides of the cut run towards the camera: nobody sees into them, and what is beside stays whole
    }
    if (p.z > level + thin - F4CutGlow(glow, level < 120.0 ? 150.0 : 44.0)) return true;
    f4cut_end = level; f4cut_on = at;
    f4cut_rim = (level < 1e8 && p.z > level - f4cut_edge && p.z > low + 8.0) || (f4cut_kind > 0u && p.z < f4cut_dark);
    uint n = (uint)f4cut_toEye.w;
    for (uint k = 0u; k < n; ++k) {
        float3 d = p - f4cut_hole[k].xyz; float t = dot(d, f4cut_toEye.xyz), r = f4cut_hole[k].w;
        if (t > r * 0.3 && length(d - t * f4cut_toEye.xyz) < r + thin) {
            if (mapped) { float2 f = at - 0.5; int2 c = (int2)floor(f); f -= c; low = lerp(lerp(F4CutFloor(c), F4CutFloor(c + int2(1, 0)), f.x), lerp(F4CutFloor(c + int2(0, 1)), F4CutFloor(c + int2(1, 1)), f.x), f.y) + f4cut_map.y + f4cut_over[k >> 2][k & 3u]; }
            if (p.z > low) return true;
        }
    }
    return false;
}
// Inside an empty shell that is cut open: black, as the solid rest of the house. Kind 2 only what lies flat (ground, slabs): a wall there may be the outside of the house.
bool F4Hidden() { return f4cut_kind == 3u && f4cut_at.z < f4cut_dark; }
bool F4Dark()
{
    if (f4cut_kind < 2u || f4cut_at.z >= f4cut_dark) return false; const float3 n = cross(ddx(f4cut_at), ddy(f4cut_at)); return f4cut_kind == 3u || abs(n.z) > 0.7 * length(n);
}
// In the g-buffer: colour times that light, more where the surface faces the camera, which looks down as the open sky does.
void F4Fill(float2 normal, float4 albedo, inout float4 glow)
{
    if (f4cut_flags == 0u) return;
    // Bare ground where a building has been taken away, and nothing else of the picture: without it that ground, in the shadow the building still throws, is a black pit in a sunny street. The map of the ground is its
    // place and its soft edge (0.485: as dark as it gets there, objplan.h, kDarkMost). No wall, floor, stair or thing gets any, and no room.
    float part = saturate(f4cut_shade / 0.485);
    if ((f4cut_flags & 65536u) != 0u) {   // for tests (tint.inl, `classic outline light 0.55 0.22`): rooms opened outdoors get it, walls and all, as it was
        if ((f4cut_flags & 2048u) != 0u) { const float3 p = f4cut_at; f4cut_share = F4CutLight((float2(p.x * f4cut_fill.w - p.y * f4cut_fill.z, dot(p.xy, f4cut_fill.zw)) + f4cut_map.zw) / f4cut_map.x); f4cut_room = f4cut_share > 0.0; }   // (by objects: evened out between the cells, whatever the map of heights has there; four reads)
        part = f4cut_room ? f4cut_share : 0.0; }
    const float k = f4cut_fill.x * part * (1.0 - f4cut_shade * ((f4cut_flags & 1024u) != 0u ? 0.5 : 1.0)) + ((f4cut_flags & 8u) != 0u ? f4cut_fill.y : 0.0); if (k <= 0.0) return;
    const float2 f = normal - 0.5; glow.xyz += saturate(albedo.xyz) * k * (0.45 + 0.55 * saturate(1.0 - 8.0 * dot(f, f)));
}
bool F4Cut(float4 position) { return F4CutLit(position, 0.0); }
#ifdef F4WATER
// The water shaders. Water he stands or swims in is no ceiling: it is always drawn, whatever its place is cut at. Up to about his height over his feet it is as the game draws it; further over him, when he is
// under it, it is thin: so much of its look (tint, waves, glitter) over the picture under it. Every other water is cut as what holds it is: it goes with an upper floor, and stays in a lower room.
static float f4water_share = 1.0; static bool f4water_own = false;
bool F4CutWater(float4 position)
{
    if (f4cut_flags == 0u) return false;
    const float4 h = mul(f4cut_toLocal, float4(position.xyz, 1.0)); const float high = h.z / h.w; if (f4cut_water.y <= 0.0 || abs(high - f4cut_water.x) > 12.0) return F4CutLit(position, 0.0);
    f4water_own = true; f4water_share = lerp(1.0, f4cut_water.y, smoothstep(110.0, 190.0, high)); return false;
}
bool F4WaterVoid(float depth) { return f4water_own && (f4cut_flags & 4u) != 0u && depth > 0.999995; }   // indoors, over nothing at all (beside the rooms, or where all is cut away): no water either
#endif
#ifdef F4BACK
// The backs of what is cut (the second set of g-buffer shaders only). The walls of the game's rooms have one side. Where such a wall is seen from behind, the solid top (f4cut_rim) is a black strip that hangs in the
// air: under it there is nothing. In true interiors, by bits 12 to 14 of the flags (`classic cutback N`): 0 the strip everywhere, as it was; 1 only where something that faces the camera is drawn right before what is
// under the strip, as the near side of a hollow wall is; 2 a low rest black down to its floor, else nothing; 3 a low rest so, the others as 1; 4 as 3, but a low rest in its own colour, dark, and black only at its top.
// Whether something is before it is asked of the scene the rays go through: whole things, uncut, as they stood a frame ago; each hit has to be under the height its own place is cut at. No scene of the frame before (the first pictures after a load): no strip.
RaytracingAccelerationStructure f4cut_scene : register(t0, space1);
cbuffer F4CutSceneCb : register(b0, space1) { float4 f4cut_other[4]; float3 f4cut_from; uint f4cut_asks; };   // the block of fwd_rt.hlsli (zeros where there is no scene). asks, bit 7: it is filled for this; from: the player's feet in the scene
static float f4cut_own = 0.0;   // so much of its own colour the back of something has; 0: black
// The colour of a back: its own, dark (indoors); the dark of a wall's inside; or outdoors where a wall stays whole that has only one side: plaster, a little warm, lighter and darker as the other side's own texture is, so that it does not look dead
float3 F4BackColour(float3 own) { return f4cut_own > 0.0 ? own * f4cut_own : lerp(f4cut_top, float3(0.27, 0.25, 0.22) * (0.6 + min(1.2, 1.6 * dot(own, float3(0.3, 0.59, 0.11)))), f4cut_plain); }
bool F4CutDrawn(float3 p)
{
    const float2 c_ = (float2(p.x * f4cut_fill.w - p.y * f4cut_fill.z, dot(p.xy, f4cut_fill.zw)) + f4cut_map.zw) / f4cut_map.x * 2.0; const int2 c = (int2)floor(c_); if (any(c < 0) || any(c > 127)) return false;
    const uint i = (uint)c.y * 128u + (uint)c.x, v = (f4cut_heights[i >> 3][(i >> 1) & 3u] >> ((i & 1u) * 16u)) & 0xffffu; return v == 65535u || p.z <= ((v & 1u) != 0u ? F4CutSlope(c_, v) : (float)v - 32768.0) + f4cut_map.y;
}
bool F4CutBack()
{
    const uint way = (f4cut_flags >> 12) & 7u; if (way == 0u || (f4cut_flags & 78u) != 6u || f4cut_end > 1e8) return f4cut_rim;
    const float ground = F4CutFloor((int2)floor(f4cut_on)) + f4cut_map.y, rest = f4cut_end - ground;
    if (way > 1u && rest > 0.0 && rest < 72.0) { if (way == 4u && f4cut_at.z < f4cut_end - 6.0) f4cut_own = 0.35; return f4cut_at.z > ground - 4.0; }
    if (way == 2u || !f4cut_rim || (f4cut_asks & 128u) == 0u) return false;
    RayDesc r; r.Origin = float3(f4cut_at.xy, f4cut_end - f4cut_edge - 4.0); r.Direction = f4cut_toEye.xyz; r.TMin = 0.5; r.TMax = min(64.0, (f4cut_edge + 4.0) / max(f4cut_toEye.z, 0.05)); const float3 from = r.Origin; r.Origin += f4cut_from;
    RayQuery<RAY_FLAG_CULL_FRONT_FACING_TRIANGLES | RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q; q.TraceRayInline(f4cut_scene, RAY_FLAG_NONE, 0x01, r);   // (what faces the camera is met from behind)
    while (q.Proceed()) if (F4CutDrawn(from + r.Direction * q.CandidateTriangleRayT())) return true;
    return false;
}
#endif
#endif
