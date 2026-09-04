#pragma once
// Local fire counter -> raycast against the collision world -> bullet hole
// decal + spark burst. Owns the decal/particle draw state (depth test on,
// write off).
#include <DirectXMath.h>

void ImpactFx_Initialize();
void ImpactFx_Finalize();

// Advances particles and turns each new round on the local fire counter into
// an impact.
void ImpactFx_Update(double elapsed_time);

// Inject the active camera's view (decided by isDebugCam in Game_Draw) and
// draw decals + particles. Pair with Direct3D_SetDepthWriteEnable(false).
void ImpactFx_SetCamera(const DirectX::XMFLOAT4X4& view);
void ImpactFx_Draw();

void ImpactFx_DebugInfo(int& decalCount, int& particleCount);
