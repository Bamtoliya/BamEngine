#include "common.hlsli"
#include "shading_flags.hlsli"
#include "normalMapDecode.hlsli"
#include "aerialPerspective.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal   : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent  : TANGENT;
    float4 Color    : COLOR0;
    nointerpolation float PickingId : TEXCOORD5;
};

// MaterialInterface.h의 MaterialConstants와 같은 배치 (Space 3, b0 / RHI Slot 2)
struct MaterialConstants
{
    uint materialFlags;
    float roughness;
    float metallic;
    float cavity;
    float4 baseColor;
    float3 emissiveColor;
    float ao;
    float3 shadingParams;
    float specularLevel;
};

ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);

// ForwardTransparent/OIT 패스 상수 버퍼(WaterLightingData)의 offset 144B(9 * float4) Aerial 필드와 레이아웃 일치
struct TranslucentAtmospherePassData
{
    float4 _PreAerial[9];
    AerialPerspectiveData Aerial;
};
ConstantBuffer<TranslucentAtmospherePassData> gTranslucentAtmosphere : register(b1, space3);

SamplerState g_SceneColorSampler : register(s0, space3);

Texture2D g_DiffuseMap : register(t0, space1);
Texture2D g_NormalMap : register(t1, space1);
SamplerState g_MaterialSampler : register(s0, space1);

float4 main(PS_INPUT input) : SV_TARGET0
{
    float4 diffuse = gMaterial.baseColor * input.Color;
    if ((gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP) != 0u)
    {
        diffuse *= g_DiffuseMap.Sample(g_MaterialSampler, input.TexCoord);
    }

    const float alpha = saturate(diffuse.a);
    if (alpha < 0.001f)
    {
        discard;
    }

    float3 N = normalize(input.Normal);
    if ((gMaterial.materialFlags & FLAG_HAS_NORMAL_MAP) != 0u)
    {
        const float3 normalSample = DecodeTangentNormal(
            g_NormalMap.Sample(g_MaterialSampler, input.TexCoord).xyz,
            IsBC5MaterialTexture(gMaterial.materialFlags, 1u));
        const float3 T = normalize(input.Tangent);
        const float3 B = cross(N, T);
        const float3x3 TBN = float3x3(T, B, N);
        N = normalize(mul(normalSample, TBN));
    }

    const float3 V = normalize(commonData.CameraPos - input.WorldPos);
    if (dot(N, V) < 0.0f)
    {
        N = -N;
    }

    const float3 L = normalize(float3(0.45f, 0.80f, 0.38f));
    const float ndl = saturate(dot(N, L));
    const float hemi = 0.35f + 0.65f * (N.y * 0.5f + 0.5f);
    const float aoVal = clamp(gMaterial.ao, 0.0f, 1.0f);
    float3 litColor = diffuse.rgb * ((0.35f * hemi + 0.75f * ndl) * aoVal) + gMaterial.emissiveColor;
    litColor = ApplyAerialPerspective(litColor, input.WorldPos, commonData.CameraPos,
        gTranslucentAtmosphere.Aerial, g_SceneColorSampler, 0.0f, 1.0f);

    return float4(litColor, alpha);
}