#ifndef BAM_RAIN_RIPPLES_HLSLI
#define BAM_RAIN_RIPPLES_HLSLI

#include "common.hlsli"

// Phase W2: 호수·강·바다 수면(waterSurfacePS)과 지형 웅덩이(terrainPuddles) 공용
// 절차적 다중 셀 동심원 빗방울 파장 법선 기울기(dH/dx, dH/dz).

float2 RainRippleHash22(float2 p)
{
	float3 p3 = frac(float3(p.xyx) * float3(0.1031f, 0.1030f, 0.0973f));
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.xx + p3.yz) * p3.zy);
}

float2 RainRippleLayerSlope(float2 worldXZ, float scale, float time, float speed)
{
	const float2 p = worldXZ * scale;
	const float2 cell = floor(p);
	const float2 local = frac(p);

	float2 slope = 0.0f;
	[unroll] for (int dy = -1; dy <= 1; ++dy)
	{
		[unroll] for (int dx = -1; dx <= 1; ++dx)
		{
			const float2 nCell = cell + float2(dx, dy);
			const float2 h = RainRippleHash22(nCell);
			const float cycle = time * speed + h.x * 6.0f + h.y * 3.0f;
			const float life = frac(cycle);
			const float2 center = float2(dx, dy) + 0.22f + 0.56f * RainRippleHash22(nCell + floor(cycle) * 17.0f);
			const float2 delta = local - center;
			const float dist = length(delta);

			const float radius = life * 0.92f;
			const float band = dist - radius;
			const float env = exp(-band * band * 22.0f) * (1.0f - life) * smoothstep(0.0f, 0.06f, life);
			if (env > 1e-4f && dist > 1e-4f)
			{
				const float wave = cos(band * 26.0f) * env;
				slope += (delta / dist) * wave;
			}
		}
	}
	return slope;
}

// 반환값: 수면 법선에 더할 XZ 기울기 (dH/dx, dH/dz)
float2 EvaluateRainRippleSlope(float2 worldXZ, float cameraDist, float rainStrength, float occlusionExposure = 1.0f)
{
	[branch] if (rainStrength <= 0.01f || cameraDist >= 65.0f || occlusionExposure <= 0.01f)
		return 0.0f;

	const float distFade = 1.0f - smoothstep(32.0f, 65.0f, cameraDist);
	const float intensity = saturate(rainStrength) * distFade * occlusionExposure;
	if (intensity <= 0.005f)
		return 0.0f;

	const float t = commonData.Time;
	const float2 s0 = RainRippleLayerSlope(worldXZ, 0.85f, t, 1.25f);
	const float2 s1 = RainRippleLayerSlope(worldXZ + float2(13.7f, 7.9f), 1.45f, t + 0.37f, 1.55f);
	return (s0 * 0.70f + s1 * 0.50f) * (intensity * 0.36f);
}

#endif
