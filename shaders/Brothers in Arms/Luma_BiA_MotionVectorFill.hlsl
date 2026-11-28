// Brothers in Arms: Road to Hill 30 — finalizes hardware depth, motion vectors, and FSR reactive masks for Luma-Upscaler.
#define MOTION_VECTOR_MARKER 65504.0

cbuffer MotionVectorFill : register(b0)
{
   float reactive_scale;
   float reactive_threshold;
   float reactive_enabled;
   float has_depth_srv;
};

Texture2D<float> depth_srv : register(t0);
Texture2D<float2> mask_input : register(t1);
RWTexture2D<float2> motion_vectors : register(u0);
RWTexture2D<float> device_depth : register(u1);
RWTexture2D<float> reactive : register(u2);
RWTexture2D<float> transparency : register(u3);

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID)
{
   uint2 size;
   motion_vectors.GetDimensions(size.x, size.y);
   if (any(id.xy >= size))
      return;

   if (reactive_enabled != 0.0)
   {
      const float2 mask = mask_input.Load(int3(id.xy, 0));
      const float reactivity = mask.x * reactive_scale;
      reactive[id.xy] = reactive_threshold > 0.0 ? (reactivity < reactive_threshold ? 0.0 : 0.9) : min(reactivity, 0.9);
      transparency[id.xy] = mask.y;
   }

   const float z = (has_depth_srv != 0.0) ? saturate(depth_srv.Load(int3(id.xy, 0))) : 0.5;
   device_depth[id.xy] = z;

   const float2 mv = motion_vectors[id.xy];
   if (!(mv.x < MOTION_VECTOR_MARKER) || !all(isfinite(mv)))
   {
      // Skybox / unpatched draws: zero velocity fallback (clean, no NaN/Inf contamination).
      motion_vectors[id.xy] = float2(0.0, 0.0);
   }
}
