#include "collision.h"

#include <d3d11.h>
#include <DirectXMath.h>

#include "debug_ostream.h"
#include "direct3d.h"
#include "shader.h"
#include "texture.h"
#include <algorithm>
using namespace DirectX;



bool Collision_OverlapCircleCircle(const Circle& a, const Circle& b)
{
	float x1 = b.center.x - a.center.x;
	float y1 = b.center.y - a.center.y;

	return (a.radius + b.radius) * (a.radius + b.radius) > (x1 * x1 + y1 * y1);
}

bool Collision_OverlapCircleBox(const Box& a, const Box& b)
{
	float at = a.center.y - a.halfHeight;
	float ab = a.center.y + a.halfHeight;
	float al = a.center.x - a.halfWidth;
	float ar = a.center.x + a.halfWidth;
	float bt = b.center.y - b.halfHeight;
	float bb = b.center.y + b.halfHeight;
	float bl = b.center.x - b.halfWidth;
	float br = b.center.x + b.halfWidth;

	return al < br && ar > bl && at < bb && ab > bt;
}


static constexpr int NUM_VERTEX = 5000; // upper bound on vertex count

namespace
{
	ID3D11Buffer* g_pVertexBuffer = nullptr;
	ID3D11Device* g_pDevice = nullptr;
	ID3D11DeviceContext* g_pContext = nullptr;
	int g_WhiteId = -1;
	XMMATRIX g_DebugViewProj = XMMatrixIdentity();
}

void Collision_DebugSetViewProj(const DirectX::XMMATRIX& viewProj)
{
	g_DebugViewProj = viewProj;
}

struct Vertex
{
	XMFLOAT3 position;
	XMFLOAT4 color;
	XMFLOAT2 uv;
};

bool Collision_IsOverLapAABB(const AABB& a, const AABB& b)
{
	return a.min.x <= b.max.x
		&& a.max.x >= b.min.x
		&& a.min.y <= b.max.y
		&& a.max.y >= b.min.y
		&& a.min.z <= b.max.z
		&& a.max.z >= b.min.z;
}

Hit Collision_IsHitAABB(const AABB& a, const AABB& b)
{
	Hit hit{};
	hit.isHit = Collision_IsOverLapAABB(a, b);
	if (!hit.isHit) return hit;

	float xdepth = std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x);
	float ydepth = std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y);
	float zdepth = std::min(a.max.z, b.max.z) - std::max(a.min.z, b.min.z);

	DirectX::XMFLOAT3 aCenter = a.GetCenter();
	DirectX::XMFLOAT3 bCenter = b.GetCenter();
	DirectX::XMFLOAT3 normal = { 0,0,0 };

	if (xdepth <= ydepth && xdepth <= zdepth) {
		normal.x = (bCenter.x > aCenter.x) ? 1.0f : -1.0f;
	}
	else if (ydepth <= xdepth && ydepth <= zdepth) {
		normal.y = (bCenter.y > aCenter.y) ? 1.0f : -1.0f;
	}
	else {
		normal.z = (bCenter.z > aCenter.z) ? 1.0f : -1.0f;
	}
	hit.normal = normal;
	return hit;
}

bool Collision_OverlapSphere(const Sphere& sphere, const DirectX::XMFLOAT3& point)
{
	XMVECTOR centerA = XMLoadFloat3(&sphere.center);
	XMVECTOR centerB = XMLoadFloat3(&point);
	XMVECTOR lsq = XMVector3LengthSq(centerB - centerA);

	return sphere.radius * sphere.radius > XMVectorGetX(lsq);
}

