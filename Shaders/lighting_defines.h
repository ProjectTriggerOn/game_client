// Lighting constants shared by C++ and HLSL. Both MSVC and fxc include this
// file, so it holds plain #defines only, with a classic include guard (fxc
// warns on #pragma once). Rebuild the shaders after changing a value: the .cso
// files bake it in.

#ifndef TRIGGERON_LIGHTING_DEFINES_H
#define TRIGGERON_LIGHTING_DEFINES_H

// Each light is 32 bytes, so the point-light cbuffer is 16 * 32 + 16 = 528
// bytes, far under D3D11's 64 KB limit. The shader loops to point_light_count,
// so a higher cap costs nothing on maps with fewer lights.
#define LIGHT_MAX_POINT_LIGHTS 16

// Mirrored by the C++ enum LightCbufferSlot (Graphics/light.h); HLSL can't use
// the enum, so both sides must agree on these numbers.
#define LIGHT_CB_SLOT_AMBIENT     1
#define LIGHT_CB_SLOT_DIRECTIONAL 2
#define LIGHT_CB_SLOT_SPECULAR    3
#define LIGHT_CB_SLOT_POINTLIGHTS 4

#endif // TRIGGERON_LIGHTING_DEFINES_H
