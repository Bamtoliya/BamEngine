#include "shading_flags.hlsli"

// gbufferPS와 같은 알파 식과 기준값으로 픽셀을 버려, 보이는 구멍과 그림자 구멍을 일치시킨다.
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
};

ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);
Texture2D diffuseMap : register(t0, space1);
SamplerState materialSampler : register(s0, space1);

void main(PS_INPUT input)
{
	float alpha = gMaterial.baseColor.a * input.Color.a;
	[branch]
	if (gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP)
	{
		alpha *= diffuseMap.Sample(materialSampler, input.TexCoord).a;
	}
	// 기준값 비트가 0이면 Masked가 아닌 반투명 재질이다. 알파가 낮을수록 더 많은 섀도맵 픽셀을 버려
	// 섀도 필터가 평균을 내면 그림자가 알파만큼 옅어진다(디더링). Masked는 기준값으로 자른다.
	[branch]
	if ((gMaterial.materialFlags >> MATERIAL_ALPHA_CUTOFF_SHIFT) == 0u)
	{
		// Interleaved Gradient Noise (Jimenez 2014). 같은 알파는 같은 무늬를 만든다.
		const float noise = frac(52.9829189f * frac(dot(input.Position.xy, float2(0.06711056f, 0.00583715f))));
		if (alpha <= noise)
			discard;
	}
	else if (alpha < GetAlphaDiscardThreshold(gMaterial.materialFlags))
		discard;
}
