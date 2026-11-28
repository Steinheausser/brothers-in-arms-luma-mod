// Brothers in Arms: Road to Hill 30 — Pre-HUD Scene Bloom Composite & Linear->sRGB Re-encode.
// Keeps the game's internal R8G8B8A8_UNORM scene target 100% D3D9-clamped while HDR expansion runs in
// Luma_DisplayComposition directly on the 16-bit FP16 scRGB swapchain (eliminating ps_1_1 / oFog black-fog bugs).
#include "Includes/Common.hlsl"

cbuffer GradeModeCB : register(b0)
{
   float input_is_linear;
   float3 pad_grade;
};

Texture2D<float4> sceneTex : register(t0); // Scene color (sRGB gamma if SMAA/raw, linear FP16 if SR output)
Texture2D<float4> bloomTex : register(t1); // Optional Luma HDR pyramidal bloom (linear FP16)
SamplerState BiALinearSampler : register(s0);

float4 main(float4 pos : SV_Position) : SV_Target0
{
   uint w, h;
   sceneTex.GetDimensions(w, h);
   const float2 uv = pos.xy / float2(max(w, 1u), max(h, 1u));

   float4 sampled = sceneTex.Load(int3(pos.xy, 0));
   float3 safeRGB = all(isfinite(sampled.rgb)) ? max(sampled.rgb, 0.0) : float3(0.0, 0.0, 0.0);
   float3 linearColor = (input_is_linear > 0.5) ? safeRGB : gamma_sRGB_to_linear(safeRGB, GCT_POSITIVE);

   const CB::LumaGameSettings gs = LumaSettings.GameSettings;

   // Optional subtle Luma pyramidal bloom blended cleanly in linear light before re-encoding.
   if (gs.LumaBloomEnable > 0.5 && gs.BloomIntensity > 0.0)
   {
      float3 bloom = bloomTex.SampleLevel(BiALinearSampler, uv, 0).rgb;
      bloom = all(isfinite(bloom)) ? max(bloom, 0.0) : float3(0.0, 0.0, 0.0);
      linearColor += bloom * (gs.BloomIntensity * 0.20);
   }

   float3 outGamma = linear_to_sRGB_gamma(saturate(linearColor), GCT_SATURATE);
   return float4(outGamma, sampled.a);
}
