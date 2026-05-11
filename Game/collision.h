#ifndef COLLISION_H
#define COLLISION_H

#include <DirectXMath.h>

#include "debug_text.h"


struct Sphere
{
	DirectX::XMFLOAT3 center;
	float radius;
};

struct Circle
{
	DirectX::XMFLOAT2 center;
	float radius;
};

struct Box
{
	DirectX::XMFLOAT2 center;
	float halfWidth;
	float halfHeight;
};
struct AABB
{
	DirectX::XMFLOAT3 min;
	DirectX::XMFLOAT3 max;

	DirectX::XMFLOAT3 GetCenter() const
	{
		DirectX::XMFLOAT3 center;
		center.x = min.x + (max.x - min.x) * 0.5f;
		center.y = min.y + (max.y - min.y) * 0.5f;
		center.z = min.z + (max.z - min.z) * 0.5f;
		return center;
	}
};
struct Hit
{
	bool isHit;
	DirectX::XMFLOAT3 normal;
};

struct Capsule
{
	DirectX::XMFLOAT3 pointA; // segment endpoint A (bottom sphere center)
	DirectX::XMFLOAT3 pointB; // segment endpoint B (top sphere center)
	float radius;
};

struct Ray
{
	DirectX::XMFLOAT3 origin;
	DirectX::XMFLOAT3 direction; // must be a unit vector
};

void Collision_DebugSetViewProj(const DirectX::XMMATRIX& viewProj);
void Collision_DebugInitialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext);
void Collision_DebugFinalize();
void Collision_DebugDraw(const Circle& circle, const DirectX::XMFLOAT4& color = { 1.0f,1.0f,0.0f,1.0f });
void Collision_DebugDraw(const Box& box, const DirectX::XMFLOAT4& color = { 1.0f,1.0f,0.0f,1.0f });

void Collision_DebugDraw(const AABB& aabb, const DirectX::XMFLOAT4& color);
void Collision_DebugDraw(const Capsule& capsule, const DirectX::XMFLOAT4& color = { 0.0f,1.0f,0.0f,1.0f });
void Collision_DebugDrawLine(const DirectX::XMFLOAT3& start, const DirectX::XMFLOAT3& end, const DirectX::XMFLOAT4& color);


#endif // COLLISION_H