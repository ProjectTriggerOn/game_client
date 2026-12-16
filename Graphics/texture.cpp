#include "texture.h"
#include "direct3d.h"
#include <string>
#include "WICTextureLoader11.h"
using namespace DirectX;
static constexpr int MAX_TEXTURES = 1024;
struct Texture
{
	std::wstring filename;
	TextureColorSpace colorSpace = TextureColorSpace::Linear;

	unsigned int width ;
	unsigned int height ;

	ID3D11Resource* pTexture = nullptr;
	ID3D11ShaderResourceView* pTextureView = nullptr;
};

namespace{
	Texture g_Textures[MAX_TEXTURES]{};
	unsigned int g_SetTextureIndex = static_cast<unsigned int>(-1);
	
	ID3D11Device* g_pDevice = nullptr;
	ID3D11DeviceContext* g_pContext = nullptr;
}

void Texture_Initialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext)
{
	for (Texture& t : g_Textures)
	{
		t.pTexture = nullptr;
	}
	g_SetTextureIndex = static_cast<unsigned int>(-1);
	g_pDevice = pDevice;
	g_pContext = pContext;
}

void Texture_Finalize(void)
{
	Texture_AllRelease();
}

int Texture_LoadFromFile(const wchar_t* pFilename, TextureColorSpace colorSpace)
{

	//既に読み込んだファイルはスキップ
	for (int i = 0; i < MAX_TEXTURES; ++i) {
		if (g_Textures[i].filename == pFilename && g_Textures[i].colorSpace == colorSpace) {
			return i;
		}
	}

	for (int i = 0; i < MAX_TEXTURES; ++i) {

		if (g_Textures[i].pTexture)continue;

		HRESULT hr;
		// Force the requested interpretation instead of trusting PNG metadata:
		// colour artwork decodes in the sampler (*_SRGB view), everything else
		// keeps the stored values (UNORM view).
		const WIC_LOADER_FLAGS loadFlags = (colorSpace == TextureColorSpace::Srgb)
			? WIC_LOADER_FORCE_SRGB
			: WIC_LOADER_IGNORE_SRGB;
		hr = CreateWICTextureFromFileEx(g_pDevice, g_pContext, pFilename, 0,
			D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0,
			loadFlags, &g_Textures[i].pTexture, &g_Textures[i].pTextureView);

		// Check hr before touching the texture: on failure pTexture is null.
		if (FAILED(hr)) {
			std::wstring message = L"Failed to load the texture.\n\n";
			message += pFilename;
			MessageBoxW(nullptr, message.c_str(), L"Error", MB_OK | MB_ICONERROR);
			return -1;
		}

		ID3D11Texture2D* pTexture = (ID3D11Texture2D*)g_Textures[i].pTexture;
		D3D11_TEXTURE2D_DESC t2desc;
		pTexture->GetDesc(&t2desc);
		g_Textures[i].width = t2desc.Width;
		g_Textures[i].height = t2desc.Height;

		g_Textures[i].filename = pFilename;
		g_Textures[i].colorSpace = colorSpace;

		return i;
		
	}

	return -1;
}

void Texture_AllRelease()
{
	for (Texture& t:g_Textures)
	{
		t.filename.clear();
		t.colorSpace = TextureColorSpace::Linear;
		SAFE_RELEASE(t.pTexture)
		SAFE_RELEASE(t.pTextureView)
	}
}

void Texture_Release(int texid)
{
	if (texid < 0 || texid >= MAX_TEXTURES)return;
	SAFE_RELEASE(g_Textures[texid].pTexture)
	SAFE_RELEASE(g_Textures[texid].pTextureView);
	g_Textures[texid].filename.clear();
	g_Textures[texid].colorSpace = TextureColorSpace::Linear;
	g_Textures[texid].width = 0;
	g_Textures[texid].height = 0;
	if (g_SetTextureIndex == static_cast<unsigned int>(texid)) {
		g_SetTextureIndex = static_cast<unsigned int>(-1);
	}
}

void Texture_Set(int texid,int slot)
{
	if (texid < 0 || texid >= MAX_TEXTURES)return;
	g_SetTextureIndex = texid;
	g_pContext->PSSetShaderResources(slot, 1, &g_Textures[texid].pTextureView);

}

unsigned int Texture_GetWidth(int texid)
{
	if (texid < 0)return 0;

	return g_Textures[texid].width;
}

unsigned int Texture_GetHeight(int texid)
{
	if (texid < 0)return 0;

	return g_Textures[texid].height;
}
