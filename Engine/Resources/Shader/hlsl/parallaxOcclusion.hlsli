#ifndef BAM_PARALLAX_OCCLUSION_HLSLI
#define BAM_PARALLAX_OCCLUSION_HLSLI

// White is the original surface. Black is the bottom of the relief.
float2 TraceParallaxUV(Texture2D heightMap, SamplerState heightSampler, float2 uv,
	float2 uvDx, float2 uvDy, float3 viewTangent, float depthScale)
{
	const float facing = viewTangent.z;
	const float scale = clamp(depthScale, 0.0f, 0.10f) * smoothstep(0.15f, 0.35f, facing);
	if (scale <= 0.0f)
		return uv;

	const int stepCount = (int)lerp(24.0f, 8.0f, saturate(facing));
	const float layerStep = rcp((float)stepCount);
	const float2 uvStep = (viewTangent.xy / max(facing, 0.15f)) * (scale * layerStep);
	float2 currentUv = uv;
	float gap = 1.0f - heightMap.SampleGrad(heightSampler, uv, uvDx, uvDy).r;
	if (gap <= 0.0f)
		return uv;

	[loop]
	for (int step = 1; step <= stepCount; ++step)
	{
		const float previousGap = gap;
		currentUv -= uvStep;
		gap = 1.0f - heightMap.SampleGrad(heightSampler, currentUv, uvDx, uvDy).r - step * layerStep;
		if (gap <= 0.0f)
			return lerp(currentUv + uvStep, currentUv, saturate(previousGap / max(previousGap - gap, 1e-6f)));
	}
	return currentUv;
}

// 셰이더 그래프 ParallaxUV 노드용. 탄젠트 공간 시선을 정점 입력으로 만들고, 높이 텍스처가 없거나 탄젠트가 없으면 uv를 그대로 둔다.
float2 GraphParallaxUV(bool heightBound, Texture2D heightMap, SamplerState heightSampler, float2 uv, float depthScale,
	float3 worldPos, float3 normal, float3 tangent, float3 cameraPos)
{
	// 화면 미분은 분기 밖에서 구한다(분기 안 미분은 이웃 픽셀 값이 정의되지 않는다).
	const float2 uvDx = ddx(uv);
	const float2 uvDy = ddy(uv);
	if (!heightBound || depthScale <= 0.0f)
		return uv;
	const float3 N = normalize(normal);
	const float3 orthoTangent = tangent - dot(tangent, N) * N;
	const float3 viewOffset = cameraPos - worldPos;
	if (dot(orthoTangent, orthoTangent) <= 1e-6f || dot(viewOffset, viewOffset) <= 1e-6f)
		return uv;
	const float3 T = normalize(orthoTangent);
	const float3 V = normalize(viewOffset);
	const float3 viewTangent = float3(dot(V, T), dot(V, cross(N, T)), dot(V, N));
	return TraceParallaxUV(heightMap, heightSampler, uv, uvDx, uvDy, viewTangent, depthScale);
}

#endif
