#ifndef BAM_TERRAIN_PUDDLES_HLSLI
#define BAM_TERRAIN_PUDDLES_HLSLI

#include "terrainLayers.hlsli"
#include "surfaceWetness.hlsli"
#include "rainRipples.hlsli"

Texture2D<float> puddleHeightNegX : register(t12, space3);
Texture2D<float> puddleHeightPosX : register(t13, space3);
Texture2D<float> puddleHeightNegZ : register(t14, space3);
Texture2D<float> puddleHeightPosZ : register(t15, space3);

float2 TerrainPuddleHeightUV(float2 texel, float2 lastTexel)
{
	return (clamp(texel, 0.0f, lastTexel) + 0.5f) / (lastTexel + 1.0f);
}

float TerrainPuddleHeight(float2 texel, float2 lastTexel, uint neighbors)
{
	[branch] if (texel.x < 0.0f && (neighbors & 1u) != 0u)
		return puddleHeightNegX.SampleLevel(TERRAIN_SAMPLER, TerrainPuddleHeightUV(texel + float2(lastTexel.x, 0.0f), lastTexel), 0);
	[branch] if (texel.x > lastTexel.x && (neighbors & 2u) != 0u)
		return puddleHeightPosX.SampleLevel(TERRAIN_SAMPLER, TerrainPuddleHeightUV(texel - float2(lastTexel.x, 0.0f), lastTexel), 0);
	[branch] if (texel.y < 0.0f && (neighbors & 4u) != 0u)
		return puddleHeightNegZ.SampleLevel(TERRAIN_SAMPLER, TerrainPuddleHeightUV(texel + float2(0.0f, lastTexel.y), lastTexel), 0);
	[branch] if (texel.y > lastTexel.y && (neighbors & 8u) != 0u)
		return puddleHeightPosZ.SampleLevel(TERRAIN_SAMPLER, TerrainPuddleHeightUV(texel - float2(0.0f, lastTexel.y), lastTexel), 0);
	return terrainHeightMap.SampleLevel(TERRAIN_SAMPLER, TerrainPuddleHeightUV(texel, lastTexel), 0);
}

// 정점 보간 법선 대신 높이맵(및 이웃 타일 높이맵) 중앙 차분을 픽셀마다 바이리니어 샘플링해 Chunk LOD 저하 시에도 산세 음영과 절벽 경사를 선명하게 유지한다.
float3 EvaluateTerrainHeightfieldNormal(float2 terrainUV, float3 fallbackNormal)
{
	const float maxHeight = terrainObject.HeightfieldData.x;
	if (maxHeight <= 1e-5f)
		return fallbackNormal;

	uint width, height;
	terrainHeightMap.GetDimensions(width, height);
	if (width < 2u || height < 2u)
		return fallbackNormal;

	const float2 lastTexel = float2(width - 1u, height - 1u);
	const float2 texel = saturate(terrainUV) * lastTexel;
	const float2 cellSpacing = max(terrainObject.HeightfieldData.yz, float2(1e-6f, 1e-6f));
	const uint neighbors = (uint)terrainObject.HeightfieldData.w;

	const float xL = ((neighbors & 1u) != 0u) ? (texel.x - 1.0f) : max(texel.x - 1.0f, 0.0f);
	const float xR = ((neighbors & 2u) != 0u) ? (texel.x + 1.0f) : min(texel.x + 1.0f, lastTexel.x);
	const float zD = ((neighbors & 4u) != 0u) ? (texel.y - 1.0f) : max(texel.y - 1.0f, 0.0f);
	const float zU = ((neighbors & 8u) != 0u) ? (texel.y + 1.0f) : min(texel.y + 1.0f, lastTexel.y);

	const float hL = TerrainPuddleHeight(float2(xL, texel.y), lastTexel, neighbors) * maxHeight;
	const float hR = TerrainPuddleHeight(float2(xR, texel.y), lastTexel, neighbors) * maxHeight;
	const float hD = TerrainPuddleHeight(float2(texel.x, zD), lastTexel, neighbors) * maxHeight;
	const float hU = TerrainPuddleHeight(float2(texel.x, zU), lastTexel, neighbors) * maxHeight;

	const float slopeX = (hR - hL) / max((xR - xL) * cellSpacing.x, 1e-6f);
	const float slopeZ = (hU - hD) / max((zU - zD) * cellSpacing.y, 1e-6f);
	const float3 worldTangent = mul(terrainObject.WorldMatrix, float4(1.0f, slopeX, 0.0f, 0.0f)).xyz;
	const float3 worldBitangent = mul(terrainObject.WorldMatrix, float4(0.0f, slopeZ, 1.0f, 0.0f)).xyz;
	const float3 geoNormal = cross(worldBitangent, worldTangent);
	const float lenSq = dot(geoNormal, geoNormal);
	return lenSq > 1e-8f ? geoNormal * rsqrt(lenSq) : fallbackNormal;
}

