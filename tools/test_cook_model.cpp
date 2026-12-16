// Offline checks for tools/cook_model.cpp output (TOMODEL1).
//
// Run from the client repo root:
//   cl /nologo /std:c++17 /EHsc /W4 /DNOMINMAX /utf-8
//      /I ThirdParty\assimp\include /I Core /I Graphics
//      tools\test_cook_model.cpp Core\asset_files.cpp
//      /Fe:test_cook_model.exe
//      /link /LIBPATH:ThirdParty\assimp\lib assimp-vc143-mt.lib
//   test_cook_model.exe <original.fbx> <cooked.tomodel> [second-cooked.tomodel]
//
// The second cooked file, when given, must be byte-identical (determinism).
// Checks: TOMODEL1 magic, no raw FBX/assbin header/user path/author metadata,
// normalized material texture names, embedded texture decode fidelity, and
// basic original-vs-cooked scene parity. Exit 0 ok, 1 failure, 2 bad usage.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "model_asset_io.h"

#include "assimp/cimport.h"
#include "assimp/material.h"
#include "assimp/postprocess.h"
#include "assimp/scene.h"

#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
	int g_Failures = 0;

	void Fail(const std::string& message)
	{
		++g_Failures;
		std::printf("FAIL: %s\n", message.c_str());
	}

	std::string ReadFile(const std::string& path, bool& ok)
	{
		std::ifstream in(ModelAssetIo::PathFromUtf8(path), std::ios::binary);
		ok = false;
		if (!in) return {};
		std::string data((std::istreambuf_iterator<char>(in)),
			std::istreambuf_iterator<char>());
		ok = !in.bad();
		return data;
	}

	bool Contains(const std::string& haystack, const std::string& needle)
	{
		return !needle.empty() && haystack.find(needle) != std::string::npos;
	}

	std::string FoldAscii(std::string value)
	{
		for (char& c : value)
			if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		return value;
	}

	std::string BasenameLower(const std::string& raw)
	{
		const size_t slash = raw.find_last_of("/\\");
		std::string name = slash == std::string::npos ? raw : raw.substr(slash + 1);
		name = FoldAscii(name);
		std::string clean;
		for (unsigned char c : name)
		{
			if (c >= 0x20 && c != 0x7F) clean.push_back(static_cast<char>(c));
		}
		return clean;
	}

	bool IsAnimated(const std::string& path)
	{
		const std::string name = FoldAscii(
			ModelAssetIo::PathFromUtf8(path).filename().string());
		return name == "red_arm003.fbx" || name == "blue_arm003.fbx" ||
			name == "lpsp_tpc_red_004.fbx" || name == "lpsp_tpc_blue_003.fbx";
	}

	unsigned FlagsFor(bool animated)
	{
		if (animated)
		{
			return aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_FlipUVs |
				aiProcess_JoinIdenticalVertices | aiProcess_LimitBoneWeights |
				aiProcess_ConvertToLeftHanded;
		}
		return static_cast<unsigned>(aiProcessPreset_TargetRealtime_MaxQuality |
			aiProcess_ConvertToLeftHanded | aiProcess_GenBoundingBoxes);
	}

	void CollectMetadataStrings(const aiMetadata* metadata, std::vector<std::string>& out)
	{
		if (!metadata) return;
		for (unsigned i = 0; i < metadata->mNumProperties; ++i)
		{
			const aiString* key = nullptr;
			const aiMetadataEntry* entry = nullptr;
			if (!metadata->Get(i, key, entry) || !entry) continue;
			if (entry->mType == AI_AISTRING)
			{
				const std::string value = static_cast<const aiString*>(entry->mData)->C_Str();
				if (value.size() >= 4) out.push_back(value);
			}
			else if (entry->mType == AI_AIMETADATA)
			{
				CollectMetadataStrings(static_cast<const aiMetadata*>(entry->mData), out);
			}
		}
	}

	void CollectNodeMetadata(const aiNode* node, std::vector<std::string>& out)
	{
		if (!node) return;
		CollectMetadataStrings(node->mMetaData, out);
		for (unsigned i = 0; i < node->mNumChildren; ++i)
			CollectNodeMetadata(node->mChildren[i], out);
	}

	bool HasNodeMetadata(const aiNode* node)
	{
		if (!node) return false;
		if (node->mMetaData) return true;
		for (unsigned i = 0; i < node->mNumChildren; ++i)
			if (HasNodeMetadata(node->mChildren[i])) return true;
		return false;
	}

	template <typename T>
	struct ComRef
	{
		T* ptr = nullptr;
		ComRef() = default;
		~ComRef() { if (ptr) ptr->Release(); }
		ComRef(const ComRef&) = delete;
		ComRef& operator=(const ComRef&) = delete;
		T** Put() { return &ptr; }
	};

	bool WicReady()
	{
		static const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		return SUCCEEDED(init) || init == RPC_E_CHANGED_MODE;
	}

	// Decode compressed image bytes into BGRA aiTexels (same order aiTexel uses).
	bool DecodeWic(const unsigned char* data, size_t size,
		unsigned& width, unsigned& height, std::vector<unsigned char>& bgra)
	{
		if (!WicReady() || !data || size == 0 || size > 0xFFFFFFFFu) return false;
		ComRef<IWICImagingFactory> factory;
		if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
			CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
			reinterpret_cast<void**>(factory.Put()))) || !factory.ptr)
			return false;
		ComRef<IWICStream> stream;
		if (FAILED(factory.ptr->CreateStream(stream.Put()))) return false;
		if (FAILED(stream.ptr->InitializeFromMemory(const_cast<BYTE*>(data),
			static_cast<DWORD>(size)))) return false;
		ComRef<IWICBitmapDecoder> decoder;
		if (FAILED(factory.ptr->CreateDecoderFromStream(stream.ptr, nullptr,
			WICDecodeMetadataCacheOnDemand, decoder.Put()))) return false;
		ComRef<IWICBitmapFrameDecode> frame;
		if (FAILED(decoder.ptr->GetFrame(0, frame.Put()))) return false;
		UINT w = 0, h = 0;
		if (FAILED(frame.ptr->GetSize(&w, &h)) || !w || !h) return false;
		const uint64_t byteCount = static_cast<uint64_t>(w) * h * 4u;
		if (byteCount > 0xFFFFFFFFu) return false;
		ComRef<IWICFormatConverter> converter;
		if (FAILED(factory.ptr->CreateFormatConverter(converter.Put()))) return false;
		if (FAILED(converter.ptr->Initialize(frame.ptr, GUID_WICPixelFormat32bppBGRA,
			WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
			return false;
		bgra.resize(static_cast<size_t>(byteCount));
		if (FAILED(converter.ptr->CopyPixels(nullptr, w * 4u,
			static_cast<UINT>(byteCount), bgra.data()))) return false;
		width = w;
		height = h;
		return true;
	}

	bool CompareTexture(const aiTexture* original, const aiTexture* cooked,
		unsigned index)
	{
		if (!original || !cooked || !cooked->pcData)
		{
			Fail("texture[" + std::to_string(index) + "] missing");
			return false;
		}
		unsigned ow = 0, oh = 0, cw = 0, ch = 0;
		std::vector<unsigned char> obgra, cbgra;
		if (original->mHeight != 0)
		{
			ow = original->mWidth; oh = original->mHeight;
			obgra.resize(static_cast<size_t>(ow) * oh * 4u);
			std::memcpy(obgra.data(), original->pcData, obgra.size());
		}
		else if (!DecodeWic(reinterpret_cast<const unsigned char*>(original->pcData),
			original->mWidth, ow, oh, obgra))
		{
			Fail("texture[" + std::to_string(index) + "] original WIC decode failed");
			return false;
		}
		if (cooked->mHeight != 0)
		{
			cw = cooked->mWidth; ch = cooked->mHeight;
			cbgra.resize(static_cast<size_t>(cw) * ch * 4u);
			std::memcpy(cbgra.data(), cooked->pcData, cbgra.size());
		}
		else if (!DecodeWic(reinterpret_cast<const unsigned char*>(cooked->pcData),
			cooked->mWidth, cw, ch, cbgra))
		{
			Fail("texture[" + std::to_string(index) + "] cooked WIC decode failed");
			return false;
		}
		if (original->mHeight == 0)
		{
			const uint64_t decodedBytes = static_cast<uint64_t>(ow) * oh * 4u;
			const uint64_t maxCooked = 192ull * 1024 * 1024;
			if (decodedBytes + 8ull * 1024 * 1024 < maxCooked && cooked->mHeight == 0)
			{
				Fail("texture[" + std::to_string(index) +
					"] should be decoded to uncompressed BGRA");
				return false;
			}
		}
		if (ow != cw || oh != ch)
		{
			Fail("texture[" + std::to_string(index) + "] size mismatch");
			return false;
		}
		if (obgra != cbgra)
		{
			Fail("texture[" + std::to_string(index) + "] pixels differ");
			return false;
		}
		return true;
	}
}

int main(int argc, char** argv)
{
	if (argc != 3 && argc != 4)
	{
		std::fprintf(stderr,
			"usage: %s <original.fbx> <cooked.tomodel> [second-cooked.tomodel]\n",
			argc > 0 ? argv[0] : "test_cook_model");
		return 2;
	}
	const std::string originalPath = argv[1];
	const std::string cookedPath = argv[2];
	bool ok = false;
	const std::string cooked = ReadFile(cookedPath, ok);
	if (!ok)
	{
		std::fprintf(stderr, "FAIL: cannot read %s\n", cookedPath.c_str());
		return 1;
	}
	if (cooked.size() <= 8 || cooked.compare(0, 8, "TOMODEL1") != 0)
	{
		Fail("cooked file does not start with TOMODEL1 + payload");
		return 1;
	}
	if (argc == 4)
	{
		const std::string second = ReadFile(argv[3], ok);
		if (!ok) Fail("cannot read second cooked file");
		else if (second != cooked) Fail("cooker output is not deterministic");
	}

	const bool animated = IsAnimated(originalPath);
	const unsigned flags = FlagsFor(animated);
	const aiScene* original = aiImportFile(originalPath.c_str(), flags);
	if (!original)
	{
		std::fprintf(stderr, "FAIL: cannot import original: %s\n", aiGetErrorString());
		return 1;
	}
	const aiScene* scene = ModelAssetIo::ImportScene(cookedPath.c_str(), flags);
	if (!scene)
	{
		const char* reason = ModelAssetIo::ImportError();
		std::fprintf(stderr, "FAIL: cannot import cooked: %s\n",
			reason ? reason : "unknown");
		aiReleaseImport(original);
		return 1;
	}

	// Raw container must not retain the FBX, assbin header or metadata blobs.
	for (const char* forbidden : {"Kaydara FBX Binary", "ASSIMP.binary-dump",
		"UserProperties", "SourceAsset_"})
	{
		if (Contains(cooked, forbidden))
			Fail(std::string("cooked bytes retain '") + forbidden + "'");
	}

	// Author strings and source directory segments from the original metadata
	// and material paths must not survive in the cooked bytes.
	std::vector<std::string> leaked;
	CollectMetadataStrings(original->mMetaData, leaked);
	CollectNodeMetadata(original->mRootNode, leaked);
	for (unsigned m = 0; m < original->mNumMaterials; ++m)
	{
		aiString path;
		if (original->mMaterials[m]->GetTexture(aiTextureType_DIFFUSE, 0, &path) != AI_SUCCESS)
			continue;
		const std::string raw = path.C_Str();
		if (raw.find_first_of("/\\") == std::string::npos) continue;
		const std::string dir = raw.substr(0, raw.find_last_of("/\\"));
		for (size_t pos = 0; pos < dir.size();)
		{
			const size_t next = dir.find_first_of("/\\", pos);
			const std::string part = dir.substr(pos,
				next == std::string::npos ? std::string::npos : next - pos);
			if (part.size() >= 3 && part != ".." && part != ".") leaked.push_back(part);
			if (next == std::string::npos) break;
			pos = next + 1;
		}
	}
	for (const std::string& token : leaked)
	{
		if (token.size() >= 4 && token != "png" && token != "jpg" &&
			Contains(cooked, token))
			Fail("cooked bytes retain original string '" + token + "'");
	}
	if (HasNodeMetadata(scene->mRootNode))
		Fail("cooked scene still has node metadata");
	if (scene->mNumMeshes != original->mNumMeshes)
		Fail("mesh count mismatch");
	if (scene->mNumMaterials != original->mNumMaterials)
		Fail("material count mismatch");
	if (scene->mNumAnimations != original->mNumAnimations)
		Fail("animation count mismatch");
	for (unsigned i = 0; i < std::min(scene->mNumAnimations, original->mNumAnimations); ++i)
	{
		const aiAnimation* a = original->mAnimations[i];
		const aiAnimation* b = scene->mAnimations[i];
		if (std::strcmp(a->mName.C_Str(), b->mName.C_Str()) != 0)
			Fail("animation[" + std::to_string(i) + "] name mismatch");
		if (a->mDuration != b->mDuration || a->mTicksPerSecond != b->mTicksPerSecond)
			Fail("animation[" + std::to_string(i) + "] timing mismatch");
		if (a->mNumChannels != b->mNumChannels)
			Fail("animation[" + std::to_string(i) + "] channel count mismatch");
	}
	if (scene->mNumTextures != original->mNumTextures)
		Fail("texture count mismatch");
	for (unsigned i = 0; i < std::min(scene->mNumTextures, original->mNumTextures); ++i)
		CompareTexture(original->mTextures[i], scene->mTextures[i], i);

	// Material bindings must resolve to the same embedded index or sidecar name,
	// and cooked texture names must be normalized (no directories, lower case).
	for (unsigned m = 0; m < std::min(scene->mNumMaterials, original->mNumMaterials); ++m)
	{
		aiString oPath, cPath;
		if (original->mMaterials[m]->GetTexture(aiTextureType_DIFFUSE, 0, &oPath) != AI_SUCCESS)
			continue;
		if (scene->mMaterials[m]->GetTexture(aiTextureType_DIFFUSE, 0, &cPath) != AI_SUCCESS)
		{
			Fail("material[" + std::to_string(m) + "] lost its texture");
			continue;
		}
		const std::string raw = cPath.C_Str();
		if (raw.find_first_of("/\\") != std::string::npos || raw.find("..") != std::string::npos ||
			BasenameLower(raw) != raw)
			Fail("material[" + std::to_string(m) + "] texture name not normalized: '" + raw + "'");

		int originalEmbedded = -1;
		for (unsigned i = 0; i < original->mNumTextures; ++i)
		{
			if (std::strcmp(oPath.C_Str(), original->mTextures[i]->mFilename.C_Str()) == 0)
			{
				originalEmbedded = static_cast<int>(i);
				break;
			}
		}
		int cookedEmbedded = -1;
		for (unsigned i = 0; i < scene->mNumTextures; ++i)
		{
			if (std::strcmp(raw.c_str(), scene->mTextures[i]->mFilename.C_Str()) == 0)
			{
				cookedEmbedded = static_cast<int>(i);
				break;
			}
		}
		if (originalEmbedded >= 0)
		{
			if (cookedEmbedded != originalEmbedded)
				Fail("material[" + std::to_string(m) + "] embedded binding " +
					std::to_string(cookedEmbedded) + " != " + std::to_string(originalEmbedded));
		}
		else
		{
			if (cookedEmbedded >= 0)
				Fail("material[" + std::to_string(m) + "] sidecar misclassified as embedded");
			const std::string ob = BasenameLower(oPath.C_Str());
			if (BasenameLower(raw) != ob)
				Fail("material[" + std::to_string(m) + "] sidecar '" + raw +
					"' != '" + ob + "'");
		}
	}

	aiReleaseImport(original);
	aiReleaseImport(scene);
	if (g_Failures != 0)
	{
		std::printf("FAIL %s (%d failure%s)\n", originalPath.c_str(),
			g_Failures, g_Failures == 1 ? "" : "s");
		return 1;
	}
	std::printf("OK %s\n", originalPath.c_str());
	return 0;
}
