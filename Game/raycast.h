#pragma once
// Ray/AABB slab intersection with an outward face normal. Pure math so it can
// be unit-tested standalone. Matches Shared/sim_raycast.h's RayAABB: MAX_RANGE 200,
// entry parameter only (a ray starting inside reports t=0).
#include <DirectXMath.h>
#include "collision.h"

// On hit: returns true, outT = ray parameter of the entry (0..200), outNormal
// = unit outward normal of the entry face. On miss: returns false, outT/outN
// untouched.
bool Raycast_AABB(const Ray& ray, const AABB& box, float& outT,
	DirectX::XMFLOAT3& outNormal);
