#include "common.hlsli"
#include "instanceData.hlsli"
#include "foliageWind.hlsli"

struct VS_INPUT
{
    float3 Position : POSITION;
};

float4 main(VS_INPUT input, uint instanceId : SV_InstanceID) : SV_POSITION
{
    float4x4 world = g_Instances[instanceId].WorldMatrix;
    float4 worldPosition = mul(world, float4(input.Position, 1.0f));
    worldPosition.xyz += ComputeFoliageWindOffset(input.Position, worldPosition.xyz, g_Instances[instanceId]);
    return mul(commonData.ViewProjection, worldPosition);
}