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
    nointerpolation float2 WaveShading : TEXCOORD8; // x: wave time, y: per-pixel normal weight
    float2 RestXZ : TEXCOORD9;
};

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
    VS_OUTPUT output;
    const InstanceData instance = g_Instances[instanceId];
    const float4x4 world = instance.WorldMatrix;
    const float4 worldPosition = mul(world, float4(input.Position, 1.0f));

    // Negative material custom data W freezes the ocean phase for mesh comparisons.
    const float4 customData = GetInstanceMaterialCustomData(instance);
    const float fixedWaveTime = -customData.w;
    const float waveTime = fixedWaveTime > 0.0f && isfinite(fixedWaveTime) ? fixedWaveTime : commonData.Time;
    const OceanSurface surface = EvaluateOcean(worldPosition.xz, waveTime);
    const float3 displaced = worldPosition.xyz + surface.Offset;

    output.Position = mul(commonData.ViewProjection, float4(displaced, 1.0f));
    output.WorldPos = displaced;
    output.Normal = normalize(surface.Normal);
    output.Tangent = normalize(surface.Tangent);
    output.TexCoord = input.TexCoord;
    output.Color = input.Color;
    output.PickingId = instance.PickingData.x;
    output.Jacobian = surface.Jacobian;
    output.RestWaterLevel = worldPosition.y;
    output.WaveShading = float2(waveTime, saturate(customData.z));
    output.RestXZ = worldPosition.xz;
    return output;
}
