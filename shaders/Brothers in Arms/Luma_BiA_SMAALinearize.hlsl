// Brothers in Arms: Road to Hill 30 — gamma 2.2/sRGB snapshot -> linear light (clamping any negative values).
#include "../Includes/Color.hlsl"

Texture2D<float4> encoded : register(t0);
RWTexture2D<float4> linear_out : register(u0);

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID)
{
   uint2 size;
   linear_out.GetDimensions(size.x, size.y);
   if (any(id.xy >= size))
      return;
   const float4 c = encoded.Load(int3(id.xy, 0));
   const float3 safeRGB = all(isfinite(c.rgb)) ? max(c.rgb, 0.0) : float3(0.0, 0.0, 0.0);
   linear_out[id.xy] = float4(gamma_sRGB_to_linear(safeRGB, GCT_POSITIVE), c.a);
}
