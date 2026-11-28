// Brothers in Arms: Road to Hill 30 — SMAA ULTRA + optional hardware depth predication.

cbuffer SmaaMetricsCB : register(b1)
{
   float4 SmaaRtMetrics;
   float4 SmaaPredication;
}

#define SMAA_RT_METRICS SmaaRtMetrics
#define SMAA_PRESET_ULTRA
#define SMAA_PREDICATION       1
#define SMAA_PREDICATION_SCALE SmaaPredication.x
#define SMAA_PREDICATION_STRENGTH  0.5
#define SMAA_PREDICATION_THRESHOLD 0.5
#define SMAAGather(tex, coord)     tex.Gather(LinearSampler, coord, 0)

#include "../Includes/Color.hlsl"

#define SMAA_NEIGHBORHOOD_OUTPUT(color, position) color.rgb = linear_to_sRGB_gamma(saturate(color.rgb), GCT_SATURATE);

#include "../Includes/SMAA_Passes.hlsl"
