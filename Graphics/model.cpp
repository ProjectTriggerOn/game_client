#include <cassert>
#include <cfloat>
#include <vector>
#include "direct3d.h"
#include "texture.h"
#include "model.h"
#include "color_math.h"
#include "asset_fallback.h"
#include "cube.h"
#include <DirectXMath.h>

#include "shader_3d.h"
#include "shader_3d_unlit.h"
using namespace DirectX;
#include "model_asset_io.h"
#include "WICTextureLoader11.h"


struct Vertex3D
{
	XMFLOAT3 position;
	XMFLOAT3 normal;
	XMFLOAT4 color;
	XMFLOAT2 uv;
};

namespace
{
	int g_TextureWhite = -1;

	// Stand-in boxes for missing props: a neutral grey that reads under the
	// map's lighting without being mistaken for any real material.
	const XMFLOAT4 kPlaceholderColor = { 0.62f, 0.61f, 0.58f, 1.0f };
	XMFLOAT3 ConvertPosition(const aiVector3D& src, bool isBlender)
	{
		if (!isBlender)
			return XMFLOAT3(src.x, src.y, src.z);
		return XMFLOAT3(src.x, -src.z, src.y); // Blender Z-up to DirectX Y-up
	}

	XMFLOAT3 ConvertNormal(const aiVector3D& src, bool isBlender)
	{
		if (!isBlender)
			return XMFLOAT3(src.x, src.y, src.z);
		return XMFLOAT3(src.x, -src.z, src.y);
	}

	// Assimp leaves an FBX's axis and unit conversion in the node hierarchy, and
	// ModelDraw never walks nodes, so a centimetre Z-up prop would draw lying down
	// at 1/100 scale. This collects each mesh's accumulated node transform for
	// ModelLoad to bake. A mesh shared by several nodes keeps the last one's.
	void CollectMeshTransforms(const aiNode* node, const aiMatrix4x4& parent,
	                           std::vector<aiMatrix4x4>& out)
	{
		const aiMatrix4x4 world = parent * node->mTransformation;
		for (unsigned int i = 0; i < node->mNumMeshes; i++)
		{
			const unsigned int meshIndex = node->mMeshes[i];
			if (meshIndex < out.size()) out[meshIndex] = world;
		}
		for (unsigned int c = 0; c < node->mNumChildren; c++)
			CollectMeshTransforms(node->mChildren[c], world, out);
	}
}



