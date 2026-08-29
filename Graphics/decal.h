#pragma once
// Bullet-hole decals in a fixed ring buffer (oldest overwritten). Drawn with
// the billboard shader but surface-aligned rather than facing the eye.
#include <DirectXMath.h>

constexpr int DECAL_MAX = 128;

void Decal_Initialize();
void Decal_Finalize();

// `normal` must be unit length; the decal is pushed slightly along it to avoid
// z-fighting.
void Decal_Create(const DirectX::XMFLOAT3& hitPos, const DirectX::XMFLOAT3& normal);

void Decal_Draw(); // depth-write-off state expected (see ImpactFx_Draw)

int Decal_GetCount(); // for the debug panel

// Test/inspection accessor (index into the pool, not a handle).
DirectX::XMFLOAT4X4 Decal_DebugGetWorldMatrix(int slotIndex);
