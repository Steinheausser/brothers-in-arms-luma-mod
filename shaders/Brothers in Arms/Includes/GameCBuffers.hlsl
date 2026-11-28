#ifndef LUMA_GAME_CB_STRUCTS
#define LUMA_GAME_CB_STRUCTS

#ifdef __cplusplus
#include "../../../Source/Core/includes/shader_types.h"
#endif

namespace CB
{
struct LumaGameSettings
{
   float Exposure;          // 1.0 = vanilla
   float Contrast;          // 1.0 = vanilla (HDR path)
   float Saturation;        // 1.0 = vanilla (HDR path)
   float HDRBoost;          // 0.0..1.0 AutoHDR / highlight expansion strength
   float HDRShoulderPow;    // 1.5..4.0 highlight rolloff shoulder exponent
   float BloomIntensity;    // 0.0..2.0 Luma pyramidal HDR bloom strength
   float BloomThreshold;    // 0.2..2.0 Luma bloom bright-pass knee
   float LumaBloomEnable;   // 0/1 toggle for Luma pyramidal HDR bloom
   float Dithering;         // 0/1 animated triangular anti-banding dither
};

struct LumaGameData
{
   float Dummy;
};
} // namespace CB

#endif // LUMA_GAME_CB_STRUCTS
