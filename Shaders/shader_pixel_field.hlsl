// Constants shared with C++.
#include "lighting_defines.h"

cbuffer PS_CONSTANT_BUFFER : register(b0)
{
    float4 diffuse_color;

}

cbuffer PS_CONSTANT_BUFFER : register(b1)
{
    float4 ambient_color;
}

cbuffer PS_CONSTANT_BUFFER : register(b2)
{
    float4 directional_world_vector;
    float4 directional_color = { 1.0f, 1.0f, 1.0f, 1.0f };
}

cbuffer PS_CONSTANT_BUFFER : register(b3)
{
    float3 eye_pos;
    float specular_power = 30.0f;
    float4 specular_color = { 0.1f, 0.1f, 0.1f, 1.0f };
    float3 fog_color;
    float2 fog_params;   // x = start, y = end; end <= start disables fog
}

struct PointLight
{
    float3 posW;
    float range;
    float4 color;
};

cbuffer PS_CONSTANT_BUFFER : register(b4)
{
    PointLight point_light[LIGHT_MAX_POINT_LIGHTS];
    int point_light_count;
    float3 dummy;
}

// After the cbuffers: its functions read them by name, and fxc needs them
// declared first.
#include "lighting_common.hlsli"

struct PS_IN
{
    float4 posH : SV_POSITION;
    float4 posW : POSITION0;
    float4 normalW : NORMAL0;
    float4 blend : COLOR0;
    float2 uv : TEXCOORD0;
};

Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
SamplerState samp;

float4 main(PS_IN pi):SV_TARGET
{
	// UV rotated 45 degrees (the samples below read pi.uv, not this)
    float2 uv;
    float angle = 3.1415926535f * 45 / 180.0f;
    uv.x = pi.uv.x * cos(angle) + pi.uv.y * sin(angle);
    uv.y = -pi.uv.x * sin(angle) + pi.uv.y * cos(angle);

    // Blend the two textures with the vertex color's g and r channels.
    float4 tex_color
		= tex0.Sample(samp, pi.uv) * pi.blend.g
		+ tex1.Sample(samp, pi.uv) * pi.blend.r;

    float3 material_color = tex_color.rgb * diffuse_color.rgb;

    // Terrain uses half-Lambert: take the shared lighting, then swap its
    // hard-Lambert directional diffuse for the wrapped one (dot -1..1 -> 0..1).
    float3 color = ApplyLighting(material_color, pi.normalW.xyz, pi.posW.xyz);

    {
        float3 normalW = normalize(pi.normalW).xyz;
        float3 dir     = directional_world_vector.xyz;
        float  hardDl  = max(0.0f, dot(-dir, normalW));
        float  softDl  = (dot(-dir, normalW) + 1.0f) * 0.5f;
        color += material_color * directional_color.rgb * (softDl - hardDl);
    }

    for (int i = 0; i < point_light_count; i++)
    {
        color += PointLightContribution(
            material_color,
            pi.normalW.xyz,
            pi.posW.xyz,
            point_light[i].posW,
            point_light[i].range,
            point_light[i].color);
    }

    // Fog only when the env sets a range.
    if (fog_params.y > fog_params.x)
    {
        color = ApplyFog(color, pi.posW.xyz);
    }

    // Terrain is opaque whatever the texture alpha.
    return float4(color, 1.0f);

}