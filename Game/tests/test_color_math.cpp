// Standalone test for Graphics/color_math.h and the values shared with
// Shaders/color_math.hlsli (sRGB transfer curve, ACES fit constants).
// Build+run from the repo root:
//   cmd /c "tools\cl_test.cmd Game\tests\test_color_math.cpp /Fe:_test_color_math.exe"
//   _test_color_math.exe
#include "../../Graphics/color_math.h"
#include <cstdio>
#include <cmath>

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { std::printf("FAIL: %s\n", m); ++g_fail; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

int main()
{
	// sRGB transfer function: piecewise curve with the knee at 0.04045
	// (linear segment below, power 2.4 above).
	CHECK(Near(ColorMath::SrgbToLinear(0.5f), 0.214041f, 1e-5f), "srgb 0.5 -> linear");
	CHECK(Near(ColorMath::SrgbToLinear(0.04045f), 0.0031308f, 1e-6f), "srgb linear segment knee");
	CHECK(Near(ColorMath::LinearToSrgb(ColorMath::SrgbToLinear(0.5f)), 0.5f, 1e-5f), "round trip");
	CHECK(Near(ColorMath::LinearToSrgb(0.0f), 0.0f) && Near(ColorMath::LinearToSrgb(1.0f), 1.0f, 1e-5f), "endpoints");

	// ACES fitted tone curve on the grey axis. Both ACES matrices reduce to the
	// identity for grey input (their rows sum to 1), so these lock the
	// RRTAndODTFit curve alone.
	auto g = [](float v) { return ColorMath::AcesFitted({ v, v, v }); };
	CHECK(Near(g(0.0f).x, 0.0f, 1e-3f), "aces black clamps to 0");
	CHECK(Near(g(0.18f).y, 0.10559f, 1e-3f), "aces mid grey");
	CHECK(Near(g(1.0f).y, 0.61912f, 1e-3f), "aces 1.0");
	CHECK(Near(g(4.0f).y, 0.90901f, 1e-3f), "aces 4.0");
	CHECK(Near(g(100.0f).y, 1.0f, 1e-3f), "aces saturates");
	CHECK(g(0.5f).y < g(0.6f).y, "aces monotonic");

	// ACES colour reference: grey inputs barely exercise the two matrices; a
	// saturated colour pins their values and direction.
	auto col = ColorMath::AcesFitted({ 1.0f, 0.2f, 0.05f });
	CHECK(Near(col.x, 0.674068f, 1e-4f) && Near(col.y, 0.145508f, 1e-4f) && Near(col.z, 0.029203f, 1e-4f), "aces colour reference");

	// Exposure: EV bias is a base-2 shift of the base exposure.
	CHECK(Near(ColorMath::ExposureFromBias(1.5f, 0.0f), 1.5f) && Near(ColorMath::ExposureFromBias(1.5f, 1.0f), 3.0f) && Near(ColorMath::ExposureFromBias(1.5f, -1.0f), 0.75f), "exposure EV");

	std::printf(g_fail ? "\n%d FAILED\n" : "\nALL PASSED\n", g_fail);
	return g_fail ? 1 : 0;
}
