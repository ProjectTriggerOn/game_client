#pragma once

#include <DirectXMath.h>
#include <unordered_map>

#include "assimp/cimport.h"
#include "assimp/scene.h"
#include "assimp/postprocess.h"
#include "assimp/matrix4x4.h"
#include <d3d11.h>

#include "collision.h"
#pragma comment (lib, "assimp-vc143-mt.lib")



struct MODEL
{
	const aiScene* AiScene = nullptr;

	ID3D11Buffer** VertexBuffer;
	ID3D11Buffer** IndexBuffer;

	std::unordered_map<std::string, ID3D11ShaderResourceView*> Texture;

	// Bounds of the vertices as uploaded (node transform, load scale and axis
	// swap applied). aiMesh::mAABB is the raw mesh, so ModelGetAABB uses these.
	DirectX::XMFLOAT3 LocalMin{};
	DirectX::XMFLOAT3 LocalMax{};
};


// bakeNodeTransforms folds each mesh's accumulated node transform into the
// vertices. It is off by default because the arms, their reticles and the
// third-person characters carry a x100 axis-conversion node they are authored
// to be drawn without; baking it moves the reticle off screen. ModelCatalog_Get
// turns it on for map and editor content, whose node transform carries the
// asset's real units and orientation.
MODEL* ModelLoad(const char* FileName, float scale = 1.0f, bool isBlender = false,
                 bool bakeNodeTransforms = false);
void ModelRelease(MODEL* model);
void ModelDraw(MODEL* model,const DirectX::XMMATRIX& mtxW);
void ModelDrawUnlit(MODEL* model, const DirectX::XMMATRIX& mtxW);
AABB ModelGetAABB(MODEL* model,const DirectX::XMFLOAT3& position);
