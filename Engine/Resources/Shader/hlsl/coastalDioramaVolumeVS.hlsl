#include "common.hlsli"
#include "instanceData.hlsli"
#include "coastalDioramaVolume.hlsli"

struct VS_INPUT
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float4 Color : COLOR;
};

CoastalWaterVaryings main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
    const float4x4 world = g_Instances[instanceId].WorldMatrix;
    const float3 origin = mul(world, float4(input.Position, 1.0f)).xyz;
    const float3 baseNormal = normalize(mul((float3x3)world, input.Normal));
    const float2 directionA = float2(-0.94f, 0.342f);
    const float2 directionB = float2(-0.80f, -0.60f);
    const float phaseA = dot(origin.xz, directionA) * 1.05f - commonData.Time * 1.35f;
    const float phaseB = dot(origin.xz, directionB) * 1.78f - commonData.Time * 1.65f;
    const float weight = input.Color.a;
    const float height = (0.34f * sin(phaseA) + 0.11f * sin(phaseB)) * weight;
    const float2 slope = (0.357f * cos(phaseA) * directionA + 0.1958f * cos(phaseB) * directionB) * weight;

    CoastalWaterVaryings output;
    output.WorldPos = origin + float3(0.0f, height, 0.0f);
    output.Position = mul(commonData.ViewProjection, float4(output.WorldPos, 1.0f));
    output.Normal = normalize(baseNormal - float3(slope.x, 0.0f, slope.y));
    output.Surface = float2(saturate(baseNormal.y), height);
    return output;
}
