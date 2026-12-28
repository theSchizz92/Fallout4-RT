// World-space radiance cache: the further bounces of the indirect light where the screen cannot give them (check R10;
// design and results: docs\port\rt_bounces.md). Included by rt_gi.hlsl; Shade() there calls CacheBounce(). C++ side:
// rt_cache.h (rtp::RadianceCache, CacheCb). The pass that keeps the cache up to date is rt_cache.hlsl.
//
// What is stored. A hash table of cells; a cell is a cube of space (edge c_cell within c_levelDist of the camera,
// doubling with each doubling of the distance) together with one of six directions (the surface normal's largest
// axis). It holds ONE colour: the cosine-weighted mean of the radiance arriving at the surfaces in it that face that
// way, lights' direct light NOT included - the quantity the indirect pass itself puts out, at a point in the world
// instead of at a pixel. A hit then reflects  albedo x (its direct light, by shadow rays as before + the cell's colour).
//
// Leaks. A cell's cube may hold surface on both sides of a wall (the floor running under a partition). Every cell
// has an anchor - the point that made it - and a hit may use a cell only if a ray from the hit reaches the anchor
// (both lifted off their surfaces). A hit that cannot see the anchor is the first of the cell's second tenant (the
// same cube and direction, a key of its own, its own anchor); one that sees neither gets no answer. Only points that
// passed this test are offered to the cell as places to trace its light from, so no cell ever mixes two sides.
//
// The table (g_cache, 12 uints a cell, the header after the last cell):
//   0 key (0: free)   1 frame last asked for   2-4 anchor (cache space)   5 anchor normal
//   6 a point offered this frame (3 x 10 bits within the cube, bit 31: there is one)   7 its normal
//   8-10 the light (floats)   11 state: bits 0-11 0 being made, 1 no light yet, n + 1 after n updates; 12-15 level;
//                                16-27 frame last updated; 28-31 updates in a row without a hit that failed to see the anchor
//
// The anchor ray is the cache's main cost at a hit, so a cell that has gone 15 updates with every hit seeing its
// anchor is "open": seven hits in eight then use it unchecked. The eighth still looks, and the first that fails
// closes the cell at once. The price: a cell across a wall that has only ever been hit from one side is open when the
// first hits arrive from the other side (the camera walks round, a door shuts across it), and about seven of them use
// the wrong side's light before one looks and closes it - once a cell, for a frame. RC_CHECK_ALL removes that and
// the saving (bounce_test.inl measures both).
//
// Places. The cache can be told to answer in some places only (RC_ONLYAT, c_places: a map of 64 x 64 cells of the world seen from
// above; the classic view, outdoors: where something is overhead). A hit anywhere else is shaded as without the cache, and so
// are the hits of the cache's own rays: no cell is made there and the light of the open street stays what it is.
//
// Ray masks. Neither this file nor rt_cache.hlsl calls TraceRayInline: every ray (the anchor ray, the update's rays,
// their shadow rays) goes through rt_common.hlsli's functions, so it takes whatever masks those take. After the merge
// with main (player-body mask, bit 0x10, g_rtBody): the update never calls SurfaceAt, so its rays - from points in the
// world - keep the body in their mask; the anchor ray in the indirect passes has the pixel's g_rtBody, like the
// pixel's other rays. Any ray added here must go through those functions too (or take g_rtBody); bit 0x10 is not free.
#ifndef RT_CACHE_HLSLI
#define RT_CACHE_HLSLI

#define RT_FLAG_CACHE 0x800u   // RtCb.g_flags: Shade() takes further bounces from the cache (rtp::FLAG_CACHE; set by rtp::RadianceCache::Attach)

cbuffer CacheCb : register(b3)
{
    float3 c_origin;    float c_cell;        // scene space + origin = cache space (a space that does not move with the camera); the edge of a level-0 cell
    float  c_levelDist; uint  c_mask;  uint c_frame;   uint c_flags;     // cells within this distance of the camera are level 0; cells in the table - 1; the cache's frame counter; RC_*
    float  c_scale;     float c_jitter; uint c_history; uint c_budget;   // look control on what hits take from the cache (1: physical); share of a cell's edge by which a lookup is shifted at random; updates a cell's light is averaged over; rays the update pass may start a frame
    uint   c_evict;     uint  c_maxSamples; float c_spare; uint c_debug; // frames unasked-for after which a cell is freed; most rays a cell a frame; -; 1: the indirect pass shows the cache at the visible surface
    float4 c_near;      // RC_AROUND: xyz: the point (scene space) the cells' sizes go by, in place of the camera's
    float4 c_map;       // RC_ONLYAT: xy: the corner of the map's first cell (cache space), z: 1 / the edge of its cells
    uint4  c_places[32];   // RC_ONLYAT: a bit a cell, row by row
};
#define RC_RECURSE 1u   // the cache's own rays read the cache at their hits: every bounce. Without: the cache holds one bounce (two in all)
#define RC_ALWAYS  2u   // every hit takes its further bounces from the cache; without: only the hits the screen has no answer for
#define RC_NOVIS   4u   // (for comparison) no ray from the hit to the cell's anchor: cells leak across walls they straddle
#define RC_CHECK_ALL 8u // every hit sends the anchor ray, open cell or not
#define RC_ADD     16u  // the cell's light comes on top of the hit's share of the ambient (g_offscreenBounce) instead of in its place: F4RHI_GI_INDOORS
#define RC_AROUND    32u  // cells are the smallest round c_near, not round the camera (a camera far above the player: cells of 128 units would lie across walls)
#define RC_ONLYAT  64u  // answers only where c_places says
#define RC_WORDS   12u
#define RC_LEVELS  8u

