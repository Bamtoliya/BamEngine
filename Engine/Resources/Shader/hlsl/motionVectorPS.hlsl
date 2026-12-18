#include "motionVector.hlsli"

Texture2D<float> gDepth : register(t4, space3);

// 화면에 보이는 면과 깊이가 같은 픽셀에만 이전 화면까지의 UV 이동량을 쓴다.
// 반투명 단계(Options.x = 1)는 G-Buffer에 깊이가 없으므로 비교하지 않고, 깊이 테스트로 불투명 물체에 가려진 곳을 거른다.
float2 main(MotionVertex input) : SV_TARGET0
{
	if (gMotion.Options.x < 0.5f)
	{
		const float surfaceDepth = gDepth.Load(int3(int2(input.Position.xy), 0));
		if (surfaceDepth >= 0.99999f || abs(surfaceDepth - input.Position.z) > 1e-4f)
			discard;
	}
	if (input.CurrentClip.w <= 0.0f || input.PreviousClip.w <= 0.0f)
		discard;

	const float2 current = input.CurrentClip.xy / input.CurrentClip.w;
	const float2 previous = input.PreviousClip.xy / input.PreviousClip.w;
	return (previous - current) * float2(0.5f, -0.5f);
}
