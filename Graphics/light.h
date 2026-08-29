#pragma once
#ifndef LIGHT_H
#define LIGHT_H

#include <d3d11.h>
#include <DirectXMath.h>

// Lighting constants shared with HLSL (LIGHT_MAX_POINT_LIGHTS, LIGHT_CB_SLOT_*).
#include "../Shaders/lighting_defines.h"

using namespace DirectX;

namespace triggeron
{
    // Typed copy of the LIGHT_MAX_POINT_LIGHTS define; prefer the define.
    inline constexpr int LIGHT_MAX_POINT_LIGHTS_CPP = LIGHT_MAX_POINT_LIGHTS;

    // PS cbuffer registers. HLSL reads the same numbers from lighting_defines.h.
    enum class LightCbufferSlot : int
    {
        Material    = 0,   // per-shader own material color; not managed here
        Ambient     = LIGHT_CB_SLOT_AMBIENT,
        Directional = LIGHT_CB_SLOT_DIRECTIONAL,
        Specular    = LIGHT_CB_SLOT_SPECULAR,
        PointLights = LIGHT_CB_SLOT_POINTLIGHTS,
    };
}

// Each struct mirrors one PS cbuffer exactly; the static_asserts at the bottom
// check the sizes against the HLSL layout.

struct PointLight
{
    DirectX::XMFLOAT3 LightPosition;   // float3
    float range;                       // float
    DirectX::XMFLOAT4 Color;           // float4
};

struct PointLightList
{
    PointLight pointLights[LIGHT_MAX_POINT_LIGHTS];
    int numPointLights;
    DirectX::XMFLOAT3 padding;
};

// A full float4 so the shader's ambient_color.w reads a defined value (1.0).
struct AmbientCB
{
    DirectX::XMFLOAT4 color;
};

// .w is always 0 so the HLSL dot(-directional_world_vector, normalW) can't pick
// up a garbage w term.
struct DirectionalLight
{
    DirectX::XMFLOAT4 DirectionalW0;   // xyz = direction, w = 0.0
    DirectX::XMFLOAT4 Color;
};

struct SpecularLight
{
    DirectX::XMFLOAT3 CameraPosition;   // offset 0, 12 B
    float SpecularPower;                // offset 12, 4 B
    DirectX::XMFLOAT4 SpecularColor;    // offset 16, 16 B

    // Fog rides in the specular cbuffer (b3) rather than taking a fifth
    // cbuffer. Packed with no implicit padding:
    //   offset 32: FogColor float3 (12 B) + FogColorPad float (4 B) = 16 B
    //   offset 48: FogStart float (4 B) + FogEnd float (4 B) + pad (8 B) = 16 B
    DirectX::XMFLOAT3 FogColor;
    float FogColorPad;
    float FogStart;
    float FogEnd;
    DirectX::XMFLOAT2 _pad;             // tail padding to 64 B
};

// CPU-side lighting state for a frame. Change it with Light_SetEnvironment or
// the per-field setters; Light_Flush uploads only the cbuffers that changed.

struct LightEnvironment
{
    DirectX::XMFLOAT4 ambient       = { 1.0f, 1.0f, 1.0f, 1.0f };
    DirectX::XMFLOAT3 sunDirection  = { 0.0f, -1.0f, 0.0f };
    DirectX::XMFLOAT4 sunColor      = { 1.0f, 1.0f, 1.0f, 1.0f };
    float             specularPower = 30.0f;
    DirectX::XMFLOAT4 specularColor = { 0.1f, 0.1f, 0.1f, 1.0f };

    // final = mix(color, fogColor, saturate((dist - fogStart) / (fogEnd - fogStart))),
    // skipped entirely when fogEnabled == 0.
    DirectX::XMFLOAT3 fogColor   = { 0.0f, 0.0f, 0.0f };
    float             fogStart   = 0.0f;
    float             fogEnd     = 0.0f;
    int               fogEnabled = 0;

    // Point lights themselves are set through the indexed API below.
    int pointLightCount = 0;
};

// Creates the four PS cbuffers. On failure returns false with nothing leaked.
bool Light_Initialize(ID3D11Device* pDevice, ID3D11DeviceContext* pContext);
void Light_Finalize(void);

// Marks changed fields dirty; does NOT upload.
void Light_SetEnvironment(const LightEnvironment& env);

LightEnvironment Light_GetEnvironment();

// The per-field setters only mark their cbuffer dirty; nothing reaches the GPU
// until Light_Flush.
void Light_SetAmbient(const DirectX::XMFLOAT3& color);

// Only direction.xyz is used; the cbuffer .w is forced to 0.
void Light_SetDirectionalWorld(
    const DirectX::XMFLOAT4& direction,
    const DirectX::XMFLOAT4& color);

void Light_SetSpecularWorld(
    const DirectX::XMFLOAT3& camera_position,
    float specular_power,
    const DirectX::XMFLOAT4& specular_color);

// fogStart / fogEnd are distances from the camera in world units. enabled ==
// false turns fog off regardless of the other values.
void Light_SetFog(bool enabled,
                  const DirectX::XMFLOAT3& color,
                  float fogStart,
                  float fogEnd);

void Light_SetPointLightByList(const PointLightList& list);
void Light_SetPointLightCount(int count);
void Light_SetPointLightWorldByCount(
    int index,
    const DirectX::XMFLOAT3& position,
    float range,
    const DirectX::XMFLOAT3& color);

// Uploads and binds every cbuffer changed since the last call. Call once per
// frame before drawing lit geometry.
void Light_Flush(void);

// Resets the dirty flags without uploading.
void Light_ClearDirty(void);

static_assert(sizeof(PointLight)     == 32, "PointLight must match the HLSL float3+float4 layout");
static_assert(sizeof(PointLightList) == sizeof(PointLight) * LIGHT_MAX_POINT_LIGHTS + 16, "PointLightList must match HLSL cbuffer layout (4-byte count + 12-byte pad)");
static_assert(sizeof(AmbientCB)      == 16, "AmbientCB must be exactly one float4");
static_assert(sizeof(DirectionalLight) == 32, "DirectionalLight must be two float4s");
static_assert(sizeof(SpecularLight)  == 64, "SpecularLight must pack to 64 B: float3+float+float4+float3+float+float+float+float2");

#endif // LIGHT_H
