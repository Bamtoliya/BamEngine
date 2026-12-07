// 순서 무관 투명(가중 평균) 합성. 누적 타깃의 rgb = Σ(색 × 알파), a = Σ알파 이다.
// 평균 색 = rgb / a, 덮는 정도 = saturate(a). 알파 1인 층(투과 굴절 표면 등)은 하나만 있어도 배경을 완전히 덮어야 하므로
// 1에 점근하는 곡선을 쓰지 않는다(예전 knee 0.8 곡선은 알파 1을 0.93으로 만들어 굴절 전 배경이 7% 비쳤다).
// 겹친 반투명 층은 실제(1 - Π(1-α))보다 불투명해질 수 있다(가중 평균 OIT의 근사).
// FullscreenQuadVS와 함께 쓰며 장면 색에 SrcAlpha/InvSrcAlpha로 섞는다(알파 채널은 쓰지 않는다).
struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

Texture2D gAccum : register(t0, space3);

float4 main(PS_INPUT input) : SV_TARGET
{
	const float4 accum = gAccum.Load(int3(int2(input.Position.xy), 0));
	const float weight = accum.a;
	if (weight < 1.0e-4f)
		discard;

	const float3 averageColor = accum.rgb / weight;
	return float4(averageColor, saturate(weight));
}