// ETerrainAttribute::Water(64/255 ≈ 0.25)만 골라내어 Hole(255/255) 경계 보간 아티팩트 없이 바이리니어 보간한다.
float SampleTerrainWaterAttribute(float2 terrainUV)
{
	uint width, height;
	terrainHoleMask.GetDimensions(width, height);
	if (width < 2u || height < 2u)
		return 0.0f;

	const uint2 last = uint2(width - 1u, height - 1u);
	const float2 coord = saturate(terrainUV) * float2(last);
	const uint2 p0 = min((uint2)floor(coord), last);
	const uint2 p1 = min(p0 + 1u, last);
	const float2 f = frac(coord);

	const float v00 = terrainHoleMask.Load(int3(p0, 0));
	const float v10 = terrainHoleMask.Load(int3(p1.x, p0.y, 0));
	const float v01 = terrainHoleMask.Load(int3(p0.x, p1.y, 0));
	const float v11 = terrainHoleMask.Load(int3(p1, 0));

	const float w00 = (v00 > 0.12f && v00 < 0.5f) ? 1.0f : 0.0f;
	const float w10 = (v10 > 0.12f && v10 < 0.5f) ? 1.0f : 0.0f;
	const float w01 = (v01 > 0.12f && v01 < 0.5f) ? 1.0f : 0.0f;
	const float w11 = (v11 > 0.12f && v11 < 0.5f) ? 1.0f : 0.0f;
	return lerp(lerp(w00, w10, f.x), lerp(w01, w11, f.x), f.y);
}

float EvaluateTerrainBasinPuddle(TerrainPixel pixel, float2 terrainUV, float metallic)
{
	const float wet = smoothstep(0.55f, 0.95f, commonData.SurfaceWetness) * (1.0f - metallic);
	const float flatness = smoothstep(0.95f, 0.995f, pixel.Slope);
	[branch] if (wet * flatness <= 0.0f)
		return 0.0f;

	uint width, height;
	terrainHeightMap.GetDimensions(width, height);
	if (width < 2u || height < 2u)
		return 0.0f;

	const float2 lastTexel = float2(width - 1u, height - 1u);
	const float2 texel = saturate(terrainUV) * lastTexel;
	const float2 cell = terrainObject.HeightfieldData.yz;
	const float3x3 world = (float3x3)terrainObject.WorldMatrix;
	const float3 cellX = mul(world, float3(cell.x, 0.0f, 0.0f));
	const float3 cellZ = mul(world, float3(0.0f, 0.0f, cell.y));
	const float2 probeStep = min(2.0f / max(float2(length(cellX), length(cellZ)), 0.001f), lastTexel);
	const float2 x = float2(probeStep.x, 0.0f);
	const float2 z = float2(0.0f, probeStep.y);
	const uint neighbors = (uint)terrainObject.HeightfieldData.w;
	const float2 nearEdge = smoothstep(0.0f, probeStep, texel);
	const float2 farEdge = smoothstep(0.0f, probeStep, lastTexel - texel);
	const float edge = min(min((neighbors & 1u) != 0u ? 1.0f : nearEdge.x, (neighbors & 2u) != 0u ? 1.0f : farEdge.x),
		min((neighbors & 4u) != 0u ? 1.0f : nearEdge.y, (neighbors & 8u) != 0u ? 1.0f : farEdge.y));
	[branch] if (edge <= 0.0f)
		return 0.0f;

	// shortcut: four rim probes approximate shallow basins, use a baked fill map for broad or winding pools.
	const float center = TerrainPuddleHeight(texel, lastTexel, neighbors);
	const float heightToWorldY = world[1].y * terrainObject.HeightfieldData.x;
	const float riseLeft = (TerrainPuddleHeight(texel - x, lastTexel, neighbors) - center) * heightToWorldY - cellX.y * probeStep.x;
	const float riseRight = (TerrainPuddleHeight(texel + x, lastTexel, neighbors) - center) * heightToWorldY + cellX.y * probeStep.x;
	const float riseDown = (TerrainPuddleHeight(texel - z, lastTexel, neighbors) - center) * heightToWorldY - cellZ.y * probeStep.y;
	const float riseUp = (TerrainPuddleHeight(texel + z, lastTexel, neighbors) - center) * heightToWorldY + cellZ.y * probeStep.y;
	const float basinDepth = min(min(riseLeft, riseRight), min(riseDown, riseUp));
	return wet * flatness * edge * smoothstep(0.008f, 0.045f, basinDepth);
}

