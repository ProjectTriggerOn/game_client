// sRGB transfer functions and the ACES fitted tone curve, shared by the CPU
// colour conversion and the GPU tone map (Shaders/color_math.hlsli). Every
// function is inline so several .cpp files can include this header without
// LNK2005 duplicate definitions. The numbers must stay identical to the HLSL
// copy; both sides are locked by Game/tests/test_color_math.cpp.
#pragma once

#include <DirectXMath.h>
#include <cmath>

namespace ColorMath
{
// sRGB transfer function (IEC 61966-2-1).
inline float SrgbToLinear(float c)
{
	if (c <= 0.04045f)
		return c / 12.92f;
	return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float LinearToSrgb(float c)
{
	if (c <= 0.0031308f)
		return c * 12.92f;
	return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

inline DirectX::XMFLOAT3 SrgbToLinear(const DirectX::XMFLOAT3& c)
{
	return { SrgbToLinear(c.x), SrgbToLinear(c.y), SrgbToLinear(c.z) };
}

// Stephen Hill's fitted ACES RRT + ODT ("aces_fitted"). Matrices multiply a
// column vector (each output is one matrix row dotted with the input), which
// matches mul(matrix, vector) in Shaders/color_math.hlsli. The older vertex
// shaders use the vector-on-the-left form, which would transpose the matrix.
inline DirectX::XMFLOAT3 AcesFitted(const DirectX::XMFLOAT3& c)
{
	const float inR = 0.59719f * c.x + 0.35458f * c.y + 0.04823f * c.z;
	const float inG = 0.07600f * c.x + 0.90834f * c.y + 0.01566f * c.z;
	const float inB = 0.02840f * c.x + 0.13383f * c.y + 0.83777f * c.z;

	const auto fit = [](float v) {
		return (v * (v + 0.0245786f) - 0.000090537f)
		     / (v * (0.983729f * v + 0.4329510f) + 0.238081f);
	};
	const float r = fit(inR);
	const float g = fit(inG);
	const float b = fit(inB);

	const float outR =  1.60475f * r - 0.53108f * g - 0.07367f * b;
	const float outG = -0.10208f * r + 1.10813f * g - 0.00605f * b;
	const float outB = -0.00327f * r - 0.07276f * g + 1.07602f * b;

	// Same clamp as saturate() on the HLSL side.
	return { std::fmax(0.0f, std::fmin(outR, 1.0f)),
	         std::fmax(0.0f, std::fmin(outG, 1.0f)),
	         std::fmax(0.0f, std::fmin(outB, 1.0f)) };
}

// +1 EV doubles the exposure.
inline float ExposureFromBias(float baseExposure, float evBias)
{
	return baseExposure * std::exp2(evBias);
}

} // namespace ColorMath
