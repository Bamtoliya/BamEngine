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

float4 main(PS_INPUT input) : SV_TARGET
{
	float3 color = inputTexture.Sample(inputSampler, input.TexCoord).rgb;
	color = ToneMapAndEncode(color, gParams.Exposure, gParams.Gamma, gParams.Mode, gParams.Srgb);

	return float4(color, 1.0f);
}