RWStructuredBuffer<uint> g_cache : register(u8);

uint RcHash(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
uint RcOctEncode(float3 n)
{
    float2 e = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0) e = (1 - abs(e.yx)) * float2(e.x >= 0 ? 1 : -1, e.y >= 0 ? 1 : -1);
    uint2 q = uint2(saturate(e * 0.5 + 0.5) * 65535 + 0.5);
    return q.x | (q.y << 16);
}
uint RcFace(float3 n) { float3 a = abs(n); return a.x >= a.y && a.x >= a.z ? (n.x < 0 ? 1u : 0u) : a.y >= a.z ? (n.y < 0 ? 3u : 2u) : (n.z < 0 ? 5u : 4u); }
uint RcLevel(float3 at) { float d = length(at - ((c_flags & RC_AROUND) ? c_near.xyz : g_cameraPos)); return d <= c_levelDist ? 0u : min(uint(log2(d / c_levelDist)) + 1, RC_LEVELS - 1); }
float RcSize(uint level) { return c_cell * float(1u << level); }
// Is the cache asked at a surface at `at` facing n? (Half a cell in front of it: the outside of a wall belongs to the street.)
bool RcHere(float3 at, float3 n)
{
    if (!(c_flags & RC_ONLYAT)) return true;
    int2 c = int2(floor((at.xy + n.xy * 32 + c_origin.xy - c_map.xy) * c_map.z)); if (any(c < 0) || any(c > 63)) return false;
    uint i = uint(c.y * 64 + c.x); return ((c_places[i >> 7][(i >> 5) & 3] >> (i & 31)) & 1) != 0;
}
#define RC_COUNT(m) ((m) & 0xfffu)
#define RC_OPEN(m)  (((m) >> 28) == 15u)
float3 RcRgb(uint i) { return float3(asfloat(g_cache[i + 8]), asfloat(g_cache[i + 9]), asfloat(g_cache[i + 10])); }
void RcMark(uint i) { if (g_cache[i + 1] != c_frame) g_cache[i + 1] = c_frame; }

