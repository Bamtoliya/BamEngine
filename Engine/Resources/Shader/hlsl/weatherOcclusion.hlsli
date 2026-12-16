#ifndef BAM_WEATHER_OCCLUSION_HLSLI
#define BAM_WEATHER_OCCLUSION_HLSLI

#include "common.hlsli"

// Phase W3: 탑다운 날씨 차폐 깊이 맵(64m x 64m, 512x512 D32_FLOAT) Bindless 샘플러.
// 지붕·처마·다리 아래에서는 0(차폐), 하늘이 열린 곳에서는 1(노출)을 반환한다.

Texture2D<float4> g_WeatherBindlessTextures[] : register(t0, space4);
SamplerState g_WeatherBindlessSampler : register(s0, space4);

float SampleWeatherOcclusion(float3 worldPos)
{
	const float4 bounds = commonData.WeatherOcclusionBounds;
	const uint texIdx = commonData.WeatherOcclusionTextureIndex;
	[branch] if (bounds.w <= 0.0f || texIdx == 0xFFFFFFFFu)
		return 1.0f;

	const float2 uv = float2(
		(worldPos.x - bounds.x) * bounds.w + 0.5f,
		-(worldPos.z - bounds.y) * bounds.w + 0.5f);
	if (any(uv <= 0.004f) || any(uv >= 0.996f))
		return 1.0f;

	const float topY = bounds.z;
	const float texel = 1.5f / 512.0f;
	static const float2 offsets[4] = {
		float2(-texel, -texel), float2(texel, -texel),
		float2(-texel,  texel), float2(texel,  texel)
	};

	float exposed = 0.0f;
	[unroll] for (uint i = 0u; i < 4u; ++i)
	{
		const float d = g_WeatherBindlessTextures[NonUniformResourceIndex(texIdx)].SampleLevel(
			g_WeatherBindlessSampler, uv + offsets[i], 0.0f).r;
		const float occluderY = topY - (0.1f + d * 119.9f);
		exposed += (d >= 0.9995f || worldPos.y >= occluderY - 0.25f) ? 0.25f : 0.0f;
	}
	return exposed;
}

#endif
