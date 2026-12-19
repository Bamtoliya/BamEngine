#ifndef BAM_WORLD_STAMP_HLSLI
#define BAM_WORLD_STAMP_HLSLI

#include "common.hlsli"
#include "bindlessSpace4.hlsli"

// Phase E4: 범용 월드 스탬프 맵(64m x 64m, 512x512 R16G16_FLOAT) 샘플러.
// 반환값 float4(depth, rim, gradX, gradZ):
//   depth : 눌림 깊이 [0..1]
//   rim   : 외곽 융기 강도 [0..1]
//   gradX : 높이 변화율 dH/dX (rim * 0.35 - depth 기반)
//   gradZ : 높이 변화율 dH/dZ
float4 SampleWorldStamp(float3 worldPos)
{
#ifdef _WEBGPU_
	return float4(0.0f, 0.0f, 0.0f, 0.0f);
#else
	const float4 bounds = commonData.WorldStampBounds;
	const uint texIdx = commonData.WorldStampTextureIndex;
	[branch] if (bounds.z <= 0.0f || texIdx == 0xFFFFFFFFu)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	const float2 uv = (worldPos.xz - bounds.xy) * bounds.z;
	if (any(uv <= 0.002f) || any(uv >= 0.998f))
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	const float2 center = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].SampleLevel(
		g_BindlessLinearSampler, uv, 0.0f).rg;

	const float texelUV = 1.0f / 512.0f;
	const float2 px = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].SampleLevel(
		g_BindlessLinearSampler, uv + float2(texelUV, 0.0f), 0.0f).rg;
	const float2 nx = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].SampleLevel(
		g_BindlessLinearSampler, uv - float2(texelUV, 0.0f), 0.0f).rg;
	const float2 pz = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].SampleLevel(
		g_BindlessLinearSampler, uv + float2(0.0f, texelUV), 0.0f).rg;
	const float2 nz = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].SampleLevel(
		g_BindlessLinearSampler, uv - float2(0.0f, texelUV), 0.0f).rg;

	const float invTwoTexels = 1.0f / max(2.0f * bounds.w, 0.01f);
	const float hPx = px.y * 0.35f - px.x;
	const float hNx = nx.y * 0.35f - nx.x;
	const float hPz = pz.y * 0.35f - pz.x;
	const float hNz = nz.y * 0.35f - nz.x;
	const float gradX = (hPx - hNx) * invTwoTexels;
	const float gradZ = (hPz - hNz) * invTwoTexels;

	return float4(center.x, center.y, gradX, gradZ);
#endif
}

float3 SampleWorldStampNormal(float3 worldPos)
{
	const float4 s = SampleWorldStamp(worldPos);
	return normalize(float3(-s.z * 2.5f, 1.0f, -s.w * 2.5f));
}

#endif
