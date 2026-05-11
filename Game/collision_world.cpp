#include "collision_world.h"
#include "net_common.h"
#include <algorithm>
#include <cmath>

using namespace DirectX;

void CollisionWorld::Clear()
{
	m_Colliders.clear();
}

void CollisionWorld::AddAABB(const AABB& aabb, bool isGround)
{
	m_Colliders.push_back({ aabb, isGround });
}

// Closest point on segment AB to a point.
static XMFLOAT3 ClosestPointOnSegmentF3(const XMFLOAT3& segA, const XMFLOAT3& segB, const XMFLOAT3& point)
{
	float abx = segB.x - segA.x;
	float aby = segB.y - segA.y;
	float abz = segB.z - segA.z;

	float abLenSq = abx * abx + aby * aby + abz * abz;
	if (abLenSq < 1e-8f)
		return segA;

	float apx = point.x - segA.x;
	float apy = point.y - segA.y;
	float apz = point.z - segA.z;

	float t = (apx * abx + apy * aby + apz * abz) / abLenSq;
	t = std::clamp(t, 0.0f, 1.0f);

	return { segA.x + abx * t, segA.y + aby * t, segA.z + abz * t };
}

// Closest point on or inside the AABB.
static XMFLOAT3 ClampToAABB(const XMFLOAT3& point, const AABB& aabb)
{
	return {
		std::clamp(point.x, aabb.min.x, aabb.max.x),
		std::clamp(point.y, aabb.min.y, aabb.max.y),
		std::clamp(point.z, aabb.min.z, aabb.max.z)
	};
}

// Pushes the capsule out of every overlapping AABB along the separating
// normal, removes velocity into the surface, and marks grounded when a ground
// collider's normal points up past GROUND_NORMAL_THRESHOLD.
CollisionWorld::Result CollisionWorld::ResolveCapsule(
	const XMFLOAT3& capsuleBottom,
	float capsuleHeight,
	float capsuleRadius,
	const XMFLOAT3& velocity) const
{
	Result result;
	result.position = capsuleBottom;
	result.velocity = velocity;
	result.isGrounded = false;

	// The inner segment runs between the two sphere centres, so the capsule spans
	// exactly bottom..bottom+height.
	float innerBottom = capsuleRadius;
	float innerTop = capsuleHeight - capsuleRadius;
	if (innerTop < innerBottom) innerTop = innerBottom; // degenerate: sphere

	// Several passes: one push can cause overlap with another collider.
	for (int iter = 0; iter < 4; ++iter)
	{
		bool anyCollision = false;

		for (const auto& collider : m_Colliders)
		{
			const AABB& aabb = collider.aabb;

			XMFLOAT3 segA = {
				result.position.x,
				result.position.y + innerBottom,
				result.position.z
			};
			XMFLOAT3 segB = {
				result.position.x,
				result.position.y + innerTop,
				result.position.z
			};

			// Expand AABB by capsule radius (Minkowski sum approach)
			AABB expanded = {
				{ aabb.min.x - capsuleRadius, aabb.min.y - capsuleRadius, aabb.min.z - capsuleRadius },
				{ aabb.max.x + capsuleRadius, aabb.max.y + capsuleRadius, aabb.max.z + capsuleRadius }
			};

			// Closest point pair between the capsule segment and the AABB.
			XMFLOAT3 closestOnSeg = ClosestPointOnSegmentF3(segA, segB,
				{ std::clamp(segA.x, aabb.min.x, aabb.max.x),
				  std::clamp(segA.y, aabb.min.y, aabb.max.y),
				  std::clamp(segA.z, aabb.min.z, aabb.max.z) });

			XMFLOAT3 closestOnAABB = ClampToAABB(closestOnSeg, aabb);

			// One more round for accuracy.
			closestOnSeg = ClosestPointOnSegmentF3(segA, segB, closestOnAABB);
			closestOnAABB = ClampToAABB(closestOnSeg, aabb);

			float dx = closestOnSeg.x - closestOnAABB.x;
			float dy = closestOnSeg.y - closestOnAABB.y;
			float dz = closestOnSeg.z - closestOnAABB.z;
			float distSq = dx * dx + dy * dy + dz * dz;

			if (distSq > capsuleRadius * capsuleRadius)
				continue; // no collision

			float dist = sqrtf(distSq);
			float nx, ny, nz;

			if (dist > 1e-6f)
			{
				// From the AABB surface toward the capsule segment.
				nx = dx / dist;
				ny = dy / dist;
				nz = dz / dist;
			}
			else
			{
				// Segment is inside the AABB: push out along the axis of least penetration.
				XMFLOAT3 aabbCenter = {
					(aabb.min.x + aabb.max.x) * 0.5f,
					(aabb.min.y + aabb.max.y) * 0.5f,
					(aabb.min.z + aabb.max.z) * 0.5f
				};
				XMFLOAT3 halfSize = {
					(aabb.max.x - aabb.min.x) * 0.5f,
					(aabb.max.y - aabb.min.y) * 0.5f,
					(aabb.max.z - aabb.min.z) * 0.5f
				};

				float relX = closestOnSeg.x - aabbCenter.x;
				float relY = closestOnSeg.y - aabbCenter.y;
				float relZ = closestOnSeg.z - aabbCenter.z;

				float overlapX = halfSize.x + capsuleRadius - fabsf(relX);
				float overlapY = halfSize.y + capsuleRadius - fabsf(relY);
				float overlapZ = halfSize.z + capsuleRadius - fabsf(relZ);

				nx = ny = nz = 0.0f;
				if (overlapX <= overlapY && overlapX <= overlapZ)
					nx = (relX >= 0.0f) ? 1.0f : -1.0f;
				else if (overlapY <= overlapX && overlapY <= overlapZ)
					ny = (relY >= 0.0f) ? 1.0f : -1.0f;
				else
					nz = (relZ >= 0.0f) ? 1.0f : -1.0f;
			}

			float penetration = capsuleRadius - dist;

			result.position.x += nx * penetration;
			result.position.y += ny * penetration;
			result.position.z += nz * penetration;

			float velDotN = result.velocity.x * nx + result.velocity.y * ny + result.velocity.z * nz;
			if (velDotN < 0.0f) // only if moving into the surface
			{
				result.velocity.x -= velDotN * nx;
				result.velocity.y -= velDotN * ny;
				result.velocity.z -= velDotN * nz;
			}

			if (collider.isGround && ny > PhysicsConfig::GROUND_NORMAL_THRESHOLD)
			{
				result.isGrounded = true;
			}

			anyCollision = true;
		}

		if (!anyCollision) break;
	}

	return result;
}
