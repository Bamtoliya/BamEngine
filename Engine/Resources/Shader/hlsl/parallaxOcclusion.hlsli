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

#endif
