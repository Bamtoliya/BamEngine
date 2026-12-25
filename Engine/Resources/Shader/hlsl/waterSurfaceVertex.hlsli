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
    nointerpolation float3 WaveShading : TEXCOORD8; // x: 파도 시각, y: 픽셀 단위 파도 법선 사용(1) 여부, z: 0 열린 수면, 1 닫힌 볼륨 옆면, 2 닫힌 볼륨 수면(R6b)
    float2 RestXZ : TEXCOORD9;
    float WaveScale : TEXCOORD10; // 수심 감쇠 파도 진폭 배율(R6c-3). PS가 같은 배율로 파도 법선을 다시 평가한다.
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
    // CustomData.y: 0 열린 수면, 1 닫힌 볼륨 옆면, 2 닫힌 볼륨 수면(R6b). 옆면의 texCoord.y는 수면에서 내려온 깊이라 윗줄(0)만
    // 수면 가장자리와 같이 파도로 움직이고, 법선은 메시의 바깥 수평 법선을 그대로 쓴다. 정지 수면은 그 정점 위 수면 높이다.
    const float volumeKind = round(customData.y);
    const bool skirt = volumeKind == 1.0f;
    const float skirtDepth = skirt ? input.TexCoord.y : 0.0f;

    // CustomData.x = 1: 정점 색 A가 그 정점의 정지 수심(m)이다(WaterBodyComponent 파도 바다·옆면, R6c-3). 얕은 곳의 파고를 줄인다.
    const float waveScale = customData.x > 0.5f ? OceanDepthWaveScale(input.Color.a) : 1.0f;

    float3 displaced = worldPosition.xyz;
    output.Normal = normalize(mul((float3x3)instance.WorldMatrix, input.Normal));
    output.Tangent = normalize(mul((float3x3)instance.WorldMatrix, input.Tangent));
    output.Jacobian = 1.0f;
    [branch] if (waves && skirtDepth < 1.0e-4f)
    {
        const OceanSurface surface = EvaluateOcean(worldPosition.xz, waveTime, 0.0f.xx, 0.0f.xx, waveScale);
        displaced += surface.Offset;
        if (!skirt)
        {
            output.Normal = normalize(surface.Normal);
            output.Tangent = normalize(surface.Tangent);
            output.Jacobian = surface.Jacobian;
        }
    }

    // 거친 호수 메시 정점의 직선 쿼드 각짐·뾰족 뿔을 막기 위해 정점 변위는 완만하게(35%) 적용하고,
    // 실제 파동·파장의 3D 입체감과 반짝임은 PS의 픽셀 단위 WaterWake 법선(wake.yz)으로 선명하게 표현한다.
    if (skirtDepth < 1.0e-4f)
    {
        const float4 swe = SampleShallowWater2D(worldPosition.xz);
        displaced.y += WaterWakeSample(worldPosition.xz).x * 0.35f * (1.0f - swe.w) + swe.x;
    }

    output.Position = mul(commonData.ViewProjection, float4(displaced, 1.0f));
    output.WorldPos = displaced;
    output.TexCoord = input.TexCoord;
    output.Color = input.Color;
    output.PickingId = instance.PickingData.x;
    output.RestWaterLevel = skirt ? mul(instance.WorldMatrix, float4(input.Position + float3(0.0f, skirtDepth, 0.0f), 1.0f)).y : worldPosition.y;
    output.WaveShading = float3(waveTime, waves ? 1.0f : 0.0f, volumeKind);
    output.RestXZ = worldPosition.xz;
    output.WaveScale = waveScale;
    return output;
}

#endif
