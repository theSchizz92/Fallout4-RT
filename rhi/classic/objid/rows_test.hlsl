// rows_test.cpp: how high a wall stands at a place, through cut.hlsli as it is (F4CutStands, F4CutLine: none its state), and whether a place is under the line of a house he stands before (F4CutBelow: head all ones, none its height)
#include "../cut.hlsli"
struct Ask { float2 at; uint head, none; };
StructuredBuffer<Ask> ask : register(t0); RWStructuredBuffer<float> say : register(u0);
[numthreads(64, 1, 1)] void Main(uint3 i : SV_DispatchThreadID) { const Ask a = ask[i.x]; say[i.x] = a.head == 0xffffffffu ? F4CutBelow(float3(a.at, asfloat(a.none))) ? 1.0 : 0.0 : F4CutStands(a.at, a.none); }
