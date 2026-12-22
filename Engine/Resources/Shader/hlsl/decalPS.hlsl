// 디퍼드 데칼. G-Buffer 위치를 상자 공간으로 옮겨 상자 안의 표면에 텍스처를 투영한다(투영·페이드는 decalProjection.hlsli).
// 쓰기 마스크가 RGB라 각 타깃의 a(하늘 판정·셰이딩 플래그·AO)는 그대로 남고, 출력 알파는 섞는 비율로만 쓰인다.
#include "decalProjection.hlsli"
#include "normalMapDecode.hlsli"

Texture2D<float> gDepth : register(t0, space3); // G-Buffer 깊이(D32_FLOAT)
Texture2D gNormalCopy : register(t1, space3); // 데칼을 그리기 전 G-Buffer 법선(a에 셰이딩 플래그)

Texture2D gBaseColorMap : register(t0, space1);
Texture2D gNormalMap : register(t1, space1);  // 접선 공간 법선
Texture2D gPBRMap : register(t2, space1);     // R 거칠기, G 금속성, B 캐비티
SamplerState gDecalSampler : register(s0, space1);

struct PS_INPUT
{
	float4 Position : SV_POSITION;
};

struct PS_OUTPUT
{
	float4 Diffuse : SV_TARGET0;
	float4 Normal : SV_TARGET1;
	float4 PBR : SV_TARGET2;
};

PS_OUTPUT main(PS_INPUT input)
{
	const DecalPixel decal = ProjectDecalPixel(int2(input.Position.xy), gDepth, gNormalCopy);
	const float fade = decal.Fade;

	// 기본 색 텍스처의 알파가 데칼의 모양이며 모든 채널에 함께 곱한다.
	float4 baseColor = gDecal.BaseColor;
	float shape = 1.0f;
	if ((gDecal.TextureFlags & DECAL_HAS_BASE_COLOR_TEXTURE) != 0u)
	{
		const float4 texel = gBaseColorMap.SampleGrad(gDecalSampler, decal.UV, decal.UVDx, decal.UVDy);
		baseColor.rgb *= texel.rgb;
		shape = texel.a;
	}

	PS_OUTPUT output;
	output.Diffuse = float4(baseColor.rgb, saturate(baseColor.a * shape * fade));

	float3 decalNormal = decal.SurfaceNormal;
	float normalAlpha = 0.0f;
	if ((gDecal.TextureFlags & DECAL_HAS_NORMAL_TEXTURE) != 0u)
	{
		const float3 tangentNormal = DecodeTangentNormal(gNormalMap.SampleGrad(gDecalSampler, decal.UV, decal.UVDx, decal.UVDy).xyz,
			(gDecal.TextureFlags & DECAL_NORMAL_TEXTURE_BC5) != 0u);
		bool valid;
		decalNormal = DecalTangentToWorld(decal, tangentNormal, valid);
		if (valid)
			normalAlpha = saturate(gDecal.NormalOpacity * shape * fade);
	}
	output.Normal = float4(decalNormal * 0.5f + 0.5f, normalAlpha);

	float3 surface = float3(gDecal.Roughness, gDecal.Metallic, 1.0f);
	if ((gDecal.TextureFlags & DECAL_HAS_PBR_TEXTURE) != 0u)
		surface = gPBRMap.SampleGrad(gDecalSampler, decal.UV, decal.UVDx, decal.UVDy).rgb;
	output.PBR = float4(clamp(surface, float3(0.04f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f)), saturate(gDecal.PBROpacity * shape * fade));
	return output;
}
