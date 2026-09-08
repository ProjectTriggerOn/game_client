#pragma once
#include <DirectXMath.h>

#include "mouse.h"
#include "player_fps.h"
#ifndef PLAYER_CAM_FPS_H
#define PLAYER_CAM_FPS_H

void PlayerCamFps_Initialize();
void PlayerCamFps_Finalize();
void PlayerCamFps_Update(double elapsed_time, const DirectX::XMFLOAT3& camera_position);

const DirectX::XMFLOAT3& PlayerCamFps_GetFront();
const DirectX::XMFLOAT3& PlayerCamFps_GetPosition();
void PlayerCamFps_SetPosition(const DirectX::XMFLOAT3& position);
void PlayerCamFps_SetFront(const DirectX::XMFLOAT3& front);

void PlayerCamFps_SetYaw(float yaw);
void PlayerCamFps_SetPitch(float pitch);

// Raw aim angles without recoil punch, for the InputCmd: it carries pure
// player intent, and punch is visual only.
float PlayerCamFps_GetRawYaw();
float PlayerCamFps_GetRawPitch();

void PlayerCamFps_SetInvertY(bool invert = true);
bool PlayerCamFps_GetInvertY();

void PlayerCamFps_SetSensitivity(float s);
float PlayerCamFps_GetSensitivity();

// Recoil punch. The camera does NOT integrate its own copy: it
// stores the absolute offset it is handed, which PlayerFps pushes every frame
// from RecoilTotalOffsets(pool) — the same value the server ray-casts through
// (WYSIWYG). Pitch is positive up, radians.
//
// It used to accumulate per-shot deltas and run its own exp(-decayHz*dt)
// recovery. That decayed the WHOLE accumulator while the pool decays only
// `punch` and never `shotKick`, so the rendered view sank below the server's
// aim line by shotKick — ~1.5° per magazine, growing all life (fixed 2026-09;
// covered by Game/tests/test_recoil_view_sync.cpp).
void PlayerCamFps_SetPunch(float punchPitch, float punchYaw);

// Reads back the rendered punch (pitch positive up, rad); PlayerFps's debug
// build checks it against the pool.
void PlayerCamFps_GetPunch(float& punchPitch, float& punchYaw);


const DirectX::XMFLOAT4X4& PlayerCamFps_GetViewMatrix();
const DirectX::XMFLOAT4X4& PlayerCamFps_GetProjectMatrix();

void PlayerCamFps_Debug(const PlayerFps& pf);

#endif
