#include "camera.h"
#include "direct3d.h"

using namespace DirectX;

namespace
{
	ID3D11Buffer* g_pViewBuffer = nullptr;
	ID3D11Buffer* g_pProjectionBuffer = nullptr;
}

void Camera_Initialize()
{
	D3D11_BUFFER_DESC buffer_desc{};
	buffer_desc.ByteWidth = sizeof(XMFLOAT4X4);
	buffer_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	buffer_desc.Usage = D3D11_USAGE_DEFAULT;
	buffer_desc.CPUAccessFlags = 0;

	Direct3D_GetDevice()->CreateBuffer(&buffer_desc, nullptr, &g_pViewBuffer);
	Direct3D_GetDevice()->CreateBuffer(&buffer_desc, nullptr, &g_pProjectionBuffer);
}

void Camera_Finalize()
{
	SAFE_RELEASE(g_pViewBuffer);
	SAFE_RELEASE(g_pProjectionBuffer);
}

void Camera_SetMatrixToShader(const XMMATRIX& view, const XMMATRIX& proj)
{
	XMFLOAT4X4 transpose;

	XMStoreFloat4x4(&transpose, XMMatrixTranspose(view));
	Direct3D_GetDeviceContext()->UpdateSubresource(g_pViewBuffer, 0, nullptr, &transpose, 0, 0);

	XMStoreFloat4x4(&transpose, XMMatrixTranspose(proj));
	Direct3D_GetDeviceContext()->UpdateSubresource(g_pProjectionBuffer, 0, nullptr, &transpose, 0, 0);

	Direct3D_GetDeviceContext()->VSSetConstantBuffers(1, 1, &g_pViewBuffer);
	Direct3D_GetDeviceContext()->VSSetConstantBuffers(2, 1, &g_pProjectionBuffer);
}
