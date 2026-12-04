// 넓은 바다 수면 정점 셰이더. 6개 거스트너 파도(oceanWaves.hlsli)를 월드 좌표 기준으로 겹쳐 CPU 부력 계산과 같은 높이를 만든다.
#include "common.hlsli"
#include "instanceData.hlsli"
#include "oceanWaves.hlsli"

struct VS_INPUT
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent : TANGENT;
    float3 Binormal : BINORMAL;
    float4 Color : COLOR;
};

struct VS_OUTPUT
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent : TANGENT;
    float4 Color : COLOR0;
    nointerpolation float PickingId : TEXCOORD5;
    float Jacobian : TEXCOORD6;
    nointerpolation float RestWaterLevel : TEXCOORD7;
};

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
    VS_OUTPUT output;
    const float4x4 world = g_Instances[instanceId].WorldMatrix;
    const float4 worldPosition = mul(world, float4(input.Position, 1.0f));

    const OceanSurface surface = EvaluateOcean(worldPosition.xz, commonData.Time);
    const float3 displaced = worldPosition.xyz + surface.Offset;

    output.Position = mul(commonData.ViewProjection, float4(displaced, 1.0f));
    output.WorldPos = displaced;
    output.Normal = normalize(surface.Normal);
    output.Tangent = normalize(surface.Tangent);
    output.TexCoord = input.TexCoord;
    output.Color = input.Color;
    output.PickingId = g_Instances[instanceId].PickingData.x;
    output.Jacobian = surface.Jacobian;
    output.RestWaterLevel = worldPosition.y;
    return output;
}
