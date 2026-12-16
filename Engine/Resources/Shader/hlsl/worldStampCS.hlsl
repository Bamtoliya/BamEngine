// Phase E4: 범용 월드 스탬프 맵(World Stamp Map, DirectX12 Compute).
// 카메라 주변 64m x 64m (512x512, 0.125m/texel, R16G16_FLOAT) 월드 XZ 핑퐁 버퍼에
// 발자국·바퀴 자국·충격 크레이터 등의 눌림 깊이(R)와 외곽 융기(G)를 누적하고 서서히 메운다.

struct WorldStampParams
{
	float2 Origin;          // 이번 버퍼 최소 월드 XZ (m, 텍셀 배수)
	int2   Shift;           // 이번 원점 - 이전 원점 (텍셀)
	float  TexelSize;       // m (0.125)
	float  RefillFactor;    // exp(-dt * refillRate)
	uint   HistoryValid;    // 0이면 이전 상태 무시
	uint   StampCount;      // 최대 32
	float4 StampPosRadius[32]; // xyz: world position, w: radius
	float4 StampDepthRim[32];  // x: depth [0..1], y: rim [0..1]
};

ConstantBuffer<WorldStampParams> gStamp : register(b0, space3);
Texture2D<float4> gPreviousStamp : register(t0, space3);
[[vk::image_format("rg16f")]]
RWTexture2D<float2> gStampOutput : register(u2, space3);

[numthreads(16, 16, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
	uint width, height;
	gStampOutput.GetDimensions(width, height);
	if (dispatchId.x >= width || dispatchId.y >= height)
		return;

	const int2 size = int2(width, height);
	const int2 prevTexel = int2(dispatchId.xy) + gStamp.Shift;

	float depth = 0.0f;
	float rim = 0.0f;
	if (gStamp.HistoryValid != 0u && all(prevTexel >= 0) && all(prevTexel < size))
	{
		const float2 prev = gPreviousStamp.Load(int3(prevTexel, 0)).rg * gStamp.RefillFactor;
		depth = prev.r >= 0.002f ? prev.r : 0.0f;
		rim = prev.g >= 0.002f ? prev.g : 0.0f;
	}

	const float2 worldXZ = gStamp.Origin + (float2(dispatchId.xy) + 0.5f) * gStamp.TexelSize;
	const uint count = min(gStamp.StampCount, 32u);

	[loop]
	for (uint i = 0u; i < count; ++i)
	{
		const float4 pr = gStamp.StampPosRadius[i];
		const float radius = max(pr.w, 0.01f);
		const float outerRadius = radius * 1.45f;
		const float2 delta = worldXZ - pr.xz;
		const float distSq = dot(delta, delta);
		if (distSq >= outerRadius * outerRadius)
			continue;

		const float dist = sqrt(distSq);
		const float stampDepth = saturate(gStamp.StampDepthRim[i].x);
		const float stampRim = saturate(gStamp.StampDepthRim[i].y);

		// 중심부 눌림(depth): 반경 45%까지 평탄, 반경 100%에서 0으로 감쇠
		const float d = (1.0f - smoothstep(radius * 0.45f, radius, dist)) * stampDepth;
		// 외곽 융기(rim): 반경 108% 부근에서 띠 형태로 솟아오름
		const float rimDist = abs(dist - radius * 1.08f) / max(radius * 0.37f, 0.01f);
		const float r = (1.0f - smoothstep(0.0f, 1.0f, rimDist)) * stampRim * stampDepth;

		depth = max(depth, d);
		rim = max(rim, r);
	}

	// 깊게 눌린 내부 영역에서는 외곽 융기를 억제해 자국 경계를 깔끔하게 유지한다.
	rim *= saturate(1.0f - depth * 1.5f);

	gStampOutput[dispatchId.xy] = float2(saturate(depth), saturate(rim));
}
