// HDR scene to swap-chain back buffer tone map.
//
// Normal mode: HDR radiance -> exposure -> ACES fitted -> manual sRGB encode
// (the swap chain stays R8G8B8A8_UNORM, so the shader encodes). Passthrough
// (--tonemap passthrough) writes saturated scene values unchanged, with no
// exposure, ACES or sRGB encode, to verify that the HDR target/depth/copy
// pipeline carries the same numbers as the pre-HDR direct-to-back-buffer path.

#include "color_math.hlsli"

cbuffer TonemapParams : register(b0)
{
    float exposure;      // linear multiplier (1.0 = unchanged)
    uint  passthrough;   // non-zero: bypass exposure/ACES/sRGB encode
    float2 pad;          // keep the cbuffer 16-byte aligned
};

Texture2D<float4> hdrScene : register(t0);
SamplerState pointClamp : register(s0);

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET
{
    const float3 hdr = hdrScene.Sample(pointClamp, uv).rgb;

    if (passthrough != 0)
        return float4(saturate(hdr), 1.0);

    return float4(LinearToSrgb(AcesFitted(hdr * exposure)), 1.0);
}
