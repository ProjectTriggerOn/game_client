// Offline parity check between an original FBX and a cooked TOMODEL1 model.
//
// Run from the client repo root:
//   cl /nologo /std:c++17 /EHsc /W4 /DNOMINMAX /utf-8
//      /I ThirdParty\assimp\include /I Core /I Graphics
//      tools\test_model_parity.cpp Core\asset_files.cpp
//      /Fe:test_model_parity.exe
//      /link /LIBPATH:ThirdParty\assimp\lib assimp-vc143-mt.lib
//   test_model_parity.exe resource\model\red_arm003.fbx cooked.bin
//
// The original is loaded with aiImportFile using the same flags as ModelLoad
// (static) or ModelAni_Load (animated); the cooked file goes through
// ModelAssetIo::ImportScene with the same flags. The exit code is 0 when the
// cooked scene matches, 1 on import errors or mismatches, and 2 on bad usage.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "assimp/cimport.h"
#include "assimp/material.h"
#include "assimp/postprocess.h"
#include "assimp/scene.h"
#include "assimp/texture.h"

#include "model_asset_io.h"

#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
	constexpr double kAbsEps = 1e-5;
	constexpr double kRelEps = 1e-6;

	struct Differ
	{
		int count = 0;

		void Report(const std::string& where, const std::string& detail)
		{
			++count;
			std::printf("DIFF %s: %s\n", where.c_str(), detail.c_str());
		}
	};

	bool Near(double a, double b)
	{
		if (a == b) return true;
		if (!std::isfinite(a) || !std::isfinite(b)) return false;
		const double diff = std::fabs(a - b);
		const double scale = std::max(std::fabs(a), std::fabs(b));
		return diff <= kAbsEps + kRelEps * scale;
	}

	std::string NumU(unsigned value)
	{
		return std::to_string(value);
	}

	std::string FloatText(float value)
	{
		char buffer[64];
		std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
		return buffer;
	}

	std::string DoubleText(double value)
	{
		char buffer[64];
		std::snprintf(buffer, sizeof(buffer), "%.17g", value);
		return buffer;
	}

	std::string Vec3Text(const aiVector3D& value)
	{
		char buffer[192];
		std::snprintf(buffer, sizeof(buffer), "(%.9g, %.9g, %.9g)",
			static_cast<double>(value.x), static_cast<double>(value.y),
			static_cast<double>(value.z));
		return buffer;
	}

	std::string QuatText(const aiQuaternion& value)
	{
		char buffer[256];
		std::snprintf(buffer, sizeof(buffer), "(w=%.9g, x=%.9g, y=%.9g, z=%.9g)",
			static_cast<double>(value.w), static_cast<double>(value.x),
			static_cast<double>(value.y), static_cast<double>(value.z));
		return buffer;
	}

	std::string Quoted(const std::string& value)
	{
		return "'" + value + "'";
	}

	void CompareVec3(Differ& differ, const std::string& where,
	                 const aiVector3D& original, const aiVector3D& cooked)
	{
		if (!Near(original.x, cooked.x) || !Near(original.y, cooked.y) ||
		    !Near(original.z, cooked.z))
		{
			differ.Report(where, "original " + Vec3Text(original) +
				" != cooked " + Vec3Text(cooked));
		}
	}

	bool QuatNear(const aiQuaternion& original, const aiQuaternion& cooked, bool negate)
	{
		const double sign = negate ? -1.0 : 1.0;
		return Near(original.w, sign * cooked.w) && Near(original.x, sign * cooked.x) &&
			Near(original.y, sign * cooked.y) && Near(original.z, sign * cooked.z);
	}

	void CompareQuat(Differ& differ, const std::string& where,
	                 const aiQuaternion& original, const aiQuaternion& cooked)
	{
		// q and -q describe the same rotation.
		if (!QuatNear(original, cooked, false) && !QuatNear(original, cooked, true))
			differ.Report(where, "original " + QuatText(original) +
				" != cooked " + QuatText(cooked));
	}

	void CompareMatrix(Differ& differ, const std::string& where,
	                   const aiMatrix4x4& original, const aiMatrix4x4& cooked)
	{
		static const char* rows = "abcd";
		for (unsigned row = 0; row < 4; ++row)
		{
			for (unsigned column = 0; column < 4; ++column)
			{
				const double a = original[row][column];
				const double b = cooked[row][column];
				if (Near(a, b)) continue;
				std::string path = where;
				path += '[';
				path += rows[row];
				path += NumU(column + 1);
				path += ']';
				differ.Report(path, "original " + FloatText(static_cast<float>(a)) +
					" != cooked " + FloatText(static_cast<float>(b)));
			}
		}
	}

	std::string NodePath(const std::string& parent, unsigned index, const aiNode* node)
	{
		std::string path = parent.empty() ? "node" : parent + "/node";
		path += "[" + NumU(index) + "]";
		if (node)
			path += "(" + Quoted(node->mName.C_Str()) + ")";
		return path;
	}

	void CompareNode(Differ& differ, const aiNode* original, const aiNode* cooked,
	                 const std::string& parentPath, unsigned index)
	{
		const std::string path = NodePath(parentPath, index, original ? original : cooked);
		if (!original || !cooked)
		{
			differ.Report(path, std::string("original ") + (original ? "present" : "missing") +
				", cooked " + (cooked ? "present" : "missing"));
			return;
		}

		if (std::strcmp(original->mName.C_Str(), cooked->mName.C_Str()) != 0)
		{
			differ.Report(path + ".name", "original " + Quoted(original->mName.C_Str()) +
				" != cooked " + Quoted(cooked->mName.C_Str()));
		}
		CompareMatrix(differ, path + ".transformation",
			original->mTransformation, cooked->mTransformation);

		if (original->mNumMeshes != cooked->mNumMeshes)
		{
			differ.Report(path + ".meshes.count", "original " + NumU(original->mNumMeshes) +
				" != cooked " + NumU(cooked->mNumMeshes));
		}
		const unsigned meshCount = std::min(original->mNumMeshes, cooked->mNumMeshes);
		for (unsigned i = 0; i < meshCount; ++i)
		{
			if (original->mMeshes[i] == cooked->mMeshes[i]) continue;
			differ.Report(path + ".mesh[" + NumU(i) + "]",
				"original " + NumU(original->mMeshes[i]) +
				" != cooked " + NumU(cooked->mMeshes[i]));
		}

		if (original->mNumChildren != cooked->mNumChildren)
		{
			differ.Report(path + ".children.count",
				"original " + NumU(original->mNumChildren) +
				" != cooked " + NumU(cooked->mNumChildren));
		}
		const unsigned childCount = std::min(original->mNumChildren, cooked->mNumChildren);
		for (unsigned i = 0; i < childCount; ++i)
		{
			CompareNode(differ, original->mChildren[i], cooked->mChildren[i], path, i);
		}
	}

	void CompareBone(Differ& differ, const std::string& meshPath,
	                 unsigned index, const aiBone* original, const aiBone* cooked)
	{
		std::string path = meshPath + ".bone[" + NumU(index) + "]";
		if (!original || !cooked)
		{
			differ.Report(path, std::string("original ") + (original ? "present" : "missing") +
				", cooked " + (cooked ? "present" : "missing"));
			return;
		}
		path += "(" + Quoted(original->mName.C_Str()) + ")";
		if (std::strcmp(original->mName.C_Str(), cooked->mName.C_Str()) != 0)
		{
			differ.Report(path + ".name", "original " + Quoted(original->mName.C_Str()) +
				" != cooked " + Quoted(cooked->mName.C_Str()));
		}
		CompareMatrix(differ, path + ".offsetMatrix",
			original->mOffsetMatrix, cooked->mOffsetMatrix);

		if (original->mNumWeights != cooked->mNumWeights)
		{
			differ.Report(path + ".weights.count",
				"original " + NumU(original->mNumWeights) +
				" != cooked " + NumU(cooked->mNumWeights));
			return;
		}
		for (unsigned w = 0; w < original->mNumWeights; ++w)
		{
			const aiVertexWeight& a = original->mWeights[w];
			const aiVertexWeight& b = cooked->mWeights[w];
			const std::string weightPath = path + ".weight[" + NumU(w) + "]";
			if (a.mVertexId != b.mVertexId)
			{
				differ.Report(weightPath + ".vertexId",
					"original " + NumU(a.mVertexId) + " != cooked " + NumU(b.mVertexId));
			}
			if (!Near(a.mWeight, b.mWeight))
			{
				differ.Report(weightPath + ".weight",
					"original " + FloatText(a.mWeight) +
					" != cooked " + FloatText(b.mWeight));
			}
		}
	}

	void CompareMesh(Differ& differ, unsigned index, const aiMesh* original, const aiMesh* cooked)
	{
		const std::string path = "mesh[" + NumU(index) + "]";
		if (!original || !cooked)
		{
			differ.Report(path, std::string("original ") + (original ? "present" : "missing") +
				", cooked " + (cooked ? "present" : "missing"));
			return;
		}
		if (original->mMaterialIndex != cooked->mMaterialIndex)
		{
			differ.Report(path + ".materialIndex",
				"original " + NumU(original->mMaterialIndex) +
				" != cooked " + NumU(cooked->mMaterialIndex));
		}

		if (original->mNumVertices != cooked->mNumVertices)
		{
			differ.Report(path + ".vertices.count",
				"original " + NumU(original->mNumVertices) +
				" != cooked " + NumU(cooked->mNumVertices));
		}
		else
		{
			for (unsigned v = 0; v < original->mNumVertices; ++v)
			{
				const std::string vertexPath = path + ".vertex[" + NumU(v) + "]";
				CompareVec3(differ, vertexPath + ".position",
					original->mVertices[v], cooked->mVertices[v]);

				if (static_cast<bool>(original->mNormals) != static_cast<bool>(cooked->mNormals))
				{
					differ.Report(vertexPath + ".normal",
						std::string("original ") + (original->mNormals ? "present" : "absent") +
						", cooked " + (cooked->mNormals ? "present" : "absent"));
				}
				else if (original->mNormals)
				{
					CompareVec3(differ, vertexPath + ".normal",
						original->mNormals[v], cooked->mNormals[v]);
				}

				const aiVector3D* aUv = original->mTextureCoords[0];
				const aiVector3D* bUv = cooked->mTextureCoords[0];
				if (static_cast<bool>(aUv) != static_cast<bool>(bUv))
				{
					differ.Report(vertexPath + ".uv",
						std::string("original ") + (aUv ? "present" : "absent") +
						", cooked " + (bUv ? "present" : "absent"));
				}
				else if (aUv)
				{
					const aiVector3D a(aUv[v].x, aUv[v].y, 0.0f);
					const aiVector3D b(bUv[v].x, bUv[v].y, 0.0f);
					CompareVec3(differ, vertexPath + ".uv", a, b);
				}
			}
		}

		if (original->mNumFaces != cooked->mNumFaces)
		{
			differ.Report(path + ".faces.count",
				"original " + NumU(original->mNumFaces) +
				" != cooked " + NumU(cooked->mNumFaces));
		}
		else
		{
			for (unsigned f = 0; f < original->mNumFaces; ++f)
			{
				const aiFace& a = original->mFaces[f];
				const aiFace& b = cooked->mFaces[f];
				const std::string facePath = path + ".face[" + NumU(f) + "]";
				if (a.mNumIndices != b.mNumIndices)
				{
					differ.Report(facePath + ".count",
						"original " + NumU(a.mNumIndices) +
						" != cooked " + NumU(b.mNumIndices));
					continue;
				}
				for (unsigned i = 0; i < a.mNumIndices; ++i)
				{
					if (a.mIndices[i] == b.mIndices[i]) continue;
					differ.Report(facePath + ".index[" + NumU(i) + "]",
						"original " + NumU(a.mIndices[i]) +
						" != cooked " + NumU(b.mIndices[i]));
				}
			}
		}

		if (original->mNumBones != cooked->mNumBones)
		{
			differ.Report(path + ".bones.count",
				"original " + NumU(original->mNumBones) +
				" != cooked " + NumU(cooked->mNumBones));
		}
		else
		{
			for (unsigned b = 0; b < original->mNumBones; ++b)
			{
				CompareBone(differ, path, b,
					original->mBones[b], cooked->mBones[b]);
			}
		}
	}

	void CompareChannel(Differ& differ, const std::string& path, unsigned index,
	                    const aiNodeAnim* oc, const aiNodeAnim* cc)
	{
		std::string channelPath = path + ".channel[" + NumU(index) + "]";
		if (!oc || !cc)
		{
			differ.Report(channelPath, std::string("original ") +
				(oc ? "present" : "missing") + ", cooked " +
				(cc ? "present" : "missing"));
			return;
		}
		channelPath += "(" + Quoted(oc->mNodeName.C_Str()) + ")";
		if (std::strcmp(oc->mNodeName.C_Str(), cc->mNodeName.C_Str()) != 0)
		{
			differ.Report(channelPath + ".nodeName",
				"original " + Quoted(oc->mNodeName.C_Str()) +
				" != cooked " + Quoted(cc->mNodeName.C_Str()));
		}

		const std::string posPath = channelPath + ".position";
		if (oc->mNumPositionKeys != cc->mNumPositionKeys)
		{
			differ.Report(posPath + ".count",
				"original " + NumU(oc->mNumPositionKeys) +
				" != cooked " + NumU(cc->mNumPositionKeys));
		}
		else
		{
			for (unsigned k = 0; k < oc->mNumPositionKeys; ++k)
			{
				const aiVectorKey& ka = oc->mPositionKeys[k];
				const aiVectorKey& kb = cc->mPositionKeys[k];
				const std::string keyPath = posPath + "[" + NumU(k) + "]";
				if (!Near(ka.mTime, kb.mTime))
				{
					differ.Report(keyPath + ".time",
						"original " + DoubleText(ka.mTime) +
						" != cooked " + DoubleText(kb.mTime));
				}
				CompareVec3(differ, keyPath + ".value", ka.mValue, kb.mValue);
			}
		}

		const std::string rotPath = channelPath + ".rotation";
		if (oc->mNumRotationKeys != cc->mNumRotationKeys)
		{
			differ.Report(rotPath + ".count",
				"original " + NumU(oc->mNumRotationKeys) +
				" != cooked " + NumU(cc->mNumRotationKeys));
		}
		else
		{
			for (unsigned k = 0; k < oc->mNumRotationKeys; ++k)
			{
				const aiQuatKey& ka = oc->mRotationKeys[k];
				const aiQuatKey& kb = cc->mRotationKeys[k];
				const std::string keyPath = rotPath + "[" + NumU(k) + "]";
				if (!Near(ka.mTime, kb.mTime))
				{
					differ.Report(keyPath + ".time",
						"original " + DoubleText(ka.mTime) +
						" != cooked " + DoubleText(kb.mTime));
				}
				CompareQuat(differ, keyPath + ".value", ka.mValue, kb.mValue);
			}
		}

		const std::string scalePath = channelPath + ".scaling";
		if (oc->mNumScalingKeys != cc->mNumScalingKeys)
		{
			differ.Report(scalePath + ".count",
				"original " + NumU(oc->mNumScalingKeys) +
				" != cooked " + NumU(cc->mNumScalingKeys));
		}
		else
		{
			for (unsigned k = 0; k < oc->mNumScalingKeys; ++k)
			{
				const aiVectorKey& ka = oc->mScalingKeys[k];
				const aiVectorKey& kb = cc->mScalingKeys[k];
				const std::string keyPath = scalePath + "[" + NumU(k) + "]";
				if (!Near(ka.mTime, kb.mTime))
				{
					differ.Report(keyPath + ".time",
						"original " + DoubleText(ka.mTime) +
						" != cooked " + DoubleText(kb.mTime));
				}
				CompareVec3(differ, keyPath + ".value", ka.mValue, kb.mValue);
			}
		}
	}

	std::vector<const aiNodeAnim*> FilterBoneChannels(const aiAnimation* animation,
	                                                 const std::set<std::string>& bones)
	{
		std::vector<const aiNodeAnim*> channels;
		for (unsigned c = 0; c < animation->mNumChannels; ++c)
		{
			const aiNodeAnim* channel = animation->mChannels[c];
			if (channel && bones.count(channel->mNodeName.C_Str()))
				channels.push_back(channel);
		}
		return channels;
	}

	void CompareChannelLists(Differ& differ, const std::string& path,
	                         const std::vector<const aiNodeAnim*>& original,
	                         const std::vector<const aiNodeAnim*>& cooked)
	{
		const unsigned count = static_cast<unsigned>(
			std::min(original.size(), cooked.size()));
		for (unsigned c = 0; c < count; ++c)
			CompareChannel(differ, path, c, original[c], cooked[c]);
	}

	void CompareAnimations(Differ& differ, const aiScene* original, const aiScene* cooked,
	                       const std::set<std::string>& boneNames)
	{
		if (original->mNumAnimations != cooked->mNumAnimations)
		{
			differ.Report("animations.count",
				"original " + NumU(original->mNumAnimations) +
				" != cooked " + NumU(cooked->mNumAnimations));
		}
		const unsigned count = std::min(original->mNumAnimations, cooked->mNumAnimations);
		for (unsigned animIndex = 0; animIndex < count; ++animIndex)
		{
			const aiAnimation* oa = original->mAnimations[animIndex];
			const aiAnimation* ca = cooked->mAnimations[animIndex];
			std::string path = "animation[" + NumU(animIndex) + "]";
			if (!oa || !ca)
			{
				differ.Report(path, std::string("original ") + (oa ? "present" : "missing") +
					", cooked " + (ca ? "present" : "missing"));
				continue;
			}
			path += "(" + Quoted(oa->mName.C_Str()) + ")";
			if (std::strcmp(oa->mName.C_Str(), ca->mName.C_Str()) != 0)
			{
				differ.Report(path + ".name", "original " + Quoted(oa->mName.C_Str()) +
					" != cooked " + Quoted(ca->mName.C_Str()));
			}
			if (!Near(oa->mDuration, ca->mDuration))
			{
				differ.Report(path + ".duration",
					"original " + DoubleText(oa->mDuration) +
					" != cooked " + DoubleText(ca->mDuration));
			}
			if (!Near(oa->mTicksPerSecond, ca->mTicksPerSecond))
			{
				differ.Report(path + ".ticksPerSecond",
					"original " + DoubleText(oa->mTicksPerSecond) +
					" != cooked " + DoubleText(ca->mTicksPerSecond));
			}

			if (oa->mNumChannels == ca->mNumChannels)
			{
				for (unsigned c = 0; c < oa->mNumChannels; ++c)
					CompareChannel(differ, path, c, oa->mChannels[c], ca->mChannels[c]);
				continue;
			}

			// Cooked data may omit channels the engine discards (non-bone nodes).
			if (!boneNames.empty())
			{
				const std::vector<const aiNodeAnim*> originalBones =
					FilterBoneChannels(oa, boneNames);
				const std::vector<const aiNodeAnim*> cookedBones =
					FilterBoneChannels(ca, boneNames);
				if (originalBones.size() != cookedBones.size())
				{
					differ.Report(path + ".channels.count",
						"original " + NumU(static_cast<unsigned>(originalBones.size())) +
						" bone channel(s) != cooked " +
						NumU(static_cast<unsigned>(cookedBones.size())) +
						" (all channels " + NumU(oa->mNumChannels) + " vs " +
						NumU(ca->mNumChannels) + ")");
				}
				CompareChannelLists(differ, path, originalBones, cookedBones);
				continue;
			}

			differ.Report(path + ".channels.count",
				"original " + NumU(oa->mNumChannels) +
				" != cooked " + NumU(ca->mNumChannels));
			const unsigned channels = std::min(oa->mNumChannels, ca->mNumChannels);
			for (unsigned c = 0; c < channels; ++c)
				CompareChannel(differ, path, c, oa->mChannels[c], ca->mChannels[c]);
		}
	}

	// ---- Embedded texture decoding -----------------------------------------

	struct Image
	{
		unsigned width = 0;
		unsigned height = 0;
		std::vector<unsigned char> rgba;
		std::string error;
	};

	template <typename T>
	struct ComRef
	{
		T* ptr = nullptr;
		ComRef() = default;
		~ComRef() { if (ptr) ptr->Release(); }
		ComRef(const ComRef&) = delete;
		ComRef& operator=(const ComRef&) = delete;
		T** Put() { return &ptr; }
		T* Get() const { return ptr; }
		T* operator->() const { return ptr; }
		explicit operator bool() const { return ptr != nullptr; }
	};

	bool WicComReady()
	{
		static const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		return SUCCEEDED(init) || init == RPC_E_CHANGED_MODE;
	}

	bool DecodeWic(const unsigned char* data, size_t size, Image& image)
	{
		if (!WicComReady())
		{
			image.error = "COM initialization failed";
			return false;
		}
		if (size > 0xFFFFFFFFu)
		{
			image.error = "image too large for WIC";
			return false;
		}
		ComRef<IWICImagingFactory> factory;
		HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
			CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
			reinterpret_cast<void**>(factory.Put()));
		if (FAILED(hr) || !factory)
		{
			image.error = "cannot create WIC imaging factory";
			return false;
		}
		ComRef<IWICStream> stream;
		hr = factory->CreateStream(stream.Put());
		if (FAILED(hr) || !stream)
		{
			image.error = "cannot create WIC stream";
			return false;
		}
		hr = stream->InitializeFromMemory(const_cast<BYTE*>(data),
			static_cast<DWORD>(size));
		if (FAILED(hr))
		{
			image.error = "cannot initialize WIC stream";
			return false;
		}
		ComRef<IWICBitmapDecoder> decoder;
		hr = factory->CreateDecoderFromStream(stream.Get(), nullptr,
			WICDecodeMetadataCacheOnDemand, decoder.Put());
		if (FAILED(hr) || !decoder)
		{
			image.error = "WIC cannot decode image";
			return false;
		}
		ComRef<IWICBitmapFrameDecode> frame;
		hr = decoder->GetFrame(0, frame.Put());
		if (FAILED(hr) || !frame)
		{
			image.error = "WIC cannot read image frame";
			return false;
		}
		UINT width = 0;
		UINT height = 0;
		hr = frame->GetSize(&width, &height);
		if (FAILED(hr) || width == 0 || height == 0)
		{
			image.error = "WIC image has invalid dimensions";
			return false;
		}
		const uint64_t pixelBytes = static_cast<uint64_t>(width) * height * 4u;
		if (pixelBytes > 0xFFFFFFFFu)
		{
			image.error = "decoded image too large";
			return false;
		}
		ComRef<IWICFormatConverter> converter;
		hr = factory->CreateFormatConverter(converter.Put());
		if (FAILED(hr) || !converter)
		{
			image.error = "cannot create WIC format converter";
			return false;
		}
		hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
			WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
		if (FAILED(hr))
		{
			image.error = "WIC cannot convert image to BGRA8";
			return false;
		}
		std::vector<unsigned char> bgra(static_cast<size_t>(pixelBytes));
		const UINT stride = width * 4u;
		hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixelBytes),
			bgra.data());
		if (FAILED(hr))
		{
			image.error = "WIC cannot copy decoded pixels";
			return false;
		}
		image.width = static_cast<unsigned>(width);
		image.height = static_cast<unsigned>(height);
		for (size_t i = 0; i + 3 < bgra.size(); i += 4)
			std::swap(bgra[i + 0], bgra[i + 2]);
		image.rgba = std::move(bgra);
		return true;
	}

	uint32_t ReadLe32(const unsigned char* data)
	{
		return static_cast<uint32_t>(data[0]) |
			(static_cast<uint32_t>(data[1]) << 8) |
			(static_cast<uint32_t>(data[2]) << 16) |
			(static_cast<uint32_t>(data[3]) << 24);
	}

	bool DecodeTotex(const unsigned char* data, size_t size, Image& image)
	{
		if (size < 24 || std::memcmp(data, "TOTEX001", 8) != 0)
		{
			image.error = "invalid TOTEX001 header";
			return false;
		}
		const uint32_t width = ReadLe32(data + 8);
		const uint32_t height = ReadLe32(data + 12);
		const uint32_t pixelSize = ReadLe32(data + 16);
		if (data[21] != 0 || data[22] != 0 || data[23] != 0 ||
			(data[20] & ~0x01u) != 0 || width == 0 || height == 0 ||
			width > 16384u || height > 16384u)
		{
			image.error = "invalid TOTEX001 fields";
			return false;
		}
		const uint64_t expected = static_cast<uint64_t>(width) * height * 4u;
		if (expected != pixelSize || static_cast<uint64_t>(size) != 24u + expected)
		{
			image.error = "invalid TOTEX001 pixel size";
			return false;
		}
		image.width = width;
		image.height = height;
		image.rgba.assign(data + 24, data + size);
		return true;
	}

	bool DecodeUncompressed(const aiTexture* texture, Image& image)
	{
		const uint64_t count = static_cast<uint64_t>(texture->mWidth) * texture->mHeight;
		if (count == 0 || count > (1u << 28))
		{
			image.error = "invalid uncompressed texture dimensions";
			return false;
		}
		image.width = texture->mWidth;
		image.height = texture->mHeight;
		image.rgba.resize(static_cast<size_t>(count) * 4u);
		for (size_t i = 0; i < static_cast<size_t>(count); ++i)
		{
			const aiTexel& texel = texture->pcData[i];
			image.rgba[i * 4 + 0] = texel.r;
			image.rgba[i * 4 + 1] = texel.g;
			image.rgba[i * 4 + 2] = texel.b;
			image.rgba[i * 4 + 3] = texel.a;
		}
		return true;
	}

	Image DecodeTexture(const aiTexture* texture)
	{
		Image image;
		if (!texture || !texture->pcData)
		{
			image.error = "missing texture data";
			return image;
		}
		if (texture->mHeight != 0)
		{
			DecodeUncompressed(texture, image);
			return image;
		}
		const unsigned char* bytes = reinterpret_cast<const unsigned char*>(texture->pcData);
		const size_t size = texture->mWidth;
		if (size >= 8 && std::memcmp(bytes, "TOTEX001", 8) == 0)
		{
			DecodeTotex(bytes, size, image);
			return image;
		}
		DecodeWic(bytes, size, image);
		return image;
	}

	bool RawTextureEqual(const aiTexture* original, const aiTexture* cooked)
	{
		if (original->mHeight != cooked->mHeight || original->mWidth != cooked->mWidth)
			return false;
		if (!original->pcData || !cooked->pcData) return original->pcData == cooked->pcData;
		if (original->mHeight == 0)
		{
			return original->mWidth == cooked->mWidth &&
				std::memcmp(original->pcData, cooked->pcData, original->mWidth) == 0;
		}
		const size_t bytes = static_cast<size_t>(original->mWidth) * original->mHeight *
			sizeof(aiTexel);
		return std::memcmp(original->pcData, cooked->pcData, bytes) == 0;
	}

	void CompareTextures(Differ& differ, const aiScene* original, const aiScene* cooked)
	{
		if (original->mNumTextures != cooked->mNumTextures)
		{
			differ.Report("textures.count",
				"original " + NumU(original->mNumTextures) +
				" != cooked " + NumU(cooked->mNumTextures));
		}
		const unsigned count = std::min(original->mNumTextures, cooked->mNumTextures);
		for (unsigned i = 0; i < count; ++i)
		{
			const aiTexture* a = original->mTextures[i];
			const aiTexture* b = cooked->mTextures[i];
			std::string path = "texture[" + NumU(i) + "]";
			if (a) path += "(" + Quoted(a->mFilename.C_Str()) + ")";
			if (!a || !b)
			{
				differ.Report(path, std::string("original ") + (a ? "present" : "missing") +
					", cooked " + (b ? "present" : "missing"));
				continue;
			}
			if (RawTextureEqual(a, b)) continue;

			const Image ai = DecodeTexture(a);
			const Image bi = DecodeTexture(b);
			if (!ai.error.empty() || !bi.error.empty())
			{
				std::string detail = "original decode ";
				detail += ai.error.empty() ? "ok" : ai.error;
				detail += ", cooked decode ";
				detail += bi.error.empty() ? "ok" : bi.error;
				differ.Report(path + ".decode", detail);
				continue;
			}
			if (ai.width != bi.width || ai.height != bi.height)
			{
				differ.Report(path + ".size",
					"original " + NumU(ai.width) + "x" + NumU(ai.height) +
					" != cooked " + NumU(bi.width) + "x" + NumU(bi.height));
				continue;
			}
			size_t mismatched = 0;
			unsigned reported = 0;
			for (size_t p = 0; p < static_cast<size_t>(ai.width) * ai.height; ++p)
			{
				const unsigned char* ap = ai.rgba.data() + p * 4;
				const unsigned char* bp = bi.rgba.data() + p * 4;
				if (std::memcmp(ap, bp, 4) == 0) continue;
				++mismatched;
				if (reported >= 5) continue;
				++reported;
				const unsigned x = static_cast<unsigned>(p % ai.width);
				const unsigned y = static_cast<unsigned>(p / ai.width);
				char buffer[192];
				std::snprintf(buffer, sizeof(buffer),
					"pixel(%u,%u) original rgba(%u,%u,%u,%u) != cooked rgba(%u,%u,%u,%u)",
					x, y, ap[0], ap[1], ap[2], ap[3], bp[0], bp[1], bp[2], bp[3]);
				differ.Report(path + ".pixel", buffer);
			}
			if (mismatched > reported)
			{
				differ.Report(path + ".pixels",
					NumU(static_cast<unsigned>(mismatched)) + " differing pixels in total");
			}
		}
	}

	// ---- Materials and texture bindings ------------------------------------

	struct TextureBinding
	{
		enum class Kind { None, Embedded, Sidecar };
		Kind kind = Kind::None;
		unsigned embedded = 0;
		std::string sidecar;
		std::string raw;
	};

	std::string FoldAscii(std::string value)
	{
		for (char& c : value)
			if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		return value;
	}

	std::string NormalizeSlashes(std::string value)
	{
		for (char& c : value)
			if (c == '\\') c = '/';
		while (value.rfind("./", 0) == 0) value.erase(0, 2);
		return value;
	}

	std::string BaseName(const std::string& value)
	{
		const size_t slash = value.find_last_of('/');
		return slash == std::string::npos ? value : value.substr(slash + 1);
	}

	std::string SanitizeSidecarPath(const std::string& raw)
	{
		return FoldAscii(BaseName(NormalizeSlashes(raw)));
	}

	bool SidecarEquivalent(const std::string& originalRaw, const std::string& cookedRaw)
	{
		const std::string a = FoldAscii(NormalizeSlashes(originalRaw));
		const std::string b = FoldAscii(NormalizeSlashes(cookedRaw));
		if (a == b) return true;
		// A sanitizer may reduce the FBX path to its basename. It must not add
		// other directory components, traversal or absolute prefixes.
		if (b == BaseName(a)) return true;
		return false;
	}

	TextureBinding ResolveBinding(const aiScene* scene, const aiMaterial* material)
	{
		TextureBinding binding;
		aiString path;
		if (!material || material->GetTexture(aiTextureType_DIFFUSE, 0, &path) != AI_SUCCESS)
			return binding;
		binding.raw = path.C_Str();
		if (binding.raw.empty()) return binding;
		// ModelLoad stores embedded textures in a map keyed by filename, so a
		// later duplicate replaces an earlier one.
		bool embeddedFound = false;
		for (unsigned i = 0; i < scene->mNumTextures; ++i)
		{
			if (scene->mTextures[i] &&
				binding.raw == scene->mTextures[i]->mFilename.C_Str())
			{
				binding.kind = TextureBinding::Kind::Embedded;
				binding.embedded = i;
				embeddedFound = true;
			}
		}
		if (embeddedFound) return binding;
		binding.kind = TextureBinding::Kind::Sidecar;
		binding.sidecar = SanitizeSidecarPath(binding.raw);
		return binding;
	}

	std::string BindingText(const TextureBinding& binding)
	{
		switch (binding.kind)
		{
		case TextureBinding::Kind::None:
			return "none";
		case TextureBinding::Kind::Embedded:
			return "embedded[" + NumU(binding.embedded) + "] via " + Quoted(binding.raw);
		case TextureBinding::Kind::Sidecar:
			return "sidecar " + Quoted(binding.sidecar) + " via " + Quoted(binding.raw);
		}
		return "unknown";
	}

	bool BindingEqual(const TextureBinding& original, const TextureBinding& cooked)
	{
		if (original.kind != cooked.kind) return false;
		if (original.kind == TextureBinding::Kind::Embedded)
			return original.embedded == cooked.embedded;
		if (original.kind == TextureBinding::Kind::Sidecar)
			return SidecarEquivalent(original.raw, cooked.raw);
		return true;
	}

	void CompareMaterials(Differ& differ, const aiScene* original, const aiScene* cooked)
	{
		if (original->mNumMaterials != cooked->mNumMaterials)
		{
			differ.Report("materials.count",
				"original " + NumU(original->mNumMaterials) +
				" != cooked " + NumU(cooked->mNumMaterials));
		}
		const unsigned count = std::min(original->mNumMaterials, cooked->mNumMaterials);
		for (unsigned i = 0; i < count; ++i)
		{
			const aiMaterial* a = original->mMaterials[i];
			const aiMaterial* b = cooked->mMaterials[i];
			const std::string path = "material[" + NumU(i) + "]";
			if (!a || !b)
			{
				differ.Report(path, std::string("original ") + (a ? "present" : "missing") +
					", cooked " + (b ? "present" : "missing"));
				continue;
			}
			aiColor3D ac(0.0f, 0.0f, 0.0f);
			aiColor3D bc(0.0f, 0.0f, 0.0f);
			a->Get(AI_MATKEY_COLOR_DIFFUSE, ac);
			b->Get(AI_MATKEY_COLOR_DIFFUSE, bc);
			const aiVector3D av(ac.r, ac.g, ac.b);
			const aiVector3D bv(bc.r, bc.g, bc.b);
			CompareVec3(differ, path + ".diffuseColor", av, bv);

			const TextureBinding ab = ResolveBinding(original, a);
			const TextureBinding bb = ResolveBinding(cooked, b);
			if (!BindingEqual(ab, bb))
			{
				differ.Report(path + ".diffuseTexture",
					"original " + BindingText(ab) + " != cooked " + BindingText(bb));
			}
		}
	}

	// ---- Top-level comparison ----------------------------------------------

	std::filesystem::path Utf8Path(const std::string& path)
	{
		return std::filesystem::u8path(path);
	}

	bool IsAnimatedFileName(const std::string& path)
	{
		std::string name = FoldAscii(Utf8Path(path).filename().string());
		static const char* const kAnimated[] = {
			"red_arm003.fbx",
			"blue_arm003.fbx",
			"lpsp_tpc_red_004.fbx",
			"lpsp_tpc_blue_003.fbx",
		};
		for (const char* animated : kAnimated)
			if (name == animated) return true;
		return false;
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

	bool StartsWithTomodel1(const std::string& path, std::string& error)
	{
		std::ifstream in(Utf8Path(path), std::ios::binary);
		if (!in)
		{
			error = "cannot open cooked file";
			return false;
		}
		char magic[8] = {};
		if (!in.read(magic, sizeof(magic)))
		{
			error = "cooked file is too short";
			return false;
		}
		if (std::memcmp(magic, "TOMODEL1", 8) != 0)
		{
			error = "cooked file does not start with TOMODEL1";
			return false;
		}
		return true;
	}

	const aiScene* ImportCookedModel(const std::string& path, unsigned flags)
	{
		return ModelAssetIo::ImportScene(path.c_str(), flags);
	}

	void CompareScenes(Differ& differ, const aiScene* original, const aiScene* cooked)
	{
		std::set<std::string> boneNames;
		for (unsigned m = 0; m < original->mNumMeshes; ++m)
		{
			const aiMesh* mesh = original->mMeshes[m];
			if (!mesh) continue;
			for (unsigned b = 0; b < mesh->mNumBones; ++b)
				if (mesh->mBones[b]) boneNames.insert(mesh->mBones[b]->mName.C_Str());
		}

		if (!original->mRootNode || !cooked->mRootNode)
		{
			differ.Report("root", std::string("original ") +
				(original->mRootNode ? "present" : "missing") + ", cooked " +
				(cooked->mRootNode ? "present" : "missing"));
		}
		else
		{
			CompareNode(differ, original->mRootNode, cooked->mRootNode,
				std::string(), 0);
		}

		if (original->mNumMeshes != cooked->mNumMeshes)
		{
			differ.Report("meshes.count",
				"original " + NumU(original->mNumMeshes) +
				" != cooked " + NumU(cooked->mNumMeshes));
		}
		const unsigned meshes = std::min(original->mNumMeshes, cooked->mNumMeshes);
		for (unsigned i = 0; i < meshes; ++i)
			CompareMesh(differ, i, original->mMeshes[i], cooked->mMeshes[i]);

		CompareAnimations(differ, original, cooked, boneNames);
		CompareMaterials(differ, original, cooked);
		CompareTextures(differ, original, cooked);
	}
}

