#pragma once

// Weapon sight reticle: a quad inside the sight's window, drawn unlit so it
// stays bright. The unlit pixel shader clip()s everything outside the dot, so
// scaling the quad in place scales only the dot. This module owns the config
// key weapon.reticle_scale, shared by the first- and third-person draw paths.

#include <DirectXMath.h>

#include "model.h"

// Subscribes to weapon.reticle_scale on the first call only. The subscription
// fires at once if the key has a value, so this is also the initial read.
void Reticle_Initialize();

// Centroid of the reticle mesh in model space, the pivot for Reticle_Draw's
// scale. Cache it at load time. Assumes ModelLoad(path, 1.0f) (scale 1,
// isBlender false) so the raw aiMesh vertices match what reaches the GPU.
DirectX::XMFLOAT3 Reticle_GetCenter(MODEL* model);

// Draws the reticle scaled about `center` by weapon.reticle_scale. `world` is
// the transform that places the un-scaled quad on the sight.
void Reticle_Draw(MODEL* model, const DirectX::XMFLOAT3& center, const DirectX::XMMATRIX& world);
