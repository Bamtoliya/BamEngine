#include "tonemapping.hlsli"

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

struct ToneMappingParams
{
	float Exposure;
	float Gamma;
	int Mode;     // 0 기존 ACES, 1 ACES Fitted(AP1), 2 PBR Neutral, 3 없음(출력 변환만)
	int Srgb;     // 0이 아니면 표준 sRGB OETF, 아니면 pow(1 / Gamma)
};

Texture2D inputTexture : register(t0, space3);
SamplerState inputSampler : register(s0, space3);
ConstantBuffer<ToneMappingParams> gParams : register(b0, space3);

float InterleavedGradientNoise(float2 pixelPos)
{
	return frac(52.9829189f * frac(dot(pixelPos, float2(0.06711056f, 0.00583715f))));
}

float4 main(PS_INPUT input) : SV_TARGET
{
	float3 color = inputTexture.Sample(inputSampler, input.TexCoord).rgb;
	color = ToneMapAndEncode(color, gParams.Exposure, gParams.Gamma, gParams.Mode, gParams.Srgb);

	// 8비트 출력 양자화 밴딩(하늘·암부)을 완화하는 Triangular PDF 디더링 (±0.5 / 255)
	const float n0 = InterleavedGradientNoise(input.Position.xy);
	const float n1 = InterleavedGradientNoise(input.Position.xy + float2(5.588238f, 5.588238f));
	const float tpdf = (n0 - n1) * (0.5f / 255.0f);
	color = saturate(color + tpdf);

	return float4(color, 1.0f);
}
