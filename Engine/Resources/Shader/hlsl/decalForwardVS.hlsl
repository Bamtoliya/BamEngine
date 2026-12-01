// 반투명 메시 위에 데칼을 덧그리는 정점 셰이더. 메시의 위치 스트림만 읽고 인스턴스마다 월드 행렬을 쓴다.
#include "common.hlsli"

struct DecalForwardInstance
{
	float4x4 World;
};
StructuredBuffer<DecalForwardInstance> gInstances : register(t0, space2);

struct VS_INPUT
{
	float3 Position : POSITION;
};

struct VS_OUTPUT
{
	float4 Position : SV_POSITION;
	float3 WorldPosition : TEXCOORD0;
};

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
	VS_OUTPUT output;
	const float4 worldPosition = mul(gInstances[instanceId].World, float4(input.Position, 1.0f));
	output.Position = mul(commonData.ViewProjection, worldPosition);
	output.WorldPosition = worldPosition.xyz;
	return output;
}
