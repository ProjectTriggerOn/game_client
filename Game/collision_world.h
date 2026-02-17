#pragma once

#include <vector>
#include <DirectXMath.h>
#include "collision.h"

struct ColliderAABB
{
	AABB aabb;
	bool isGround; // true = can land on this surface
};

class CollisionWorld
{
public:
	void Clear();
	void AddAABB(const AABB& aabb, bool isGround = true);

	struct Result
	{
		DirectX::XMFLOAT3 position; // corrected position (capsule bottom)
		DirectX::XMFLOAT3 velocity; // corrected velocity
		bool isGrounded;            // true if standing on a ground surface
	};

	// capsuleBottom is the foot position; the capsule spans bottom..bottom+height.
	// Velocity into a contact surface is removed.
	Result ResolveCapsule(const DirectX::XMFLOAT3& capsuleBottom,
	                      float capsuleHeight,
	                      float capsuleRadius,
	                      const DirectX::XMFLOAT3& velocity) const;

	const std::vector<ColliderAABB>& GetColliders() const { return m_Colliders; }

private:
	std::vector<ColliderAABB> m_Colliders;
};