// 정적 습윤/웅덩이 보정(V3 VT 캐시에 베이킹 가능). 시간 의존 리플은 ApplyDynamicTerrainWaterRipples로 분리한다.
float ApplyStaticTerrainWetness(TerrainPixel pixel, float2 terrainUV, float metallic,
	inout float3 albedo, inout float roughness, inout float3 normal)
{
	ApplySurfaceWetness(albedo, roughness, metallic, pixel.WorldPos, pixel.WorldNormal);

	const float waterAttr = SampleTerrainWaterAttribute(terrainUV);
	const float basinPuddle = EvaluateTerrainBasinPuddle(pixel, terrainUV, metallic);
	const float paintedWetness = waterAttr * smoothstep(0.25f, 0.70f, pixel.Slope) * (1.0f - metallic);
	const float paintedPuddle = waterAttr * smoothstep(0.90f, 0.99f, pixel.Slope) * (1.0f - metallic);
	const float totalPuddle = max(basinPuddle, paintedPuddle);
	const float shoreWetness = max(paintedWetness, totalPuddle);
	if (shoreWetness <= 0.0f)
		return 0.0f;

	albedo *= lerp(1.0f, 0.92f, shoreWetness);
	roughness = lerp(roughness, min(roughness, 0.50f), paintedWetness * (1.0f - totalPuddle));
	roughness = lerp(roughness, min(roughness, 0.08f), totalPuddle);
	// 물에 젖은 모래·흙은 물막이 미세 틈새를 채우므로 사면에서도 노멀 주름을 강하게 완화한다.
	normal = normalize(lerp(normal, pixel.WorldNormal, shoreWetness * 0.85f));
	normal = normalize(lerp(normal, float3(0.0f, 1.0f, 0.0f), totalPuddle));
	return totalPuddle;
}

// 근거리 동적 물결 노멀(시간 의존, V3 VT 캐시 제외 대상). 우천 시 공용 동심원 빗방울 파장을 합성한다.
void ApplyDynamicTerrainWaterRipples(TerrainPixel pixel, float puddleAmount, inout float3 normal)
{
	[branch] if (puddleAmount <= 0.01f || pixel.CameraDist >= 42.0f)
		return;

	const float rainStrength = max(commonData.WeatherParams.z, commonData.SurfaceWetness * 0.65f);
	const float skyExposure = SampleWeatherOcclusion(pixel.WorldPos);
	const float2 rainSlope = EvaluateRainRippleSlope(pixel.WorldPos.xz, pixel.CameraDist, rainStrength, skyExposure) * puddleAmount;
	if (any(rainSlope != 0.0f))
	{
		normal = normalize(normal + float3(-rainSlope.x, 0.0f, -rainSlope.y));
		return;
	}

	if (pixel.CameraDist >= 35.0f)
		return;
	const float distFade = (1.0f - smoothstep(18.0f, 35.0f, pixel.CameraDist)) * puddleAmount;
	const float2 p = pixel.WorldPos.xz;
	const float t = commonData.Time;
	const float w1 = sin(dot(p, float2(3.7f, 2.1f)) + t * 2.3f);
	const float w2 = cos(dot(p, float2(-2.9f, 4.1f)) - t * 1.9f);
	const float3 ripplePerturb = float3((w1 * 3.7f - w2 * 2.9f) * 0.008f, 0.0f, (w1 * 2.1f + w2 * 4.1f) * 0.008f);
	normal = normalize(normal + ripplePerturb * distFade);
}

void ApplyWetTerrainSurface(TerrainPixel pixel, float2 terrainUV, float metallic,
	inout float3 albedo, inout float roughness, inout float3 normal)
{
	const float puddleAmount = ApplyStaticTerrainWetness(pixel, terrainUV, metallic, albedo, roughness, normal);
	ApplyDynamicTerrainWaterRipples(pixel, puddleAmount, normal);
}

#endif
