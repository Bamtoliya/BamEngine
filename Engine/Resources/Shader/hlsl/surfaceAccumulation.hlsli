#ifndef BAM_SURFACE_ACCUMULATION_HLSLI
#define BAM_SURFACE_ACCUMULATION_HLSLI

#include "common.hlsli"
#include "shading_flags.hlsli"
#include "weatherOcclusion.hlsli"
#include "surfaceWetness.hlsli"

// Phase W2: WeatherMap 기반 눈(Snow)·화산재(Ash) 표면 퇴적 공용 셰이더.
// 지형(terrainPS), 일반/스킨드 메시·식생(gbufferPS), 임포스터(impostorOctahedralPS)에서 공용으로 호출한다.

float WeatherHash21(float2 p)
{
	p = frac(p * float2(123.34f, 456.21f));
	p += dot(p, p + 45.32f);
	return frac(p.x * p.y);
}

float2 WeatherGrad2(float2 cell)
{
	const float angle = WeatherHash21(cell) * 6.2831853f;
	return float2(cos(angle), sin(angle));
}

// 2D Simplex Gradient Noise + 해석적 도함수(dN/dx, dN/dy).
// Value Noise의 정수 격자 경계 0-기울기 밴드 및 축 정렬 격자 아티팩트를 근본적으로 제거한다.
// 반환값: float3(noise01 in [0, 1], dNoise01/dx, dNoise01/dy)
float3 WeatherSimplexNoiseDeriv(float2 p)
{
	const float K1 = 0.366025404f; // (sqrt(3) - 1) / 2
	const float K2 = 0.211324865f; // (3 - sqrt(3)) / 6

	const float2 i = floor(p + (p.x + p.y) * K1);
	const float2 a = p - i + (i.x + i.y) * K2;
	const float2 o = (a.x > a.y) ? float2(1.0f, 0.0f) : float2(0.0f, 1.0f);
	const float2 b = a - o + K2;
	const float2 c = a - 1.0f + 2.0f * K2;

	const float3 h = max(0.5f - float3(dot(a, a), dot(b, b), dot(c, c)), 0.0f);
	const float3 h2 = h * h;
	const float3 h3 = h2 * h;
	const float3 h4 = h2 * h2;

	const float2 g0 = WeatherGrad2(i);
	const float2 g1 = WeatherGrad2(i + o);
	const float2 g2 = WeatherGrad2(i + 1.0f);

	const float3 n = float3(dot(g0, a), dot(g1, b), dot(g2, c));
	const float scale = 45.0f * 0.5f; // [-1, 1] -> [-0.5, 0.5]
	const float val = saturate(dot(h4, n) * scale + 0.5f);
	const float2 grad = (
		(h4.x * g0 - 8.0f * h3.x * n.x * a) +
		(h4.y * g1 - 8.0f * h3.y * n.y * b) +
		(h4.z * g2 - 8.0f * h3.z * n.z * c)
	) * scale;
	return float3(val, grad);
}

float WeatherValueNoise(float2 p)
{
	return WeatherSimplexNoiseDeriv(p).x;
}

// 공간 WeatherMap 분포(0~1). WeatherMapParams.z == 0이면 씬 전체 균일(1.0) 반환.
float SampleSpatialWeatherFactor(float2 worldXZ)
{
	const float invScale = commonData.WeatherMapParams.z;
	if (invScale <= 0.0f)
		return 1.0f;

	const float2 uv = (worldXZ - commonData.WeatherMapParams.xy) * invScale;
	const float n0 = WeatherValueNoise(uv * 2.0f);
	const float n1 = WeatherValueNoise(uv * 5.3f + float2(17.1f, 31.7f));
	const float mapVal = saturate(n0 * 0.68f + n1 * 0.32f);
	return lerp(1.0f, mapVal, saturate(commonData.WeatherMapParams.w));
}

