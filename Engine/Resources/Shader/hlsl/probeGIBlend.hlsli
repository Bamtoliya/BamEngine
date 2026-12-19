// 프로브 GI 아틀라스 섞기 (cs_6_5, DirectX12 전용). 포함하기 전에 PROBE_TEXELS와 PROBE_BLEND_DISTANCE를 정한다.
// 스레드 그룹 하나가 프로브 칸 하나를 맡는다. 안쪽 텍셀마다 광선 결과를 방향 가중치로 평균 내 이전 값과 섞고,
// 같은 그룹 안에서 테두리 텍셀을 채워 다른 Dispatch 없이 쌍선형 샘플이 이웃 칸으로 새지 않게 한다.
// - 조도(PROBE_BLEND_DISTANCE 0): rgb = 코사인 가중 평균 밝기. 뒷면에 닿은 광선은 뺀다. 크게 바뀐 텍셀은 이력 비율을 낮춘다.
// - 거리(PROBE_BLEND_DISTANCE 1): rg = 거리, 거리 제곱의 평균(체비쇼프 가시성 검사에 쓴다, 3단계).
#include "raytracing.hlsli"
#include "probeGI.hlsli"

[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gAtlas : register(u2, space3);
ConstantBuffer<ProbeGIUpdateParams> gParams : register(b1, space3);

groupshared float4 gTexels[PROBE_TEXELS * PROBE_TEXELS];

float4 BlendTexel(uint row, uint2 local, float4 previous)
{
	const float3 texelDirection = ProbeTexelDirection(local, PROBE_TEXELS);
	Texture2D<float4> rayData = gBindlessTextures[gParams.RayDataTexture];
	float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
	float totalWeight = 0.0f;
	for (uint rayIndex = 0u; rayIndex < gParams.RaysPerProbe; ++rayIndex)
	{
		const float weight = max(dot(texelDirection, ProbeRayDirection(rayIndex, gParams)), 0.0f);
		if (weight <= 0.0f)
			continue;
		// HLSL에서 sample은 보간 한정자라 이름으로 쓰지 않는다.
		const float4 rayResult = rayData.Load(int3(rayIndex, row, 0));
#if PROBE_BLEND_DISTANCE
		const float distanceWeight = pow(weight, gParams.DistanceExponent);
		// probeGITraceRTCS는 뒷면 적중 시 -0.2 * hitDistance로 기록하므로 5배를 곱해 원래 거리로 복원한다.
		const float rawDist = rayResult.a < 0.0f ? (-rayResult.a * 5.0f) : rayResult.a;
		const float rayDistance = min(rawDist, gParams.MaxProbeDistance);
		sum.rg += float2(rayDistance, rayDistance * rayDistance) * distanceWeight;
		totalWeight += distanceWeight;
#else
		if (rayResult.a < 0.0f)
			continue;
		sum.rgb += rayResult.rgb * weight;
		totalWeight += weight;
#endif
	}
	// 쓸 수 있는 광선이 없으면(모두 뒷면) 이전 값을 그대로 둔다.
	if (totalWeight <= 1e-7f)
		return previous;

	float4 result = sum / totalWeight;
	result.a = 1.0f;
	float hysteresis = (row < gParams.FreshCount || previous.a <= 0.0f) ? 0.0f : gParams.Hysteresis;
#if !PROBE_BLEND_DISTANCE
	// 조명이 크게 바뀐 텍셀만 이력 비율을 완만하게 낮춘다. 어두운 영역(얇은 벽 뒤 등)의 소수 광선 노이즈에 과민 반응하지 않도록 하한(0.5)과 감쇠 폭(최대 0.20)을 제한한다.
	const float3 change = abs(result.rgb - previous.rgb);
	const float maxChange = max(change.r, max(change.g, change.b));
	const float previousBrightness = max(previous.r, max(previous.g, previous.b));
	const float relativeChange = maxChange / max(previousBrightness, 0.5f);
	if (relativeChange > gParams.ChangeThreshold)
	{
		const float reduction = saturate((relativeChange - gParams.ChangeThreshold) / max(gParams.ChangeThreshold * 3.0f, 0.5f)) * 0.20f;
		hysteresis = max(hysteresis - reduction, 0.0f);
	}
	// 제곱근(감마) 공간에서 보간해 단일 프레임의 밝은 광선 스파이크가 어두운 프로브에 튀는 현상을 억제한다.
	const float3 blendedSqrt = lerp(sqrt(max(result.rgb, 0.0f)), sqrt(max(previous.rgb, 0.0f)), hysteresis);
	return float4(blendedSqrt * blendedSqrt, 1.0f);
#else
	return lerp(result, previous, hysteresis);
#endif
}

[numthreads(PROBE_TEXELS, PROBE_TEXELS, 1)]
void main(uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID, uint groupIndex : SV_GroupIndex)
{
	// 비울 때는 행이 곧 프로브 번호다.
	const uint row = groupId.x;
	const uint probeIndex = gParams.ClearAll != 0u ? row : (gParams.FirstProbe + row) % gParams.ProbeCount;
	const uint2 origin = ProbeTileOrigin(probeIndex, gParams.GridCounts, PROBE_TEXELS);
	const uint2 local = groupThreadId.xy + 1u;

	float4 value = float4(0.0f, 0.0f, 0.0f, 0.0f);
	if (gParams.ClearAll == 0u)
		value = BlendTexel(row, local, gAtlas[origin + local]);
	gAtlas[origin + local] = value;
	gTexels[groupThreadId.y * PROBE_TEXELS + groupThreadId.x] = value;

	GroupMemoryBarrierWithGroupSync();

	if (groupIndex < 4u * PROBE_TEXELS + 4u)
	{
		const uint2 border = ProbeBorderTexel(groupIndex, PROBE_TEXELS);
		const uint2 source = ProbeBorderSource(border, PROBE_TEXELS) - 1u;
		gAtlas[origin + border] = gTexels[source.y * PROBE_TEXELS + source.x];
	}
}
