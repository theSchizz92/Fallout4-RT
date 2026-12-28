// The shaders of objid_test.cpp: does a pixel know its triangle, and what does that cost.
cbuffer Frame : register(b0) { row_major float4x4 f_viewProj; };
cbuffer Draw : register(b1) { float4 d_place; float4 d_turn; };   // xyz, scale; cos, sin, how far apart instances stand
struct VIn { float3 at : POSITION; float3 normal : NORMAL; float number : NUMBER; };
struct VOut { float4 at : SV_Position; float3 normal : NORMAL; float3 world : WORLD; nointerpolation float number : NUMBER; };
VOut VSMain(VIn v, uint instance : SV_InstanceID)
{
    VOut o; float3 p = v.at * d_place.w; p = float3(p.x * d_turn.x - p.y * d_turn.y, p.x * d_turn.y + p.y * d_turn.x, p.z) + d_place.xyz; p.x += instance * d_turn.z;
    o.world = p; o.at = mul(float4(p, 1), f_viewProj); o.normal = float3(v.normal.x * d_turn.x - v.normal.y * d_turn.y, v.normal.x * d_turn.y + v.normal.y * d_turn.x, v.normal.z); o.number = v.number; return o;
}
// 1. the number itself, beside the one that was written into the vertices
uint2 PSNumber(VOut i, uint number : SV_PrimitiveID) : SV_Target { return uint2(number + 1, (uint)(i.number + 0.5) + 1); }
struct HConst { float edge[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };
HConst HSConst(InputPatch<VOut, 3> p) { HConst c; c.edge[0] = c.edge[1] = c.edge[2] = 5; c.inside = 4; return c; }
[domain("tri")][partitioning("integer")][outputtopology("triangle_cw")][outputcontrolpoints(3)][patchconstantfunc("HSConst")]
VOut HSMain(InputPatch<VOut, 3> p, uint i : SV_OutputControlPointID) { return p[i]; }
[domain("tri")] VOut DSMain(HConst c, float3 b : SV_DomainLocation, const OutputPatch<VOut, 3> p)
{
    VOut o; o.at = p[0].at * b.x + p[1].at * b.y + p[2].at * b.z; o.normal = p[0].normal; o.world = p[0].world; o.number = p[0].number; return o;
}
// 2. the cost: a g-buffer like the game's (five targets), with the cut's test before it. COST 1: no test, 2: as it was (the map alone), 3: the object by the triangle's number, 4: by the piece that is drawn
#ifdef COST
Texture2D<float4> t_noise : register(t0); SamplerState s_wrap : register(s0);
#if COST == 2
#define F4CUT_MAPONLY 1
#elif COST == 3   // the way not taken: the triangle's own number, and a look into two buffers
ByteAddressBuffer f4obj_numbers : register(t2, space1);   // the object of each triangle, 16 bits each
ByteAddressBuffer f4obj_states : register(t3, space1);    // by object number
cbuffer F4ObjCb : register(b3, space1) { uint f4obj_word; };   // 0: nothing is known; bit 31: all of it is the object in the low 16 bits; else 1 + the place of its first triangle's number
static uint f4obj_triangle = 0u;
uint F4ObjState()
{
    if (f4obj_word == 0u) return 0u; uint n = f4obj_word & 0xffffu;
    if ((f4obj_word & 0x80000000u) == 0u) { const uint at = f4obj_word - 1u + f4obj_triangle; n = (f4obj_numbers.Load((at >> 1) << 2) >> ((at & 1u) << 4)) & 0xffffu; }
    return f4obj_states.Load(n << 2);
}
#define F4OBJ_STATE F4ObjState()
#endif
#if COST > 1
#include "../cut.hlsli"
#endif
#if COST == 3
#define NUMBER , uint number : SV_PrimitiveID
#define KNOW f4obj_triangle = number;
#else
#define NUMBER
#define KNOW
#endif
#if COST > 1
#define CUT(at) KNOW if (F4Cut(at)) discard;
#else
#define CUT(at)
#endif
struct G { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; float2 d : SV_Target3; float4 e : SV_Target4; };
G PSGbuffer(VOut i NUMBER)
{
    CUT(i.at) G o; const float2 uv = i.world.xy * 0.01 + i.world.z * 0.013; const float4 x = t_noise.Sample(s_wrap, uv), y = t_noise.Sample(s_wrap, uv * 2.1 + 0.3), z = t_noise.Sample(s_wrap, uv * 0.7 + 0.1);
    o.a = x; o.b = float4(normalize(i.normal + (y.xyz - 0.5) * 0.3) * 0.5 + 0.5, z.x); o.c = z; o.d = i.world.xy * 1e-4; o.e = x * y;
#if COST > 1
    F4Fill(o.b.xy, o.a, o.e); if (F4Dark()) o.a.xyz = 0.0;
#endif
    return o;
}
void PSDepth(float4 at : SV_Position NUMBER) { CUT(at) }
#endif
