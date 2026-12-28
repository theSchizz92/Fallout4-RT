// The pixel shader of depth-only draws while something is cut open: it writes nothing and drops what is cut. Built twice: with F4CUT_MAPONLY for a package whose shaders know no objects.
#include "cut.hlsli"
void main(float4 position : SV_Position) { if (F4Cut(position)) discard; }
