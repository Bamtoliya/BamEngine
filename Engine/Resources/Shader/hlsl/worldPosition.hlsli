#ifndef BAM_WORLD_POSITION_HLSLI
#define BAM_WORLD_POSITION_HLSLI

#include "common.hlsli"

// P5-4: G-Buffer Depth(D32_FLOAT, Standard-Z 0=Near..1=Far) 기반 월드/뷰 위치 재구성 공용 헬퍼.
// 화면 UV([0,1]^2, +Y 하향)와 NDC 깊이 z([0,1])로부터 월드 좌표를 복원한다.
float3 ReconstructWorldPosition(float2 screenUV, float ndcDepth, float4x4 invViewProj)
{
	const float2 ndcXY = float2(screenUV.x * 2.0f - 1.0f, 1.0f - screenUV.y * 2.0f);
	const float4 worldH = mul(invViewProj, float4(ndcXY, ndcDepth, 1.0f));
	return worldH.xyz / max(abs(worldH.w), 1e-6f) * (worldH.w < 0.0f ? -1.0f : 1.0f);
}

float3 ReconstructWorldPosition(float2 screenUV, float ndcDepth)
{
	return ReconstructWorldPosition(screenUV, ndcDepth, commonData.InvViewProjection);
}

float3 ReconstructViewPosition(float2 screenUV, float ndcDepth, float4x4 invProj)
{
	const float2 ndcXY = float2(screenUV.x * 2.0f - 1.0f, 1.0f - screenUV.y * 2.0f);
	const float4 viewH = mul(invProj, float4(ndcXY, ndcDepth, 1.0f));
	return viewH.xyz / max(abs(viewH.w), 1e-6f) * (viewH.w < 0.0f ? -1.0f : 1.0f);
}

float3 ReconstructViewPosition(float2 screenUV, float ndcDepth)
{
	return ReconstructViewPosition(screenUV, ndcDepth, commonData.InvProjection);
}

float3 ReconstructWorldPositionFromPixel(int2 pixelCoord, float2 invScreenSize, float ndcDepth)
{
	const float2 uv = (float2(pixelCoord) + 0.5f) * invScreenSize;
	return ReconstructWorldPosition(uv, ndcDepth, commonData.InvViewProjection);
}

#endif
