#pragma once
#ifndef SCENE_LIGHTING_H
#define SCENE_LIGHTING_H

#include <DirectXMath.h>

// Applies the loaded map's lighting environment to the shared lighting
// pipeline, converting every value to linear before it reaches the GPU.
// Ambient and fog colours (and the default grey ambient fallback) are
// sRGB-decoded; the fixed grey specular tint is decoded; the directional colour
// from Map_GetDirectionalLight is already linear (premultiplied by intensity)
// and must not be decoded again; point-light colours are decoded in map.cpp.
//
// Finishes with Light_Flush(), the single per-frame lighting upload. Call once
// per frame before drawing lit geometry, after the camera matrices are set.
// `eyePos` is the active camera's world-space position.
void SceneLighting_ApplyFromMap(const DirectX::XMFLOAT3& eyePos);

#endif // SCENE_LIGHTING_H