MODEL* ModelLoad(const char* FileName, float scale, bool isBlender,
                 bool bakeNodeTransforms)
{
	MODEL* model = new MODEL;

	// aiProcess_GenBoundingBoxes is 0x80000000, so the OR'd flags are a negative
	// int; the cast avoids C4245.
	model->AiScene = ModelAssetIo::ImportScene(FileName, static_cast<unsigned int>(aiProcessPreset_TargetRealtime_MaxQuality | aiProcess_ConvertToLeftHanded | aiProcess_GenBoundingBoxes));

	// A map can reference an FBX the install lacks (licensed art is not in a
	// public clone). Callers either skip the model or ask for a placeholder.
	if (!model->AiScene) {
		AssetFallback_ReportMissing(FileName, ModelAssetIo::ImportError());
		delete model;
		return nullptr;
	}

	model->VertexBuffer = new ID3D11Buffer * [model->AiScene->mNumMeshes];
	model->IndexBuffer = new ID3D11Buffer * [model->AiScene->mNumMeshes];

	// Identity unless the caller opts in; see CollectMeshTransforms.
	std::vector<aiMatrix4x4> meshTransform(model->AiScene->mNumMeshes);
	if (bakeNodeTransforms)
		CollectMeshTransforms(model->AiScene->mRootNode, aiMatrix4x4(), meshTransform);

	aiVector3D bakedMin( FLT_MAX,  FLT_MAX,  FLT_MAX);
	aiVector3D bakedMax(-FLT_MAX, -FLT_MAX, -FLT_MAX);


	for (unsigned int m = 0; m < model->AiScene->mNumMeshes; m++)
	{
		aiMesh* mesh = model->AiScene->mMeshes[m];


		{
			Vertex3D* vertex = new Vertex3D[mesh->mNumVertices];

			// Either may be missing: aiProcess_SortByPType can produce a sub-mesh
			// with no UV set, and some assets have no normals.
			const aiVector3D* uv0     = mesh->mTextureCoords[0];
			const aiVector3D* normals = mesh->mNormals;

			for (unsigned int v = 0; v < mesh->mNumVertices; v++)
			{
				XMFLOAT3 pos = ConvertPosition(meshTransform[m] * mesh->mVertices[v], isBlender);
				vertex[v].position = XMFLOAT3(pos.x * scale, pos.y * scale, pos.z * scale);
				// Rotation/scale part only. Node transforms here are rotation plus
				// uniform scale, so renormalizing stands in for the inverse-transpose.
				aiVector3D rawNormal = normals ? aiMatrix3x3(meshTransform[m]) * normals[v]
				                               : aiVector3D(0.0f, 1.0f, 0.0f);
				if (rawNormal.SquareLength() > 0.0f) rawNormal.Normalize();
				XMFLOAT3 normal = ConvertNormal(rawNormal, isBlender);
				vertex[v].normal = normal;
				vertex[v].uv = uv0 ? XMFLOAT2(uv0[v].x, uv0[v].y) : XMFLOAT2(0.0f, 0.0f);
				vertex[v].color = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);

				const XMFLOAT3& bp = vertex[v].position;
				if (bp.x < bakedMin.x) bakedMin.x = bp.x;
				if (bp.y < bakedMin.y) bakedMin.y = bp.y;
				if (bp.z < bakedMin.z) bakedMin.z = bp.z;
				if (bp.x > bakedMax.x) bakedMax.x = bp.x;
				if (bp.y > bakedMax.y) bakedMax.y = bp.y;
				if (bp.z > bakedMax.z) bakedMax.z = bp.z;
			}

			D3D11_BUFFER_DESC bd;
			ZeroMemory(&bd, sizeof(bd));
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.ByteWidth = sizeof(Vertex3D) * mesh->mNumVertices;
			bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
			bd.CPUAccessFlags = 0;
			D3D11_SUBRESOURCE_DATA sd;
			ZeroMemory(&sd, sizeof(sd));
			sd.pSysMem = vertex;

			Direct3D_GetDevice()->CreateBuffer(&bd, &sd, &model->VertexBuffer[m]);

			delete[] vertex;
		}



		{
			// Count all face triangles; polygon faces are split into triangles.
			unsigned int numTriangles = 0;
			for (unsigned int f = 0; f < mesh->mNumFaces; f++) {
				const aiFace* face = &mesh->mFaces[f];
				if (face->mNumIndices >= 3) {
					numTriangles += (face->mNumIndices - 2);
				}
			}
			unsigned int* index = new unsigned int[numTriangles * 3];
			unsigned int idx = 0;
			for (unsigned int f = 0; f < mesh->mNumFaces; f++) {
				const aiFace* face = &mesh->mFaces[f];
				if (face->mNumIndices < 3) {
					continue;
				}
				// Fan triangulation.
				for (unsigned int t = 0; t < face->mNumIndices - 2; t++) {
					index[idx * 3 + 0] = face->mIndices[0];
					index[idx * 3 + 1] = face->mIndices[t + 1];
					index[idx * 3 + 2] = face->mIndices[t + 2];
					idx++;
				}
			}

			D3D11_BUFFER_DESC bd;
			ZeroMemory(&bd, sizeof(bd));
			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.ByteWidth = sizeof(unsigned int) * numTriangles * 3;
			bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
			bd.CPUAccessFlags = 0;

			D3D11_SUBRESOURCE_DATA sd;
			ZeroMemory(&sd, sizeof(sd));
			sd.pSysMem = index;

			Direct3D_GetDevice()->CreateBuffer(&bd, &sd, &model->IndexBuffer[m]);

			delete[] index;
		}

	}

	// No vertices: an empty box rather than an inverted one.
	if (bakedMin.x > bakedMax.x) { bakedMin = aiVector3D(0.0f, 0.0f, 0.0f); bakedMax = bakedMin; }
	model->LocalMin = XMFLOAT3(bakedMin.x, bakedMin.y, bakedMin.z);
	model->LocalMax = XMFLOAT3(bakedMax.x, bakedMax.y, bakedMax.z);

	// FBX material colours are authored in sRGB; decode each material's diffuse
	// colour once here so ModelDraw / ModelDrawUnlit hand linear values to the
	// shaders. Pure-colour materials without a texture rely on this for their
	// hue in the linear lighting pipeline.
	model->MaterialDiffuse.resize(model->AiScene->mNumMaterials, XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f));
	for (unsigned int i = 0; i < model->AiScene->mNumMaterials; i++)
	{
		aiColor3D diffuse(0.0f, 0.0f, 0.0f);
		model->AiScene->mMaterials[i]->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse);
		const XMFLOAT3 linear = ColorMath::SrgbToLinear({ diffuse.r, diffuse.g, diffuse.b });
		model->MaterialDiffuse[i] = { linear.x, linear.y, linear.z, 1.0f };
	}

	g_TextureWhite = Texture_LoadFromFile(L"resource/texture/white.png");

	for (unsigned int i = 0; i < model->AiScene->mNumTextures; i++)
	{
		aiTexture* aitexture = model->AiScene->mTextures[i];

		ID3D11ShaderResourceView* texture;
		ID3D11Resource* resource;

		ModelAssetIo::CreateEmbeddedTexture(
			Direct3D_GetDevice(),
			Direct3D_GetDeviceContext(),
			aitexture,
			&resource,
			&texture,
			WIC_LOADER_FORCE_SRGB);

		assert(texture);

		resource->Release(); // the shader resource view keeps the texture alive

		model->Texture[aitexture->mFilename.data] = texture;
	}

	const std::string modelPath(FileName);


	size_t pos = modelPath.find_last_of("/\\");
	std::string directory;


	if (pos != std::string::npos)
	{
		directory = modelPath.substr(0, pos);
	}
	else
	{
		directory = "";
	}

	for (unsigned int m = 0; m < model->AiScene->mNumMeshes; m++)
	{
		aiString filename;
		aiMaterial* aiMaterial = model->AiScene->mMaterials[model->AiScene->mMeshes[m]->mMaterialIndex];
		aiMaterial->GetTexture(aiTextureType_DIFFUSE, 0, &filename);

		if (filename.length == 0)
		{
			continue;
		}
		if (model->Texture.count(filename.C_Str()))
		{
			continue;
		}

		ID3D11ShaderResourceView* texture;
		ID3D11Resource* resource;

		std::string texFileName = directory + "/" + filename.C_Str();
		int len = MultiByteToWideChar(
			CP_UTF8,
			0,
			texFileName.c_str(),
			-1,
			nullptr,
			0);
		wchar_t* pWideFileName = new wchar_t[len];
		MultiByteToWideChar(
			CP_UTF8,
			0,
			texFileName.c_str(),
			-1,
			pWideFileName,
			len);
		texture = nullptr;
		resource = nullptr;
		const HRESULT hr = CreateWICTextureFromFileEx(
			Direct3D_GetDevice(),
			Direct3D_GetDeviceContext(),
			pWideFileName,
			0, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0,
			WIC_LOADER_FORCE_SRGB,
			&resource,
			&texture);
		delete[] pWideFileName;
		// A missing sidecar texture is skipped, not cached, so the mesh falls
		// back to white plus its material colour.
		if (FAILED(hr) || !texture)
		{
			AssetFallback_ReportMissing(texFileName.c_str(), "drawing the mesh untextured");
			if (resource) resource->Release();
			continue;
		}
		resource->Release(); // the shader resource view keeps the texture alive
		model->Texture[filename.C_Str()] = texture;

	}

	return model;
}

