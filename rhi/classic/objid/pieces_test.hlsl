// The shaders of pieces_test.cpp: what stands for the game's own (built at run time as shader model 5, "OLD") and what a package has in their place. Every triangle has a cell of 16 x 16 pixels of its own.
struct V { float4 pos : SV_Position; nointerpolation uint id : TEXCOORD0; };
float4 Place(float2 cell, uint corner) { const float2 p = (cell + float2(corner == 1u ? 1.0 : 0.0, corner == 2u ? 1.0 : 0.0)) * 16.0; return float4(p.x / 512.0 - 1.0, 1.0 - p.y / 384.0, 0.5, 1.0); }
#ifdef BONES   // as people, flags and machines come: what has bones and stays is left to the map
#define ID BLENDINDICES0
#else
#define ID TEXCOORD0
#endif
V VSIndexed(float3 cell : POSITION, uint id : ID) { V o; o.pos = Place(cell.xy, (uint)cell.z); o.id = id; return o; }
// As the game's vertex shaders for merge-instanced meshes: nothing but SV_VertexID comes in
cbuffer Geom : register(b2) { float4 rows[12]; };   // [0].x: the mesh's first cell; [8]: bytes a vertex, triangles a block, first index, 0; [11].xy: 1
ByteAddressBuffer Vertices : register(t4); ByteAddressBuffer Indices : register(t6); ByteAddressBuffer Lookup : register(t7); struct Shape { uint w[20]; }; StructuredBuffer<Shape> Shapes : register(t8);
uint Half(ByteAddressBuffer b, uint i) { const uint w = b.Load((i & ~1u) * 2u); return (i & 1u) != 0u ? w >> 16 : w & 0xffffu; }
V VSPulled(uint vertex : SV_VertexID)
{
    const uint i = vertex + asuint(rows[8].z), shape = Half(Lookup, i / (3u * asuint(rows[8].y))), v = Half(Indices, i) * asuint(rows[8].x); const uint2 at = Vertices.Load2(v); const uint corner = Vertices.Load(v + 8u);
    const uint n = asuint(rows[0].x) + at.x + Shapes[shape].w[3]; V o; o.pos = Place(float2(n % 64u, n / 64u) * rows[11].xy, corner); o.id = n + 1u; return o;
}
#ifdef OLD
uint PSColour(V i) : SV_Target { return i.id; }
uint PSLight(V i) : SV_Target { return i.id + 1u; }
#else
#include "../cut.hlsli"
#ifdef GLOW   // as every effect: things go 44 units lower, what people hold does not
#define SHINES 1.0
#else
#define SHINES 0.0
#endif
uint PSColour(V i) : SV_Target { if (F4CutLit(i.pos, SHINES)) discard; return i.id | (f4cut_rim ? 1u << 24 : 0u) | (uint)(F4CutUnder(f4cut_at) * 63.0 + 0.5) << 25; }
#endif
