#pragma once
#include <DirectXMath.h>

#include "mouse.h"
#include "player_fps.h"
#ifndef PLAYER_CAM_FPS_H
#define PLAYER_CAM_FPS_H

void PlayerCamFps_Initialize();
void PlayerCamFps_Finalize();
// This frame's mouse delta -> raw yaw/pitch. Must run before the input sampler
// reads the raw angles, or every command carries the previous frame's aim.
void PlayerCamFps_ApplyMouseLook();
// View from the (already updated) angles plus the recoil punch.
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

// Stores the absolute recoil offset PlayerFps pushes every frame from
// RecoilTotalOffsets(pool), the value the server ray-casts through. The camera
// must not integrate or decay a copy of its own: the pool never decays
// shotKick, so a camera-side decay sinks the view below the server's aim line.
// Pitch positive up, radians.
void PlayerCamFps_SetPunch(float punchPitch, float punchYaw);

// Reads back the rendered punch (pitch positive up, rad); PlayerFps's debug
// build checks it against the pool.
void PlayerCamFps_GetPunch(float& punchPitch, float& punchYaw);


const DirectX::XMFLOAT4X4& PlayerCamFps_GetViewMatrix();
const DirectX::XMFLOAT4X4& PlayerCamFps_GetProjectMatrix();

void PlayerCamFps_Debug(const PlayerFps& pf);

#endif
