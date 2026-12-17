#include "model_ani.h"
#include "asset_fallback.h"
#include "cube.h"
#include "direct3d.h"
#include "texture.h"
#include "shader_3d_ani.h"
#include "model_asset_io.h"
#include "WICTextureLoader11.h"
#include "color_math.h"
#include <iostream>
#include <set>

using namespace DirectX;

namespace
{
	int g_TextureWhiteAni = -1;

	XMFLOAT4X4 ToXMFLOAT4X4(const aiMatrix4x4& aiMat)
	{
		// Assimp is column-major; DirectXMath is row-major.
		return XMFLOAT4X4(
			aiMat.a1, aiMat.b1, aiMat.c1, aiMat.d1,
			aiMat.a2, aiMat.b2, aiMat.c2, aiMat.d2,
			aiMat.a3, aiMat.b3, aiMat.c3, aiMat.d3,
			aiMat.a4, aiMat.b4, aiMat.c4, aiMat.d4
		);
	}

	XMMATRIX ToXMMATRIX(const aiMatrix4x4& aiMat)
	{
		// Assimp is column-major; DirectXMath is row-major.
		return XMMATRIX(
			aiMat.a1, aiMat.b1, aiMat.c1, aiMat.d1,
			aiMat.a2, aiMat.b2, aiMat.c2, aiMat.d2,
			aiMat.a3, aiMat.b3, aiMat.c3, aiMat.d3,
			aiMat.a4, aiMat.b4, aiMat.c4, aiMat.d4
		);
	}
	
	template <typename T>
	int FindKeyIndex(double animationTime, const std::vector<T>& keys)
	{
		for (size_t i = 0; i < keys.size() - 1; i++)
		{
			if (animationTime < keys[i + 1].time)
				return (int)i;
		}
		return 0;
	}
}

