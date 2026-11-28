// Brothers in Arms: Road to Hill 30 — Luma multi-scale HDR pyramidal bloom.
#include "Includes/Common.hlsl"

float3 bia_bloom_threshold(float3 color)
{
   color = all(abs(color) <= FLT_MAX) ? max(color, 0.0) : 0.0;
   const float mch = max3(color);
   const float weight = saturate((mch - LumaSettings.GameSettings.BloomThreshold) * 0.75);
   return color * weight;
}

#define LUMA_BLOOM_THRESHOLD_FUNCTION(color) bia_bloom_threshold(color)

#include "../Includes/Bloom.hlsl"
