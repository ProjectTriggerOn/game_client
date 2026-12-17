#include "texture.h"
#include "direct3d.h"
#include <string>
#include <vector>
#include "WICTextureLoader11.h"
#include "asset_fallback.h"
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

	// Stands in for every missing texture without a fallback file: loud enough
	// to spot, but a valid texture so draws need no special case. Each slot that
	// uses it holds its own reference.
	ID3D11Texture2D* g_pCheckerTexture = nullptr;
	ID3D11ShaderResourceView* g_pCheckerView = nullptr;
	constexpr UINT CHECKER_SIZE = 64;
	constexpr UINT CHECKER_CELL = 8;

	bool CreateCheckerTexture()
	{
		if (g_pCheckerView) return true;

		std::vector<UINT> pixels(CHECKER_SIZE * CHECKER_SIZE);
		for (UINT y = 0; y < CHECKER_SIZE; ++y) {
			for (UINT x = 0; x < CHECKER_SIZE; ++x) {
				const bool odd = (((x / CHECKER_CELL) + (y / CHECKER_CELL)) & 1) != 0;
				pixels[y * CHECKER_SIZE + x] = odd ? 0xFFFF00FF : 0xFF282828; // magenta / dark grey, RGBA bytes
			}
		}

		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = CHECKER_SIZE;
		desc.Height = CHECKER_SIZE;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA sd{};
		sd.pSysMem = pixels.data();
		sd.SysMemPitch = CHECKER_SIZE * sizeof(UINT);

		if (FAILED(g_pDevice->CreateTexture2D(&desc, &sd, &g_pCheckerTexture))) return false;
		if (FAILED(g_pDevice->CreateShaderResourceView(g_pCheckerTexture, nullptr, &g_pCheckerView))) {
			SAFE_RELEASE(g_pCheckerTexture);
			return false;
		}
		return true;
	}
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
	SAFE_RELEASE(g_pCheckerView);
	SAFE_RELEASE(g_pCheckerTexture);
}

int Texture_LoadFromFile(const wchar_t* pFilename, TextureColorSpace colorSpace, const wchar_t* pFallbackFilename)
{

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

		// Textures are art, which a public clone may lack, so a failed load
		// degrades instead of stopping the game. The slot keeps the requested
		// name, so later loads of it hit the cache and it is logged once.
		if (FAILED(hr) && pFallbackFilename) {
			hr = CreateWICTextureFromFileEx(g_pDevice, g_pContext, pFallbackFilename, 0,
				D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0,
				loadFlags, &g_Textures[i].pTexture, &g_Textures[i].pTextureView);
			if (SUCCEEDED(hr)) {
				std::string detail = "using ";
				for (const wchar_t* p = pFallbackFilename; *p; ++p) detail += static_cast<char>(*p); // ASCII paths
				AssetFallback_ReportMissing(pFilename, detail.c_str());
			}
		}

		// Check hr before touching the texture: on failure pTexture is null.
		if (FAILED(hr)) {
			if (!CreateCheckerTexture()) return -1;
			AssetFallback_ReportMissing(pFilename, "using the checker texture");
			g_pCheckerTexture->AddRef();
			g_pCheckerView->AddRef();
			g_Textures[i].pTexture = g_pCheckerTexture;
			g_Textures[i].pTextureView = g_pCheckerView;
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
