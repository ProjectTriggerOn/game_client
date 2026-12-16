// Turns the map's authored sRGB lighting values into the linear environment the
// HDR pipeline expects, shared by the game scene and the editor.

#include "scene_lighting.h"

#include <DirectXMath.h>

#include "color_math.h"
#include "light.h"
#include "map.h"

using namespace DirectX;

namespace
{
    // Fixed specular and ambient fallback constants copied from the pre-HDR
    // lighting setup; authored in sRGB, so decode them like map colours.
    constexpr float kSpecularPower = 4.0f;
    constexpr float kSpecularGrey  = 0.3f;
    constexpr float kDefaultAmbient = 0.5f;

    XMFLOAT4 LinearColor4(const XMFLOAT3& srgb, float alpha)
    {
        const XMFLOAT3 linear = ColorMath::SrgbToLinear(srgb);
        return { linear.x, linear.y, linear.z, alpha };
    }
}

void SceneLighting_ApplyFromMap(const XMFLOAT3& eyePos)
{
    // Ambient: the map's env when authored, otherwise the default grey
    // fallback. Both are sRGB and must be decoded.
    if (Map_HasEnvironment()) {
        Light_SetAmbient(ColorMath::SrgbToLinear(Map_GetAmbient()));
    } else {
        Light_SetAmbient(ColorMath::SrgbToLinear(
            { kDefaultAmbient, kDefaultAmbient, kDefaultAmbient }));
    }

    // Map_GetDirectionalLight already returns linear colour (sRGB-decoded, then
    // scaled by intensity), so do not decode it again. With no sun, the
    // straight-down white fallback is identical in both spaces.
    XMFLOAT3 sunDir  = { 0.0f, -1.0f, 0.0f };
    XMFLOAT3 sunColor = { 1.0f, 1.0f, 1.0f };
    XMFLOAT3 authored;
    if (Map_GetDirectionalLight(&authored, &sunColor)) {
        sunDir = authored;
    }

    XMFLOAT4 dir;
    XMStoreFloat4(&dir, XMVector3Normalize(XMLoadFloat3(&sunDir)));
    Light_SetDirectionalWorld(dir, { sunColor.x, sunColor.y, sunColor.z, 1.0f });

    // Fixed specular power and grey colour; the grey is sRGB, so decode it.
    Light_SetSpecularWorld(eyePos, kSpecularPower,
        LinearColor4({ kSpecularGrey, kSpecularGrey, kSpecularGrey }, 1.0f));

    // Fog colour comes from the map env, decoded; no env means fog off. The
    // shader additionally gates on fogEnd > fogStart.
    if (Map_HasEnvironment()) {
        Light_SetFog(true, ColorMath::SrgbToLinear(Map_GetFogColor()),
            Map_GetFogStart(), Map_GetFogEnd());
    } else {
        Light_SetFog(false, { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f);
    }

    // Keep the point-light cbuffer populated with the lights closest to the
    // camera (colours are decoded in map.cpp) and upload every dirty cbuffer.
    Map_UpdatePointLightsNearCamera(eyePos);
    Light_Flush();
}
