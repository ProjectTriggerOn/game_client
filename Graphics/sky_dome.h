#pragma once
#include <DirectXMath.h>

// Falls back to "resource/model/sky.fbx" if assetPath is null or empty.
// Returns false if the model fails to load.
bool SkyDome_Initialize(const char* assetPath = nullptr);
void SkyDome_Finalize();
void SkyDome_SetPosition(const DirectX::XMFLOAT3& position);

void SkyDome_Draw();
