// 시간 누적 안티앨리어싱. 프레임마다 조금씩 다른 위치에서 그린 화면을 이전 결과와 섞는다.
// 이전 결과는 이번 프레임 주변 픽셀의 범위로 잘라 잔상을 막는다.

// DeferredScenePostProcess.cpp의 TemporalAAParams (b1, space3)
struct TemporalAAParams
{
	float4x4 ViewProjection;         // 지터를 뺀 행렬
	float4x4 PreviousViewProjection;
	float4x4 InvViewProjection;      // 이번 G-Buffer의 지터가 포함된 역행렬
	float3 CameraPosition;
	uint HasHistory;
	float2 JitterPixels;             // 이번 프레임이 옮겨진 거리(y는 아래 방향)
	float StillBlend;                // 멈춘 픽셀에 섞는 이번 프레임의 비율
	float MovingBlend;
	float Sharpness;                 // CAS 샤프닝 강도 (0=꺼짐, 0~1). History에는 미적용
	float3 _Pad0;
};
ConstantBuffer<TemporalAAParams> gParams : register(b1, space3);

Texture2D gDiffuse : register(t0, space3);
Texture2D gColor : register(t1, space3);     // 이번 프레임의 HDR 장면
Texture2D gHistory : register(t2, space3);   // RGB는 압축한 색, A는 선형 뷰 깊이(하늘은 0)
Texture2D gMotion : register(t3, space3);    // 움직인 물체의 UV 이동량
Texture2D<float> gDepth : register(t4, space3);
Texture2D<float> gReactive : register(t5, space3); // 반투명·파티클·수면 반응도(R8_UNORM)
SamplerState gSampler : register(s0, space3);

// 모션 벡터 타깃의 지우기 값. 움직인 물체가 없는 픽셀이다.
static const float NO_MOTION = 100.0f;

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

struct PS_OUTPUT
{
	float4 Color : SV_TARGET0;
	float4 History : SV_TARGET1;
};

// 아주 밝은 픽셀 하나가 결과를 흔들지 않도록 0~1로 눌러서 섞는다. NaN은 0이 된다.
float3 Compress(float3 color)
{
	color = clamp(color, 0.0f, 65000.0f);
	return color / (1.0f + max(color.r, max(color.g, color.b)));
}

float3 Expand(float3 color)
{
	return color / max(1.0f - max(color.r, max(color.g, color.b)), 0.00002f);
}

float3 ToYCoCg(float3 c)
{
	return float3(dot(c, float3(0.25f, 0.5f, 0.25f)), dot(c, float3(0.5f, 0.0f, -0.5f)), dot(c, float3(-0.25f, 0.5f, -0.25f)));
}

