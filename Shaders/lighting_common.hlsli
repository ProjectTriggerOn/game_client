// Lighting math shared by the lit pixel shaders (shader_pixel_3d, _3d_ani,
// _field). The caller declares every cbuffer, sampler and texture, plus the
// PointLight struct, before including this; the functions read these globals
// by name:
//   cbuffer b1: float4 ambient_color
//   cbuffer b2: float4 directional_world_vector  (world-space, w = 0)
//               float4 directional_color
//   cbuffer b3: float3 eye_pos
//               float  specular_power
//               float4 specular_color
//               float3 fog_color
//               float2 fog_params       // x = start, y = end (distances)

#ifndef TRIGGERON_LIGHTING_COMMON_HLSLI
#define TRIGGERON_LIGHTING_COMMON_HLSLI

#include "lighting_defines.h"

// Directional (Lambert) + ambient + Phong specular, without point lights.
// material_color is the combined albedo (tex * vertexColor * diffuse).
float3 ApplyLighting(
    float3 material_color,
    float3 normalW,
    float3 posW)
{
    float3 normal = normalize(normalW);

    float3 dir = directional_world_vector.xyz;

    float dl = max(0.0f, dot(-dir, normal));
    float3 diffuse = material_color * directional_color.rgb * dl;

    float3 ambient = material_color * ambient_color.rgb;

    float3 toEye = normalize(eye_pos - posW);
    float3 r = reflect(normalize(dir), normal);
    float t = pow(max(dot(r, toEye), 0.0f), specular_power);
    float3 specular = specular_color.rgb * t;

    return ambient + diffuse + specular;
}

// One point light's diffuse + specular; the caller sums it over its lights.
// Diffuse attenuation is (max(1 - dist/range, 0))^2, zero when range <= 0
// rather than dividing by zero. Specular uses the light's own color, not
// specular_color, and is not attenuated.
float3 PointLightContribution(
    float3 material_color,
    float3 normalW,
    float3 posW,
    float3 light_posW,
    float light_range,
    float4 light_color)
{
    float3 normal = normalize(normalW);

    float3 lightToPixel = posW - light_posW;
    float dist = length(lightToPixel);

    float A = 0.0f;
    if (light_range > 0.0f)
    {
        float oneMinus = max(1.0f - dist / light_range, 0.0f);
        A = oneMinus * oneMinus;
    }

    // From the light to the pixel.
    float3 LtoP = normalize(lightToPixel);
    float3 diffuse = material_color * light_color.rgb * A
                   * max(0.0f, dot(-LtoP, normal));

    float3 toEye = normalize(eye_pos - posW);
    float3 r     = reflect(LtoP, normal);
    float  t     = pow(max(dot(r, toEye), 0.0f), specular_power);
    float3 spec  = light_color.rgb * t;

    return diffuse + spec;
}

// Linear distance fog on the lit color. Callers apply it only when
// fog_params.y > fog_params.x, so an all-zero env block means no fog.
float3 ApplyFog(float3 color, float3 posW)
{
    float dist = length(eye_pos - posW);
    float fogStart = fog_params.x;
    float fogEnd   = fog_params.y;
    float range    = max(fogEnd - fogStart, 1e-6f);
    float factor   = saturate((dist - fogStart) / range);
    return lerp(color, fog_color, factor);
}

#endif // TRIGGERON_LIGHTING_COMMON_HLSLI
