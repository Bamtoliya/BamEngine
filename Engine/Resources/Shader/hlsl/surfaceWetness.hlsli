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

// ============================================================================
// U2-4.4 .. U2-4.6: Shoreline & Waterfall Rock Animated Water Film Helpers
// Explicit-parameter API so lightingPS.hlsl & G-buffer shaders can call them
// without WaterLightingData / LightingPassData CBV register conflicts.
// ============================================================================

// Samples the 2D Shoreline SDF texture (space4 Bindless):
//   x = signed distance to shore wall (m, >0 water / <=0 rock/land)
//   yz = unit XZ normal pointing from wall toward water
//   w = domain validity weight (0..1)
float4 SampleSurfaceShoreSdf(float2 worldXZ, float4 shoreSdfDomain, uint shoreSdfTex)
{
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
	if (shoreSdfDomain.z <= 0.0f || shoreSdfTex == 0xFFFFFFFFu)
		return float4(1000.0f, 0.0f, 0.0f, 0.0f);
	const float2 local = (worldXZ - shoreSdfDomain.xy) / shoreSdfDomain.z;
	if (any(local <= 0.0f) || any(local >= 1.0f))
		return float4(1000.0f, 0.0f, 0.0f, 0.0f);

	uint width = 0u, height = 0u;
	g_BindlessTextures2D[NonUniformResourceIndex(shoreSdfTex)].GetDimensions(width, height);
	if (width < 2u || height < 2u)
		return float4(1000.0f, 0.0f, 0.0f, 0.0f);

	const float2 p = local * float2(width, height) - 0.5f;
	const float2 f = frac(p);
	const int2 base = int2(floor(p));
	const int2 last = int2(width, height) - 1;
	const float4 s00 = g_BindlessTextures2D[NonUniformResourceIndex(shoreSdfTex)].Load(int3(clamp(base, int2(0, 0), last), 0));
	const float4 s10 = g_BindlessTextures2D[NonUniformResourceIndex(shoreSdfTex)].Load(int3(clamp(base + int2(1, 0), int2(0, 0), last), 0));
	const float4 s01 = g_BindlessTextures2D[NonUniformResourceIndex(shoreSdfTex)].Load(int3(clamp(base + int2(0, 1), int2(0, 0), last), 0));
	const float4 s11 = g_BindlessTextures2D[NonUniformResourceIndex(shoreSdfTex)].Load(int3(clamp(base + int2(1, 1), int2(0, 0), last), 0));
	const float4 s = lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y);
	const float nLen = length(s.gb);
	const float2 n = (nLen > 1.0e-4f) ? (s.gb / nLen) : float2(0.0f, 0.0f);
	const float edgeDist = min(min(local.x, 1.0f - local.x), min(local.y, 1.0f - local.y)) * shoreSdfDomain.z;
	const float weight = smoothstep(0.0f, 6.0f, edgeDist) * step(1.0e-4f, nLen);
	return float4(s.r, n.x, n.y, weight);
#else
	return float4(1000.0f, 0.0f, 0.0f, 0.0f);
#endif
}

