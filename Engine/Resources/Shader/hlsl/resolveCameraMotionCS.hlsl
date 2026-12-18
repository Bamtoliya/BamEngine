// 정적 픽셀 카메라 모션 채우기 (Compute, DirectX12).
// _MotionVectors 타깃의 NO_MOTION(100.0) 픽셀만 카메라 재투영 모션으로 채워
// AMD FSR이 정적 배경을 매 프레임 화면 밖으로 이동한 것으로 오판해 떨리는 문제를 방지한다.

struct ResolveCameraMotionParams
{
	float4x4 ViewProjection;
	float4x4 PreviousViewProjection;
	float4x4 InvViewProjection;
	float3   CameraPosition;
	uint     HasHistory;
};

ConstantBuffer<ResolveCameraMotionParams> gParams : register(b0, space3);
Texture2D gDiffuse : register(t0, space3);
Texture2D<float> gDepth : register(t1, space3);
[[vk::image_format("rg16f")]]
RWTexture2D<float2> gMotionRW : register(u2, space3);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
	uint width = 0u, height = 0u;
	gMotionRW.GetDimensions(width, height);
	if (dispatchId.x >= width || dispatchId.y >= height)
		return;

	const float2 existing = gMotionRW[dispatchId.xy];
	// 움직인 오브젝트·반투명 패스가 기록한 유효 모션 벡터는 유지한다.
	if (abs(existing.x) < 50.0f)
		return;

	if (gParams.HasHistory == 0u)
	{
		gMotionRW[dispatchId.xy] = float2(0.0f, 0.0f);
		return;
	}

	const int3 coord = int3(dispatchId.xy, 0);
	const float4 diffuse = gDiffuse.Load(coord);
	const float2 uv = (float2(dispatchId.xy) + 0.5f) / float2(max(width, 1u), max(height, 1u));
	const float ndcDepth = gDepth.Load(coord);
	float3 position;
	if (diffuse.a > 0.0f && ndcDepth < 0.99999f)
	{
		const float4 world = mul(gParams.InvViewProjection, float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), ndcDepth, 1.0f));
		position = world.xyz / max(abs(world.w), 1e-6f);
	}
	else
	{
		const float4 world = mul(gParams.InvViewProjection, float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 1.0f, 1.0f));
		position = gParams.CameraPosition + normalize(world.xyz / world.w - gParams.CameraPosition) * 1000000.0f;
	}

	const float4 current = mul(gParams.ViewProjection, float4(position, 1.0f));
	const float4 previous = mul(gParams.PreviousViewProjection, float4(position, 1.0f));
	float2 motion = float2(0.0f, 0.0f);
	if (current.w > 0.0f && previous.w > 0.0f)
	{
		const float2 curNdc = current.xy / current.w;
		const float2 prevNdc = previous.xy / previous.w;
		motion = (prevNdc - curNdc) * float2(0.5f, -0.5f);
	}
	gMotionRW[dispatchId.xy] = motion;
}
