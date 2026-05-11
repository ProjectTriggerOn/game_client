
cbuffer VS_CONSTANT_BUFFER : register(b0)
{
    float4x4 world;
}

cbuffer VS_CONSTANT_BUFFER : register(b1)
{
    float4x4 view;
}

cbuffer VS_CONSTANT_BUFFER : register(b2)
{
    float4x4 proj;
}

cbuffer VS_BONE_BUFFER : register(b3)
{
    float4x4 boneTransforms[256];
}

struct VS_IN
{
    float4 posL : POSITION0;
    float3 normalL : NORMAL0;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float4 weights : WEIGHTS;
    uint4 bones : BONES;
};

struct VS_OUT
{
    float4 posH : SV_POSITION;
    float4 posW : POSITION0;
    float4 normalW : NORMAL0;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

VS_OUT main(VS_IN vi)
{
    VS_OUT vo;
    
    float4x4 boneTransform =
        boneTransforms[vi.bones.x] * vi.weights.x +
        boneTransforms[vi.bones.y] * vi.weights.y +
        boneTransforms[vi.bones.z] * vi.weights.z +
        boneTransforms[vi.bones.w] * vi.weights.w;

    // The normal skips the inverse-transpose: bones are assumed to carry no
    // non-uniform scale.
    float4 posL_skinned = mul(vi.posL, boneTransform);
    float4 normalL_skinned = mul(float4(vi.normalL, 0.0f), boneTransform);

    float4x4 mtxWV = mul(world, view);
    float4x4 mtxWVP = mul(mtxWV, proj);
    
    vo.posH = mul(posL_skinned, mtxWVP);
    vo.posW = mul(posL_skinned, world);
    
    float4 normalW = mul(normalL_skinned, world);
    vo.normalW = normalize(normalW);
    
    vo.color = vi.color;
    vo.uv = vi.uv;

    return vo;
}