bool Collision_isHitRayOnSphere(const Ray& ray, const Sphere& sphere, float* outDistance)
{
	XMVECTOR rayOrigin = XMLoadFloat3(&ray.origin);
	XMVECTOR rayDirection = XMLoadFloat3(&ray.direction);
	XMVECTOR sphereCenter = XMLoadFloat3(&sphere.center);
	XMVECTOR m = rayOrigin - sphereCenter;
	float b = XMVectorGetX(XMVector3Dot(m, rayDirection));
	float c = XMVectorGetX(XMVector3Dot(m, m)) - sphere.radius * sphere.radius;
	// Ray origin outside the sphere and pointing away from the center
	if (c > 0.0f && b > 0.0f) {
		return false;
	}
	float discriminant = b * b - c;
	// No intersection
	if (discriminant < 0.0f) {
		return false;
	}
	// Compute intersection distance
	float t = -b - sqrtf(discriminant);
	// Ray origin is inside the sphere
	if (t < 0.0f) {
		t = 0.0f;
	}
	if (outDistance) {
		*outDistance = t;
	}
	return true;
}

bool Collision_OverlapSphere(const Sphere& sphereA, const Sphere& sphereB)
{
	XMVECTOR centerA = XMLoadFloat3(&sphereA.center);
	XMVECTOR centerB = XMLoadFloat3(&sphereB.center);
	XMVECTOR lsq = XMVector3LengthSq(centerB - centerA);

	return (sphereA.radius + sphereB.radius) * (sphereA.radius + sphereB.radius) > XMVectorGetX(lsq);
}

// ============================================================
// Helper: closest point on a segment to a given point (returns t in [0,1])
// ============================================================
static XMVECTOR ClosestPointOnSegment(XMVECTOR segA, XMVECTOR segB, XMVECTOR point, float* outT = nullptr)
{
	XMVECTOR ab = segB - segA;
	float abLenSq = XMVectorGetX(XMVector3LengthSq(ab));
	float t = 0.0f;
	if (abLenSq > 1e-8f) {
		t = XMVectorGetX(XMVector3Dot(point - segA, ab)) / abLenSq;
		t = std::clamp(t, 0.0f, 1.0f);
	}
	if (outT) *outT = t;
	return segA + ab * t;
}

// ============================================================
// Helper: squared closest distance between two segments + closest points
// ============================================================
static float ClosestDistanceSqSegmentSegment(
	XMVECTOR p1, XMVECTOR q1,
	XMVECTOR p2, XMVECTOR q2,
	XMVECTOR* outClosest1 = nullptr,
	XMVECTOR* outClosest2 = nullptr)
{
	XMVECTOR d1 = q1 - p1; // direction of segment 1
	XMVECTOR d2 = q2 - p2; // direction of segment 2
	XMVECTOR r = p1 - p2;

	float a = XMVectorGetX(XMVector3Dot(d1, d1)); // |d1|^2
	float e = XMVectorGetX(XMVector3Dot(d2, d2)); // |d2|^2
	float f = XMVectorGetX(XMVector3Dot(d2, r));

	float s, t;
	const float EPSILON = 1e-8f;

	if (a <= EPSILON && e <= EPSILON) {
		// Both segments degenerate to points
		s = t = 0.0f;
	}
	else if (a <= EPSILON) {
		// Segment 1 degenerates to a point
		s = 0.0f;
		t = std::clamp(f / e, 0.0f, 1.0f);
	}
	else {
		float c = XMVectorGetX(XMVector3Dot(d1, r));
		if (e <= EPSILON) {
			// Segment 2 degenerates to a point
			t = 0.0f;
			s = std::clamp(-c / a, 0.0f, 1.0f);
		}
		else {
			float b = XMVectorGetX(XMVector3Dot(d1, d2));
			float denom = a * e - b * b;

			if (denom != 0.0f) {
				s = std::clamp((b * f - c * e) / denom, 0.0f, 1.0f);
			}
			else {
				s = 0.0f;
			}

			t = (b * s + f) / e;

			if (t < 0.0f) {
				t = 0.0f;
				s = std::clamp(-c / a, 0.0f, 1.0f);
			}
			else if (t > 1.0f) {
				t = 1.0f;
				s = std::clamp((b - c) / a, 0.0f, 1.0f);
			}
		}
	}

	XMVECTOR closest1 = p1 + d1 * s;
	XMVECTOR closest2 = p2 + d2 * t;
	if (outClosest1) *outClosest1 = closest1;
	if (outClosest2) *outClosest2 = closest2;

	return XMVectorGetX(XMVector3LengthSq(closest1 - closest2));
}

