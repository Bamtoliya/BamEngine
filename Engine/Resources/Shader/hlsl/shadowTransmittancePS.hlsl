#include "shading_flags.hlsli"

// 반투명 캐스터의 투과율 섀도맵. 불투명 섀도맵은 그대로 두고, 반투명 표면이 빛을 얼마나 통과시키는지를
// 색 타깃에 곱셈 블렌드로 쌓는다(rgb). a는 가장 앞 반투명 표면의 광원 깊이(최솟값 블렌드)라 받는 면이 그 앞인지 가린다.
// 알파 식은 shadowDepthMaskedPS와 같다. 정점 셰이더도 shadowDepthMaskedVS를 그대로 쓴다.
struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
	float4 Color : COLOR0;
};

struct MaterialConstants
{
	uint   materialFlags;
	float  roughness;
	float  metallic;
	float  cavity;
	float4 baseColor;
	float3 emissiveColor;
	float  ao;
	float3 shadingParams;
	float  specularLevel;
};

ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);
Texture2D diffuseMap : register(t0, space1);
SamplerState materialSampler : register(s0, space1);

float4 main(PS_INPUT input) : SV_TARGET
{
	float alpha = gMaterial.baseColor.a * input.Color.a;
	[branch]
	if ((gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP) != 0u)
	{
		alpha *= diffuseMap.Sample(materialSampler, input.TexCoord).a;
	}
	const float transmittance = 1.0f - saturate(alpha);
	return float4(transmittance, transmittance, transmittance, input.Position.z);
}
