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

    // Alpha cutout: discard near-transparent fragments so they never write depth.
    // Blending alone is not enough: Game_Draw() runs Map_Draw() after the player
    // draws, so a transparent fragment that wrote depth makes the map behind it
    // fail the LESS test and leaves the sky dome visible through the quad. This
    // is safe for the sky dome and the reticles (the other ModelDrawUnlit
    // callers): the sky texture is an opaque JPG, and the reticle quad relies on
    // the discard for its transparent surround. Shader_3DUnlit_SetColor always
    // passes alpha 1.0.
    clip(color.a - 0.5f);

    return color;
}