MODEL_ANI* ModelAni_Load(const char* FileName)
{
	MODEL_ANI* model = new MODEL_ANI;

	unsigned int flags = aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_FlipUVs | aiProcess_JoinIdenticalVertices | aiProcess_LimitBoneWeights | aiProcess_ConvertToLeftHanded;
	model->AiScene = ModelAssetIo::ImportScene(FileName, flags);

	// Licensed art a public clone lacks. The placeholder keeps the real clip
	// list, so state machines timed by clip progress behave as with the model.
	if (!model->AiScene)
	{
		AssetFallback_ReportMissing(FileName, ModelAssetIo::ImportError());
		const std::vector<AssetFallbackClip>& clips = AssetFallback_GetClips(FileName);
		const bool hasBounds = AssetFallback_GetModelBounds(FileName, &model->LocalMin, &model->LocalMax);
		if (clips.empty() && !hasBounds)
		{
			delete model;
			return nullptr;
		}
		for (const AssetFallbackClip& clip : clips)
		{
			Animation anim;
			anim.name = clip.name;
			anim.duration = clip.duration;
			anim.ticksPerSecond = clip.ticksPerSecond;
			model->Animations.push_back(anim);
		}
		XMStoreFloat4x4(&model->GlobalInverseTransform, XMMatrixIdentity());
		if (g_TextureWhiteAni == -1)
			g_TextureWhiteAni = Texture_LoadFromFile(L"resource/texture/white.png");
		return model;
	}

	XMFLOAT4X4 rootTransform = ToXMFLOAT4X4(model->AiScene->mRootNode->mTransformation);
	XMMATRIX globalInv = XMMatrixInverse(nullptr, XMLoadFloat4x4(&rootTransform));

	XMStoreFloat4x4(&model->GlobalInverseTransform, globalInv);

	std::string modelPath(FileName);
	size_t pos = modelPath.find_last_of("/\\");
	std::string directory = (pos != std::string::npos) ? modelPath.substr(0, pos) : "";
	
	// Embedded textures
	for (unsigned int i = 0; i < model->AiScene->mNumTextures; i++)
	{
		aiTexture* aitexture = model->AiScene->mTextures[i];
		ID3D11ShaderResourceView* texture = nullptr;
		ID3D11Resource* resource = nullptr;
		ModelAssetIo::CreateEmbeddedTexture(Direct3D_GetDevice(), Direct3D_GetDeviceContext(), aitexture, &resource, &texture, WIC_LOADER_FORCE_SRGB);
		if(texture) {
			resource->Release();
			model->Textures[aitexture->mFilename.data] = texture;
		}
	}

	// Diffuse textures on disk, relative to the model's directory
	for (unsigned int m = 0; m < model->AiScene->mNumMaterials; m++)
	{
		aiString filename;
		aiMaterial* mat = model->AiScene->mMaterials[m];
		if (mat->GetTexture(aiTextureType_DIFFUSE, 0, &filename) == AI_SUCCESS)
		{
			if (model->Textures.find(filename.C_Str()) == model->Textures.end())
			{
				std::string texPath = directory + "/" + filename.C_Str();
				
				int len = MultiByteToWideChar(CP_UTF8, 0, texPath.c_str(), -1, nullptr, 0);
				wchar_t* wpath = new wchar_t[len];
				MultiByteToWideChar(CP_UTF8, 0, texPath.c_str(), -1, wpath, len);
				
				ID3D11ShaderResourceView* texture = nullptr;
				ID3D11Resource* resource = nullptr;
				CreateWICTextureFromFileEx(Direct3D_GetDevice(), Direct3D_GetDeviceContext(), wpath, 0, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, WIC_LOADER_FORCE_SRGB, &resource, &texture);
				delete[] wpath;
				
				if (texture) {
					resource->Release();
					model->Textures[filename.C_Str()] = texture;
				}
			}
		}
	}
	
	// Diffuse colours are authored in sRGB; decode once at load so ModelAni_Draw
	// uses the linear values (see model.cpp for the same rule).
	model->MaterialDiffuse.resize(model->AiScene->mNumMaterials, XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f));
	for (unsigned int i = 0; i < model->AiScene->mNumMaterials; i++)
	{
		aiColor3D color(0.0f, 0.0f, 0.0f);
		model->AiScene->mMaterials[i]->Get(AI_MATKEY_COLOR_DIFFUSE, color);
		const XMFLOAT3 linear = ColorMath::SrgbToLinear({ color.r, color.g, color.b });
		model->MaterialDiffuse[i] = { linear.x, linear.y, linear.z, 1.0f };
	}

	if (g_TextureWhiteAni == -1)
		g_TextureWhiteAni = Texture_LoadFromFile(L"resource/texture/white.png");


	model->Meshes.resize(model->AiScene->mNumMeshes);
	for (unsigned int m = 0; m < model->AiScene->mNumMeshes; m++)
	{
		aiMesh* mesh = model->AiScene->mMeshes[m];
		std::vector<Vertex3D_Ani> vertices(mesh->mNumVertices);
		std::vector<unsigned int> indices;

		for (unsigned int v = 0; v < mesh->mNumVertices; v++)
		{
			vertices[v].position = XMFLOAT3(mesh->mVertices[v].x , mesh->mVertices[v].y , mesh->mVertices[v].z);
			vertices[v].normal = XMFLOAT3(mesh->mNormals[v].x, mesh->mNormals[v].y, mesh->mNormals[v].z);
			if (mesh->mTextureCoords[0])
				vertices[v].uv = XMFLOAT2(mesh->mTextureCoords[0][v].x, mesh->mTextureCoords[0][v].y);
			else
				vertices[v].uv = XMFLOAT2(0, 0);
			vertices[v].color = XMFLOAT4(1, 1, 1, 1);
			
			vertices[v].weights = XMFLOAT4(0, 0, 0, 0);
			vertices[v].bones = XMUINT4(0, 0, 0, 0);
		}

		for (unsigned int b = 0; b < mesh->mNumBones; b++)
		{
			aiBone* bone = mesh->mBones[b];
			std::string boneName = bone->mName.C_Str();
			int boneIndex = 0;

			if (model->BoneMapping.find(boneName) == model->BoneMapping.end())
			{
				boneIndex = (int)model->Bones.size();
				Bone newBone;
				newBone.name = boneName;
				newBone.offsetMatrix = ToXMFLOAT4X4(bone->mOffsetMatrix);
				XMStoreFloat4x4(&newBone.localMatrix, XMMatrixIdentity());
				model->Bones.push_back(newBone);
				model->BoneMapping[boneName] = boneIndex;
			}
			else
			{
				boneIndex = model->BoneMapping[boneName];
			}

			for (unsigned int w = 0; w < bone->mNumWeights; w++)
			{
				unsigned int vertexId = bone->mWeights[w].mVertexId;
				float weight = bone->mWeights[w].mWeight;
				
				// First free of the four influence slots
				if (vertices[vertexId].weights.x == 0.0f) {
					vertices[vertexId].weights.x = weight;
					vertices[vertexId].bones.x = boneIndex;
				} else if (vertices[vertexId].weights.y == 0.0f) {
					vertices[vertexId].weights.y = weight;
					vertices[vertexId].bones.y = boneIndex;
				} else if (vertices[vertexId].weights.z == 0.0f) {
					vertices[vertexId].weights.z = weight;
					vertices[vertexId].bones.z = boneIndex;
				} else if (vertices[vertexId].weights.w == 0.0f) {
					vertices[vertexId].weights.w = weight;
					vertices[vertexId].bones.w = boneIndex;
				}
			}
		}

		// Normalize; vertices with no weights follow bone 0.
		for (auto& v : vertices)
		{
			float totalWeight = v.weights.x + v.weights.y + v.weights.z + v.weights.w;
			if (totalWeight > 0.0f)
			{
				v.weights.x /= totalWeight;
				v.weights.y /= totalWeight;
				v.weights.z /= totalWeight;
				v.weights.w /= totalWeight;
			}
			else
			{
				v.weights.x = 1.0f;
				v.bones.x = 0; 
			}
		}

		for (unsigned int f = 0; f < mesh->mNumFaces; f++)
		{
			aiFace face = mesh->mFaces[f];
			for (unsigned int i = 0; i < face.mNumIndices; i++)
				indices.push_back(face.mIndices[i]);
		}

		D3D11_BUFFER_DESC bd{};
		bd.Usage = D3D11_USAGE_DEFAULT;
		bd.ByteWidth = sizeof(Vertex3D_Ani) * (UINT)vertices.size();
		bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		D3D11_SUBRESOURCE_DATA sd{};
		sd.pSysMem = vertices.data();
		Direct3D_GetDevice()->CreateBuffer(&bd, &sd, &model->Meshes[m].VertexBuffer);

		bd.ByteWidth = sizeof(unsigned int) * (UINT)indices.size();
		bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
		sd.pSysMem = indices.data();
		Direct3D_GetDevice()->CreateBuffer(&bd, &sd, &model->Meshes[m].IndexBuffer);

		model->Meshes[m].IndexCount = (unsigned int)indices.size();
		model->Meshes[m].MaterialIndex = mesh->mMaterialIndex;
	}

	struct NodeTraverser {
		MODEL_ANI* model;
		void Traverse(aiNode* node, int parentIndex) {
			std::string nodeName = node->mName.C_Str();
			int boneIndex = -1;
			
			if (model->BoneMapping.count(nodeName)) {
				boneIndex = model->BoneMapping[nodeName];
				model->Bones[boneIndex].parentIndex = parentIndex;
				
				// The node transform is the bone's bind pose.
				XMMATRIX transform = ToXMMATRIX(node->mTransformation);
				XMStoreFloat4x4(&model->Bones[boneIndex].localMatrix, transform);

				if (parentIndex != -1) {
					model->Bones[parentIndex].children.push_back(boneIndex);
				}
			}
			
			for (unsigned int i = 0; i < node->mNumChildren; i++) {
				Traverse(node->mChildren[i], boneIndex != -1 ? boneIndex : parentIndex);
			}
		}
	};
	NodeTraverser traverser{model};
	traverser.Traverse(model->AiScene->mRootNode, -1);

	for (unsigned int i = 0; i < model->AiScene->mNumAnimations; i++)
	{
		aiAnimation* aiAnim = model->AiScene->mAnimations[i];
		Animation anim;
		anim.name = aiAnim->mName.C_Str();
		anim.duration = aiAnim->mDuration;
		anim.ticksPerSecond = aiAnim->mTicksPerSecond != 0 ? aiAnim->mTicksPerSecond : 25.0f;

		for (unsigned int c = 0; c < aiAnim->mNumChannels; c++)
		{
			aiNodeAnim* channel = aiAnim->mChannels[c];
			AnimationChannel ch;
			ch.boneName = channel->mNodeName.C_Str();
			if (model->BoneMapping.count(ch.boneName))
			{
				ch.boneIndex = model->BoneMapping[ch.boneName];
				
				for (unsigned int k = 0; k < channel->mNumPositionKeys; k++) {
					ch.positionKeys.push_back({ channel->mPositionKeys[k].mTime, XMFLOAT3(channel->mPositionKeys[k].mValue.x, channel->mPositionKeys[k].mValue.y, channel->mPositionKeys[k].mValue.z) });
				}
				for (unsigned int k = 0; k < channel->mNumRotationKeys; k++) {
					ch.rotationKeys.push_back({ channel->mRotationKeys[k].mTime, XMFLOAT4(channel->mRotationKeys[k].mValue.x, channel->mRotationKeys[k].mValue.y, channel->mRotationKeys[k].mValue.z, channel->mRotationKeys[k].mValue.w) });
				}
				for (unsigned int k = 0; k < channel->mNumScalingKeys; k++) {
					ch.scalingKeys.push_back({ channel->mScalingKeys[k].mTime, XMFLOAT3(channel->mScalingKeys[k].mValue.x, channel->mScalingKeys[k].mValue.y, channel->mScalingKeys[k].mValue.z) });
				}
				anim.channels.push_back(ch);
			}
		}
		model->Animations.push_back(anim);
	}

	return model;
}

