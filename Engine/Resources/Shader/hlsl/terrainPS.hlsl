#include "shading_flags.hlsli"
#include "terrainPuddles.hlsli"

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
};

PS_OUTPUT main(PS_INPUT input)
{
	PS_OUTPUT output;
	const float3 N = normalize(input.Normal);
	const TerrainPixel pixel = TerrainBeginPixel(input.WorldPos, N, input.TexCoord);

	if (TerrainIsHole(pixel))
		clip(-1);

	// 칠한 레이어 PBR 합성(Height-based Blending, ORMH, Triplanar, 원거리 매크로 타일링 포함).
	// 가파른 절벽(경사 0.55~0.78 사이에서 전환)은 칠한 것과 무관하게 레이어 1(암석)로 덮는다.
	float4 paintedColor;
	float3 paintedNormalTS;
	float paintedRoughness;
	float paintedMetallic;
	float paintedAO;
	TerrainBlendLayersPBR(pixel, paintedColor, paintedNormalTS, paintedRoughness, paintedMetallic, paintedAO);

	const float cliffWeight = 1.0f - smoothstep(0.55f, 0.78f, pixel.Slope);
	float4 finalColor = paintedColor;
	float3 finalNormalTS = paintedNormalTS;
	float finalRoughness = paintedRoughness;
	float finalMetallic = paintedMetallic;
	float finalAO = paintedAO;
	[branch] if (cliffWeight > 0.0f)
	{
		const float4 cliffColor = TerrainSampleLayer(pixel, 1);
		const float cliffFallbackHeight = dot(cliffColor.rgb, float3(0.299f, 0.587f, 0.114f));
		const float4 cliffOrmh = TerrainSampleLayerOrmh(pixel, 1, cliffFallbackHeight);
		finalColor = lerp(paintedColor, cliffColor, cliffWeight);
		finalNormalTS = normalize(lerp(paintedNormalTS, TerrainSampleLayerNormalTS(pixel, 1), cliffWeight));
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

	const uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | FLAG_RECEIVE_DECALS | FLAG_APPLY_SSAO;
	output.Diffuse = finalColor;
	output.Normal = float4(worldNormal * 0.5f + 0.5f, PackShadingData(SHADING_MODEL_DEFAULT_LIT, defaultMeshFlags));
	output.PBR = float4(finalRoughness, finalMetallic, 0.5f, saturate(finalAO));
	output.Emission = float4(0.0f, 0.0f, 0.0f, 0.0f);
	output.Position = float4(input.WorldPos, input.PickingId);
	return output;
}