// ============================================================
// Capsule vs Capsule — overlap test
// ============================================================
bool Collision_OverlapCapsuleCapsule(const Capsule& a, const Capsule& b)
{
	XMVECTOR a1 = XMLoadFloat3(&a.pointA);
	XMVECTOR a2 = XMLoadFloat3(&a.pointB);
	XMVECTOR b1 = XMLoadFloat3(&b.pointA);
	XMVECTOR b2 = XMLoadFloat3(&b.pointB);

	float distSq = ClosestDistanceSqSegmentSegment(a1, a2, b1, b2);
	float radiusSum = a.radius + b.radius;
	return distSq <= radiusSum * radiusSum;
}

// ============================================================
// Capsule vs Capsule — hit test (returns contact normal)
// ============================================================
Hit Collision_IsHitCapsuleCapsule(const Capsule& a, const Capsule& b)
{
	Hit hit{};

	XMVECTOR a1 = XMLoadFloat3(&a.pointA);
	XMVECTOR a2 = XMLoadFloat3(&a.pointB);
	XMVECTOR b1 = XMLoadFloat3(&b.pointA);
	XMVECTOR b2 = XMLoadFloat3(&b.pointB);

	XMVECTOR closestA, closestB;
	float distSq = ClosestDistanceSqSegmentSegment(a1, a2, b1, b2, &closestA, &closestB);
	float radiusSum = a.radius + b.radius;

	hit.isHit = (distSq <= radiusSum * radiusSum);
	if (!hit.isHit) return hit;

	XMVECTOR diff = closestA - closestB;
	float dist = sqrtf(distSq);
	if (dist > 1e-8f) {
		XMVECTOR normal = diff / dist;
		XMStoreFloat3(&hit.normal, normal);
	}
	else {
		hit.normal = { 0.0f, 1.0f, 0.0f }; // default to up when fully overlapping
	}
	return hit;
}

// ============================================================
// Capsule vs Sphere — overlap test
// ============================================================
bool Collision_OverlapCapsuleSphere(const Capsule& capsule, const Sphere& sphere)
{
	XMVECTOR a = XMLoadFloat3(&capsule.pointA);
	XMVECTOR b = XMLoadFloat3(&capsule.pointB);
	XMVECTOR center = XMLoadFloat3(&sphere.center);

	XMVECTOR closest = ClosestPointOnSegment(a, b, center);
	XMVECTOR diff = center - closest;
	float distSq = XMVectorGetX(XMVector3LengthSq(diff));
	float radiusSum = capsule.radius + sphere.radius;
	return distSq <= radiusSum * radiusSum;
}

// ============================================================
// Capsule vs AABB — overlap test
// ============================================================
bool Collision_OverlapCapsuleAABB(const Capsule& capsule, const AABB& aabb)
{
	// Sample points along the capsule segment and track the minimum distance
	// to the AABB. (A more accurate approach is to solve the closest point
	// on the segment analytically.)
	XMVECTOR segA = XMLoadFloat3(&capsule.pointA);
	XMVECTOR segB = XMLoadFloat3(&capsule.pointB);
	XMVECTOR aabbMin = XMLoadFloat3(&aabb.min);
	XMVECTOR aabbMax = XMLoadFloat3(&aabb.max);

	// Iterative search for the closest point on the segment to the AABB.
	float bestDistSq = FLT_MAX;
	const int STEPS = 16;
	for (int i = 0; i <= STEPS; ++i) {
		float t = static_cast<float>(i) / STEPS;
		XMVECTOR segPoint = segA + (segB - segA) * t;

		// Closest point on the AABB to segPoint (clamp to AABB bounds)
		XMVECTOR clamped = XMVectorClamp(segPoint, aabbMin, aabbMax);
		float distSq = XMVectorGetX(XMVector3LengthSq(segPoint - clamped));
		if (distSq < bestDistSq) {
			bestDistSq = distSq;
		}
	}

	return bestDistSq <= capsule.radius * capsule.radius;
}