void ModelAni_Release(MODEL_ANI* model)
{
	if (!model) return;
	for (auto& mesh : model->Meshes) {
		if (mesh.VertexBuffer) mesh.VertexBuffer->Release();
		if (mesh.IndexBuffer) mesh.IndexBuffer->Release();
	}
	for (auto& pair : model->Textures) {
		if (pair.second) pair.second->Release();
	}
	if (model->AiScene) aiReleaseImport(model->AiScene);
	delete model;
}

void ModelAni_DrawPlaceholder(MODEL_ANI* model, const DirectX::XMMATRIX& mtxW, const DirectX::XMFLOAT4& color)
{
	if (!model || model->AiScene) return;
	const XMFLOAT3& mn = model->LocalMin;
	const XMFLOAT3& mx = model->LocalMax;
	const XMMATRIX box = XMMatrixScaling(mx.x - mn.x, mx.y - mn.y, mx.z - mn.z)
	                   * XMMatrixTranslation((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f);
	Cube_Draw(g_TextureWhiteAni, box * mtxW, color);
}

void ModelAni_Draw(MODEL_ANI* model, const DirectX::XMMATRIX& mtxW, Animator* animator, bool isBlender)
{
	if (!model || !model->AiScene) return;
	Shader_3D_Ani_Begin();

	XMMATRIX mtxWorld = mtxW;

	if (isBlender)
	{
		mtxWorld = XMMatrixRotationX(XMConvertToRadians(90.0f)) * mtxW;
	}

	Shader_3D_Ani_SetWorldMatrix(mtxWorld);

	if (animator)
	{
		const auto& boneMatrices = animator->GetFinalBoneMatrices();
		Shader_3D_Ani_SetBoneMatrices(boneMatrices.data(), (int)boneMatrices.size());
	}
	
	Direct3D_GetDeviceContext()->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	
	for (const auto& mesh : model->Meshes)
	{
		aiMaterial* mat = model->AiScene->mMaterials[mesh.MaterialIndex];
		aiString texPath;
		if (mat->GetTexture(aiTextureType_DIFFUSE, 0, &texPath) == AI_SUCCESS)
		{
			if (model->Textures.count(texPath.C_Str()))
			{
				Direct3D_GetDeviceContext()->PSSetShaderResources(0, 1, &model->Textures[texPath.C_Str()]);
				Shader_3D_Ani_SetColor(XMFLOAT4(1, 1, 1, 1));
			}
		}
		else
		{
			Texture_Set(g_TextureWhiteAni);
			Shader_3D_Ani_SetColor(model->MaterialDiffuse[mesh.MaterialIndex]);
		}
		
		UINT stride = sizeof(Vertex3D_Ani);
		UINT offset = 0;
		Direct3D_GetDeviceContext()->IASetVertexBuffers(0, 1, &mesh.VertexBuffer, &stride, &offset);
		Direct3D_GetDeviceContext()->IASetIndexBuffer(mesh.IndexBuffer, DXGI_FORMAT_R32_UINT, 0);
		
		Direct3D_GetDeviceContext()->DrawIndexed(mesh.IndexCount, 0, 0);
	}
}
