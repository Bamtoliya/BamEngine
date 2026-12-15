// 새 물 경로(WaterRenderingRebuildPlan R1)의 정점 단계. waterSurfaceVS(파도)·waterSurfaceFlatVS(평면)가
// WATER_SURFACE_WAVES 값만 바꿔 include한다. 출력은 waterSurfacePS 입력과 같아야 한다.
#ifndef BAM_WATER_SURFACE_VERTEX_HLSLI
#define BAM_WATER_SURFACE_VERTEX_HLSLI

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
    nointerpolation float2 WaveShading : TEXCOORD8; // x: 파도 시각, y: 픽셀 단위 파도 법선 사용(1) 여부
    float2 RestXZ : TEXCOORD9;
};

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
    VS_OUTPUT output;
    const InstanceData instance = g_Instances[instanceId];
    const float4 worldPosition = mul(instance.WorldMatrix, float4(input.Position, 1.0f));

    // oceanVS와 같은 약속: 머티리얼 CustomData.w가 음수면 그 절댓값 시각으로 파도를 멈춘다(비교 캡처용).
    const float4 customData = GetInstanceMaterialCustomData(instance);
    const float fixedWaveTime = -customData.w;
    const float waveTime = fixedWaveTime > 0.0f && isfinite(fixedWaveTime) ? fixedWaveTime : commonData.Time;
    // CustomData.z: 0이면 이 VS의 기본값, 1이면 평면, 2면 파도. WaterBodyComponent는 BodyType·UseOceanWaves로 정해 넣는다(CPU 부력과 같은 기준, R6a).
    const bool waves = customData.z > 1.5f || (customData.z < 0.5f && WATER_SURFACE_WAVES != 0);

    float3 displaced = worldPosition.xyz;
    output.Normal = normalize(mul((float3x3)instance.WorldMatrix, input.Normal));
    output.Tangent = normalize(mul((float3x3)instance.WorldMatrix, input.Tangent));
    output.Jacobian = 1.0f;
    [branch] if (waves)
    {
        const OceanSurface surface = EvaluateOcean(worldPosition.xz, waveTime);
        displaced += surface.Offset;
        output.Normal = normalize(surface.Normal);
        output.Tangent = normalize(surface.Tangent);
        output.Jacobian = surface.Jacobian;
    }

    output.Position = mul(commonData.ViewProjection, float4(displaced, 1.0f));
    output.WorldPos = displaced;
    output.TexCoord = input.TexCoord;
    output.Color = input.Color;
    output.PickingId = instance.PickingData.x;
    output.RestWaterLevel = worldPosition.y;
    output.WaveShading = float2(waveTime, waves ? 1.0f : 0.0f);
    output.RestXZ = worldPosition.xz;
    return output;
}

#endif
