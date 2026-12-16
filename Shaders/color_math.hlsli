// sRGB transfer functions and the ACES fitted tone curve for the tone map.
// The numbers must stay identical to Graphics/color_math.h; both sides are
// locked by Game/tests/test_color_math.cpp.
//
// Matrices are applied matrix-on-the-left: mul(matrix, vector) is a row dot
// product. Do not copy the vector-on-the-left form used by
// Shaders/shader_vertex_3d.hlsl, which would transpose the matrix.

#ifndef TRIGGERON_COLOR_MATH_HLSLI
#define TRIGGERON_COLOR_MATH_HLSLI

// Stephen Hill's fitted ACES RRT + ODT ("aces_fitted").
static const float3x3 ACESInputMat = float3x3(
    0.59719,  0.35458,  0.04823,
    0.07600,  0.90834,  0.01566,
    0.02840,  0.13383,  0.83777);

static const float3x3 ACESOutputMat = float3x3(
     1.60475, -0.53108, -0.07367,
    -0.10208,  1.10813, -0.00605,
    -0.00327, -0.07276,  1.07602);

// sRGB transfer function (IEC 61966-2-1), same curve as the C++ side. max()
// keeps pow() out of NaN on negative inputs; step(c, knee) is 1 when c <= knee,
// so lerp(hi, lo, ...) selects the linear segment at equality, matching the
// C++ <= branches in Graphics/color_math.h.
float3 SrgbToLinear(float3 c)
{
    const float3 lo = c / 12.92;
    const float3 hi = pow((max(c, 0.0) + 0.055) / 1.055, 2.4);
    return lerp(hi, lo, step(c, 0.04045));
}

float3 LinearToSrgb(float3 c)
{
    const float3 lo = c * 12.92;
    const float3 hi = 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
    return lerp(hi, lo, step(c, 0.0031308));
}

// Stephen Hill's fitted ACES RRT + ODT (see the matrices above).
float RRTAndODTFit(float v)
{
    return (v * (v + 0.0245786) - 0.000090537)
         / (v * (0.983729 * v + 0.4329510) + 0.238081);
}

float3 AcesFitted(float3 c)
{
    float3 v = mul(ACESInputMat, c);
    v = float3(RRTAndODTFit(v.r), RRTAndODTFit(v.g), RRTAndODTFit(v.b));
    v = mul(ACESOutputMat, v);
    return saturate(v);
}

#endif // TRIGGERON_COLOR_MATH_HLSLI
