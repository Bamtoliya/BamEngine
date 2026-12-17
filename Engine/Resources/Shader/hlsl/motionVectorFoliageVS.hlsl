#include "motionVector.hlsli"
#include "foliageWind.hlsli"

StructuredBuffer<InstanceData> gFoliageInstances : register(t0, space2);

struct VS_INPUT
{
	float3 Position : POSITION;
	float3 Normal : NORMAL;
	float2 TexCoord : TEXCOORD0;
	float3 Tangent : TANGENT;
	float4 Color : COLOR;
};

MotionVertex main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
	const InstanceData instance = gFoliageInstances[instanceId];
	const float3 baseWorld = mul(instance.WorldMatrix, float4(input.Position, 1.0f)).xyz;
	const float3 currOffset = ComputeFoliageWindOffset(input.Position, baseWorld, instance, input.Color, commonData.Time);
	const float3 prevOffset = ComputeFoliageWindOffset(input.Position, baseWorld, instance, input.Color, gMotion.Options.y);
	return MakeMotionVertex(float4(baseWorld + currOffset, 1.0f), float4(baseWorld + prevOffset, 1.0f));
}
