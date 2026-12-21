#ifndef BAM_SURFACE_WETNESS_HLSLI
#define BAM_SURFACE_WETNESS_HLSLI

#include "common.hlsli"
#include "weatherOcclusion.hlsli"

void ApplySurfaceWetnessAmount(inout float3 albedo, inout float roughness, float metallic, float wetness)
{
	const float amount = wetness * (1.0f - metallic);
	if (amount <= 0.0f)
		return;

	albedo *= lerp(1.0f, 0.72f, amount);
	roughness = lerp(roughness, max(roughness * 0.55f, 0.04f), amount);
}

void ApplySurfaceWetness(inout float3 albedo, inout float roughness, float metallic)
{
	ApplySurfaceWetnessAmount(albedo, roughness, metallic, commonData.SurfaceWetness);
}

float SampleGroundWetness(float3 worldPos, float3 normal)
{
#ifdef _WEBGPU_
	return 0.0f;
#else
	float4 region = commonData.GroundWetnessCenterAndWidth;
	const uint texIdx = commonData.GroundWetnessTextureIndex;
	if (region.w <= 0.0f || texIdx == 0xFFFFFFFFu || normal.y < 0.9f || abs(worldPos.y - region.y) > 0.04f)
		return 0.0f;
	float2 uv = (worldPos.xz - region.xz) / region.w + 0.5f;
	if (any(uv < 0.0f) || any(uv > 1.0f))
		return 0.0f;
	const float water = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].SampleLevel(
		g_BindlessLinearSampler, uv, 0.0f).r;
	float2 edge = min(uv, 1.0f - uv) * 64.0f;
	return water * saturate(min(edge.x, edge.y));
#endif
}

float EvaluateWaterContactWetness(float3 worldPos)
{
	float waterWet = 0.0f;
	// 1. 전역 호수/바다 수면선 습윤 (EnvironmentPadding.x = 수면 Y, EnvironmentPadding.y = 모세관 습윤 폭)
	if (commonData.EnvironmentPadding.y > 0.001f)
	{
		const float hAboveWater = worldPos.y - commonData.EnvironmentPadding.x;
		const float rippleNoise = frac(sin(dot(floor(worldPos.xz * 2.5f), float2(12.9898f, 78.233f))) * 43758.5453f) * 0.12f;
		waterWet = max(waterWet, 1.0f - smoothstep(0.05f + rippleNoise, commonData.EnvironmentPadding.y + rippleNoise, hAboveWater));
	}
	// 2. 강 스플라인·폭포 물보라 구형 습윤 볼륨 (NormalAndHold.xyz == 0, NormalAndHold.w = 반경 m)
	[loop] for (uint i = 0; i < min(commonData.RainWetnessCount, 24u) && waterWet < 1.0f; ++i)
	{
		const RainWetnessPatch patch = commonData.RainWetnessPatches[i];
		if (dot(patch.NormalAndHold.xyz, patch.NormalAndHold.xyz) >= 0.05f || patch.NormalAndHold.w <= 0.05f)
			continue;
		const float radius = patch.NormalAndHold.w;
		const float3 delta = worldPos - patch.PositionAndStrength.xyz;
		const float distSq = dot(delta, delta);
		if (distSq >= radius * radius)
			continue;
		const float dist = sqrt(distSq);
		const float falloff = 1.0f - smoothstep(radius * 0.38f, radius, dist);
		waterWet = max(waterWet, saturate(patch.PositionAndStrength.w * falloff));
	}
	return saturate(waterWet);
}

void ApplySurfaceWetness(inout float3 albedo, inout float roughness, float metallic, float3 worldPos, float3 worldNormal)
{
	float impactWetness = 0.0f;
	[loop] for (uint i = 0; i < min(commonData.RainWetnessCount, 24u) && impactWetness < 1.0f; ++i)
	{
		const RainWetnessPatch patch = commonData.RainWetnessPatches[i];
		if (dot(patch.NormalAndHold.xyz, patch.NormalAndHold.xyz) < 0.05f)
			continue;
		const float3 delta = worldPos - patch.PositionAndStrength.xyz;
		const float distanceSquared = dot(delta, delta);
		if (distanceSquared >= 0.55f * 0.55f) continue;
		const float facing = smoothstep(0.4f, 0.8f, dot(worldNormal, patch.NormalAndHold.xyz));
		const float thickness = 1.0f - smoothstep(0.025f, 0.10f, abs(dot(delta, patch.NormalAndHold.xyz)));
		const float falloff = 1.0f - smoothstep(0.0f, 0.55f * 0.55f, distanceSquared);
		const float contribution = patch.PositionAndStrength.w * facing * thickness * falloff;
		impactWetness += (1.0f - impactWetness) * contribution;
	}
	const float skyExposure = SampleWeatherOcclusion(worldPos);
	const float baseWetness = max(commonData.SurfaceWetness * skyExposure, SampleGroundWetness(worldPos, worldNormal));
	const float waterContactWet = EvaluateWaterContactWetness(worldPos);
	ApplySurfaceWetnessAmount(albedo, roughness, metallic, max(max(baseWetness, impactWetness * skyExposure), waterContactWet));
	if (waterContactWet > 0.001f)
	{
		const float porousDarken = waterContactWet * (1.0f - metallic);
		albedo *= lerp(1.0f, 0.68f, porousDarken);
		roughness = lerp(roughness, min(roughness, 0.11f), porousDarken * 0.90f);
	}
	const float impactContrast = max(0.0f, impactWetness - commonData.SurfaceWetness) * (1.0f - metallic);
	albedo *= lerp(1.0f, 0.82f, impactContrast);
}

void ApplySkinnedSurfaceWetness(inout float3 albedo, inout float roughness, float metallic,
	float4 receiver, float2 uv, float vertexAlpha)
{
	const bool cloth = receiver.w == -1.0f;
	const float mask = lerp(1.0f, saturate(vertexAlpha), receiver.z);
	const float absorption = receiver.x * mask * (1.0f - metallic);
	const float water = receiver.y * mask;
	albedo *= lerp(1.0f, cloth ? 0.53f : 0.85f, absorption);
	if (cloth)
	{
		roughness = lerp(roughness, max(roughness * 0.75f, 0.10f), max(absorption, water));
		return;
	}
	// Small UV-space highlights follow the surface and fade when their cells become subpixel.
	const float2 tiled = uv * 96.0f;
	const float footprint = max(length(ddx(tiled)), length(ddy(tiled)));
	const float visibility = 1.0f - smoothstep(0.18f, 0.55f, footprint);
	if (water <= 0.0f || visibility <= 0.0f) return;
	const float2 cell = floor(tiled);
	const float seed = frac(52.9829189f * frac(dot(cell, float2(0.06711056f, 0.00583715f))));
	const float coverage = smoothstep(seed * 0.9f, seed * 0.9f + 0.1f, water);
	const float2 center = 0.31f + 0.38f * float2(seed, frac(seed * 5.73f));
	const float2 offset = frac(tiled) - center;
	const float radius = lerp(0.10f, 0.19f, frac(seed * 3.71f));
	const float distanceSquared = dot(offset, offset);
	const float bead = (1.0f - smoothstep(0.24f * radius * radius, radius * radius, distanceSquared)) * coverage * visibility;
	roughness = lerp(roughness, min(roughness, 0.13f), bead * 0.85f);
}

#endif
