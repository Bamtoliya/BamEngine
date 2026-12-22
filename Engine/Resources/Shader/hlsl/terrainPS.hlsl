#include "shading_flags.hlsli"
#include "specularAA.hlsli"
#include "terrainPuddles.hlsli"
#define BAM_TERRAIN_SNOW_PIXEL
#include "terrainSnow.hlsli"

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
	float  Picking : SV_TARGET4;
	float4 ShadingData : SV_TARGET5;
};

PS_OUTPUT main(PS_INPUT input)
{
	PS_OUTPUT output;
	const float3 N = EvaluateTerrainHeightfieldNormal(input.TexCoord, normalize(input.Normal));
	const TerrainPixel pixel = TerrainBeginPixel(input.WorldPos, N, input.TexCoord);

	if (TerrainIsHole(pixel))
		clip(-1);

	// 칠한 레이어 PBR 합성(Height-based Blending, ORMH, Triplanar, 원거리 매크로 타일링 포함).
	// 가파른 절벽은 랜드스케이프/지형의 절벽 설정(ApplyCliffLayer, CliffLayerIndex, CliffStart/EndSlopeDeg)과 ORMH 높이를 함께 반영한다.
	const int cliffLayer = TerrainCliffLayerIndex();
	const float cliffWeight = TerrainCliffWeight(pixel);
	float4 finalColor = 0.0f.xxxx;
	float3 finalNormalTS = float3(0.0f, 0.0f, 1.0f);
	float finalRoughness = 0.0f;
	float finalMetallic = 0.0f;
	float finalAO = 1.0f;
	float baseHeight = 0.5f;
	float finalCavity = 0.5f;
	// 절벽이 완전히 덮은 픽셀에서는 아래쪽 페인트 레이어의 POM을 생략한다.
	[branch] if (cliffWeight < 1.0f)
		TerrainBlendLayersPBRDetail(pixel, finalColor, finalNormalTS, finalRoughness, finalMetallic, finalAO, baseHeight, finalCavity);
	[branch] if (cliffWeight > 0.0f && cliffLayer >= 0)
	{
		float4 cliffColor;
		float3 cliffNormalTS;
		float4 cliffOrmh;
		TerrainSampleCliffSurface(pixel, (uint)cliffLayer, cliffColor, cliffNormalTS, cliffOrmh);
		const float cliffBlend = TerrainComputeCliffHeightBlend(cliffWeight, baseHeight, cliffOrmh.a);
		const float cliffCavity = TerrainLayerHasOrmh((uint)cliffLayer) ? TerrainEvaluateMicroCavity(pixel, cliffOrmh) : 0.5f;
		// 절벽 전이 경계(바위와 풀·흙이 맞물리는 틈새)에 미세 접촉 음영을 살짝 더해 경계 입체감을 보강한다.
		const float transitionCrevice = 4.0f * cliffBlend * (1.0f - cliffBlend);
		finalColor = lerp(finalColor, cliffColor, cliffBlend);
		finalNormalTS = normalize(lerp(finalNormalTS, cliffNormalTS, cliffBlend));
		finalAO = lerp(finalAO, cliffOrmh.r, cliffBlend) * (1.0f - 0.12f * transitionCrevice);
		finalRoughness = lerp(finalRoughness, cliffOrmh.g, cliffBlend);
		finalMetallic = lerp(finalMetallic, cliffOrmh.b, cliffBlend);
		finalCavity = lerp(finalCavity, cliffCavity, cliffBlend) - 0.06f * transitionCrevice;
	}
	finalColor *= input.Color;
	finalRoughness = clamp(finalRoughness, 0.04f, 1.0f);
	finalMetallic = saturate(finalMetallic);

	// Triplanar 월드 노멀을 접선 공간으로 보낸 기저와 동일해야 한다.
	const float3x3 TBN = float3x3(pixel.WorldTangent, pixel.WorldBitangent, pixel.WorldNormal);
	float3 worldNormal = normalize(mul(finalNormalTS, TBN));
	const float waterAttr = SampleTerrainWaterAttribute(input.TexCoord);
	// 수중 바닥 자갈·강돌 자동 노출 및 수변 모세관 젖음: 자갈 레이어(3: wet_mud_pebbles, 4: cliff_talus_scree)가 바인딩된 자연 지형에서
	// 물 아래에 초록 잔디(Layer 0)가 그대로 비치지 않도록 2K 강자갈·파쇄석 높이 블렌딩으로 전환하고 물가 습윤 광택을 부여한다.
	// 수중 바닥 자갈·강돌 자동 노출 및 호수·강줄기·폭포 수변 모세관 젖음(U2-4.4/U2-4.5):
	// 호수 수면 아래뿐만 아니라 강 스플라인 유로·폭포 착수 구역에서도 강자갈 바닥 노출, 지면 습윤 암화·수막 광택, 적설 융해를 일관되게 적용한다.
	const float dynamicWaterWet = EvaluateWaterContactWetness(pixel.WorldPos, worldNormal);
	float autoShoreWet = max(waterAttr, dynamicWaterWet) * (1.0f - cliffWeight * 0.55f);
	if (TerrainLayerHasNormal(3u) && TerrainLayerHasOrmh(3u))
	{
		const float hasLakeLevel = (commonData.EnvironmentPadding.y > 0.001f) ? 1.0f : 0.0f;
		const float lakeLevel = commonData.EnvironmentPadding.x;
		const float shoreJitter = (SurfaceWetnessNoise2D(pixel.WorldPos.xz * 1.15f) - 0.5f) * 0.18f;
		const float belowLake = hasLakeLevel * (1.0f - smoothstep(lakeLevel - 0.12f + shoreJitter, lakeLevel + 0.24f + shoreJitter, pixel.WorldPos.y));
		const float riverChannelBed = smoothstep(0.62f, 0.92f, dynamicWaterWet) * smoothstep(0.42f, 0.86f, pixel.Slope);
		const float pebbleBedMask = saturate(max(belowLake, max(waterAttr * 0.95f, riverChannelBed * 0.88f)) * (1.0f - cliffWeight * 0.85f));
		if (pebbleBedMask > 0.01f)
		{
			const float4 pebbleCol = TerrainSampleAlbedoAtScale(pixel, 3u, 1.45f) * terrainObject.LayerTint[3];
			const float3 pebbleN   = TerrainSampleNormalAtScale(pixel, 3u, 1.45f);
			const float4 pebbleOrm = TerrainSampleLayerOrmh(pixel, 3u, 0.5f);
			float4 bedCol = pebbleCol;
			float3 bedN   = pebbleN;
			float4 bedOrm = pebbleOrm;
			if (TerrainLayerHasNormal(4u) && TerrainLayerHasOrmh(4u))
			{
				const float4 screeCol = TerrainSampleAlbedoAtScale(pixel, 4u, 1.30f) * terrainObject.LayerTint[4];
				const float3 screeN   = TerrainSampleNormalAtScale(pixel, 4u, 1.30f);
				const float4 screeOrm = TerrainSampleLayerOrmh(pixel, 4u, 0.5f);
				const float screeMix  = smoothstep(pebbleOrm.a - 0.18f, pebbleOrm.a + 0.18f, screeOrm.a * 0.92f) * 0.55f;
				bedCol = lerp(pebbleCol, screeCol, screeMix);
				bedN   = normalize(lerp(pebbleN, screeN, screeMix));
				bedOrm = lerp(pebbleOrm, screeOrm, screeMix);
			}
			const float grassReplace = saturate(pebbleBedMask * (0.65f + 0.35f * pixel.Weights0.x));
			const float heightBoost  = smoothstep(baseHeight - 0.22f, baseHeight + 0.16f, bedOrm.a);
			const float bedBlend     = saturate(grassReplace * lerp(0.72f, 1.0f, heightBoost));
			finalColor = lerp(finalColor, bedCol, bedBlend);
			worldNormal = normalize(lerp(worldNormal, normalize(mul(bedN, TBN)), bedBlend));
			finalAO = lerp(finalAO, bedOrm.r, bedBlend);
			finalRoughness = lerp(finalRoughness, bedOrm.g, bedBlend);
		}
	}
	// Submerged sediment has no separate air/water film on top of its grains.
	// Use the existing standing-water level only where terrain is explicitly painted Water.
	const float submergedBed = (commonData.EnvironmentPadding.y > 0.001f)
		? smoothstep(0.10f, 0.30f, commonData.EnvironmentPadding.x - pixel.WorldPos.y) * smoothstep(0.25f, 0.75f, waterAttr)
		: 0.0f;
	const float bedRoughnessBeforeWet = finalRoughness;
	const float3 bedNormalBeforeWet = worldNormal;
	ApplyWetTerrainSurface(pixel, input.TexCoord, finalMetallic, finalColor.rgb, finalRoughness, worldNormal);
	if (autoShoreWet > 0.005f)
	{
		// ApplyWetTerrainSurface 내부의 ApplySurfaceWetness에 더해 지형 토양·모래의 수막 평탄화 및 추가 다공성 습윤 보강
		const float wetFilm = smoothstep(0.20f, 0.80f, autoShoreWet) * (1.0f - finalMetallic);
		finalColor.rgb *= lerp(1.0f, 0.76f, autoShoreWet * (1.0f - finalMetallic));
		finalRoughness = lerp(finalRoughness, min(finalRoughness, 0.085f), wetFilm * 0.88f);
		worldNormal = normalize(lerp(worldNormal, pixel.WorldNormal, wetFilm * 0.42f));
	}
	// 물막이 자갈 틈을 채우는 물가에서는 미세 Cavity 자기 그림자를 부드럽게 완화한다.
	// Keep absorbed-moisture darkening, but remove puddle gloss and ripple flattening below the surface.
	finalRoughness = lerp(finalRoughness, max(bedRoughnessBeforeWet, 0.45f), submergedBed * (1.0f - finalMetallic));
	worldNormal = normalize(lerp(worldNormal, bedNormalBeforeWet, submergedBed));
	finalCavity = clamp(lerp(finalCavity, 0.5f, saturate(max(waterAttr, autoShoreWet) * 0.85f)), 0.08f, 0.5f);

	float3 terrainEmission = float3(0.0f, 0.0f, 0.0f);
	uint terrainShadingModel = SHADING_MODEL_DEFAULT_LIT;
	float3 terrainShadingParams = DEFAULT_SHADING_DATA.rgb;
	float waterDryMask = 1.0f - saturate(max(waterAttr, autoShoreWet * 1.12f));
	[branch] if (commonData.WeatherParams.x > 0.001f && round(commonData.WeatherParams.y) == 1.0f)
		waterDryMask = min(waterDryMask, TerrainSnowDryMask(terrainHoleMask, input.TexCoord));
	ApplySurfaceAccumulation(input.WorldPos, worldNormal, finalColor.rgb, finalRoughness, finalMetallic,
		terrainEmission, terrainShadingModel, terrainShadingParams, waterDryMask);

	const uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | FLAG_RECEIVE_DECALS | FLAG_APPLY_SSAO;
	output.Diffuse = finalColor;
	output.Normal = float4(worldNormal * 0.5f + 0.5f, PackShadingData(terrainShadingModel, defaultMeshFlags));
	output.PBR = float4(ApplySpecularAntiAliasing(finalRoughness, worldNormal), finalMetallic, finalCavity, saturate(finalAO));
	output.Emission = float4(terrainEmission, 0.0f);
	output.Picking = input.PickingId;
	output.ShadingData = float4(terrainShadingParams, DEFAULT_SHADING_DATA.a);
	return output;
}
