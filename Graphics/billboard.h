#pragma once
// Camera-facing unit quad renderer. The caller supplies the view matrix each
// frame via Billboard_SetCamera.
#include <d3d11.h>
#include <DirectXMath.h>

void Billboard_Initialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext);
void Billboard_Finalize(void);

// The active camera's view matrix (FPS or TPS, the caller decides). Its
// transposed rotation is the basis that turns the quad toward the eye.
void Billboard_SetCamera(const DirectX::XMFLOAT4X4& view);

void Billboard_Draw(int texID, const DirectX::XMFLOAT3& position,
	const DirectX::XMFLOAT2& scale, const DirectX::XMFLOAT2& pivot,
	const DirectX::XMFLOAT4& color);

// Draws the unit quad with an explicit world matrix and no camera facing
// (surface-aligned decals).
void Billboard_DrawWorld(int texID, const DirectX::XMMATRIX& world,
	const DirectX::XMFLOAT4& color);
