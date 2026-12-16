// Phase 3-B: 식생 지속 자국 맵(Foliage Trail Map, DirectX12 Compute).
// 카메라 주변 64m x 64m (256x256, 0.25m/texel) 월드 XZ 핑퐁 버퍼에
// FoliageInteractorComponent가 지나간 눕힘 방향(RG)과 강도(B)를 기록하고 수 초간 서서히 감쇠한다.

struct FoliageTrailParams
{
	float2 Origin;          // 이번 버퍼 최소 월드 XZ (m, 텍셀 배수)
	int2   Shift;           // 이번 원점 - 이전 원점 (텍셀)
	float  TexelSize;       // m (0.25)
	float  Decay;           // exp(-dt / recoverySeconds)
	uint   HistoryValid;    // 0이면 이전 상태 무시
	uint   InteractorCount; // 최대 8
	float4 Interactors[8];  // xyz: world position, w: radius
	float4 InteractorStrengths[2]; // 각 인터랙터별 눌림 강도 [0..1]
};

ConstantBuffer<FoliageTrailParams> gTrail : register(b0, space3);
Texture2D<float4> gPreviousTrail : register(t0, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gTrailOutput : register(u2, space3);

[numthreads(16, 16, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
	uint width, height;
	gTrailOutput.GetDimensions(width, height);
	if (dispatchId.x >= width || dispatchId.y >= height)
		return;

	const int2 size = int2(width, height);
	const int2 prevTexel = int2(dispatchId.xy) + gTrail.Shift;

	float2 dir = float2(0.0f, 0.0f);
	float strength = 0.0f;
	float trailY = 0.0f;
	if (gTrail.HistoryValid != 0u && all(prevTexel >= 0) && all(prevTexel < size))
	{
		const float4 prev = gPreviousTrail.Load(int3(prevTexel, 0));
		strength = prev.b * gTrail.Decay;
		if (strength >= 0.005f)
		{
			dir = prev.rg;
			trailY = prev.a;
		}
		else
		{
			strength = 0.0f;
		}
	}

	const float2 worldXZ = gTrail.Origin + (float2(dispatchId.xy) + 0.5f) * gTrail.TexelSize;
	const uint count = min(gTrail.InteractorCount, 8u);
	float2 pushSum = float2(0.0f, 0.0f);
	float inflSum = 0.0f;
	float maxInfl = 0.0f;
	float newY = 0.0f;
	bool hasNewY = false;

	[loop]
	for (uint i = 0u; i < count; ++i)
	{
		const float4 interactor = gTrail.Interactors[i];
		const float radius = max(interactor.w, 0.01f);
		const float2 delta = worldXZ - interactor.xz;
		const float distSq = dot(delta, delta);
		if (distSq >= radius * radius)
			continue;

		// 제자리 점프·상공 통과 보호: 기존 바닥 자국이 살아있으면 그보다 0.5m 이상 높은 공중 인터랙터는 덮어쓰지 않는다.
		if (strength > 0.05f && interactor.y > trailY + 0.5f)
			continue;

		const float dist = sqrt(distSq);
		const float interactorStrength = saturate(gTrail.InteractorStrengths[i >> 2u][i & 3u]);
		// 중심부(반경 35%)는 최대 눌림을 유지하고 외곽에서 부드럽게 감쇠해 자국 폭이 또렷하게 남도록 한다.
		const float infl = (1.0f - smoothstep(radius * 0.35f, radius, dist)) * interactorStrength;
		if (infl <= 1e-4f)
			continue;

		const float2 push = distSq > 1e-4f ? (delta * rsqrt(distSq)) : float2(0.0f, 1.0f);
		pushSum += push * infl;
		inflSum += infl;
		maxInfl = max(maxInfl, infl);
		if (!hasNewY || interactor.y < newY)
		{
			newY = interactor.y;
			hasNewY = true;
		}
	}

	if (inflSum > 1e-4f)
	{
		const float pushLenSq = dot(pushSum, pushSum);
		const float2 newDir = pushLenSq > 1e-5f ? (pushSum * rsqrt(pushLenSq)) : float2(0.0f, 1.0f);
		const float newStrength = saturate(maxInfl);
		if (newStrength >= strength || (hasNewY && newY < trailY - 0.5f))
		{
			const float blend = saturate(newStrength / max(strength + newStrength, 1e-4f) + 0.35f);
			const float2 mixed = lerp(dir, newDir, strength > 0.005f ? blend : 1.0f);
			const float mLenSq = dot(mixed, mixed);
			dir = mLenSq > 1e-5f ? (mixed * rsqrt(mLenSq)) : newDir;
			strength = newStrength;
			if (hasNewY)
				trailY = newY;
		}
		else
		{
			const float2 mixed = lerp(dir, newDir, 0.25f * newStrength);
			const float mLenSq = dot(mixed, mixed);
			dir = mLenSq > 1e-5f ? (mixed * rsqrt(mLenSq)) : dir;
		}
	}

	gTrailOutput[dispatchId.xy] = float4(dir, strength, trailY);
}