// Evaluates combined shoreline SDF swash/capillary wetness & waterfall/PBF rock wetness.
// outWaterfallBias (0..1) indicates steep waterfall/contact-zone strength for animated streaks.
float EvaluateShoreAndWaterfallWetness(
	float3 worldPos,
	float3 worldNormal,
	float4 shoreSdfDomain,
	uint shoreSdfTex,
	out float outWaterfallBias,
	out float outShoreExtraWetness)
{
	const float contactWet = EvaluateWaterContactWetness(worldPos, worldNormal);
	float shoreWet = 0.0f;
	float waterfallStrength = 0.0f;

	// Detect proximity to waterfall/PBF fluid contact patches for animated vertical rivulets
	[loop] for (uint i = 0u; i < min(commonData.RainWetnessCount, 24u) && waterfallStrength < 1.0f; ++i)
	{
		const RainWetnessPatch patch = commonData.RainWetnessPatches[i];
		const float nLenSq = dot(patch.NormalAndHold.xyz, patch.NormalAndHold.xyz);
		const bool isWaterfallSphere = (nLenSq < 0.05f && patch.NormalAndHold.w > 0.05f);
		const bool isFluidContact = (nLenSq >= 0.05f && patch.NormalAndHold.w < -0.05f);
		if (!isWaterfallSphere && !isFluidContact)
			continue;
		const float radius = isWaterfallSphere ? patch.NormalAndHold.w : -patch.NormalAndHold.w;
		const float3 delta = worldPos - patch.PositionAndStrength.xyz;
		const float distSq = dot(delta, delta);
		if (distSq >= radius * radius)
			continue;
		const float falloff = 1.0f - smoothstep(radius * 0.25f, radius, sqrt(distSq));
		float facing = 1.0f;
		if (isFluidContact)
		{
			const float3 patchN = patch.NormalAndHold.xyz * rsqrt(nLenSq);
			facing = smoothstep(-0.08f, 0.50f, dot(worldNormal, patchN));
		}
		waterfallStrength = max(waterfallStrength, saturate(patch.PositionAndStrength.w * falloff * facing));
	}

	// 2D Shore SDF swash / spray band along cliffs and shoreline rocks
	const float4 shore = SampleSurfaceShoreSdf(worldPos.xz, shoreSdfDomain, shoreSdfTex);
	if (shore.w > 0.001f)
	{
		const float hAboveWater = worldPos.y - shoreSdfDomain.w;
		const float swashJitter = (SurfaceWetnessNoise2D(worldPos.xz * 1.15f + float2(3.1f, -5.7f)) - 0.5f) * 0.22f;
		// Horizontal proximity to shoreline boundary (0..2.4 m into rock/bank)
		const float horizBand = 1.0f - smoothstep(0.15f, 2.40f, abs(shore.x) + swashJitter);
		// Vertical capillary + wave-splash band (-0.25 m submerged .. +1.35 m above waterline)
		const float vertBand = (1.0f - smoothstep(0.10f + swashJitter, 1.35f + swashJitter, hAboveWater))
			* smoothstep(-1.50f, -0.05f, hAboveWater);
		// Faces turned toward the water body receive stronger wave splash
		const float facingWater = saturate(dot(worldNormal.xz, shore.yz) * 0.55f + 0.65f);
		const float overhangGuard = (hAboveWater > 0.12f) ? lerp(0.32f, 1.0f, saturate(worldNormal.y * 0.60f + 0.58f)) : 1.0f;
		shoreWet = saturate(horizBand * vertBand * facingWater * overhangGuard * shore.w);
	}

	const float steepness = saturate(1.0f - abs(worldNormal.y));
	outWaterfallBias = saturate(max(waterfallStrength, shoreWet * 0.45f) * smoothstep(0.10f, 0.65f, steepness));
	outShoreExtraWetness = saturate(shoreWet - contactWet);
	return saturate(max(contactWet, shoreWet));
}

// U2-4.5 / U2-4.6: Gravity-aligned triplanar animated water film streaks & normal perturbation.
// Uses distance-based frequency attenuation (no ddx/ddy inside branches) for TAA stability.
void EvaluateGravityWaterFilmStreaks(
	float3 worldPos,
	float3 worldNormal,
	float time,
	float streakSpeed,
	float filmMask,
	out float outStreakMask,
	out float3 outNormalOffset)
{
	outStreakMask = 0.0f;
	outNormalOffset = float3(0.0f, 0.0f, 0.0f);
	if (filmMask <= 0.005f)
		return;

	const float camDist = length(worldPos - commonData.CameraPos);
	const float distFade = 1.0f - smoothstep(22.0f, 75.0f, camDist);
	if (distFade <= 0.005f)
		return;

	const float steepness = saturate(1.0f - abs(worldNormal.y));
	const float speed = max(streakSpeed, 0.05f);
	const float scrollY = time * speed;

	// Dual-axis gravity-aligned triplanar blend weights (XY facing Z, ZY facing X)
	const float2 sideWeights = pow(max(abs(worldNormal.zx), float2(1.0e-4f, 1.0e-4f)), 4.0f);
	const float sideSum = max(sideWeights.x + sideWeights.y, 1.0e-4f);
	const float wXY = sideWeights.x / sideSum;
	const float wZY = sideWeights.y / sideSum;

	// Anisotropic stretched rivulet coordinates: high horizontal freq, low vertical freq, flowing downward (-Y)
	const float2 uvXY0 = float2(worldPos.x * 5.2f, worldPos.y * 1.15f + scrollY * 1.10f);
	const float2 uvZY0 = float2(worldPos.z * 5.2f, worldPos.y * 1.15f + scrollY * 1.10f + 7.3f);
	const float2 uvXY1 = float2(worldPos.x * 9.6f + 3.7f, worldPos.y * 1.95f + scrollY * 1.65f);
	const float2 uvZY1 = float2(worldPos.z * 9.6f - 2.9f, worldPos.y * 1.95f + scrollY * 1.65f + 11.1f);

	const float rivXY0 = SurfaceWetnessNoise2D(uvXY0);
	const float rivZY0 = SurfaceWetnessNoise2D(uvZY0);
	const float rivXY1 = SurfaceWetnessNoise2D(uvXY1);
	const float rivZY1 = SurfaceWetnessNoise2D(uvZY1);

	const float macroRivulet = rivXY0 * wXY + rivZY0 * wZY;
	const float fineRivulet = rivXY1 * wXY + rivZY1 * wZY;

	// Animated running beads pulsing down the rivulet channels
	const float beadPhase = worldPos.y * 3.8f + scrollY * 2.4f + macroRivulet * 4.2f;
	const float beadPulse = 0.65f + 0.35f * sin(beadPhase);
	const float rivuletShape = smoothstep(0.42f, 0.80f, macroRivulet * 0.62f + fineRivulet * 0.38f) * beadPulse;
	const float slopeWeight = smoothstep(0.08f, 0.55f, steepness);

	// Subtle animated surface ripple on flatter wet rock ledges
	const float flatWeight = 1.0f - slopeWeight;
	const float2 flatUV = worldPos.xz * 2.8f + float2(time * 0.18f, -time * 0.14f);
	const float flatFilm = SurfaceWetnessNoise2D(flatUV) * 0.55f + SurfaceWetnessNoise2D(flatUV * 2.1f - time * 0.25f) * 0.45f;

	outStreakMask = saturate((rivuletShape * slopeWeight + smoothstep(0.35f, 0.78f, flatFilm) * flatWeight * 0.35f) * filmMask * distFade);

	// Analytical finite-difference normal perturbation projected into the surface tangent plane
	const float eps = 0.045f;
	const float dHdx = (SurfaceWetnessNoise2D(uvXY0 + float2(eps * 5.2f, 0.0f)) - rivXY0) * wXY;
	const float dHdz = (SurfaceWetnessNoise2D(uvZY0 + float2(eps * 5.2f, 0.0f)) - rivZY0) * wZY;
	const float dHdy = ((SurfaceWetnessNoise2D(uvXY0 + float2(0.0f, eps * 1.15f)) - rivXY0) * wXY
		+ (SurfaceWetnessNoise2D(uvZY0 + float2(0.0f, eps * 1.15f)) - rivZY0) * wZY) * 0.55f;

	const float3 rawGrad = float3(dHdx, dHdy, dHdz) * (slopeWeight * 0.42f * filmMask * distFade);
	// Project perturbation perpendicular to worldNormal so normal length stays well-behaved
	outNormalOffset = rawGrad - worldNormal * dot(rawGrad, worldNormal);
}

