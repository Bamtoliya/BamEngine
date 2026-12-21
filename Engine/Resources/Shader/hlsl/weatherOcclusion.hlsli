#ifndef BAM_WEATHER_OCCLUSION_HLSLI
#define BAM_WEATHER_OCCLUSION_HLSLI

#include "common.hlsli"
#include "bindlessSpace4.hlsli"

// Phase W3: 탑다운 날씨 차폐 깊이 맵(64m x 64m, 512x512 D32_FLOAT, 깊이 범위 240m) Bindless 샘플러.
// 지붕·처마·다리 아래에서는 0(차폐), 하늘이 열린 곳에서는 1(노출)을 반환한다.

float EvaluateWeatherOcclusionTexel(uint texIdx, int2 coord, float topY, float worldY)
{
#ifdef _WEBGPU_
	return 1.0f;
#else
	const float d = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(coord, 0)).r;
	const float occluderY = topY - (0.1f + d * 239.9f);
	return (d >= 0.9995f || worldY >= occluderY - 0.25f) ? 1.0f : 0.0f;
#endif
}

// 가장 가까운 셀을 중심으로 세 셀을 잇는 2차 B-스플라인. d는 [-0.5, 0.5].
float3 SnowFilterWeights(float d)
{
	return float3(0.5f * (0.5f - d) * (0.5f - d), 0.75f - d * d, 0.5f * (0.5f + d) * (0.5f + d));
}

float SampleWeatherOcclusion(float3 worldPos, bool filterSnow = false)
{
#ifdef _WEBGPU_
	return 1.0f;
#else
	const float4 bounds = commonData.WeatherOcclusionBounds;
	const uint texIdx = commonData.WeatherOcclusionTextureIndex;
	[branch] if (bounds.w <= 0.0f || texIdx == 0xFFFFFFFFu)
		return 1.0f;

	const float2 uv = float2(
		(worldPos.x - bounds.x) * bounds.w + 0.5f,
		-(worldPos.z - bounds.y) * bounds.w + 0.5f);
	const float edgeDist = min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
	if (edgeDist <= 0.0f)
		return 1.0f;

	// D32_FLOAT 깊이를 선형 보간하면 처마 경계에 허공 깊이가 생겨 깜빡이므로,
	// 정수 텍셀 Load로 개별 깊이 비교 후 2x2 PCF 결과를 쌍선형 보간한다.
	const float topY = bounds.z;
	const float2 texelPos = uv * 512.0f - 0.5f;
	if (filterSnow)
	{
		const int2 center = int2(round(texelPos));
		const float3 wx = SnowFilterWeights(texelPos.x - center.x);
		const float3 wy = SnowFilterWeights(texelPos.y - center.y);
		float visibility = 0.0f;
		[unroll] for (int y = 0; y < 3; ++y)
		{
			[unroll] for (int x = 0; x < 3; ++x)
			{
				const int2 coord = clamp(center + int2(x - 1, y - 1), int2(0, 0), int2(511, 511));
				visibility += wx[x] * wy[y] * EvaluateWeatherOcclusionTexel(texIdx, coord, topY, worldPos.y);
			}
		}
		return lerp(1.0f, visibility, smoothstep(0.0f, 0.08f, edgeDist));
	}
	const int2 p0 = clamp(int2(floor(texelPos)), int2(0, 0), int2(511, 511));
	const int2 p1 = min(p0 + int2(1, 1), int2(511, 511));
	const float2 f = saturate(texelPos - float2(p0));

	const float e00 = EvaluateWeatherOcclusionTexel(texIdx, int2(p0.x, p0.y), topY, worldPos.y);
	const float e10 = EvaluateWeatherOcclusionTexel(texIdx, int2(p1.x, p0.y), topY, worldPos.y);
	const float e01 = EvaluateWeatherOcclusionTexel(texIdx, int2(p0.x, p1.y), topY, worldPos.y);
	const float e11 = EvaluateWeatherOcclusionTexel(texIdx, int2(p1.x, p1.y), topY, worldPos.y);
	const float exposed = lerp(lerp(e00, e10, f.x), lerp(e01, e11, f.x), f.y);

	// 64m 영역 외곽 8%(약 5m) 구간에서 노출(1.0)로 부드럽게 페이드해 하드 컷오프를 방지한다.
	const float edgeFade = smoothstep(0.0f, 0.08f, edgeDist);
	return lerp(1.0f, exposed, edgeFade);
#endif
}

#endif
