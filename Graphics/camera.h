#pragma once
#ifndef CAMERA_H
#define CAMERA_H
#include <DirectXMath.h>

void Camera_Initialize();
void Camera_Finalize(void);

void Camera_SetMatrixToShader(const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& proj);

#endif
