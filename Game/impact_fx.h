#pragma once
// Locally predicted shot ray -> raycast against the map colliders -> bullet
// hole decal + spark burst. Owns the decal/particle draw state (depth test on,
// write off).
#include <DirectXMath.h>

#include "sim_player.h"

void ImpactFx_Initialize();
void ImpactFx_Finalize();

void ImpactFx_Update(double elapsed_time);

// One locally predicted shot (PredictedStep::shot): decal and sparks where the
// ray first meets the map.
void ImpactFx_OnShot(const sim::ShotRay& shot);

// Inject the active camera's view (decided by isDebugCam in Game_Draw) and
// draw decals + particles. Pair with Direct3D_SetDepthWriteEnable(false).
void ImpactFx_SetCamera(const DirectX::XMFLOAT4X4& view);
void ImpactFx_Draw();

void ImpactFx_DebugInfo(int& decalCount, int& particleCount);
