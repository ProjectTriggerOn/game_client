// Standalone test for Graphics/decal.{h,cpp} logic (not in the vcxproj).
// /DDECAL_TEST_BUILD keeps decal.cpp D3D-free, so there is no link-time
// dependency on billboard.cpp. Build+run from the repo root in a vcvars64 shell:
//   cl /nologo /std:c++17 /EHsc /W4 /DDECAL_TEST_BUILD /I . /I Graphics ^
//      Game\tests\test_decal.cpp Graphics\decal.cpp ^
//      /Fe:_test_decal.exe && _test_decal.exe
#include "../../Graphics/decal.h"
#include <cstdio>
#include <cmath>

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { std::printf("FAIL: %s\n", m); ++g_fail; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

using namespace DirectX;

int main()
{
	// 1. Ring buffer caps at DECAL_MAX: DECAL_MAX+1 creates keep count at MAX
	Decal_Initialize();
	for (int i = 0; i < DECAL_MAX + 1; ++i)
		Decal_Create({ (float)i * 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });
	CHECK(Decal_GetCount() == DECAL_MAX, "count caps at DECAL_MAX");

	// 2. Ring order: oldest overwritten first. Slot 0 holds write #DECAL_MAX
	//    (translation.x = DECAL_MAX), slot 1 holds write #1 (translation.x = 1).
	const XMFLOAT4X4 slot0 = Decal_DebugGetWorldMatrix(0);
	const XMFLOAT4X4 slot1 = Decal_DebugGetWorldMatrix(1);
	CHECK(Near(slot0._41, (float)DECAL_MAX), "slot 0 overwritten by newest write");
	CHECK(Near(slot1._41, 1.0f), "slot 1 holds write #1");
	Decal_Finalize();

	// 3. Basis orientation (floor decal, normal +Y): axes are packed as ROWS
	//    because the pipeline reads basis axes from matrix rows.
	//    For n=(0,1,0): t1=cross(up,n)=(0,0,1), t2=cross(n,t1)=(1,0,0).
	//    Scaled by DECAL_SIZE: row0=t1*S=(0,0,0.15), row1=t2*S=(0.15,0,0),
	//    row2=n*S=(0,0.15,0), so the +Y normal appears at _32=0.15.
	Decal_Initialize();
	Decal_Create({ 5.0f, 0.0f, 5.0f }, { 0.0f, 1.0f, 0.0f });
	const XMFLOAT4X4 floorWorld = Decal_DebugGetWorldMatrix(0);
	CHECK(Near(floorWorld._32, 0.15f), "normal +Y*S lands at _32 (row-packed)");
	CHECK(Near(floorWorld._21, 0.15f), "t2.x*S at _21 (t2=+X in row1)");
	CHECK(Near(floorWorld._13, 0.15f), "t1.z*S at _13 (t1=+Z in row0)");
	CHECK(Near(floorWorld._12, 0.0f) && Near(floorWorld._33, 0.0f), "normal cross components zero");

	//-------------------------------------------------------------------------
	// 4. Lift: world._42 = hitPos.y + normal.y * DECAL_LIFT = 0 + 0.05
	//    (lift raised 0.01 -> 0.05: the visual cube mesh sits a hair above the
	//    collider face; 0.01 was buried and depth-tested away)
	//-------------------------------------------------------------------------
	CHECK(Near(floorWorld._42, 0.05f), "decal lifted 0.05 along +Y (anti z-fight)");
	Decal_Finalize();

	std::printf(g_fail ? "\n%d FAILED\n" : "\nALL PASSED\n", g_fail);
	return g_fail ? 1 : 0;
}