// Where a cell lives: the slot its probing starts at and the 32 bits that tell it from the others that start there.
// meta: level << 4 | face << 1 | tenant.
struct RcKey { uint slot; uint tag; };
RcKey RcKeyOf(int3 ic, uint meta)
{
    uint a = RcHash(uint(ic.x) + RcHash(uint(ic.y) + RcHash(uint(ic.z) + RcHash(meta))));
    uint b = RcHash(uint(ic.x) * 0x9e3779b1u ^ RcHash(uint(ic.y) * 0x85ebca77u ^ RcHash(uint(ic.z) * 0xc2b2ae3du ^ (meta * 0x27d4eb2fu + 0x165667b1u))));
    RcKey k; k.slot = a & c_mask; k.tag = b ? b : 1u; return k;
}
// The cell's first word in g_cache, or ~0. make: an absent cell is made (made = true for the caller that made it).
uint RcFind(RcKey k, bool make, out bool made)
{
    made = false; uint j;
    for (j = 0; j < 4; ++j) { uint i = ((k.slot + j) & c_mask) * RC_WORDS; if (g_cache[i] == k.tag) return i; }
    if (!make) return ~0u;
    for (j = 0; j < 4; ++j) {
        uint i = ((k.slot + j) & c_mask) * RC_WORDS; if (g_cache[i] != 0) continue;
        uint was; InterlockedCompareExchange(g_cache[i], 0u, k.tag, was);
        if (was == 0) { made = true; return i; }
        if (was == k.tag) return i;
    }
    return ~0u;   // (the four places are taken: no answer here until one of them is freed)
}
// Does a hit at `at` facing n see the cell's anchor?
bool RcVisible(float3 at, float3 n, uint i, uint rnd)
{
    if (c_flags & RC_NOVIS) return true;
    if (RC_OPEN(g_cache[i + 11]) && ((rnd >> 18) & 7) && !(c_flags & RC_CHECK_ALL)) return true;
    float3 a = float3(asfloat(g_cache[i + 2]), asfloat(g_cache[i + 3]), asfloat(g_cache[i + 4])) - c_origin;
    float3 o = at + n * g_rayBias, d = a + OctDecode(g_cache[i + 5]) * g_rayBias - o; float len = length(d);
    if (len < 0.25 * g_rayBias) return true;
    if (any(Visibility(o, d / len, 0, len) > 0)) return true;
    if (g_cache[i + 11] >> 28) InterlockedAnd(g_cache[i + 11], 0x0fffffffu);   // the cell holds two sides of something: every hit looks from now on
    return false;
}
// The cell's light for a hit at `at` (scene space) facing n; false when the cache has no answer there. Marks the
// cell as asked for (which is what keeps it updated), makes it when it does not exist.
bool CacheLight(float3 at, float3 n, uint rnd, out float3 e)
{
    e = 0;
    float3 q = at + c_origin; uint level = RcLevel(at), face = RcFace(n); float size = RcSize(level);
    int3 ic = int3(floor(q / size)); bool made; uint i;
    // a neighbouring cell now and then, so that cells do not show as squares in what is lit by them alone
    if (c_jitter > 0) {
        float3 t, b; Basis(n, t, b);
        float3 qj = q + (t * ((rnd & 0xffff) / 65536.0 - 0.5) + b * ((rnd >> 16) / 65536.0 - 0.5)) * (2 * c_jitter * size);
        int3 ij = int3(floor(qj / size));
        if (any(ij != ic)) {
            i = RcFind(RcKeyOf(ij, (level << 4) | (face << 1)), false, made);
            if (i != ~0u && RC_COUNT(g_cache[i + 11]) > 1 && RcVisible(at, n, i, rnd)) { RcMark(i); e = RcRgb(i); return true; }
        }
    }
    // the hit's own cell: its first tenant, or its second
    for (uint tenant = 0; tenant < 2; ++tenant) {
        i = RcFind(RcKeyOf(ic, (level << 4) | (face << 1) | tenant), true, made);
        if (i == ~0u) break;
        if (made) {
            g_cache[i + 2] = asuint(q.x); g_cache[i + 3] = asuint(q.y); g_cache[i + 4] = asuint(q.z); g_cache[i + 5] = RcOctEncode(n);
            g_cache[i + 6] = 0; g_cache[i + 1] = c_frame; g_cache[i + 11] = (level << 12) | 1u;   // (the state last: until then nobody reads the rest)
            break;
        }
        RcMark(i);
        if (RC_COUNT(g_cache[i + 11]) < 2) break;   // made a moment ago: no light yet
        if (!RcVisible(at, n, i, rnd)) continue;
        if (!(rnd & 0x30000u)) {   // offered as the place the cell's next rays start from (one hit in four offers; the last to write is taken)
            uint3 o = uint3(clamp((q - float3(ic) * size) * (1024.0 / size), 0, 1023));
            g_cache[i + 7] = RcOctEncode(n); g_cache[i + 6] = o.x | (o.y << 10) | (o.z << 20) | 0x80000000u;
        }
        e = RcRgb(i); return true;
    }
    // nothing there yet (a new cell; the camera moved and the level changed): the cell one level up, then one down
    for (uint k = 0; k < 2; ++k) {
        uint l2 = k ? level - 1 : level + 1; if (l2 >= RC_LEVELS) continue;
        i = RcFind(RcKeyOf(int3(floor(q / RcSize(l2))), (l2 << 4) | (face << 1)), false, made);
        if (i != ~0u && RC_COUNT(g_cache[i + 11]) > 1 && RcVisible(at, n, i, rnd)) { RcMark(i); e = RcRgb(i); return true; }
    }
    return false;
}
// What Shade() adds to a hit's direct light: the cell's light, or `otherwise` (what it used before there was a cache)
// where the cache has no answer.
float3 CacheBounce(uint2 px, uint k, float3 at, float3 n, float3 otherwise)
{
    float3 e;
#ifdef RT_CACHE_UPDATE
    if (!(c_flags & RC_RECURSE)) return 0;   // the cache holds one bounce
    return CacheLight(at, n, RcHash(px.x + RcHash(px.y + RcHash(k + 0x51ed27u))), e) ? e : otherwise;
#else
    return CacheLight(at, n, RcHash(px.x + RcHash(px.y + RcHash(k + 0x51ed27u))), e) ? e * c_scale : otherwise;
#endif
}
#endif
