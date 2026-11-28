// Brothers in Arms: Road to Hill 30 — plane-deviation depth edge mask for SMAA predication.
// Reads hardware D24/D32 device depth (0 = near, 1 = far) and outputs unitless edge-ness in [0, 1].

Texture2D<float> depth : register(t0);
RWTexture2D<float> uav : register(u0);

cbuffer PredCB : register(b0)
{
   float tolerance;
   float3 padding;
}

float LinearizeRoughDepth(float d)
{
   // Approximate view-space inverse depth for standard D3D9 perspective (near ~ 1, far ~ 65536).
   return 1.0 / max(1.0 - saturate(d), 1e-4);
}

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID)
{
   uint2 size;
   uav.GetDimensions(size.x, size.y);
   if (any(id.xy >= size))
      return;

   const int2 maxCoord = int2(size) - 1;
   const int2 p = int2(id.xy);
   const float c = LinearizeRoughDepth(depth.Load(int3(p, 0)));
   const float l = LinearizeRoughDepth(depth.Load(int3(clamp(p - int2(1, 0), int2(0, 0), maxCoord), 0)));
   const float r = LinearizeRoughDepth(depth.Load(int3(clamp(p + int2(1, 0), int2(0, 0), maxCoord), 0)));
   const float t = LinearizeRoughDepth(depth.Load(int3(clamp(p - int2(0, 1), int2(0, 0), maxCoord), 0)));
   const float b = LinearizeRoughDepth(depth.Load(int3(clamp(p + int2(0, 1), int2(0, 0), maxCoord), 0)));

   // Second-derivative (tangent-plane) deviation catches silhouettes without firing on sloped ground/walls.
   const float dx = abs(l + r - 2.0 * c);
   const float dy = abs(t + b - 2.0 * c);
   const float dev = max(dx, dy);
   const float denom = max(c * tolerance, 1e-4);
   uav[id.xy] = saturate(dev / denom);
}