// ============================================================
// Ray vs Capsule — hit test
// ============================================================
bool Collision_isHitRayOnCapsule(const Ray& ray, const Capsule& capsule, float* outDistance)
{
	// Model the capsule as an infinite cylinder + two end hemispheres.
	// First test the ray against the cylinder portion, then against the spheres.

	XMVECTOR rayOrig = XMLoadFloat3(&ray.origin);
	XMVECTOR rayDir = XMLoadFloat3(&ray.direction);
	XMVECTOR capA = XMLoadFloat3(&capsule.pointA);
	XMVECTOR capB = XMLoadFloat3(&capsule.pointB);
	XMVECTOR capAxis = capB - capA;
	float capLenSq = XMVectorGetX(XMVector3LengthSq(capAxis));

	float bestT = FLT_MAX;
	bool hasHit = false;

	if (capLenSq > 1e-8f) {
		// Ray vs cylinder body
		XMVECTOR capDir = capAxis / sqrtf(capLenSq);
		XMVECTOR oc = rayOrig - capA;

		// Strip out the component along the capsule axis
		float dDotAxis = XMVectorGetX(XMVector3Dot(rayDir, capDir));
		float ocDotAxis = XMVectorGetX(XMVector3Dot(oc, capDir));

		XMVECTOR dPerp = rayDir - capDir * dDotAxis;
		XMVECTOR ocPerp = oc - capDir * ocDotAxis;

		float a = XMVectorGetX(XMVector3Dot(dPerp, dPerp));
		float b = XMVectorGetX(XMVector3Dot(dPerp, ocPerp));
		float c = XMVectorGetX(XMVector3Dot(ocPerp, ocPerp)) - capsule.radius * capsule.radius;

		float disc = b * b - a * c;
		if (disc >= 0.0f && a > 1e-8f) {
			float sqrtDisc = sqrtf(disc);
			float t = (-b - sqrtDisc) / a;
			if (t < 0.0f) t = (-b + sqrtDisc) / a;

			if (t >= 0.0f) {
				// Check the intersection lies within the cylinder span
				float hitOnAxis = ocDotAxis + t * dDotAxis;
				float capLen = sqrtf(capLenSq);
				if (hitOnAxis >= 0.0f && hitOnAxis <= capLen) {
					if (t < bestT) { bestT = t; hasHit = true; }
				}
			}
		}
	}

	// Ray vs the two end hemispheres
	Sphere sphereA = { capsule.pointA, capsule.radius };
	Sphere sphereB = { capsule.pointB, capsule.radius };
	float tA, tB;
	if (Collision_isHitRayOnSphere(ray, sphereA, &tA)) {
		if (tA < bestT) { bestT = tA; hasHit = true; }
	}
	if (Collision_isHitRayOnSphere(ray, sphereB, &tB)) {
		if (tB < bestT) { bestT = tB; hasHit = true; }
	}

	if (hasHit && outDistance) {
		*outDistance = bestT;
	}
	return hasHit;
}


void Collision_DebugInitialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext)
{

	g_WhiteId = Texture_LoadFromFile(L"resource/texture/white.png");
	g_pDevice = pDevice;
	g_pContext = pContext;

	D3D11_BUFFER_DESC bd = {};
	bd.Usage = D3D11_USAGE_DYNAMIC;
	bd.ByteWidth = sizeof(Vertex) * NUM_VERTEX;
	bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

	g_pDevice->CreateBuffer(&bd, NULL, &g_pVertexBuffer);

}

void Collision_DebugFinalize()
{
	SAFE_RELEASE(g_pVertexBuffer);
}

