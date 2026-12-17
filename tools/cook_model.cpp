// Offline model cooker: raw binary FBX on stdin -> TOMODEL1 on stdout.
//
//   cl.exe /std:c++17 /EHsc /I ThirdParty/assimp/include tools/cook_model.cpp
//       /link /LIBPATH:ThirdParty/assimp/lib assimp-vc143-mt.lib
//   cook_model.exe < foo.fbx > foo.tomodel
//
// The FBX is imported with Assimp flags 0 and exported as assbin. Before the
// export, scene/node metadata is removed, material texture references and
// embedded texture names are normalized, and embedded images are decoded via
// WIC into uncompressed BGRA aiTexels when the cooked blob fits the 192 MiB
// pack bound; otherwise the original compressed bytes are kept with PNG/JPEG
// metadata chunks stripped. The assbin header (which holds an export time and
// process-specific bytes) is not written; TOMODEL1 carries its own small table
// followed by the assbin body. Diagnostics go to stderr. No files are created.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "assimp/cexport.h"
#include "assimp/cimport.h"
#include "assimp/material.h"
#include "assimp/scene.h"
#include "assimp/texture.h"

#include <objbase.h>
#include <wincodec.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
	constexpr unsigned char kCookedMagic[8] = { 'T', 'O', 'M', 'O', 'D', 'E', 'L', '1' };
	constexpr uint32_t kCookedVersion = 1;
	constexpr size_t kCookedHeaderSize = 20;
	constexpr size_t kAssbinHeaderSize = 512;
	constexpr uint64_t kMaxCookedBytes = 192ull * 1024 * 1024;
	constexpr char kAssbinMagic[] = "ASSIMP.binary-dump.";

	template <typename T>
	struct ComPtr
	{
		T* ptr = nullptr;
		ComPtr() = default;
		~ComPtr() { if (ptr) ptr->Release(); }
		ComPtr(const ComPtr&) = delete;
		ComPtr& operator=(const ComPtr&) = delete;
		T** Put() { return &ptr; }
		T* operator->() const { return ptr; }
	};

	struct SceneGuard
	{
		const aiScene* scene = nullptr;
		~SceneGuard() { if (scene) aiReleaseImport(scene); }
	};

	struct BlobGuard
	{
		const aiExportDataBlob* blob = nullptr;
		~BlobGuard() { if (blob) aiReleaseExportBlob(blob); }
	};

	void Error(const char* message)
	{
		std::fprintf(stderr, "cook_model: error: %s\n", message);
	}

	void WriteLe32(unsigned char* out, uint32_t value)
	{
		out[0] = static_cast<unsigned char>(value);
		out[1] = static_cast<unsigned char>(value >> 8);
		out[2] = static_cast<unsigned char>(value >> 16);
		out[3] = static_cast<unsigned char>(value >> 24);
	}

	uint32_t ReadBe32(const unsigned char* data)
	{
		return (static_cast<uint32_t>(data[0]) << 24) |
			(static_cast<uint32_t>(data[1]) << 16) |
			(static_cast<uint32_t>(data[2]) << 8) |
			static_cast<uint32_t>(data[3]);
	}

	bool ReadStdin(std::vector<unsigned char>& out)
	{
		if (_setmode(_fileno(stdin), _O_BINARY) == -1) return false;
		unsigned char buffer[64 * 1024];
		for (;;)
		{
			const size_t got = std::fread(buffer, 1, sizeof(buffer), stdin);
			if (got > 0)
			{
				if (out.size() + got > kMaxCookedBytes) return false;
				out.insert(out.end(), buffer, buffer + got);
			}
			if (got < sizeof(buffer))
			{
				if (std::ferror(stdin)) return false;
				break;
			}
		}
		return !out.empty();
	}

	bool WriteStdout(const unsigned char* data, size_t size)
	{
		if (_setmode(_fileno(stdout), _O_BINARY) == -1) return false;
		return std::fwrite(data, 1, size, stdout) == size && std::fflush(stdout) == 0;
	}

	void ClearNodeMetadata(aiNode* node)
	{
		if (!node) return;
		delete node->mMetaData;
		node->mMetaData = nullptr;
		for (unsigned int i = 0; i < node->mNumChildren; ++i)
			ClearNodeMetadata(node->mChildren[i]);
	}

	void StripMetadata(aiScene* scene)
	{
		delete scene->mMetaData;
		scene->mMetaData = nullptr;
		scene->mName.Set("");
		ClearNodeMetadata(scene->mRootNode);
	}

	std::string FoldAscii(std::string value)
	{
		for (char& c : value)
			if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		return value;
	}

	std::string NormalizeTextureName(const std::string& raw)
	{
		const size_t slash = raw.find_last_of("/\\");
		std::string name = slash == std::string::npos ? raw : raw.substr(slash + 1);
		std::string clean;
		clean.reserve(name.size());
		for (unsigned char c : name)
		{
			if (c < 0x20 || c == 0x7F) continue;
			clean.push_back(static_cast<char>(c));
		}
		clean = FoldAscii(std::move(clean));
		if (clean.empty() || clean == "." || clean == "..") return {};
		if (clean.size() > 1023) clean.resize(1023);
		return clean;
	}

	bool IsTextureProperty(const char* key)
	{
		if (!key) return false;
		if (std::strcmp(key, "$tex.file") == 0) return true;
		const size_t len = std::strlen(key);
		return len >= 5 && std::strcmp(key + len - 5, "|file") == 0;
	}

	bool ReadPropertyString(const aiMaterialProperty* property, std::string& out)
	{
		if (!property || property->mType != aiPTI_String || !property->mData ||
			property->mDataLength < 5)
			return false;
		uint32_t length = 0;
		std::memcpy(&length, property->mData, sizeof(length));
		const size_t available = property->mDataLength - 4;
		if (length >= available) length = static_cast<uint32_t>(available - 1);
		out.assign(property->mData + 4, length);
		return true;
	}

	bool WritePropertyString(aiMaterialProperty* property, const std::string& value)
	{
		if (!property || value.size() > 1023) return false;
		const size_t bytes = 4 + value.size() + 1;
		char* data = new (std::nothrow) char[bytes];
		if (!data) return false;
		WriteLe32(reinterpret_cast<unsigned char*>(data),
			static_cast<uint32_t>(value.size()));
		std::memcpy(data + 4, value.data(), value.size());
		data[4 + value.size()] = '\0';
		delete[] property->mData;
		property->mData = data;
		property->mDataLength = static_cast<unsigned int>(bytes);
		return true;
	}

	bool DecodeImageBgra(IWICImagingFactory* factory, const std::vector<unsigned char>& data,
		aiTexel*& outTexels, unsigned int& outWidth, unsigned int& outHeight)
	{
		outTexels = nullptr;
		outWidth = 0;
		outHeight = 0;
		if (!factory || data.empty() || data.size() > 0xFFFFFFFFu) return false;
		ComPtr<IWICStream> stream;
		if (FAILED(factory->CreateStream(stream.Put())) || !stream.ptr) return false;
		if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data.data()),
			static_cast<DWORD>(data.size()))))
			return false;
		ComPtr<IWICBitmapDecoder> decoder;
		if (FAILED(factory->CreateDecoderFromStream(stream.ptr, nullptr,
			WICDecodeMetadataCacheOnDemand, decoder.Put())) || !decoder.ptr)
			return false;
		ComPtr<IWICBitmapFrameDecode> frame;
		if (FAILED(decoder->GetFrame(0, frame.Put())) || !frame.ptr) return false;
		UINT width = 0;
		UINT height = 0;
		if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0)
			return false;
		const uint64_t pixels = static_cast<uint64_t>(width) * height;
		if (pixels > 0xFFFFFFFFull / 4u || pixels > std::numeric_limits<size_t>::max() / sizeof(aiTexel) ||
			pixels * 4u > kMaxCookedBytes)
			return false;
		ComPtr<IWICFormatConverter> converter;
		if (FAILED(factory->CreateFormatConverter(converter.Put())) || !converter.ptr)
			return false;
		if (FAILED(converter->Initialize(frame.ptr, GUID_WICPixelFormat32bppBGRA,
			WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
			return false;
		aiTexel* texels = new (std::nothrow) aiTexel[static_cast<size_t>(pixels)];
		if (!texels) return false;
		const UINT stride = width * 4u;
		const UINT byteCount = static_cast<UINT>(pixels * 4u);
		if (FAILED(converter->CopyPixels(nullptr, stride, byteCount,
			reinterpret_cast<BYTE*>(texels))))
		{
			delete[] texels;
			return false;
		}
		outTexels = texels;
		outWidth = width;
		outHeight = height;
		return true;
	}

	bool StripPngMetadata(const std::vector<unsigned char>& data,
		std::vector<unsigned char>& out)
	{
		static const unsigned char signature[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
		if (data.size() < 8 || std::memcmp(data.data(), signature, 8) != 0) return false;
		out.clear();
		out.reserve(data.size());
		out.insert(out.end(), data.begin(), data.begin() + 8);
		size_t pos = 8;
		bool sawHeader = false;
		bool sawEnd = false;
		while (pos + 12 <= data.size())
		{
			const uint32_t length = ReadBe32(data.data() + pos);
			if (length > data.size() - pos - 12) return false;
			const unsigned char* type = data.data() + pos + 4;
			const size_t total = 12 + static_cast<size_t>(length);
			if (std::memcmp(type, "IHDR", 4) == 0) sawHeader = true;
			if (std::memcmp(type, "IEND", 4) == 0)
			{
				out.insert(out.end(), data.begin() + pos, data.begin() + pos + total);
				sawEnd = true;
				break;
			}
			const bool metadata =
				std::memcmp(type, "tEXt", 4) == 0 || std::memcmp(type, "zTXt", 4) == 0 ||
				std::memcmp(type, "iTXt", 4) == 0 || std::memcmp(type, "tIME", 4) == 0 ||
				std::memcmp(type, "eXIf", 4) == 0;
			if (!metadata)
				out.insert(out.end(), data.begin() + pos, data.begin() + pos + total);
			pos += total;
		}
		return sawHeader && sawEnd;
	}

	bool KeepJpegSegment(unsigned char marker, const unsigned char* payload, size_t length)
	{
		if (marker >= 0xE0 && marker <= 0xEF)
		{
			if (marker == 0xE0)
				return length >= 5 && std::memcmp(payload, "JFIF\0", 5) == 0;
			if (marker == 0xE2)
				return length >= 12 && std::memcmp(payload, "ICC_PROFILE\0", 12) == 0;
			if (marker == 0xEE)
				return length >= 5 && std::memcmp(payload, "Adobe", 5) == 0;
			return false;
		}
		return marker != 0xFE;
	}

	bool StripJpegMetadata(const std::vector<unsigned char>& data,
		std::vector<unsigned char>& out)
	{
		if (data.size() < 4 || data[0] != 0xFF || data[1] != 0xD8) return false;
		out.clear();
		out.reserve(data.size());
		out.push_back(0xFF);
		out.push_back(0xD8);
		size_t pos = 2;
		while (pos < data.size())
		{
			if (data[pos] != 0xFF) return false;
			const size_t markerStart = pos;
			while (pos < data.size() && data[pos] == 0xFF) ++pos;
			if (pos >= data.size()) return false;
			const unsigned char marker = data[pos++];
			if (marker == 0xD9)
			{
				out.push_back(0xFF);
				out.push_back(0xD9);
				return true;
			}
			if (marker == 0x00 || marker == 0xD8) return false;
			if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7))
			{
				out.push_back(0xFF);
				out.push_back(marker);
				continue;
			}
			if (marker == 0xDA)
			{
				if (data.size() < 2 || data[data.size() - 2] != 0xFF ||
					data[data.size() - 1] != 0xD9)
					return false;
				out.insert(out.end(), data.begin() + markerStart, data.end());
				return true;
			}
			if (pos + 2 > data.size()) return false;
			const size_t segmentLength =
				(static_cast<size_t>(data[pos]) << 8) | data[pos + 1];
			if (segmentLength < 2 || pos + segmentLength > data.size()) return false;
			const unsigned char* payload = data.data() + pos + 2;
			if (KeepJpegSegment(marker, payload, segmentLength - 2))
				out.insert(out.end(), data.begin() + markerStart,
					data.begin() + pos + segmentLength);
			pos += segmentLength;
		}
		return false;
	}

	bool StripImageMetadata(const std::vector<unsigned char>& data,
		std::vector<unsigned char>& out)
	{
		if (data.size() >= 8 && data[0] == 0x89 && data[1] == 'P' &&
			data[2] == 'N' && data[3] == 'G')
			return StripPngMetadata(data, out);
		if (data.size() >= 2 && data[0] == 0xFF && data[1] == 0xD8)
			return StripJpegMetadata(data, out);
		return false;
	}

	bool SetCompressedTexture(aiTexture* texture, const std::vector<unsigned char>& bytes,
		const char hint[9])
	{
		const size_t texels = (bytes.size() + sizeof(aiTexel) - 1) / sizeof(aiTexel);
		aiTexel* data = new (std::nothrow) aiTexel[texels]();
		if (!data) return false;
		std::memcpy(data, bytes.data(), bytes.size());
		delete[] texture->pcData;
		texture->pcData = data;
		texture->mWidth = static_cast<unsigned int>(bytes.size());
		texture->mHeight = 0;
		std::memset(texture->achFormatHint, 0, sizeof(texture->achFormatHint));
		std::memcpy(texture->achFormatHint, hint, 8);
		return true;
	}

	struct TextureState
	{
		std::string originalName;
		std::string canonicalName;
		std::vector<unsigned char> originalCompressed;
		std::vector<unsigned char> strippedCompressed;
		char originalHint[9] = {};
		bool wasCompressed = false;
		bool decoded = false;
	};

	int ResolveEmbeddedIndex(const std::string& value,
		const std::vector<std::string>& originalNames)
	{
		for (size_t i = 0; i < originalNames.size(); ++i)
			if (value == originalNames[i]) return static_cast<int>(i);
		return -1;
	}

	std::string SidecarName(const std::string& raw)
	{
		std::string name = NormalizeTextureName(raw);
		if (name.empty()) name = "texture";
		return name;
	}

	void BuildCanonicalNames(std::vector<TextureState>& textures,
		const std::set<std::string>& sidecars)
	{
		std::map<std::string, std::vector<size_t>> groups;
		for (size_t i = 0; i < textures.size(); ++i)
		{
			std::string name = NormalizeTextureName(textures[i].originalName);
			if (name.empty() || name[0] == '*')
				name = "*" + std::to_string(i);
			textures[i].canonicalName = name;
			groups[name].push_back(i);
		}
		for (const auto& group : groups)
		{
			if (group.second.size() <= 1) continue;
			for (size_t index : group.second)
				textures[index].canonicalName = "*" + std::to_string(index);
		}
		for (size_t i = 0; i < textures.size(); ++i)
		{
			const std::string& name = textures[i].canonicalName;
			if (!name.empty() && name[0] != '*' && sidecars.count(name) != 0)
				textures[i].canonicalName = "*" + std::to_string(i);
		}
	}

	bool EncodePayload(const aiScene* scene, const std::vector<TextureState>& textures,
		const aiExportDataBlob* blob, std::vector<unsigned char>& out)
	{
		if (!blob || !blob->data || blob->size <= kAssbinHeaderSize)
		{
			Error("assbin export produced an empty blob");
			return false;
		}
		const unsigned char* blobBytes = static_cast<const unsigned char*>(blob->data);
		if (std::memcmp(blobBytes, kAssbinMagic, sizeof(kAssbinMagic) - 1) != 0)
		{
			Error("assbin exporter returned an unexpected format");
			return false;
		}
		const uint64_t bodySize = blob->size - kAssbinHeaderSize;
		if (bodySize < 8 || bodySize > 0xFFFFFFFFull)
		{
			Error("assbin body size outside the TOMODEL1 range");
			return false;
		}
		const uint32_t textureCount = scene->mNumTextures;
		if (textureCount != textures.size())
		{
			Error("internal texture table mismatch");
			return false;
		}
		uint64_t total = kCookedHeaderSize + bodySize;
		for (const TextureState& texture : textures)
		{
			if (texture.canonicalName.empty() || texture.canonicalName.size() > 1023)
			{
				Error("normalized texture name is invalid");
				return false;
			}
			total += 4 + texture.canonicalName.size();
		}
		out.resize(static_cast<size_t>(total));
		unsigned char* p = out.data();
		std::memcpy(p, kCookedMagic, sizeof(kCookedMagic));
		WriteLe32(p + 8, kCookedVersion);
		WriteLe32(p + 12, static_cast<uint32_t>(bodySize));
		WriteLe32(p + 16, textureCount);
		p += kCookedHeaderSize;
		for (const TextureState& texture : textures)
		{
			WriteLe32(p, static_cast<uint32_t>(texture.canonicalName.size()));
			p += 4;
			std::memcpy(p, texture.canonicalName.data(), texture.canonicalName.size());
			p += texture.canonicalName.size();
		}
		std::memcpy(p, blobBytes + kAssbinHeaderSize, static_cast<size_t>(bodySize));
		return true;
	}
	bool Cook(std::vector<unsigned char> input, std::vector<unsigned char>& cooked)
	{
		SceneGuard sceneGuard;
		sceneGuard.scene = aiImportFileFromMemory(
			reinterpret_cast<const char*>(input.data()),
			static_cast<unsigned int>(input.size()), 0, "fbx");
		if (!sceneGuard.scene)
		{
			std::fprintf(stderr, "cook_model: error: FBX import failed: %s\n",
				aiGetErrorString());
			return false;
		}
		// Assimp no longer needs the raw FBX once the scene is built.
		std::vector<unsigned char>().swap(input);

		aiScene* scene = const_cast<aiScene*>(sceneGuard.scene);
		StripMetadata(scene);

		std::vector<TextureState> textures(scene->mNumTextures);
		for (unsigned int i = 0; i < scene->mNumTextures; ++i)
		{
			aiTexture* texture = scene->mTextures[i];
			TextureState& state = textures[i];
			state.originalName = texture->mFilename.C_Str();
			std::memcpy(state.originalHint, texture->achFormatHint, 9);
			state.originalHint[8] = '\0';
			state.wasCompressed = (texture->mHeight == 0);
			if (state.wasCompressed)
			{
				state.originalCompressed.resize(texture->mWidth);
				if (texture->mWidth && texture->pcData)
					std::memcpy(state.originalCompressed.data(), texture->pcData, texture->mWidth);
			}
		}

		std::vector<std::string> originalNames;
		originalNames.reserve(textures.size());
		for (const TextureState& texture : textures) originalNames.push_back(texture.originalName);

		// First pass: find sidecar names so an embedded name never aliases one.
		std::set<std::string> sidecars;
		for (unsigned int m = 0; m < scene->mNumMaterials; ++m)
		{
			aiMaterial* material = scene->mMaterials[m];
			for (unsigned int p = 0; p < material->mNumProperties; ++p)
			{
				aiMaterialProperty* property = material->mProperties[p];
				if (!IsTextureProperty(property->mKey.C_Str())) continue;
				std::string value;
				if (!ReadPropertyString(property, value)) continue;
				if (ResolveEmbeddedIndex(value, originalNames) < 0)
					sidecars.insert(SidecarName(value));
			}
		}
		BuildCanonicalNames(textures, sidecars);

		// Rewrite material texture references to the normalized names.
		for (unsigned int m = 0; m < scene->mNumMaterials; ++m)
		{
			aiMaterial* material = scene->mMaterials[m];
			for (unsigned int p = 0; p < material->mNumProperties; ++p)
			{
				aiMaterialProperty* property = material->mProperties[p];
				if (!IsTextureProperty(property->mKey.C_Str())) continue;
				std::string value;
				if (!ReadPropertyString(property, value)) continue;
				const int embedded = ResolveEmbeddedIndex(value, originalNames);
				const std::string normalized = embedded >= 0
					? textures[static_cast<size_t>(embedded)].canonicalName
					: SidecarName(value);
				if (normalized != value && !WritePropertyString(property, normalized))
				{
					Error("cannot normalize material texture name");
					return false;
				}
			}
		}

		ComPtr<IWICImagingFactory> factory;
		if (!textures.empty())
		{
			if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
				CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
				reinterpret_cast<void**>(factory.Put()))) || !factory.ptr)
			{
				Error("cannot create the WIC imaging factory");
				return false;
			}
		}

		// Normalize names and decode embedded images to uncompressed BGRA texels.
		bool anyDecoded = false;
		for (unsigned int i = 0; i < scene->mNumTextures; ++i)
		{
			aiTexture* texture = scene->mTextures[i];
			TextureState& state = textures[i];
			texture->mFilename.Set(state.canonicalName.c_str());
			if (!state.wasCompressed) continue;
			aiTexel* decoded = nullptr;
			unsigned int width = 0;
			unsigned int height = 0;
			if (DecodeImageBgra(factory.ptr, state.originalCompressed, decoded, width, height))
			{
				delete[] texture->pcData;
				texture->pcData = decoded;
				texture->mWidth = width;
				texture->mHeight = height;
				std::memset(texture->achFormatHint, 0, sizeof(texture->achFormatHint));
				std::memcpy(texture->achFormatHint, "bgra8888", 8);
				state.decoded = true;
				anyDecoded = true;
			}
			else
			{
				if (!StripImageMetadata(state.originalCompressed, state.strippedCompressed))
				{
					Error("cannot decode or strip metadata from an embedded texture");
					return false;
				}
				if (!SetCompressedTexture(texture, state.strippedCompressed, state.originalHint))
				{
					Error("out of memory storing an embedded texture");
					return false;
				}
			}
		}

		// Export and, if the uncompressed images no longer fit, retry with the
		// metadata-stripped original compressed bytes.
		{
			BlobGuard blob;
			blob.blob = aiExportSceneToBlob(scene, "assbin", 0);
			if (!blob.blob || !EncodePayload(scene, textures, blob.blob, cooked))
			{
				if (!blob.blob) Error("assbin export failed");
				return false;
			}
			if (cooked.size() > kMaxCookedBytes && anyDecoded)
			{
				for (unsigned int i = 0; i < scene->mNumTextures; ++i)
				{
					TextureState& state = textures[i];
					if (!state.wasCompressed || !state.decoded) continue;
					if (state.strippedCompressed.empty() &&
						!StripImageMetadata(state.originalCompressed, state.strippedCompressed))
					{
						Error("cannot strip metadata from an oversized embedded texture");
						return false;
					}
					aiTexture* texture = scene->mTextures[i];
					if (!SetCompressedTexture(texture, state.strippedCompressed, state.originalHint))
					{
						Error("out of memory storing an embedded texture");
						return false;
					}
					state.decoded = false;
				}
				aiReleaseExportBlob(blob.blob);
				blob.blob = aiExportSceneToBlob(scene, "assbin", 0);
				if (!blob.blob || !EncodePayload(scene, textures, blob.blob, cooked))
				{
					if (!blob.blob) Error("assbin export failed");
					return false;
				}
			}
			if (cooked.size() > kMaxCookedBytes)
			{
				Error("cooked model exceeds the 192 MiB pack limit");
				return false;
			}
		}
		return true;
	}
}

int main(int argc, char** argv)
{
	if (argc != 1)
	{
		std::fprintf(stderr,
			"usage: %s (reads binary FBX on stdin, writes TOMODEL1 on stdout)\n",
			argc > 0 ? argv[0] : "cook_model");
		return 2;
	}

	std::vector<unsigned char> input;
	if (!ReadStdin(input))
	{
		Error("cannot read binary FBX from stdin (or input is empty/too large)");
		return 1;
	}
	if (input.size() > std::numeric_limits<unsigned int>::max())
	{
		Error("FBX input is too large");
		return 1;
	}
	const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
	{
		Error("COM initialization failed for WIC");
		return 1;
	}
	const bool uninitCom = SUCCEEDED(comResult);

	std::vector<unsigned char> cooked;
	const bool ok = Cook(std::move(input), cooked);
	if (uninitCom) CoUninitialize();
	if (!ok) return 1;
	if (!WriteStdout(cooked.data(), cooked.size()))
	{
		Error("cannot write cooked model to stdout");
		return 1;
	}
	return 0;
}