MODEL* ModelCreatePlaceholder(const char* FileName)
{
	MODEL* model = new MODEL;
	model->VertexBuffer = nullptr;
	model->IndexBuffer = nullptr;
	// Without a table entry, a 1 m box standing on the origin keeps the prop
	// visible where the map put it.
	if (!AssetFallback_GetModelBounds(FileName, &model->LocalMin, &model->LocalMax))
	{
		model->LocalMin = XMFLOAT3(-0.5f, 0.0f, -0.5f);
		model->LocalMax = XMFLOAT3(0.5f, 1.0f, 0.5f);
	}
	g_TextureWhite = Texture_LoadFromFile(L"resource/texture/white.png");
	return model;
}


void ModelRelease(MODEL* model)
{
	if (model->AiScene)
	{
		for (unsigned int m = 0; m < model->AiScene->mNumMeshes; m++)
		{
			model->VertexBuffer[m]->Release();
			model->IndexBuffer[m]->Release();
		}
	}

	delete[] model->VertexBuffer;
	delete[] model->IndexBuffer;


	for (std::pair<const std::string, ID3D11ShaderResourceView*> pair : model->Texture)
	{
		pair.second->Release();
	}


	if (model->AiScene) aiReleaseImport(model->AiScene);


	delete model;
}

void ModelDraw(MODEL* model, const DirectX::XMMATRIX& mtxW)
{
	if (!model->AiScene)
	{
		const XMFLOAT3& mn = model->LocalMin;
		const XMFLOAT3& mx = model->LocalMax;
		const XMMATRIX box = XMMatrixScaling(mx.x - mn.x, mx.y - mn.y, mx.z - mn.z)
		                   * XMMatrixTranslation((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f);
		Cube_Draw(g_TextureWhite, box * mtxW, kPlaceholderColor);
		return;
	}

	Shader_3D_Begin();
	Shader_3D_SetWorldMatrix(mtxW);
	Direct3D_GetDeviceContext()->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	for (unsigned int m = 0; m < model->AiScene->mNumMeshes; m++)
	{
		const unsigned int materialIndex = model->AiScene->mMeshes[m]->mMaterialIndex;
		aiString texture;
		aiMaterial* aiMaterial = model->AiScene->mMaterials[materialIndex];
		aiMaterial->GetTexture(aiTextureType_DIFFUSE, 0, &texture);

		auto texIt = model->Texture.find(texture.data);
		if (texIt != model->Texture.end())
		{
			Direct3D_GetDeviceContext()->PSSetShaderResources(0, 1, &texIt->second);
		}
		else
		{
			Texture_Set(g_TextureWhite);
		}
		// Already linear (decoded at load); set once for both branches.
		Shader_3D_SetColor(model->MaterialDiffuse[materialIndex]);

		UINT stride = sizeof(Vertex3D);
		UINT offset = 0;
		Direct3D_GetDeviceContext()->IASetVertexBuffers(0, 1, &model->VertexBuffer[m], &stride, &offset);
		Direct3D_GetDeviceContext()->IASetIndexBuffer(model->IndexBuffer[m], DXGI_FORMAT_R32_UINT, 0);

		Direct3D_GetDeviceContext()->DrawIndexed(
			model->AiScene->mMeshes[m]->mNumFaces * 3, 0, 0);
	}
}




void ModelDrawUnlit(MODEL* model, const DirectX::XMMATRIX& mtxW,
                    const DirectX::XMFLOAT4& tint)
{
	// Unlit models are the sky and the sight reticles; a box would only hide
	// the scene, so their placeholders draw nothing.
	if (!model->AiScene) return;

	Shader_3DUnlit_Begin();
	Shader_3DUnlit_SetWorldMatrix(mtxW);
	Direct3D_GetDeviceContext()->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	for (unsigned int m = 0; m < model->AiScene->mNumMeshes; m++)
	{
		const unsigned int materialIndex = model->AiScene->mMeshes[m]->mMaterialIndex;
		aiString texture;
		aiMaterial* aiMaterial = model->AiScene->mMaterials[materialIndex];
		aiMaterial->GetTexture(aiTextureType_DIFFUSE, 0, &texture);

		auto texIt = model->Texture.find(texture.data);
		if (texIt != model->Texture.end())
		{
			Direct3D_GetDeviceContext()->PSSetShaderResources(0, 1, &texIt->second);
		}
		else
		{
			Texture_Set(g_TextureWhite);
		}
		// Already linear (decoded at load, see ModelLoad); tint is white except
		// for the sky dome and reticles, which pass the shared HDR unlit
		// compensation tint (Graphics/unlit_compensation.h).
		const XMFLOAT4& material = model->MaterialDiffuse[materialIndex];
		Shader_3DUnlit_SetColor({
			material.x * tint.x, material.y * tint.y,
			material.z * tint.z, material.w * tint.w });

		UINT stride = sizeof(Vertex3D);
		UINT offset = 0;
		Direct3D_GetDeviceContext()->IASetVertexBuffers(0, 1, &model->VertexBuffer[m], &stride, &offset);
		Direct3D_GetDeviceContext()->IASetIndexBuffer(model->IndexBuffer[m], DXGI_FORMAT_R32_UINT, 0);

		Direct3D_GetDeviceContext()->DrawIndexed(
			model->AiScene->mMeshes[m]->mNumFaces * 3, 0, 0);
	}
}

AABB ModelGetAABB(MODEL* model, const DirectX::XMFLOAT3& position)
{
	// LocalMin/Max, not aiMesh::mAABB, which knows nothing of the baked node
	// transform, load scale or axis swap.
	AABB aabb;
	aabb.min.x = model->LocalMin.x + position.x;
	aabb.min.y = model->LocalMin.y + position.y;
	aabb.min.z = model->LocalMin.z + position.z;
	aabb.max.x = model->LocalMax.x + position.x;
	aabb.max.y = model->LocalMax.y + position.y;
	aabb.max.z = model->LocalMax.z + position.z;
	return aabb;
}
