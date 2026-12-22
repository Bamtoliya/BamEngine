// 앰비언트 오클루전 공간 필터와 시간 누적 (DirectX12 Compute)
// 같은 면의 5x5 이웃으로 이번 프레임 값을 고르게 만들고, 이전 결과를 이웃 범위로 잘라 섞는다.
// 출력: r 가시성(lightingPS가 t13으로 읽음), g 카메라 거리, b 누적 횟수.
// 물체별 모션 벡터가 없어 움직이는 물체의 이력은 이웃 범위로만 제한한다.
#include "ambientOcclusion.hlsli"

Texture2D<float> gRawOcclusion : register(t14, space3);
Texture2D<float4> gHistory : register(t15, space3);
Texture2D<float2> gMotion : register(t19, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutput : register(u2, space3);

static const int FILTER_RADIUS = 2;
static const float AO_NO_MOTION = 100.0f;

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
	uint width, height;
	gOutput.GetDimensions(width, height);
	if (dispatchId.x >= width || dispatchId.y >= height)
		return;

	const int3 pixel = int3(dispatchId.xy, 0);
	float3 normal, position;
	if (!ReceivesAmbientOcclusion(pixel, normal, position))
	{
		gOutput[dispatchId.xy] = float4(1.0f, 0.0f, 0.0f, 1.0f);
		return;
	}

	const bool isFoliage = IsFoliageAmbientOcclusionPixel(pixel);
	const float cameraDistance = distance(position, gAOParams.CameraPosition);
	// 같은 면으로 볼 평면 거리. 식생은 잎 군집 단위 공간 스무딩을 위해 허용 범위를 넓힌다.
	const float planeTolerance = isFoliage ? (0.25f + 0.04f * cameraDistance) : (0.02f + 0.01f * cameraDistance);
	const float normalPower = isFoliage ? 2.0f : 8.0f;

	// 1. 공간 필터와 이웃 통계
	float weightSum = 0.0f;
	float moment1 = 0.0f;
	float moment2 = 0.0f;
	[unroll]
	for (int y = -FILTER_RADIUS; y <= FILTER_RADIUS; ++y)
	{
		[unroll]
		for (int x = -FILTER_RADIUS; x <= FILTER_RADIUS; ++x)
		{
			const int2 neighbor = int2(dispatchId.xy) + int2(x, y);
			if (neighbor.x < 0 || neighbor.y < 0 || neighbor.x >= (int)width || neighbor.y >= (int)height)
				continue;
			float3 neighborNormal, neighborPosition;
			if (!ReceivesAmbientOcclusion(int3(neighbor, 0), neighborNormal, neighborPosition))
				continue;

			const float planeDistance = abs(dot(normal, neighborPosition - position));
			float weight = saturate(1.0f - planeDistance / planeTolerance);
			weight *= pow(saturate(dot(normal, neighborNormal)), normalPower);
			if (weight <= 0.0f)
				continue;
			const float value = gRawOcclusion.Load(int3(neighbor, 0));
			weightSum += weight;
			moment1 += value * weight;
			moment2 += value * value * weight;
		}
	}
	// 중심 픽셀은 항상 가중치 1로 들어가 weightSum이 0이 되지 않는다.
	const float mean = moment1 / max(weightSum, 0.0001f);
	const float deviation = sqrt(max(moment2 / max(weightSum, 0.0001f) - mean * mean, 0.0f));

	// 2. 이전 화면에서 같은 면 찾기 (표면 모션 벡터 우선 + 2x2 쌍선형 깊이·법선 가중 재투영).
	float history = mean;
	float count = 0.0f;
	if (gAOParams.HistoryValid != 0u)
	{
		float2 previousUV = float2(-1.0f, -1.0f);
		bool surfaceMoved = false;
		if (gAOParams.HasMotionVector != 0u)
		{
			const float2 motion = gMotion.Load(pixel).xy;
			if (all(abs(motion) < AO_NO_MOTION * 0.5f))
			{
				previousUV = (float2(dispatchId.xy) + 0.5f) / float2(width, height) + motion;
				surfaceMoved = true;
			}
		}
		if (!surfaceMoved)
		{
			const float4 previousClip = mul(gAOParams.PrevViewProjection, float4(position, 1.0f));
			if (previousClip.w > 0.0001f)
				previousUV = previousClip.xy / previousClip.w * float2(0.5f, -0.5f) + 0.5f + gAOParams.PrevJitterUV;
		}
		if (all(previousUV >= 0.0f) && all(previousUV < 1.0f))
		{
			const float2 texelPos = previousUV * float2(width, height) - 0.5f;
			const int2 baseCoord = int2(floor(texelPos));
			const float2 f = frac(texelPos);
			const float expectedDistance = distance(position, gAOParams.PrevCameraPosition);
			const float depthTol = (isFoliage || surfaceMoved)
				? (0.35f + 0.10f * expectedDistance)
				: (0.08f + 0.05f * expectedDistance);
			const float normalDotMin = isFoliage ? 0.35f : 0.75f;

			float histSum = 0.0f;
			float countSum = 0.0f;
			float wSum = 0.0f;
			[unroll]
			for (int dy = 0; dy <= 1; ++dy)
			{
				[unroll]
				for (int dx = 0; dx <= 1; ++dx)
				{
					const int2 c = clamp(baseCoord + int2(dx, dy), int2(0, 0), int2((int)width - 1, (int)height - 1));
					const float4 prev = gHistory.Load(int3(c, 0));
					if (prev.b <= 0.0f || abs(prev.g - expectedDistance) >= depthTol)
						continue;
					if (dot(normal, UnpackOctNormal10(prev.a)) <= normalDotMin)
						continue;
					const float bw = (dx == 0 ? (1.0f - f.x) : f.x) * (dy == 0 ? (1.0f - f.y) : f.y);
					histSum += prev.r * bw;
					countSum += prev.b * bw;
					wSum += bw;
				}
			}
			if (wSum > 1e-4f)
			{
				history = histSum / wSum;
				count = countSum / wSum;
			}
		}
	}

	// 3. 이력을 이웃 범위로 부드럽게 제한해 카메라 이동 시 저샘플 AO 노이즈가 들끓는 현상을 줄인다.
	const float margin = 2.25f * deviation + 0.06f;
	history = lerp(history, clamp(history, mean - margin, mean + margin), 0.35f);
	count = min(count + 1.0f, max(gAOParams.MaxHistory, 1.0f));
	const float result = saturate(lerp(history, mean, 1.0f / count));
	gOutput[dispatchId.xy] = float4(result, cameraDistance, count, PackOctNormal10(normal));
}
