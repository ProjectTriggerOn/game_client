#pragma once

#include <d3d11.h>
#include <DirectXMath.h>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <DirectXMath.h>
#include <unordered_map>

#include "assimp/cimport.h"
#include "assimp/scene.h"
#include "assimp/postprocess.h"
#include "assimp/matrix4x4.h"
#pragma comment (lib, "assimp-vc143-mt.lib")
#include "assimp/scene.h"
#include "animator.h"

struct Vertex3D_Ani
{
	DirectX::XMFLOAT3 position;
	DirectX::XMFLOAT3 normal;
	DirectX::XMFLOAT4 color;
	DirectX::XMFLOAT2 uv;
	DirectX::XMFLOAT4 weights;
	DirectX::XMUINT4 bones;
};

struct Bone
{
	std::string name;
	DirectX::XMFLOAT4X4 offsetMatrix; // Inverse Bind Pose Matrix
	DirectX::XMFLOAT4X4 localMatrix;  // Local transformation (Bind Pose)
	
	int parentIndex = -1;
	std::vector<int> children;
};

struct KeyFrame
{
	double time;
	DirectX::XMFLOAT3 value; // Position or Scale
};

struct KeyFrameRot
{
	double time;
	DirectX::XMFLOAT4 value; // Quaternion
};

struct AnimationChannel
{
	std::string boneName;
	int boneIndex;
	std::vector<KeyFrame> positionKeys;
	std::vector<KeyFrameRot> rotationKeys;
	std::vector<KeyFrame> scalingKeys;
};

struct Animation
{
	std::string name;
	double duration;
	double ticksPerSecond;
	std::vector<AnimationChannel> channels;
};

// AiScene is null for a placeholder (see ModelAni_Load): no meshes or bones,
// only the clip list and the bounds.
struct MODEL_ANI
{
	const aiScene* AiScene = nullptr;
	
	struct Mesh
	{
		ID3D11Buffer* VertexBuffer;
		ID3D11Buffer* IndexBuffer;
		unsigned int IndexCount;
		int MaterialIndex;
	};
	std::vector<Mesh> Meshes;

	std::unordered_map<std::string, ID3D11ShaderResourceView*> Textures;

	// Diffuse colours decoded to linear at load (RGB, alpha 1).
	// ModelAni_Draw hands these straight to the lit shader.
	std::vector<DirectX::XMFLOAT4> MaterialDiffuse;
	
	std::vector<Bone> Bones;
	std::map<std::string, int> BoneMapping; // Name to Index
	
	std::vector<Animation> Animations;
	
	DirectX::XMFLOAT4X4 GlobalInverseTransform;

	// Placeholder only: bounds in the frame ModelAni_Draw's mtxW receives.
	DirectX::XMFLOAT3 LocalMin{};
	DirectX::XMFLOAT3 LocalMax{};
};

// A file that fails to load returns a placeholder built from
// resource/fallback/model_bounds.txt, or nullptr if the table has no entry.
MODEL_ANI* ModelAni_Load(const char* FileName);
void ModelAni_Release(MODEL_ANI* model);
// Draws nothing for a placeholder.
void ModelAni_Draw(MODEL_ANI* model, const DirectX::XMMATRIX& mtxW, Animator* animator, bool isBlender);
// Draws a placeholder as a box of its bounds.
void ModelAni_DrawPlaceholder(MODEL_ANI* model, const DirectX::XMMATRIX& mtxW, const DirectX::XMFLOAT4& color);
