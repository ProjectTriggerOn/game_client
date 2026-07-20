#pragma once

#include "asset_files.h"
#include "asset_texture.h"
#include "assimp/cimport.h"
#include "assimp/scene.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace ModelAssetIo
{
	inline std::filesystem::path PathFromUtf8(const std::string& utf8)
	{
		return std::filesystem::u8path(utf8);
	}

	inline bool IsFbxName(const std::string& name)
	{
		return _stricmp(PathFromUtf8(name).extension().string().c_str(), ".fbx") == 0;
	}

	inline std::vector<std::string> ListFbx(const std::string& directory)
	{
		std::vector<std::string> names;
		for (const std::string& name : AssetFiles::List(PathFromUtf8(directory)))
			if (IsFbxName(name))
				names.push_back(directory + "/" + name);
		return names;
	}

	// Set by ImportScene; ImportError reads it, falling back to Assimp's message.
	inline thread_local const char* g_importError = nullptr;

	// Cooked model layout (all integers little-endian), written by
	// tools/cook_model.cpp:
	//   0   8  ASCII "TOMODEL1"
	//   8   4  format version (1)
	//   12  4  assbin body size
	//   16  4  embedded texture count
	//   20  .. texture table: u32 name size + normalized name bytes
	//   ..  .. assbin body (an Assimp assbin blob without its 512-byte header)
	//
	// The assbin header carries a wall-clock date and process-specific bytes,
	// so it is not stored. A canonical header is rebuilt here before handing
	// the body and the runtime postprocess flags to Assimp.
	inline constexpr unsigned char kCookedMagic[8] = { 'T', 'O', 'M', 'O', 'D', 'E', 'L', '1' };
	inline constexpr size_t kCookedHeaderSize = 20;
	inline constexpr uint32_t kCookedVersion = 1;
	inline constexpr uint32_t kMaxCookedTextures = 4096;
	inline constexpr size_t kAssbinHeaderSize = 512;
	inline constexpr char kAssbinHeaderLine[] =
		"ASSIMP.binary-dump.Thu Jan 01 00:00:00 1970\n";
	static_assert(sizeof(kAssbinHeaderLine) - 1 == 44, "assbin date line length");
	inline constexpr uint32_t kAssbinVersion = 1;

	inline uint32_t ReadLe32(const unsigned char* data)
	{
		return static_cast<uint32_t>(data[0]) |
			(static_cast<uint32_t>(data[1]) << 8) |
			(static_cast<uint32_t>(data[2]) << 16) |
			(static_cast<uint32_t>(data[3]) << 24);
	}

	inline void WriteLe32(unsigned char* data, uint32_t value)
	{
		data[0] = static_cast<unsigned char>(value);
		data[1] = static_cast<unsigned char>(value >> 8);
		data[2] = static_cast<unsigned char>(value >> 16);
		data[3] = static_cast<unsigned char>(value >> 24);
	}

	inline const aiScene* ImportCookedScene(const AssetFiles::Bytes& bytes, unsigned int flags)
	{
		g_importError = nullptr;
		if (bytes.size() < kCookedHeaderSize)
		{
			g_importError = "truncated cooked model";
			return nullptr;
		}
		const uint32_t version = ReadLe32(bytes.data() + 8);
		const uint32_t bodySize = ReadLe32(bytes.data() + 12);
		const uint32_t textureCount = ReadLe32(bytes.data() + 16);
		if (version != kCookedVersion)
		{
			g_importError = "unsupported cooked model version";
			return nullptr;
		}
		if (textureCount > kMaxCookedTextures)
		{
			g_importError = "too many cooked model textures";
			return nullptr;
		}

		size_t offset = kCookedHeaderSize;
		std::vector<std::string> textureNames;
		textureNames.reserve(textureCount);
		for (uint32_t i = 0; i < textureCount; ++i)
		{
			if (bytes.size() - offset < 4)
			{
				g_importError = "truncated cooked model texture table";
				return nullptr;
			}
			const uint32_t nameSize = ReadLe32(bytes.data() + offset);
			offset += 4;
			if (nameSize == 0 || nameSize > 1023 || nameSize > bytes.size() - offset)
			{
				g_importError = "invalid cooked model texture name";
				return nullptr;
			}
			textureNames.emplace_back(
				reinterpret_cast<const char*>(bytes.data() + offset), nameSize);
			offset += nameSize;
		}
		if (bytes.size() - offset != bodySize)
		{
			g_importError = "cooked model body size mismatch";
			return nullptr;
		}
		if (bodySize < 8 || bodySize > UINT32_MAX - kAssbinHeaderSize)
		{
			g_importError = "invalid cooked model body size";
			return nullptr;
		}

		std::vector<unsigned char> assbin(kAssbinHeaderSize + static_cast<size_t>(bodySize), 0);
		std::memcpy(assbin.data(), kAssbinHeaderLine, sizeof(kAssbinHeaderLine) - 1);
		WriteLe32(assbin.data() + 44, kAssbinVersion);
		std::memcpy(assbin.data() + kAssbinHeaderSize, bytes.data() + offset, bodySize);

		const aiScene* scene = aiImportFileFromMemory(
			reinterpret_cast<const char*>(assbin.data()),
			static_cast<unsigned int>(assbin.size()), flags, "assbin");
		if (!scene)
		{
			// Leave the error null so ImportError() reports aiGetErrorString().
			return nullptr;
		}
		if (scene->mNumTextures != textureCount)
		{
			aiReleaseImport(scene);
			g_importError = "cooked model texture table does not match scene";
			return nullptr;
		}
		// Assbin does not preserve aiTexture::mFilename. Restore the normalized
		// names stored in the cooked table so material lookups keep working.
		for (uint32_t i = 0; i < textureCount; ++i)
		{
			if (!scene->mTextures[i])
			{
				aiReleaseImport(scene);
				g_importError = "cooked model has a missing texture";
				return nullptr;
			}
			aiTexture* texture = const_cast<aiTexture*>(scene->mTextures[i]);
			texture->mFilename.Set(textureNames[i].c_str());
		}
		return scene;
	}

	inline const aiScene* ImportScene(const char* fileName, unsigned int flags)
	{
		g_importError = nullptr;
		const std::filesystem::path path = PathFromUtf8(fileName);
		AssetFiles::Bytes bytes;
		if (!AssetFiles::Read(path, bytes))
		{
			g_importError = "file not found";
			return nullptr;
		}
		if (bytes.size() >= sizeof(kCookedMagic) &&
			std::memcmp(bytes.data(), kCookedMagic, sizeof(kCookedMagic)) == 0)
			return ImportCookedScene(bytes, flags);

		const std::string ext = path.extension().string();
		return aiImportFileFromMemory(
			reinterpret_cast<const char*>(bytes.data()),
			static_cast<unsigned int>(bytes.size()),
			flags,
			ext.empty() ? nullptr : ext.c_str() + 1);
	}

	inline const char* ImportError()
	{
		return g_importError ? g_importError : aiGetErrorString();
	}

	// Uploads an embedded Assimp texture as a D3D11 resource and view. Cooked
	// models store uncompressed BGRA texels; loose FBX carries encoded bytes.
	inline HRESULT CreateEmbeddedTexture(ID3D11Device* device, ID3D11DeviceContext* context,
		const aiTexture* texture, ID3D11Resource** resource, ID3D11ShaderResourceView** view,
		DirectX::WIC_LOADER_FLAGS loadFlags = DirectX::WIC_LOADER_DEFAULT)
	{
		if (resource) *resource = nullptr;
		if (view) *view = nullptr;
		if (!texture || !texture->pcData) return E_INVALIDARG;
		if (texture->mHeight == 0)
			return DirectX::CreateWICTextureFromMemoryEx(device, context,
				reinterpret_cast<const uint8_t*>(texture->pcData),
				static_cast<size_t>(texture->mWidth), 0,
				D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, loadFlags,
				resource, view);
		if (!device || (!resource && !view)) return E_INVALIDARG;

		const UINT width = texture->mWidth;
		const UINT height = texture->mHeight;
		if (!width || !height) return E_FAIL;
		const uint64_t pixelBytes = static_cast<uint64_t>(width) * height * 4u;
		if (pixelBytes > UINT32_MAX) return E_FAIL;
		UINT maxDimension = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
		switch (device->GetFeatureLevel())
		{
		case D3D_FEATURE_LEVEL_9_1:
		case D3D_FEATURE_LEVEL_9_2: maxDimension = 2048; break;
		case D3D_FEATURE_LEVEL_9_3: maxDimension = 4096; break;
		case D3D_FEATURE_LEVEL_10_0:
		case D3D_FEATURE_LEVEL_10_1: maxDimension = 8192; break;
		default: break;
		}
		if (width > maxDimension || height > maxDimension) return E_FAIL;

		// aiTexel stores b, g, r, a, matching DXGI_FORMAT_B8G8R8A8_UNORM.
		const bool srgb = (loadFlags & DirectX::WIC_LOADER_FORCE_SRGB) != 0;
		DXGI_FORMAT format = srgb ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
		                          : DXGI_FORMAT_B8G8R8A8_UNORM;
		UINT support = 0;
		if (FAILED(device->CheckFormatSupport(format, &support)) ||
			!(support & D3D11_FORMAT_SUPPORT_TEXTURE2D))
		{
			format = DXGI_FORMAT_B8G8R8A8_UNORM;
			if (FAILED(device->CheckFormatSupport(format, &support)) ||
				!(support & D3D11_FORMAT_SUPPORT_TEXTURE2D))
				return E_FAIL;
		}

		bool autogen = false;
		if (context && view)
		{
			UINT mipSupport = 0;
			if (SUCCEEDED(device->CheckFormatSupport(format, &mipSupport)) &&
				(mipSupport & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
				autogen = true;
		}

		const UINT pitch = width * 4u;
		const UINT imageSize = static_cast<UINT>(pixelBytes);
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = width;
		desc.Height = height;
		desc.MipLevels = autogen ? 0u : 1u;
		desc.ArraySize = 1;
		desc.Format = format;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		if (autogen) desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
		desc.MiscFlags = autogen ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0u;

		D3D11_SUBRESOURCE_DATA init{};
		init.pSysMem = texture->pcData;
		init.SysMemPitch = pitch;
		init.SysMemSlicePitch = imageSize;
		ID3D11Texture2D* texture2d = nullptr;
		HRESULT hr = device->CreateTexture2D(&desc, autogen ? nullptr : &init, &texture2d);
		if (FAILED(hr) || !texture2d)
		{
			if (texture2d) texture2d->Release();
			return FAILED(hr) ? hr : E_FAIL;
		}
		if (view)
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
			viewDesc.Format = format;
			viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			viewDesc.Texture2D.MipLevels = autogen ? ~0u : 1u;
			ID3D11ShaderResourceView* srv = nullptr;
			hr = device->CreateShaderResourceView(texture2d, &viewDesc, &srv);
			if (FAILED(hr) || !srv)
			{
				if (srv) srv->Release();
				texture2d->Release();
				return FAILED(hr) ? hr : E_FAIL;
			}
			if (autogen)
			{
				context->UpdateSubresource(texture2d, 0, nullptr, texture->pcData, pitch, imageSize);
				context->GenerateMips(srv);
			}
			*view = srv;
		}
		if (resource) *resource = texture2d;
		else texture2d->Release();
		return S_OK;
	}
}
