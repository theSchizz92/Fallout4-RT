// backs_test.cpp: a wall seen from behind, through cut.hlsli as it is. What comes out: 1 cut away, 2 not drawn, 3 black, 4 its own colour, dark.
#define F4BACK 1
#include "../cut.hlsli"
float4 VSMain(uint i : SV_VertexID) : SV_Position { return float4(i == 1u ? 3.0 : -1.0, i == 2u ? -3.0 : 1.0, 0.5, 1.0); }
float4 PSMain(float4 at : SV_Position) : SV_Target
{
    const uint r = F4CutLit(at, 0.0) ? 1u : !F4CutBack() ? 2u : f4cut_own > 0.0 ? 4u : 3u; return float4((float)r / 255.0, 0.0, 0.0, 1.0);
}
