// 화면 공간 서브서피스 산란(분리형, Jimenez 외 SSSS): 한 방향 블러. 가로와 세로로 두 번 돌린다.
// 입력은 lightingPS SV_TARGET1이 쓴 Subsurface 확산광(rgb)과 마스크(a)다. 세로 패스의 결과는 HdrColor에 더해진다.
// 번지는 폭은 거리(월드 길이를 화면 길이로 바꿈)와 SubsurfaceWidth로, 채널별 번짐 정도는 G-Buffer RT5 rgb로 정한다.
// FullscreenQuadVS와 함께 쓴다.

#define SSS_SAMPLES 11

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

struct SssBlurParams
{
	float4 Kernel[SSS_SAMPLES]; // rgb: 가중치(합이 1, 0번이 중심), a: 정규화한 오프셋(약 -2~2)
	float2 Direction;           // 화면 방향. (1, 0) 또는 (0, 1)
	float2 ProjScale;           // 투영 행렬의 [0][0], [1][1] (= 1 / tan(fov / 2) 와 종횡비 반영)
	float3 CameraPos;
	float Width;                // 번짐 폭(월드 길이, m)
	float4x4 InvProjection;     // D32_FLOAT 깊이 → 뷰 공간 거리 복원용
};

Texture2D gSource : register(t0, space3);      // 확산광 rgb, 마스크 a (가로 패스는 _SssDiffuse, 세로 패스는 가로 결과)
Texture2D<float> gDepth : register(t1, space3); // G-Buffer 깊이(D32_FLOAT)
Texture2D gShadingData : register(t2, space3); // G-Buffer RT5, rgb = 채널별 번짐 정도(SubsurfaceColor × SubsurfaceStrength)
SamplerState gSampler : register(s0, space3);
ConstantBuffer<SssBlurParams> gSss : register(b1, space3);

float SssCameraDistance(int2 pixel, float2 invSize)
{
	const float ndcDepth = gDepth.Load(int3(pixel, 0));
	if (ndcDepth >= 0.99999f)
		return 1.0e6f;
	const float2 uv = (float2(pixel) + 0.5f) * invSize;
	const float4 viewH = mul(gSss.InvProjection, float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), ndcDepth, 1.0f));
	return length(viewH.xyz / max(abs(viewH.w), 1e-6f));
}

float4 main(PS_INPUT input) : SV_TARGET0
{
	const int2 pixel = int2(input.Position.xy);
	const float4 center = gSource.Load(int3(pixel, 0));
	if (center.a < 0.5f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	uint width, height;
	gSource.GetDimensions(width, height);
	const float2 size = float2(width, height);
	const float2 invSize = 1.0f / max(size, float2(1.0f, 1.0f));

	// 번짐 정도가 1을 넘는 값(SubsurfaceStrength > 1)은 색의 세기로 이미 반영됐으므로 번짐은 1로 제한한다.
	const float3 strength = saturate(gShadingData.Load(int3(pixel, 0)).rgb);
	const float depth = max(SssCameraDistance(pixel, invSize), 0.01f);

	// 월드 길이 → UV 길이. 커널의 오프셋 범위가 ±2이고 3으로 나누는 것은 원 논문과 같은 보정이다.
	const float2 uvStep = gSss.Width * 0.5f * gSss.ProjScale / depth * gSss.Direction * (1.0f / 3.0f);

	float3 blurred = center.rgb * lerp(float3(1.0f, 1.0f, 1.0f), gSss.Kernel[0].rgb, strength);
	[unroll]
	for (int i = 1; i < SSS_SAMPLES; ++i)
	{
		const float2 uv = input.TexCoord + gSss.Kernel[i].a * uvStep;
		const int2 neighborPixel = clamp(int2(uv * size), int2(0, 0), int2(size) - 1);
		const float4 neighbor = gSource.SampleLevel(gSampler, uv, 0.0f);
		const float neighborDepth = SssCameraDistance(neighborPixel, invSize);

		// 산란 대상이 아닌 이웃(마스크가 1이 아님)이나 깊이가 많이 다른 이웃은 중심 값으로 바꿔 번짐이 면을 넘지 않게 한다.
		const float reject = neighbor.a < 0.999f ? 1.0f : saturate(abs(depth - neighborDepth) / (gSss.Width * 2.0f));
		blurred += gSss.Kernel[i].rgb * strength * lerp(neighbor.rgb, center.rgb, reject);
	}
	return float4(blurred, 1.0f);
}
