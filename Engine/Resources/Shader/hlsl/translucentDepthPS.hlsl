// 반투명 메시의 시선 방향 거리를 R32_FLOAT 타깃에 기록한다(피사계 심도용). 0은 반투명이 없다는 뜻이다.
// 불투명 깊이로 깊이 검사하고 겹침은 덮어쓴다. 호출부가 반투명 패스와 같은 뒤→앞 순서로 그리므로 가장 앞 표면이 남는다.
// decalForwardVS.hlsl과 함께 쓴다.
struct TranslucentDepthParams
{
	float3 CameraPosition;
	float Padding0;
	float3 CameraForward;
	float Padding1;
};
ConstantBuffer<TranslucentDepthParams> gParams : register(b0, space3);

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float3 WorldPosition : TEXCOORD0;
};

float main(PS_INPUT input) : SV_TARGET0
{
	// 깊이 0과 구분하도록 아주 작은 하한을 둔다.
	return max(dot(input.WorldPosition - gParams.CameraPosition, gParams.CameraForward), 1.0e-4f);
}
