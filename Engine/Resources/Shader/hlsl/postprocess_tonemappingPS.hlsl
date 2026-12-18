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
	int Mode;          // 0 기존 ACES, 1 ACES Fitted(AP1), 2 PBR Neutral, 3 없음, 4 AgX Base, 5 AgX Punchy
	int Srgb;          // 0이 아니면 표준 sRGB OETF, 아니면 pow(1 / Gamma)
	float LutStrength;    // 0..1 (0이면 3D LUT 비활성)
	int LutPreset;        // 0 Custom 2D Strip LUT(t0, space1), 1 Neutral, 2 Warm Filmic, 3 Cool Teal-Orange, 4 High Contrast Cinema
	float ExposureEV100;  // 물리 카메라 노출값(EV100, ExposureMode == 1일 때 사용)
	int ExposureMode;     // 0 기존 선형 Exposure 배수, 1 물리 EV100 (1 / (1.2 * exp2(EV100)))
};

Texture2D lutTexture : register(t0, space1);
SamplerState lutSampler : register(s0, space1);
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
	const float effectiveExposure = gParams.ExposureMode != 0
		? (1.0f / (1.2f * exp2(gParams.ExposureEV100)))
		: gParams.Exposure;
	color = ToneMapAndEncode(color, effectiveExposure, gParams.Gamma, gParams.Mode, gParams.Srgb);

	// 32^3 3D 컬러 그레이딩 LUT (커스텀 2D Strip 텍스처 또는 내장 그레이딩 프리셋)
	const float lutStrength = saturate(gParams.LutStrength);
	if (lutStrength > 0.0001f)
	{
		const float3 graded = gParams.LutPreset == 0
			? SampleColorGradingLutStrip(lutTexture, lutSampler, color)
			: ApplyBuiltInColorGrading(color, gParams.LutPreset);
		color = lerp(color, graded, lutStrength);
	}

	// 8비트 출력 양자화 밴딩(하늘·암부)을 완화하는 Triangular PDF 디더링 (±0.5 / 255)
	const float n0 = InterleavedGradientNoise(input.Position.xy);
	const float n1 = InterleavedGradientNoise(input.Position.xy + float2(5.588238f, 5.588238f));
	const float tpdf = (n0 - n1) * (0.5f / 255.0f);
	color = saturate(color + tpdf);

	return float4(color, 1.0f);
}
