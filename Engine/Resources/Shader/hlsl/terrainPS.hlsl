#include "shading_flags.hlsli"
#include "specularAA.hlsli"
#include "terrainPuddles.hlsli"
#include "surfaceAccumulation.hlsli"

// 기본 지형 표면. 셰이더 그래프 Terrain 도메인이 같은 함수(terrainLayers.hlsli)로 같은 결과를 만들 수 있다.

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float3 WorldPos : WORLD_POSITION;
	float3 Normal : NORMAL;
	float2 TexCoord : TEXCOORD0;
	float3 Tangent : TANGENT;
	float4 Color : COLOR0;
	nointerpolation float PickingId : TEXCOORD5;
};

struct PS_OUTPUT
{
	float4 Diffuse : SV_TARGET0;
	float4 Normal : SV_TARGET1;
	float4 PBR : SV_TARGET2;
	float4 Emission : SV_TARGET3;
	float4 Position : SV_TARGET4;
	float4 ShadingData : SV_TARGET5;
};

PS_OUTPUT main(PS_INPUT input)
{
	PS_OUTPUT output;
	const float3 N = normalize(input.Normal);
	const TerrainPixel pixel = TerrainBeginPixel(input.WorldPos, N, input.TexCoord);

	if (TerrainIsHole(pixel))
		clip(-1);

	// 칠한 레이어 PBR 합성(Height-based Blending, ORMH, Triplanar, 원거리 매크로 타일링 포함).
	// 가파른 절벽은 랜드스케이프/지형의 절벽 설정(ApplyCliffLayer, CliffLayerIndex, CliffStart/EndSlopeDeg)을 따른다.
	float4 paintedColor;
	float3 paintedNormalTS;
	float paintedRoughness;
	float paintedMetallic;
	float paintedAO;
	TerrainBlendLayersPBR(pixel, paintedColor, paintedNormalTS, paintedRoughness, paintedMetallic, paintedAO);

	const int cliffLayer = TerrainCliffLayerIndex();
	const float cliffWeight = TerrainCliffWeight(pixel);
	float4 finalColor = paintedColor;
	float3 finalNormalTS = paintedNormalTS;
	float finalRoughness = paintedRoughness;
	float finalMetallic = paintedMetallic;
	float finalAO = paintedAO;
	[branch] if (cliffWeight > 0.0f && cliffLayer >= 0)
	{
		float4 cliffColor;
		float3 cliffNormalTS;
		float4 cliffOrmh;
		TerrainSampleLayerSurface(pixel, (uint)cliffLayer, cliffColor, cliffNormalTS, cliffOrmh);
		finalColor = lerp(paintedColor, cliffColor, cliffWeight);
		finalNormalTS = normalize(lerp(paintedNormalTS, cliffNormalTS, cliffWeight));
		finalAO = lerp(paintedAO, cliffOrmh.r, cliffWeight);
		finalRoughness = lerp(paintedRoughness, cliffOrmh.g, cliffWeight);
		finalMetallic = lerp(paintedMetallic, cliffOrmh.b, cliffWeight);
	}
	finalColor *= input.Color;
	finalRoughness = clamp(finalRoughness, 0.04f, 1.0f);
	finalMetallic = saturate(finalMetallic);

	const float3 T = normalize(input.Tangent - dot(input.Tangent, N) * N);
	const float3 B = cross(N, T);
	const float3x3 TBN = float3x3(T, B, N);
	float3 worldNormal = normalize(mul(finalNormalTS, TBN));
	ApplyWetTerrainSurface(pixel, input.TexCoord, finalMetallic, finalColor.rgb, finalRoughness, worldNormal);

	float3 terrainEmission = float3(0.0f, 0.0f, 0.0f);
	uint terrainShadingModel = SHADING_MODEL_DEFAULT_LIT;
	float3 terrainShadingParams = DEFAULT_SHADING_DATA.rgb;
	const float waterDryMask = 1.0f - SampleTerrainWaterAttribute(input.TexCoord);
	ApplySurfaceAccumulation(input.WorldPos, worldNormal, finalColor.rgb, finalRoughness, finalMetallic,
		terrainEmission, terrainShadingModel, terrainShadingParams, waterDryMask);

	const uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | FLAG_RECEIVE_DECALS | FLAG_APPLY_SSAO;
	output.Diffuse = finalColor;
	output.Normal = float4(worldNormal * 0.5f + 0.5f, PackShadingData(terrainShadingModel, defaultMeshFlags));
	output.PBR = float4(ApplySpecularAntiAliasing(finalRoughness, worldNormal), finalMetallic, 0.5f, saturate(finalAO));
	output.Emission = float4(terrainEmission, 0.0f);
	output.Position = float4(input.WorldPos, input.PickingId);
	output.ShadingData = float4(terrainShadingParams, DEFAULT_SHADING_DATA.a);
	return output;
}
