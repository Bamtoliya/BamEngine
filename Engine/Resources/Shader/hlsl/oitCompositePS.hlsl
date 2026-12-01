// 순서 무관 투명(가중 평균) 합성. 누적 타깃의 rgb = Σ(색 × 알파), a = Σ알파 이다.
// 평균 색 = rgb / a, 덮는 정도는 a에서 구한다. 알파 합이 knee 이하(층이 하나일 때 포함)면 그대로 알파로 쓰고,
// 그 위로는 1에 부드럽게 접근시킨다(겹친 층의 합이 1을 넘어도 불투명해지는 것으로 본다).
// FullscreenQuadVS와 함께 쓰며 장면 색에 SrcAlpha/InvSrcAlpha로 섞는다(알파 채널은 쓰지 않는다).
struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

Texture2D gAccum : register(t0, space3);

static const float COVERAGE_KNEE = 0.8f;

float4 main(PS_INPUT input) : SV_TARGET
{
	const float4 accum = gAccum.Load(int3(int2(input.Position.xy), 0));
	const float weight = accum.a;
	if (weight < 1.0e-4f)
		discard;

	const float3 averageColor = accum.rgb / weight;
	const float coverage = weight < COVERAGE_KNEE
		? weight
		: COVERAGE_KNEE + (1.0f - COVERAGE_KNEE) * (1.0f - exp(-(weight - COVERAGE_KNEE) / (1.0f - COVERAGE_KNEE)));
	return float4(averageColor, saturate(coverage));
}
