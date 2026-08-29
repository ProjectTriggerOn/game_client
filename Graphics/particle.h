#pragma once
// Particle pool driven by a table of registered ParticleConfigs. Only
// Particle_Draw touches D3D, so the rest is unit-testable.
#include <DirectXMath.h>

constexpr int PARTICLE_MAX = 1024;
constexpr int PARTICLE_CONFIG_MAX = 32;

// Ranged fields are sampled uniformly in [min, max] per particle. Velocity is
// `direction` tilted by a uniform disc sample of half-angle `spreadDeg`.
struct ParticleConfig
{
	DirectX::XMFLOAT3 direction{ 0.0f, 1.0f, 0.0f }; // unit vector (cone axis)
	float spreadDeg = 0.0f;      // cone half-angle in degrees
	float speedMin = 1.0f;
	float speedMax = 1.0f;
	float lifeMin = 1.0f;        // seconds
	float lifeMax = 1.0f;
	float sizeMin = 1.0f;        // world units (quad scale)
	float sizeMax = 1.0f;
	float sizeGrowRate = 0.0f;   // units per second, may be negative
	float gravity = 0.0f;        // units per second^2, pulls -Y
	float damping = 0.0f;        // velocity *= (1 - damping*dt), 0 = none
	DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
	bool alphaFadeout = true;    // scale alpha by remaining lifetime
	int textureId = -1;
};

ParticleConfig ParticleConfigDefaults();

void Particle_Initialize();
void Particle_Finalize();
void Particle_Update(double elapsed_time);
void Particle_Draw();

int Particle_RegisterConfig(const ParticleConfig& config); // -1 when full
void Particle_Emit(int configId, const DirectX::XMFLOAT3& pos, int count);

// Overrides only the cone axis for this burst, e.g. sparks along a hit normal
// that isn't known when the config is registered.
void Particle_EmitDirectional(int configId, const DirectX::XMFLOAT3& pos,
	int count, const DirectX::XMFLOAT3& direction);

int Particle_GetActiveCount();

// Test/inspection accessors (index into the pool, not a handle).
DirectX::XMFLOAT3 Particle_DebugGetPosition(int slotIndex);
DirectX::XMFLOAT4 Particle_DebugGetColor(int slotIndex);
DirectX::XMFLOAT3 Particle_DebugGetVelocity(int slotIndex);
