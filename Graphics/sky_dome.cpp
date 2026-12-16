#include "sky_dome.h"

#include "direct3d.h"
#include "model.h"
#include "shader_3d_unlit.h"
#include "unlit_compensation.h"
#include "debug_ostream.h"
#include "DirectXMath.h"
using namespace DirectX;
namespace
{
	MODEL* g_pSkyDomeModel = nullptr;
	XMFLOAT3 g_Position = { 0.0f, 0.0f, 0.0f };

	// Used when the map doesn't author a sky asset.
	const char* kDefaultSkyAsset = "resource/model/sky.fbx";

	// Unlit surfaces (sky dome, reticles) bypass lighting but still pass through
	// exposure and ACES, so they scale their linear radiance with the shared
	// UnlitCompensation::kHdrTint (Graphics/unlit_compensation.h) to keep the
	// pre-HDR brightness.
}

bool SkyDome_Initialize(const char* assetPath)
{
	const char* path = (assetPath && assetPath[0] != '\0') ? assetPath : kDefaultSkyAsset;
	g_pSkyDomeModel = ModelLoad(path, 50.0f, true);
	if (!g_pSkyDomeModel) {
		hal::dout << "SkyDome_Initialize() : failed to load sky asset " << path << std::endl;
		return false;
	}
	return true;
}

void SkyDome_Finalize()
{
	ModelRelease(g_pSkyDomeModel);
	g_pSkyDomeModel = nullptr;
}

void SkyDome_SetPosition(const DirectX::XMFLOAT3& position)
{
	g_Position = position;
}



void SkyDome_Draw()
{
	if (!g_pSkyDomeModel) return;

	Direct3D_SetDepthEnable(false);
	Direct3D_SetCullMode(D3D11_CULL_NONE);

	Shader_3DUnlit_Begin();

	const float tintValue = UnlitCompensation::kHdrTint;
	const XMFLOAT4 skyTint = { tintValue, tintValue, tintValue, 1.0f };
	ModelDrawUnlit(g_pSkyDomeModel,
		XMMatrixTranslationFromVector(XMLoadFloat3(&g_Position)), skyTint);

	Direct3D_SetCullMode(D3D11_CULL_BACK);
	Direct3D_SetDepthEnable(true);
}
