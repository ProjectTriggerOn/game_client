cbuffer PS_CONSTANT_BUFFER : register(b0)
{
    float4 diffuse_color;
}

struct PS_IN
{
    float4 posH : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Texture2D tex;
SamplerState samplerState;

float4 main(PS_IN ps_in) : SV_TARGET
{
    float4 color = tex.Sample(samplerState, ps_in.uv) * diffuse_color;

    // Alpha cutout so transparent texels never write depth: Map_Draw() runs after
    // the player draws, so a depth-writing transparent fragment would hide the map
    // behind it and show the sky dome through the quad. The sky dome (the only
    // other ModelDrawUnlit caller) is unaffected: its JPG and tint are fully opaque.
    clip(color.a - 0.5f);

    return color;
}