// Main U2-4.4..U2-4.6 entry point for deferred lighting (lightingPS.hlsl) or forward/G-buffer passes.
// Applies animated shoreline/waterfall water film streaks, roughness suppression, normal ripple, and
// porous darkening (non-duplicating when G-buffer ApplySurfaceWetness already darkened contact zones).
void ApplyWaterFilmWetness(
	inout float3 albedo,
	inout float roughness,
	inout float3 worldNormal,
	float metallic,
	float3 worldPos,
	float time,
	float4 shoreSdfDomain,
	uint shoreSdfTex,
	float filmStrength,
	float streakSpeed,
	float porosityDarken)
{
	if (filmStrength <= 0.001f)
		return;

	float waterfallBias = 0.0f;
	float shoreExtraWet = 0.0f;
	const float wetness = EvaluateShoreAndWaterfallWetness(
		worldPos, worldNormal, shoreSdfDomain, shoreSdfTex, waterfallBias, shoreExtraWet);
	if (wetness <= 0.001f)
		return;

	const float strength = saturate(filmStrength);
	const float dielectric = 1.0f - saturate(metallic);
	const float filmCoverage = saturate(smoothstep(0.18f, 0.85f, wetness) * strength * dielectric);

	// Additional porous darkening for ShoreSDF swash zone (avoids double-darkening G-buffer contact zones)
	if (shoreExtraWet > 0.001f && porosityDarken > 0.001f)
	{
		const float extraDark = saturate(shoreExtraWet * porosityDarken * strength * dielectric);
		albedo *= lerp(1.0f, 0.62f, extraDark);
	}

	// Animated gravity-aligned water film & rivulet streaks
	float streakMask = 0.0f;
	float3 streakNormalOffset = float3(0.0f, 0.0f, 0.0f);
	const float activeFilm = saturate(max(filmCoverage * 0.65f, waterfallBias * strength * dielectric));
	EvaluateGravityWaterFilmStreaks(worldPos, worldNormal, time, streakSpeed, activeFilm, streakMask, streakNormalOffset);

	// Roughness suppression: glistening wet rock film + sharper specular along active rivulet streaks
	const float targetRoughness = lerp(0.11f, 0.038f, saturate(streakMask * 0.85f + waterfallBias * 0.35f));
	const float glossWeight = saturate(filmCoverage * 0.72f + streakMask * 0.65f);
	roughness = lerp(roughness, min(roughness, targetRoughness), glossWeight);

	// Subtle animated water-film normal perturbation
	if (dot(streakNormalOffset, streakNormalOffset) > 1.0e-7f)
		worldNormal = normalize(worldNormal + streakNormalOffset);
}

// Convenience overload matching integrator contract parameter list (default porosityDarken = 0.35)
void ApplyWaterFilmWetness(
	inout float3 albedo,
	inout float roughness,
	inout float3 worldNormal,
	float metallic,
	float3 worldPos,
	float time,
	float4 shoreSdfDomain,
	uint shoreSdfTex,
	float filmStrength,
	float streakSpeed)
{
	ApplyWaterFilmWetness(albedo, roughness, worldNormal, metallic, worldPos, time,
		shoreSdfDomain, shoreSdfTex, filmStrength, streakSpeed, 0.35f);
}

#endif