void Collision_DebugDraw(const Circle& circle, const DirectX::XMFLOAT4& color)
{
	int vertexNum = static_cast<int>(circle.radius * XM_2PI + 1);

	Shader_Begin();

	D3D11_MAPPED_SUBRESOURCE msr;
	g_pContext->Map(g_pVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &msr);

	Vertex* v = (Vertex*)msr.pData;

	const float rad = 2.0f * DirectX::XM_PI / vertexNum;

	for (int i = 0; i < vertexNum; ++i) {
		float angle = rad * i;
		v[i].position = {
			circle.center.x + circle.radius * cosf(angle),
			circle.center.y + circle.radius * sinf(angle),
			0.0f
		};
		v[i].color = color;
		v[i].uv = { 0.0f,0.0f };
	}

	g_pContext->Unmap(g_pVertexBuffer, 0);

	UINT stride = sizeof(Vertex);
	UINT offset = 0;
	g_pContext->IASetVertexBuffers(0, 1, &g_pVertexBuffer, &stride, &offset);

	Shader_SetWorldMatrix(XMMatrixIdentity());


	g_pContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);

	Texture_Set(g_WhiteId);

	g_pContext->Draw(vertexNum, 0);
}

void Collision_DebugDraw(const Box& box, const DirectX::XMFLOAT4& color)
{

	Shader_Begin();

	D3D11_MAPPED_SUBRESOURCE msr;
	g_pContext->Map(g_pVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &msr);

	Vertex* v = (Vertex*)msr.pData;

	v[0].position = { box.center.x - box.halfWidth,box.center.y - box.halfHeight,0.0f };
	v[1].position = { box.center.x + box.halfWidth,box.center.y - box.halfHeight,0.0f };
	v[2].position = { box.center.x + box.halfWidth,box.center.y + box.halfHeight,0.0f };
	v[3].position = { box.center.x - box.halfWidth,box.center.y + box.halfHeight,0.0f };

	for (int i = 0; i < 4; ++i) {

		v[i].color = color;
		v[i].uv = { 0.0f,0.0f };
	}

	g_pContext->Unmap(g_pVertexBuffer, 0);

	UINT stride = sizeof(Vertex);
	UINT offset = 0;
	g_pContext->IASetVertexBuffers(0, 1, &g_pVertexBuffer, &stride, &offset);

	Shader_SetWorldMatrix(XMMatrixIdentity());


	g_pContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);

	Texture_Set(g_WhiteId);

	g_pContext->Draw(4, 0);
}

void Collision_DebugDraw(const AABB& aabb, const DirectX::XMFLOAT4& color)
{
	DirectX::XMFLOAT3 corners[8] = {
		{ aabb.min.x, aabb.min.y, aabb.min.z }, // 0: Bottom-Back-Left
		{ aabb.max.x, aabb.min.y, aabb.min.z }, // 1: Bottom-Back-Right
		{ aabb.max.x, aabb.max.y, aabb.min.z }, // 2: Top-Back-Right
		{ aabb.min.x, aabb.max.y, aabb.min.z }, // 3: Top-Back-Left
		{ aabb.min.x, aabb.min.y, aabb.max.z }, // 4: Bottom-Front-Left
		{ aabb.max.x, aabb.min.y, aabb.max.z }, // 5: Bottom-Front-Right
		{ aabb.max.x, aabb.max.y, aabb.max.z }, // 6: Top-Front-Right
		{ aabb.min.x, aabb.max.y, aabb.max.z }  // 7: Top-Front-Left
	};

	// 2. Define 12 edges (24 vertices)
	Vertex v[24];

	auto set_line = [&](int v_index, int corner_a, int corner_b) {
		v[v_index].position = corners[corner_a];
		v[v_index].color = color;
		v[v_index].uv = { 0.0f, 0.0f };

		v[v_index + 1].position = corners[corner_b];
		v[v_index + 1].color = color;
		v[v_index + 1].uv = { 0.0f, 0.0f };
		};

	// Bottom face (4 edges)
	set_line(0, 0, 1);
	set_line(2, 1, 5);
	set_line(4, 5, 4);
	set_line(6, 4, 0);

	// Top face (4 edges)
	set_line(8, 3, 2);
	set_line(10, 2, 6);
	set_line(12, 6, 7);
	set_line(14, 7, 3);

	// Vertical edges (4 edges)
	set_line(16, 0, 3);
	set_line(18, 1, 2);
	set_line(20, 5, 6);
	set_line(22, 4, 7);


	Shader_Begin();
	Shader_SetMatrix(g_DebugViewProj);

	D3D11_MAPPED_SUBRESOURCE msr;
	g_pContext->Map(g_pVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &msr);

	memcpy(msr.pData, v, sizeof(Vertex) * 24);

	g_pContext->Unmap(g_pVertexBuffer, 0);

	UINT stride = sizeof(Vertex);
	UINT offset = 0;
	g_pContext->IASetVertexBuffers(0, 1, &g_pVertexBuffer, &stride, &offset);

	Shader_SetWorldMatrix(DirectX::XMMatrixIdentity());

	g_pContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);

	Texture_Set(g_WhiteId);

	g_pContext->Draw(24, 0);
}

