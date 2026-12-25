// 불투명 전용 HDR 색과 반투명/파티클/수면 합성 후 HDR 색의 차이를 비교해
// TAA·AMD FSR 공용 R8_UNORM Reactive Mask를 생성한다 (Compute, DirectX12).

Texture2D gOpaqueColor : register(t0, space3);
Texture2D gFinalColor : register(t1, space3);
[[vk::image_format("r8")]]
RWTexture2D<unorm float> gReactiveRW : register(u2, space3);

float3 CompressHdr(float3 color)
{
	color = clamp(color, 0.0f, 65000.0f);
	return color / (1.0f + max(color.r, max(color.g, color.b)));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
	uint width = 0u, height = 0u;
	gReactiveRW.GetDimensions(width, height);
	if (dispatchId.x >= width || dispatchId.y >= height)
		return;

	const int3 coord = int3(dispatchId.xy, 0);
	const float3 opaqueComp = CompressHdr(gOpaqueColor.Load(coord).rgb);
	const float3 finalComp = CompressHdr(gFinalColor.Load(coord).rgb);
	const float3 diff = abs(finalComp - opaqueComp);
	const float maxDiff = max(diff.r, max(diff.g, diff.b));

	// 미세 부동소수점/정밀도 노이즈(0.025 이하)는 무시하고 반투명·폭포 수막·파티클·수면 덮임 영역은 신속히 반응시킨다.
	gReactiveRW[dispatchId.xy] = saturate((maxDiff - 0.025f) * 4.5f);
}
