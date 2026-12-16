#pragma once

// Weapon sight reticle: a quad inside the sight's see-through window, drawn
// unlit and compensated for the HDR exposure + ACES tone map with the shared
// unlit tint (Graphics/unlit_compensation.h), as the sky dome is. Everything
// outside the dot is transparent and discarded by the unlit pixel shader's
// clip(), so scaling the quad in place scales only the visible dot.
//
// Owns the config key weapon.reticle_scale, shared by the first- and
// third-person draw paths.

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
