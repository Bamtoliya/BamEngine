#ifndef BAM_SURFACE_ACCUMULATION_HLSLI
#define BAM_SURFACE_ACCUMULATION_HLSLI

#include "common.hlsli"
#include "shading_flags.hlsli"
#include "weatherOcclusion.hlsli"

// Phase W2: WeatherMap 기반 눈(Snow)·화산재(Ash) 표면 퇴적 공용 셰이더.
// 지형(terrainPS), 일반/스킨드 메시·식생(gbufferPS), 임포스터(impostorOctahedralPS)에서 공용으로 호출한다.

float WeatherHash21(float2 p)
{
	p = frac(p * float2(123.34f, 456.21f));
	p += dot(p, p + 45.32f);
	return frac(p.x * p.y);
}

float WeatherValueNoise(float2 p)
{
	const float2 i = floor(p);
	const float2 f = frac(p);
	const float2 u = f * f * (3.0f - 2.0f * f);
	const float a = WeatherHash21(i);
	const float b = WeatherHash21(i + float2(1.0f, 0.0f));
	const float c = WeatherHash21(i + float2(0.0f, 1.0f));
	const float d = WeatherHash21(i + float2(1.0f, 1.0f));
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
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

// 바람에 날려 쌓인 부드러운 눈더미(Snow Drift)의 절차적 표면 기울기(dH/dx, dH/dz)
float2 EvaluateSnowDriftSlope(float2 worldXZ)
{
	const float eps = 0.08f;
	const float2 p = worldXZ * 0.45f;
	const float h0 = WeatherValueNoise(p) * 0.65f + WeatherValueNoise(p * 2.8f + float2(5.2f, 1.7f)) * 0.35f;
	const float hx = WeatherValueNoise(p + float2(eps, 0.0f)) * 0.65f + WeatherValueNoise((p + float2(eps, 0.0f)) * 2.8f + float2(5.2f, 1.7f)) * 0.35f;
	const float hz = WeatherValueNoise(p + float2(0.0f, eps)) * 0.65f + WeatherValueNoise((p + float2(0.0f, eps)) * 2.8f + float2(5.2f, 1.7f)) * 0.35f;
	return float2(hx - h0, hz - h0) / eps;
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

	const float skyExposure = occlusionExposure * SampleWeatherOcclusion(worldPos);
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
			// 겨울철 서리 낀 저채도 톤
			albedo = lerp(albedo, float3(luma * 0.85f, luma * 0.92f, luma * 0.96f), localAmount * 0.45f);
			// 뿌리 쪽은 지면 눈밭에 파묻히고, 잎 끝/윗면에는 얇은 서리·눈가루가 맺힘
			const float buried = (1.0f - smoothstep(0.05f, 0.45f * localAmount + 0.05f, foliageHeight)) * smoothstep(0.2f, 0.8f, localAmount);
			const float tipFrost = smoothstep(0.35f, 0.88f, worldNormal.y + surfaceBias) * localAmount * (0.25f + 0.45f * microNoise);
			const float cover = saturate(max(buried * 0.92f, tipFrost * 0.72f));
			const float3 snowCol = lerp(float3(0.76f, 0.83f, 0.92f), float3(0.92f, 0.95f, 0.99f), saturate(foliageHeight + 0.25f));
			albedo = lerp(albedo, snowCol, cover);
			roughness = lerp(roughness, 0.52f, cover);
			return cover;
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
	const float cover = smoothstep(threshold - 0.16f, threshold + 0.16f, upMask + (macroNoise - 0.35f) * 0.38f);
	if (cover <= 0.001f)
		return 0.0f;

	if (accumType == 1u)
	{
		// 눈(Snow): 얇은 경계(푸른 서리) -> 두꺼운 눈더미(설백) 그라데이션 + 눈더미 절차적 법선 요철 + 근거리 스파클
		const float thickness = smoothstep(0.15f, 0.85f, cover * localAmount + macroNoise * 0.2f);
		const float3 frostColor = float3(0.74f, 0.82f, 0.92f);
		const float3 deepSnowColor = float3(0.93f, 0.96f, 0.99f);
		const float3 snowAlbedo = lerp(frostColor, deepSnowColor, thickness);
		albedo = lerp(albedo, snowAlbedo, cover);
		metallic = lerp(metallic, 0.0f, cover);

		// 평평한 페인트 느낌을 없애는 눈더미 절차적 법선 요철
		const float2 driftSlope = EvaluateSnowDriftSlope(worldPos.xz) * (0.35f * cover * (0.4f + 0.6f * thickness));
		const float3 snowNormal = normalize(float3(-driftSlope.x, 1.0f, -driftSlope.y));
		worldNormal = normalize(lerp(worldNormal, snowNormal, cover * 0.72f));

		float snowRoughness = lerp(0.50f, 0.32f, microNoise);
		const float camDist = length(commonData.CameraPos - worldPos);
		[branch] if (camDist < 22.0f)
		{
			const float3 viewDir = normalize(commonData.CameraPos - worldPos);
			const float2 sparkCell = floor(worldPos.xz * 24.0f + viewDir.xz * 4.0f);
			const float spark = step(0.976f, WeatherHash21(sparkCell)) * (1.0f - smoothstep(10.0f, 22.0f, camDist));
			snowRoughness = lerp(snowRoughness, 0.05f, spark * cover);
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
		// 화산재(Ash): 어두운 무광 회색 + 미세 요철 + 지형/바위 틈새 잔열 불씨(Ember Glow)
		const float3 ashAlbedo = lerp(float3(0.08f, 0.075f, 0.075f), float3(0.17f, 0.16f, 0.155f), macroNoise);
		albedo = lerp(albedo, ashAlbedo, cover);
		roughness = lerp(roughness, 0.94f, cover);
		metallic = lerp(metallic, 0.0f, cover);

		const float2 ashSlope = EvaluateSnowDriftSlope(worldPos.xz * 1.6f) * (0.25f * cover);
		const float3 ashNormal = normalize(float3(-ashSlope.x, 1.0f, -ashSlope.y));
		worldNormal = normalize(lerp(worldNormal, ashNormal, cover * 0.5f));

		const float emberNoise = WeatherValueNoise(worldPos.xz * 4.2f + float2(7.3f, 11.1f));
		const float pulse = 0.55f + 0.45f * sin(commonData.Time * 2.4f + emberNoise * 12.0f);
		const float ember = smoothstep(0.86f, 0.97f, emberNoise) * cover * pulse;
		emission += float3(1.0f, 0.24f, 0.03f) * (ember * 0.85f);
	}

	return cover;
}

#endif