// 바람에 날려 쌓인 부드러운 눈더미(Snow Drift)의 절차적 높이 및 해석적 표면 기울기(dH/dx, dH/dz)
void EvaluateSnowDrift(float2 worldXZ, out float driftHeight, out float2 driftSlope)
{
	const float s0 = 0.45f;
	const float s1 = 0.45f * 2.35f;
	const float3 d0 = WeatherSimplexNoiseDeriv(worldXZ * s0);
	const float3 d1 = WeatherSimplexNoiseDeriv(worldXZ * s1 + float2(5.2f, 1.7f));
	driftHeight = d0.x * 0.65f + d1.x * 0.35f;
	driftSlope = d0.yz * (0.65f * s0) + d1.yz * (0.35f * s1);
}

// 반환값: 최종 퇴적 덮임 비율 (0~1)
// isFoliage: 잔디/나뭇잎일 때 true(불씨 제외, 서리·파묻힘 전용 처리)
float ApplySurfaceAccumulation(
	float3 worldPos,
	inout float3 worldNormal,
	inout float3 albedo,
	inout float roughness,
	inout float metallic,
	inout float3 emission,
	inout uint shadingModel,
	inout float3 shadingParams,
	float occlusionExposure = 1.0f,
	float surfaceBias = 0.0f,
	bool isFoliage = false,
	float foliageHeight = 1.0f)
{
	const float amount = saturate(commonData.WeatherParams.x);
	const uint accumType = (uint)round(commonData.WeatherParams.y);
	[branch] if (amount <= 0.001f || accumType == 0u || occlusionExposure <= 0.001f)
		return 0.0f;

	const float minAlt = commonData.WeatherParams.w;
	const float altMask = smoothstep(minAlt - 2.0f, minAlt + 4.0f, worldPos.y);
	if (altMask <= 0.001f)
		return 0.0f;

	// U2-4.5: 호수·강 유로·폭포 물보라 접촉 습윤 구역에서는 적설·화산재가 자동으로 녹거나 씻겨 내려가도록 노출도를 감쇠한다.
	const float waterMeltExposure = 1.0f - saturate(EvaluateWaterContactWetness(worldPos, worldNormal) * 1.15f);
	const float skyExposure = occlusionExposure * waterMeltExposure * SampleWeatherOcclusion(worldPos, accumType == 1u && !isFoliage);
	if (skyExposure <= 0.001f)
		return 0.0f;

	const float spatial = SampleSpatialWeatherFactor(worldPos.xz);
	const float localAmount = saturate(amount * (0.45f + 0.55f * spatial) * altMask * skyExposure);
	if (localAmount <= 0.001f)
		return 0.0f;

	const float macroNoise = WeatherValueNoise(worldPos.xz * 0.32f) * 0.6f + WeatherValueNoise(worldPos.xz * 1.4f + worldPos.y * 0.25f) * 0.4f;
	const float microNoise = WeatherValueNoise(worldPos.xz * 3.8f + worldPos.y * 0.5f);

	// 식생(잔디) 전용 처리: 페인트칠 느낌을 없애기 위해 저채도 서리 톤 + 뿌리 눈 파묻힘 + 잎 윗면 얇은 눈가루로 표현
	if (isFoliage)
	{
		const float luma = dot(albedo, float3(0.299f, 0.587f, 0.114f));
		if (accumType == 1u)
		{
			// 폭설 구간(0.45~0.95): 풀은 지면 눈 속에 더 깊게 파묻히고, 나뭇잎 아랫면도 순백 대신 차가운 회청색 서리 비율이 점진적으로 올라간다.
			const float heavySnow = smoothstep(0.45f, 0.95f, localAmount);
			const float buryHeight = lerp(0.05f, 0.78f, saturate(localAmount * 0.72f + heavySnow * 0.28f));
			const float buried = (1.0f - smoothstep(0.04f, buryHeight, foliageHeight)) * smoothstep(0.18f, 0.75f, localAmount);
			const float upFacing = smoothstep(-0.08f, 0.52f, worldNormal.y + surfaceBias);
			const float leafNoiseA = WeatherValueNoise(worldPos.xz * 11.0f + float2(worldPos.y * 8.5f, -worldPos.y * 6.5f));
			const float leafNoiseB = WeatherValueNoise(worldPos.xz * 25.0f + float2(-worldPos.y * 15.0f, worldPos.y * 13.0f));
			const float leafPatch = saturate(leafNoiseA * 0.62f + leafNoiseB * 0.38f);
			const float patchThreshold = lerp(0.86f, 0.36f, localAmount);
			const float patchMask = smoothstep(patchThreshold - 0.09f, patchThreshold + 0.09f, upFacing * (0.20f + 0.92f * leafPatch));
			const float snowMask = upFacing * patchMask * localAmount;

			// 폭설 시 잎/풀 아랫면(N.y <= 0) 서리·회청색 음영: 윗면 순백과 명암 대비를 유지해 납작해지지 않도록 한다.
			const float underFrost = heavySnow * (1.0f - upFacing) * lerp(0.32f, 0.56f, leafPatch);
			const float3 frostUnderCol = lerp(float3(luma * 0.72f, luma * 0.80f, luma * 0.90f), float3(0.64f, 0.73f, 0.84f), 0.65f);
			albedo = lerp(albedo, frostUnderCol, underFrost);
			roughness = lerp(roughness, 0.54f, underFrost * 0.6f);

			const float cover = saturate(max(buried * 0.92f, snowMask * 0.90f));
			const float3 snowCol = lerp(float3(0.78f, 0.85f, 0.93f), float3(0.93f, 0.96f, 1.00f), saturate(patchMask * 0.75f + 0.20f));
			albedo = lerp(albedo, snowCol, cover);
			roughness = lerp(roughness, 0.46f, cover);
			return max(cover, underFrost * 0.5f);
		}
		else if (accumType == 2u)
		{
			// 화산재: 식생에는 불씨 없이 잿빛 먼지만 덮임
			albedo = lerp(albedo, float3(luma * 0.42f, luma * 0.40f, luma * 0.39f), localAmount * 0.65f);
			const float dust = smoothstep(0.25f, 0.85f, worldNormal.y + surfaceBias) * localAmount * 0.65f;
			albedo = lerp(albedo, float3(0.14f, 0.135f, 0.13f), dust);
			roughness = lerp(roughness, 0.94f, max(dust, localAmount * 0.4f));
			return dust;
		}
		return 0.0f;
	}

	const float upMask = smoothstep(0.28f, 0.76f, worldNormal.y + surfaceBias);
	if (upMask <= 0.001f)
		return 0.0f;

	const float threshold = lerp(0.92f, 0.10f, localAmount);
	// 수평면에서도 낮은 노출도와 적설량이 실제 덮임에 반영되어야 한다.
	const float slopeCover = smoothstep(threshold - 0.16f, threshold + 0.16f, upMask + (macroNoise - 0.35f) * 0.38f);
	const float snowFade = smoothstep(0.0f, 0.21f, localAmount) * smoothstep(0.0f, 0.92f, skyExposure);
	const float cover = accumType == 1u ? slopeCover * snowFade : slopeCover;
	if (cover <= 0.001f)
		return 0.0f;

	float driftHeight;
	float2 rawDriftSlope;
	EvaluateSnowDrift(worldPos.xz, driftHeight, rawDriftSlope);
	const float edgeCrevice = smoothstep(0.0f, 0.26f, cover) * (1.0f - smoothstep(0.26f, 0.68f, cover));

	if (accumType == 1u)
	{
		// 눈(Snow): 얇은 경계(푸른 서리) -> 두꺼운 눈더미(설백) 그라데이션 + 눈더미 볼륨/층 대비 + 절차적 법선 요철 + 근거리 스파클
		const float thickness = smoothstep(0.15f, 0.85f, cover * localAmount + macroNoise * 0.2f);
		const float3 frostColor = float3(0.68f, 0.77f, 0.88f);
		const float3 deepSnowColor = float3(0.91f, 0.95f, 0.99f);
		float3 snowAlbedo = lerp(frostColor, deepSnowColor, thickness);
		snowAlbedo *= lerp(0.86f, 1.03f, driftHeight) * (1.0f - edgeCrevice * 0.22f);
		albedo = lerp(albedo, snowAlbedo, cover);
		metallic = lerp(metallic, 0.0f, cover);

		// 평평한 페인트 느낌을 없애는 눈더미 절차적 법선 요철
		const float2 driftSlope = rawDriftSlope * lerp(0.10f, 0.38f, thickness);
		const float3 baseNormal = normalize(lerp(worldNormal, float3(0, 1, 0), 0.32f * thickness));
		const float3 snowNormal = normalize(baseNormal - float3(driftSlope.x, 0, driftSlope.y));
		worldNormal = normalize(lerp(worldNormal, snowNormal, cover));

		float snowRoughness = lerp(0.50f, 0.32f, microNoise);
		const float camDist = length(commonData.CameraPos - worldPos);
		[branch] if (camDist < 12.0f)
		{
			// 월드에 고정한 결정의 중심만 부드럽게 빛나게 한다.
			const float2 grid = worldPos.xz * 24.0f;
			const float2 cell = floor(grid);
			const float2 center = 0.32f + 0.36f * float2(WeatherHash21(cell + 13.7f), WeatherHash21(cell + 51.2f));
			const float2 delta = frac(grid) - center;
			const float crystal = 1.0f - smoothstep(0.0f, 0.09f, dot(delta, delta));
			const float spark = smoothstep(0.90f, 1.0f, WeatherHash21(cell)) * crystal * (1.0f - smoothstep(4.0f, 12.0f, camDist));
			snowRoughness = lerp(snowRoughness, 0.20f, spark * cover);
		}
		roughness = lerp(roughness, snowRoughness, cover);

		if (cover > 0.45f && shadingModel == SHADING_MODEL_DEFAULT_LIT)
		{
			shadingModel = SHADING_MODEL_SUBSURFACE;
			shadingParams = float3(0.50f, 0.72f, 1.0f);
		}
	}
	else if (accumType == 2u)
	{
		// 화산재(Ash): 어두운 무광 회색 + 볼륨/층 대비 + 미세 요철 + 골짜기/바위 틈새 잔열 불씨(Ember Glow)
		const float3 ashAlbedo = lerp(float3(0.06f, 0.058f, 0.058f), float3(0.18f, 0.17f, 0.165f), macroNoise)
			* lerp(0.84f, 1.04f, driftHeight) * (1.0f - edgeCrevice * 0.20f);
		albedo = lerp(albedo, ashAlbedo, cover);
		roughness = lerp(roughness, 0.94f, cover);
		metallic = lerp(metallic, 0.0f, cover);

		float unusedAshHeight;
		float2 rawAshSlope;
		EvaluateSnowDrift(worldPos.xz * 1.6f, unusedAshHeight, rawAshSlope);
		const float2 ashSlope = rawAshSlope * (0.45f * cover);
		const float3 ashNormal = normalize(float3(-ashSlope.x, 1.0f, -ashSlope.y));
		worldNormal = normalize(lerp(worldNormal, ashNormal, cover * 0.68f));

		const float emberNoise = WeatherValueNoise(worldPos.xz * 4.2f + float2(7.3f, 11.1f));
		const float pulse = 0.55f + 0.45f * sin(commonData.Time * 2.4f + emberNoise * 12.0f);
		const float ember = smoothstep(0.86f, 0.97f, emberNoise) * cover * pulse * (0.5f + 0.5f * (1.0f - driftHeight));
		emission += float3(1.0f, 0.24f, 0.03f) * (ember * 0.85f);
	}

	return cover;
}

#endif