int main(int argc, char** argv)
{
	if (argc != 3)
	{
		std::fprintf(stderr, "usage: %s <original.fbx> <cooked.tomodel>\n",
			argc > 0 ? argv[0] : "test_model_parity");
		return 2;
	}
	const std::string originalPath = argv[1];
	const std::string cookedPath = argv[2];
	const bool animated = IsAnimatedFileName(originalPath);
	const unsigned flags = FlagsFor(animated);

	std::string magicError;
	if (!StartsWithTomodel1(cookedPath, magicError))
	{
		std::fprintf(stderr, "ERROR: %s: %s\n", cookedPath.c_str(), magicError.c_str());
		return 1;
	}

	const aiScene* original = aiImportFile(originalPath.c_str(), flags);
	if (!original)
	{
		std::fprintf(stderr, "ERROR: cannot import original %s: %s\n",
			originalPath.c_str(), aiGetErrorString());
		return 1;
	}

	const aiScene* imported = ImportCookedModel(cookedPath, flags);
	if (!imported)
	{
		const char* reason = ModelAssetIo::ImportError();
		std::fprintf(stderr, "ERROR: cannot import cooked %s: %s\n",
			cookedPath.c_str(), reason ? reason : "unknown error");
		aiReleaseImport(original);
		return 1;
	}

	Differ differ;
	CompareScenes(differ, original, imported);
	aiReleaseImport(original);
	aiReleaseImport(imported);

	std::printf("%s %s: %s vs %s (%d difference%s)\n",
		differ.count == 0 ? "OK" : "FAIL",
		animated ? "animated" : "static",
		originalPath.c_str(), cookedPath.c_str(),
		differ.count, differ.count == 1 ? "" : "s");
	return differ.count == 0 ? 0 : 1;
}