void Collision_DebugDrawLine(const DirectX::XMFLOAT3& start, const DirectX::XMFLOAT3& end, const DirectX::XMFLOAT4& color)
{
	Vertex v[2];
	v[0].position = start;
	v[0].color = color;
	v[0].uv = { 0, 0 };
	v[1].position = end;
	v[1].color = color;
	v[1].uv = { 0, 0 };

	Shader_Begin();
	Shader_SetMatrix(g_DebugViewProj);

	D3D11_MAPPED_SUBRESOURCE msr;
	g_pContext->Map(g_pVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &msr);
	memcpy(msr.pData, v, sizeof(Vertex) * 2);
	g_pContext->Unmap(g_pVertexBuffer, 0);

	UINT stride = sizeof(Vertex);
	UINT offset = 0;
	g_pContext->IASetVertexBuffers(0, 1, &g_pVertexBuffer, &stride, &offset);

	Shader_SetWorldMatrix(DirectX::XMMatrixIdentity());
	g_pContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
	Texture_Set(g_WhiteId);

	g_pContext->Draw(2, 0);
}

void Collision_DebugDraw(const Capsule& capsule, const DirectX::XMFLOAT4& color)
{
	const int CIRCLE_SEGMENTS = 16; // segments per ring
	const int NUM_RINGS = 3;        // rings along the axis (excluding both ends)

	XMVECTOR a = XMLoadFloat3(&capsule.pointA);
	XMVECTOR b = XMLoadFloat3(&capsule.pointB);
	XMVECTOR axis = b - a;
	float axisLen = XMVectorGetX(XMVector3Length(axis));

	// Build an orthonormal basis around the capsule axis
	XMVECTOR up;
	if (axisLen > 1e-6f) {
		up = XMVector3Normalize(axis);
	}
	else {
		up = XMVectorSet(0, 1, 0, 0);
	}

	// Pick a non-parallel helper vector for the cross product
	XMVECTOR helper = XMVectorSet(1, 0, 0, 0);
	if (fabsf(XMVectorGetX(XMVector3Dot(up, helper))) > 0.9f) {
		helper = XMVectorSet(0, 0, 1, 0);
	}
	XMVECTOR right = XMVector3Normalize(XMVector3Cross(up, helper));
	XMVECTOR forward = XMVector3Cross(right, up);

	// Vertex layout (LINELIST):
	//   ring lines:        (NUM_RINGS + 2) * CIRCLE_SEGMENTS * 2
	//   axial connectors:  4 lines * 2 vertices = 8
	//   hemisphere arcs:   4 arcs * arcSegments * 2 vertices
	const int ringVertices = (NUM_RINGS + 2) * CIRCLE_SEGMENTS * 2;
	const int lineVertices = 8;
	const int arcSegments = CIRCLE_SEGMENTS / 2;
	const int arcVertices = 4 * arcSegments * 2;
	const int totalVertices = ringVertices + lineVertices + arcVertices;

	Vertex v[NUM_VERTEX];
	int vi = 0;

	auto addLine = [&](XMVECTOR p1, XMVECTOR p2) {
		if (vi + 2 > NUM_VERTEX) return;
		XMStoreFloat3(&v[vi].position, p1);
		v[vi].color = color;
		v[vi].uv = { 0, 0 };
		vi++;
		XMStoreFloat3(&v[vi].position, p2);
		v[vi].color = color;
		v[vi].uv = { 0, 0 };
		vi++;
	};

	// Draw rings (bottom, top, and intermediate)
	for (int ring = 0; ring <= NUM_RINGS + 1; ++ring) {
		float t = static_cast<float>(ring) / (NUM_RINGS + 1);
		XMVECTOR center = a + axis * t;

		for (int i = 0; i < CIRCLE_SEGMENTS; ++i) {
			float angle0 = XM_2PI * i / CIRCLE_SEGMENTS;
			float angle1 = XM_2PI * (i + 1) / CIRCLE_SEGMENTS;

			XMVECTOR p0 = center + (right * cosf(angle0) + forward * sinf(angle0)) * capsule.radius;
			XMVECTOR p1 = center + (right * cosf(angle1) + forward * sinf(angle1)) * capsule.radius;
			addLine(p0, p1);
		}
	}

	// Draw 4 axial lines connecting bottom and top
	for (int i = 0; i < 4; ++i) {
		float angle = XM_2PI * i / 4;
		XMVECTOR offset = (right * cosf(angle) + forward * sinf(angle)) * capsule.radius;
		addLine(a + offset, b + offset);
	}

	// Draw hemisphere arcs at both ends.
	// Bottom hemisphere (downward): equator -> bottom pole -> equator (PI -> 2*PI)
	for (int plane = 0; plane < 2; ++plane) {
		XMVECTOR planeDir = (plane == 0) ? right : forward;
		for (int i = 0; i < arcSegments; ++i) {
			float angle0 = XM_PI + XM_PI * i / arcSegments;
			float angle1 = XM_PI + XM_PI * (i + 1) / arcSegments;

			XMVECTOR p0 = a + planeDir * (cosf(angle0) * capsule.radius) + up * (sinf(angle0) * capsule.radius);
			XMVECTOR p1 = a + planeDir * (cosf(angle1) * capsule.radius) + up * (sinf(angle1) * capsule.radius);
			addLine(p0, p1);
		}
	}

	// Top hemisphere (upward): equator -> top pole -> equator (0 -> PI)
	for (int plane = 0; plane < 2; ++plane) {
		XMVECTOR planeDir = (plane == 0) ? right : forward;
		for (int i = 0; i < arcSegments; ++i) {
			float angle0 = XM_PI * i / arcSegments;
			float angle1 = XM_PI * (i + 1) / arcSegments;

			XMVECTOR p0 = b + planeDir * (cosf(angle0) * capsule.radius) + up * (sinf(angle0) * capsule.radius);
			XMVECTOR p1 = b + planeDir * (cosf(angle1) * capsule.radius) + up * (sinf(angle1) * capsule.radius);
			addLine(p0, p1);
		}
	}

	Shader_Begin();
	Shader_SetMatrix(g_DebugViewProj);

	D3D11_MAPPED_SUBRESOURCE msr;
	g_pContext->Map(g_pVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &msr);
	memcpy(msr.pData, v, sizeof(Vertex) * vi);
	g_pContext->Unmap(g_pVertexBuffer, 0);

	UINT stride = sizeof(Vertex);
	UINT offset = 0;
	g_pContext->IASetVertexBuffers(0, 1, &g_pVertexBuffer, &stride, &offset);

	Shader_SetWorldMatrix(DirectX::XMMatrixIdentity());
	g_pContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
	Texture_Set(g_WhiteId);

	g_pContext->Draw(vi, 0);
}