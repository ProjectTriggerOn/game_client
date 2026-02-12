
cbuffer VS_CONSTANT_BUFFER : register(b0)
{float4x4 proj;}

cbuffer VS_CONSTANT_BUFFER : register(b1)
{
    float4x4 world;
}
struct VS_IN
{
    float4 posL : POSITION0;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

struct VS_OUT
{
    float4 posH : SV_POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

VS_OUT main(VS_IN vi)
{
    VS_OUT vo;
    
    vi.posL = mul(vi.posL, world);
    vo.posH  = mul(vi.posL, proj);
    vo.color = vi.color;
    vo.uv    = vi.uv;
    return vo;
}