float3 FromYCoCg(float3 c)
{
	return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

float2 ClipToUV(float4 clip)
{
	return clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
}

// 원근 투영의 clip.w는 양의 뷰 깊이다. 물체 모션이 있어도 다음 프레임이 읽을 깊이는 항상 계산한다.
bool FindMotion(int2 pixel, float2 sampleUV, float depth, bool hasSurface,
	out float2 motion, out float currentDepth, out float expectedDepth)
{
	motion = gMotion.Load(int3(pixel, 0)).xy;
	const float2 ndc = sampleUV * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
	const float4 world = mul(gParams.InvViewProjection, float4(ndc, hasSurface ? depth : 1.0f, 1.0f));
	float3 position = world.xyz / max(world.w, 1e-7f);
	if (!hasSurface)
	{
		position = gParams.CameraPosition + normalize(position - gParams.CameraPosition) * 1000000.0f;
	}
	const float4 current = mul(gParams.ViewProjection, float4(position, 1.0f));
	const float4 previous = mul(gParams.PreviousViewProjection, float4(position, 1.0f));
	currentDepth = hasSurface ? clamp(current.w, 0.0f, 65000.0f) : 0.0f;
	expectedDepth = hasSurface ? clamp(previous.w, 0.0f, 65000.0f) : 0.0f;
	if (all(abs(motion) < NO_MOTION * 0.5f))
		return true;

	motion = float2(0.0f, 0.0f);
	if (current.w <= 0.0f || previous.w <= 0.0f)
		return false;
	motion = ClipToUV(previous) - ClipToUV(current);
	return true;
}

// 선형 표본 5개로 근사한 Catmull-Rom. 선형 보간만 되풀이하면 화면이 계속 흐려진다.
float3 SampleHistory(float2 uv, float2 size)
{
	const float2 position = uv * size;
	const float2 center = floor(position - 0.5f) + 0.5f;
	const float2 f = position - center;
	const float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
	const float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
	const float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
	const float2 w3 = f * f * (-0.5f + 0.5f * f);
	const float2 w12 = w1 + w2;
	const float2 uv0 = (center - 1.0f) / size;
	const float2 uv3 = (center + 2.0f) / size;
	const float2 uv12 = (center + w2 / w12) / size;

	float4 sum = float4(gHistory.SampleLevel(gSampler, float2(uv12.x, uv0.y), 0.0f).rgb, 1.0f) * w12.x * w0.y;
	sum += float4(gHistory.SampleLevel(gSampler, float2(uv0.x, uv12.y), 0.0f).rgb, 1.0f) * w0.x * w12.y;
	sum += float4(gHistory.SampleLevel(gSampler, float2(uv12.x, uv12.y), 0.0f).rgb, 1.0f) * w12.x * w12.y;
	sum += float4(gHistory.SampleLevel(gSampler, float2(uv3.x, uv12.y), 0.0f).rgb, 1.0f) * w3.x * w12.y;
	sum += float4(gHistory.SampleLevel(gSampler, float2(uv12.x, uv3.y), 0.0f).rgb, 1.0f) * w12.x * w3.y;
	return max(sum.rgb / sum.a, 0.0f);
}

PS_OUTPUT main(PS_INPUT input)
{
	uint2 renderSize, displaySize;
	gColor.GetDimensions(renderSize.x, renderSize.y);
	gHistory.GetDimensions(displaySize.x, displaySize.y);
	const int2 outPixel = int2(input.Position.xy);
	const float2 uv = (float2(outPixel) + 0.5f) / float2(max(displaySize, uint2(1u, 1u)));
	const float2 renderPos = uv * float2(renderSize);
	const int2 basePixel = clamp(int2(floor(renderPos)), int2(0, 0), int2(renderSize) - 1);
	const float4 center = gColor.Load(int3(basePixel, 0));

	// 1. 내부 렌더 해상도 3x3 이웃 범위와, 출력 픽셀 위치 기준 지터 보정 샘플 재구성(NativeTSR 업스케일링 지원)
	float3 mean = float3(0.0f, 0.0f, 0.0f);
	float3 squared = float3(0.0f, 0.0f, 0.0f);
	float3 minimum = float3(1e6f, 1e6f, 1e6f);
	float3 maximum = float3(-1e6f, -1e6f, -1e6f);
	float3 filtered = float3(0.0f, 0.0f, 0.0f);
	float filteredWeight = 0.0f;
	// 움직이는 물체의 가장자리도 물체와 함께 움직이도록 가장 가까운 면의 이동량을 쓴다.
	int2 nearestPixel = basePixel;
	float nearestDepth = 1.0f;
	bool hasSurface = false;
	for (int y = -1; y <= 1; ++y)
	{
		for (int x = -1; x <= 1; ++x)
		{
			const int2 tap = clamp(basePixel + int2(x, y), int2(0, 0), int2(renderSize) - 1);
			const float3 value = ToYCoCg(Compress(gColor.Load(int3(tap, 0)).rgb));
			mean += value;
			squared += value * value;
			minimum = min(minimum, value);
			maximum = max(maximum, value);

			const float2 offset = (float2(tap) + 0.5f) - renderPos - gParams.JitterPixels;
			const float weight = exp(-2.29f * dot(offset, offset));
			filtered += value * weight;
			filteredWeight += weight;

			if (gDiffuse.Load(int3(tap, 0)).a >= 0.01f)
			{
				const float tapDepth = gDepth.Load(int3(tap, 0));
				if (tapDepth < nearestDepth)
				{
					nearestDepth = tapDepth;
					nearestPixel = tap;
					hasSurface = true;
				}
			}
		}
	}
	filtered /= max(filteredWeight, 1e-5f);
	mean /= 9.0f;
	const float3 deviation = sqrt(max(squared / 9.0f - mean * mean, 0.0f));

	// 2. 이전 결과 (출력 해상도 Catmull-Rom + 깊이 Disocclusion 리젝션 + Reactive Mask)
	float3 result = filtered;
	float motionSpeed = 0.0f;
	float2 motion;
	float currentDepth, expectedDepth;
	const float2 sampleUV = (float2(nearestPixel) + 0.5f) / float2(renderSize);
	const bool validMotion = FindMotion(nearestPixel, sampleUV, nearestDepth, hasSurface, motion, currentDepth, expectedDepth);
	if (gParams.HasHistory != 0u && validMotion)
	{
		const float2 previousUV = uv + motion;
		if (all(previousUV >= 0.0f) && all(previousUV <= 1.0f))
		{
			float3 history = ToYCoCg(SampleHistory(previousUV, float2(displaySize)));
			const float3 low = max(minimum, mean - deviation * 1.25f);
			const float3 high = min(maximum, mean + deviation * 1.25f);
			// 범위의 중심 쪽으로 당겨 자른다. 축마다 따로 자르면 없던 색이 생긴다.
			const float3 boxCenter = (low + high) * 0.5f;
			const float3 boxExtent = max((high - low) * 0.5f, 0.0001f);
			const float3 direction = history - boxCenter;
			const float3 units = abs(direction) / boxExtent;
			const float outside = max(units.x, max(units.y, units.z));
			if (outside > 1.0f)
				history = boxCenter + direction / outside;

			// 색과 달리 깊이는 보간하면 경계에 존재하지 않는 표면이 생긴다.
			const int2 prevPixel = min(int2(previousUV * float2(displaySize)), int2(displaySize) - 1);
			const float prevDepth = gHistory.Load(int3(prevPixel, 0)).a;
			float disocclusion = hasSurface != (prevDepth > 0.0f) ? 1.0f : 0.0f;
			if (hasSurface && prevDepth > 0.0f)
			{
				const float depthTol = 0.25f + 0.08f * min(expectedDepth, prevDepth);
				disocclusion = saturate((abs(expectedDepth - prevDepth) - depthTol) / depthTol);
			}

			motionSpeed = length(motion * float2(displaySize));
			const float reactive = gReactive.Load(int3(basePixel, 0));
			const float blendFactor = max(
				max(lerp(gParams.StillBlend, gParams.MovingBlend, saturate(motionSpeed / 8.0f)), disocclusion),
				reactive * 0.85f);
			result = lerp(history, filtered, blendFactor);
		}
	}

	const float3 compressed = clamp(FromYCoCg(result), 0.0f, 0.99998f);
	float3 displayCompressed = compressed;
	if (gParams.Sharpness > 0.001f)
	{
		// 휘도(Y) 채널만 대비 적응형 샤프닝하고 이웃 [minimum.x, maximum.x] 안에 엄격히 가둬 링잉(오버슈트)을 차단한다.
		// 프레임 드랍/고속 이동 시 모션 속도에 비례해 샤프닝을 감쇠한다.
		const float motionAtten = 1.0f - saturate(motionSpeed / 6.0f);
		const float lumaContrast = saturate(1.0f - (maximum.x - minimum.x) * 2.0f);
		const float lumaHighPass = result.x - mean.x;
		const float sharpenedY = clamp(
			result.x + lumaHighPass * (gParams.Sharpness * 0.65f) * lumaContrast * motionAtten,
			minimum.x, maximum.x);
		displayCompressed = clamp(FromYCoCg(float3(sharpenedY, result.y, result.z)), 0.0f, 0.99998f);
	}
	PS_OUTPUT output;
	output.Color = float4(Expand(displayCompressed), center.a);
	output.History = float4(compressed, currentDepth);
	return output;
}
