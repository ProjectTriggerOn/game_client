#include "impact_fx.h"
#include "raycast.h"
#include "decal.h"
#include "particle.h"
#include "billboard.h"
#include "map.h"
#include "net_client_types.h"
#include "direct3d.h"
#include "texture.h"
#include "debug_log.h"

using namespace DirectX;

namespace
{
	constexpr int   SPARKS_PER_HIT = 12;
	constexpr float SPARK_SPEED_MIN = 1.5f;
	constexpr float SPARK_SPEED_MAX = 6.0f;
	constexpr float SPARK_LIFE_MIN = 0.25f;
	constexpr float SPARK_LIFE_MAX = 0.6f;
	constexpr float SPARK_SIZE_MIN = 0.05f;
	constexpr float SPARK_SIZE_MAX = 0.12f;
	constexpr float SPARK_SPREAD_DEG = 55.0f; // cone around the surface normal
	constexpr float SPARK_GRAVITY = 9.8f;
	constexpr float SPARK_GROW = -0.05f;      // sparks shrink as they cool

	int g_SparkTexId = -1;
	int g_SparkConfigId = -1;
}

void ImpactFx_Initialize()
{
	// Renderer bases first (billboard owns the quad + its shader).
	Billboard_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());
	Decal_Initialize();
	Particle_Initialize();

	g_SparkTexId = Texture_LoadFromFile(L"resource/texture/sparks.png");

	// One reusable spark config; the cone axis is overridden per burst via
	// Particle_EmitDirectional (hit normal), so `direction` here is unused.
	ParticleConfig spark = ParticleConfigDefaults();
	spark.spreadDeg = SPARK_SPREAD_DEG;
	spark.speedMin = SPARK_SPEED_MIN;
	spark.speedMax = SPARK_SPEED_MAX;
	spark.lifeMin = SPARK_LIFE_MIN;
	spark.lifeMax = SPARK_LIFE_MAX;
	spark.sizeMin = SPARK_SIZE_MIN;
	spark.sizeMax = SPARK_SIZE_MAX;
	spark.sizeGrowRate = SPARK_GROW;
	spark.gravity = SPARK_GRAVITY;
	spark.damping = 1.5f;                        // sparks lose speed quickly in air
	spark.color = { 1.0f, 0.75f, 0.35f, 1.0f };  // hot orange
	spark.alphaFadeout = true;
	spark.textureId = g_SparkTexId;
	g_SparkConfigId = Particle_RegisterConfig(spark);
}

void ImpactFx_Finalize()
{
	Particle_Finalize();
	Decal_Finalize();
	Billboard_Finalize();
}

static void HitSparkBurst(const XMFLOAT3& hitPos, const XMFLOAT3& normal)
{
	Particle_EmitDirectional(g_SparkConfigId, hitPos, SPARKS_PER_HIT, normal);
}

void ImpactFx_Update(double elapsed_time)
{
	Particle_Update(elapsed_time);
}

void ImpactFx_OnShot(const sim::ShotRay& shot)
{
	// The predicted shot ray is the one the server resolves (ComputeShotRay on
	// the same post-step state), so the decal lands where the hit is decided.
	const XMFLOAT3 eye = ToXM(shot.origin);
	const XMFLOAT3 dir = ToXM(shot.dir);
	const Ray ray{ eye, dir };
	float bestT = 0.0f;
	XMFLOAT3 bestNormal{};
	bool hit = false;
	for (const sim::Collider& col : Map_GetColliders())
	{
		const AABB box{ ToXM(col.box.min), ToXM(col.box.max) };
		float t = 0.0f;
		XMFLOAT3 n{};
		if (Raycast_AABB(ray, box, t, n) && (!hit || t < bestT))
		{
			hit = true;
			bestT = t;
			bestNormal = n;
		}
	}

	// Raycast_AABB reports origin-inside-box hits as t==0 with outNormal
	// left untouched, so treat those as no visual impact (nothing to hit).
	if (!hit || bestT <= 0.0f) return;

	const XMFLOAT3 hitPos{
		eye.x + dir.x * bestT,
		eye.y + dir.y * bestT,
		eye.z + dir.z * bestT };
	Decal_Create(hitPos, bestNormal);
	HitSparkBurst(hitPos, bestNormal);
}

void ImpactFx_SetCamera(const XMFLOAT4X4& view)
{
	Billboard_SetCamera(view);
}

void ImpactFx_Draw()
{
	Direct3D_SetDepthWriteEnable(false);
	// TEMP DIAGNOSTIC: culling off so a wrong-winding decal quad still renders.
	Direct3D_SetCullMode(D3D11_CULL_NONE);
	Decal_Draw();
	Direct3D_SetCullMode(D3D11_CULL_BACK);
	Particle_Draw();
	Direct3D_SetDepthWriteEnable(true);
}

void ImpactFx_DebugInfo(int& decalCount, int& particleCount)
{
	decalCount = Decal_GetCount();
	particleCount = Particle_GetActiveCount();
}
