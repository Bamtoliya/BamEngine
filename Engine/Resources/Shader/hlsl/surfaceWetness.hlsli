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

float SurfaceWetnessHash21(float2 p)
{
	p = frac(p * float2(127.1f, 311.7f));
	p += dot(p, p + 34.23f);
	return frac(p.x * p.y);
}

float SurfaceWetnessNoise2D(float2 p)
{
	const float2 i = floor(p);
	const float2 u = frac(p);
	const float2 f = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
	const float a = SurfaceWetnessHash21(i);
	const float b = SurfaceWetnessHash21(i + float2(1.0f, 0.0f));
	const float c = SurfaceWetnessHash21(i + float2(0.0f, 1.0f));
	const float d = SurfaceWetnessHash21(i + float2(1.0f, 1.0f));
	return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float EvaluateWaterContactWetness(float3 worldPos, float3 worldNormal)
{
	float waterWet = 0.0f;
	const float swashNoise = (SurfaceWetnessNoise2D(worldPos.xz * 0.95f) * 0.65f +
		SurfaceWetnessNoise2D(worldPos.xz * 2.65f + 7.3f) * 0.35f - 0.5f) * 0.24f;

	// 1. 전역 호수/바다 수면선 습윤 (EnvironmentPadding.x = 정지 수면 Y, EnvironmentPadding.y = 모세관·물결 습윤 폭)
	if (commonData.EnvironmentPadding.y > 0.001f)
	{
		const float hAboveWater = worldPos.y - commonData.EnvironmentPadding.x;
		const float overhangGuard = (hAboveWater > 0.08f) ? lerp(0.30f, 1.0f, saturate(worldNormal.y * 0.65f + 0.55f)) : 1.0f;
		const float shoreBand = 1.0f - smoothstep(0.04f + swashNoise * 0.5f, commonData.EnvironmentPadding.y + swashNoise, hAboveWater);
		waterWet = max(waterWet, shoreBand * overhangGuard);
	}

	// 2. 강 스플라인 유로·폭포 물보라 구형 볼륨(NormalAndHold.xyz == 0, w > 0) 및
	//    PBF 유체-고체 방향성 접촉 패치(U2-4.4: NormalAndHold.xyz != 0, w < 0 -> 반경 = -w, 법선·평면 두께 가드로 뒷면 번짐 차단)
	[loop] for (uint i = 0; i < min(commonData.RainWetnessCount, 24u) && waterWet < 1.0f; ++i)
	{
		const RainWetnessPatch patch = commonData.RainWetnessPatches[i];
		const float normalLenSq = dot(patch.NormalAndHold.xyz, patch.NormalAndHold.xyz);
		if (normalLenSq < 0.05f)
		{
			if (patch.NormalAndHold.w <= 0.05f)
				continue;
			const float radius = patch.NormalAndHold.w;
			const float3 delta = worldPos - patch.PositionAndStrength.xyz;
			const float distSq = dot(delta, delta);
			const float maxR = radius + 0.25f;
			if (distSq >= maxR * maxR)
				continue;
			const float dist = sqrt(distSq) + swashNoise * (radius * 0.18f);
			const float falloff = 1.0f - smoothstep(radius * 0.36f, radius, dist);
			waterWet = max(waterWet, saturate(patch.PositionAndStrength.w * falloff));
		}
		else if (patch.NormalAndHold.w < -0.05f)
		{
			const float radius = -patch.NormalAndHold.w;
			const float3 patchNormal = patch.NormalAndHold.xyz * rsqrt(normalLenSq);
			const float3 delta = worldPos - patch.PositionAndStrength.xyz;
			const float distSq = dot(delta, delta);
			if (distSq >= radius * radius)
				continue;
			const float facing = smoothstep(-0.08f, 0.52f, dot(worldNormal, patchNormal));
			const float planeThickness = 1.0f - smoothstep(radius * 0.38f, radius * 0.90f, abs(dot(delta, patchNormal)));
			const float dist = sqrt(distSq) + swashNoise * (radius * 0.15f);
			const float falloff = 1.0f - smoothstep(radius * 0.24f, radius, dist);
			waterWet = max(waterWet, saturate(patch.PositionAndStrength.w * facing * planeThickness * falloff));
		}
	}
	return saturate(waterWet);
}

float EvaluateWaterContactWetness(float3 worldPos)
{
	return EvaluateWaterContactWetness(worldPos, float3(0.0f, 1.0f, 0.0f));
}

void ApplySurfaceWetness(inout float3 albedo, inout float roughness, float metallic, float3 worldPos, float3 worldNormal)
{
	float impactWetness = 0.0f;
	[loop] for (uint i = 0; i < min(commonData.RainWetnessCount, 24u) && impactWetness < 1.0f; ++i)
	{
		const RainWetnessPatch patch = commonData.RainWetnessPatches[i];
		if (dot(patch.NormalAndHold.xyz, patch.NormalAndHold.xyz) < 0.05f || patch.NormalAndHold.w < 0.0f)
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
	const float waterContactWet = EvaluateWaterContactWetness(worldPos, worldNormal);
	ApplySurfaceWetnessAmount(albedo, roughness, metallic, max(max(baseWetness, impactWetness * skyExposure), waterContactWet));
	// U2-4.4: 다공성 흡수 습윤(알베도 암화, 모세관 외곽까지 지속)과 표면 수막(낮은 러프니스 정반사 광택) 분리
	if (waterContactWet > 0.001f)
	{
		const float dielectric = 1.0f - metallic;
		const float absorbedMoisture = saturate(waterContactWet * 1.15f) * dielectric;
		const float waterFilm = smoothstep(0.24f, 0.82f, waterContactWet) * dielectric;
		albedo *= lerp(1.0f, 0.56f, absorbedMoisture);
		roughness = lerp(roughness, min(roughness, 0.095f), waterFilm * 0.92f);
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
