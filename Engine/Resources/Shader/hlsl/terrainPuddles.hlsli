#ifndef BAM_TERRAIN_PUDDLES_HLSLI
#define BAM_TERRAIN_PUDDLES_HLSLI

#include "terrainLayers.hlsli"
#include "surfaceWetness.hlsli"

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

void ApplyWetTerrainSurface(TerrainPixel pixel, float2 terrainUV, float metallic,
	inout float3 albedo, inout float roughness, inout float3 normal)
{
	ApplySurfaceWetness(albedo, roughness, metallic, pixel.WorldPos, pixel.WorldNormal);
	const float wet = smoothstep(0.55f, 0.95f, commonData.SurfaceWetness) * (1.0f - metallic);
	const float flatness = smoothstep(0.95f, 0.995f, pixel.Slope);
	[branch] if (wet * flatness <= 0.0f)
		return;

	uint width, height;
	terrainHeightMap.GetDimensions(width, height);
	if (width < 2u || height < 2u)
		return;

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
		return;

	// shortcut: four rim probes approximate shallow basins, use a baked fill map for broad or winding pools.
	const float center = TerrainPuddleHeight(texel, lastTexel, neighbors);
	const float heightToWorldY = world[1].y * terrainObject.HeightfieldData.x;
	const float riseLeft = (TerrainPuddleHeight(texel - x, lastTexel, neighbors) - center) * heightToWorldY - cellX.y * probeStep.x;
	const float riseRight = (TerrainPuddleHeight(texel + x, lastTexel, neighbors) - center) * heightToWorldY + cellX.y * probeStep.x;
	const float riseDown = (TerrainPuddleHeight(texel - z, lastTexel, neighbors) - center) * heightToWorldY - cellZ.y * probeStep.y;
	const float riseUp = (TerrainPuddleHeight(texel + z, lastTexel, neighbors) - center) * heightToWorldY + cellZ.y * probeStep.y;
	const float basinDepth = min(min(riseLeft, riseRight), min(riseDown, riseUp));
	const float puddle = wet * flatness * edge * smoothstep(0.008f, 0.045f, basinDepth);
	if (puddle <= 0.0f)
		return;

	albedo *= lerp(1.0f, 0.80f, puddle);
	roughness = lerp(roughness, min(roughness, 0.045f), puddle);
	normal = normalize(lerp(normal, float3(0.0f, 1.0f, 0.0f), puddle));
}

#endif
