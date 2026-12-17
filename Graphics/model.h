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



// AiScene is null for a placeholder: no meshes, only the bounds.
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
// Stands in for an FBX that failed to load. ModelDraw draws it as a box of the
// real asset's bounds (resource/fallback/model_bounds.txt), or a 1 m box when
// the table has no entry; ModelDrawUnlit draws nothing.
MODEL* ModelCreatePlaceholder(const char* FileName);
void ModelRelease(MODEL* model);
void ModelDraw(MODEL* model,const DirectX::XMMATRIX& mtxW);
void ModelDrawUnlit(MODEL* model, const DirectX::XMMATRIX& mtxW);
AABB ModelGetAABB(MODEL* model,const DirectX::XMFLOAT3& position);
