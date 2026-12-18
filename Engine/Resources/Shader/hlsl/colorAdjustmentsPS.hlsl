struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

// 머티리얼 파라미터 버퍼 (b0, space3)
struct ColorAdjustmentsParams
{
    float Saturation; // 채도: 0.0 (흑백) ~ 1.0 (원본) ~ 2.0 (과포화)
    float Contrast;   // 대비: 0.5 (저대비) ~ 1.0 (원본) ~ 2.0 (고대비)
    float Brightness; // 밝기 오프셋: -1.0 ~ 1.0 (기본 0.0)
    float _pad0;      // 16바이트 정렬
};

Texture2D inputTexture : register(t0, space3);
SamplerState inputSampler : register(s0, space3);
ConstantBuffer<ColorAdjustmentsParams> gParams : register(b0, space3);

float4 main(PS_INPUT input) : SV_TARGET
{
    float4 color = inputTexture.Sample(inputSampler, input.TexCoord);

    // 톤매핑 이전 선형 HDR 공간(RGBA16F)에서 동작한다.
    // 1. 밝기 (Brightness: 선형 노출 오프셋)
    color.rgb += gParams.Brightness;

    // 2. 대비 (Contrast: 선형 중간 회색 0.18 기준 확장/수축, HDR 하이라이트 보존)
    color.rgb = max((color.rgb - 0.18f) * gParams.Contrast + 0.18f, 0.0f);

    // 3. 채도 (Saturation: 선형 Rec.709 휘도 가중치 기준 보간)
    float luminance = dot(color.rgb, float3(0.2126f, 0.7152f, 0.0722f));
    color.rgb = max(lerp(float3(luminance, luminance, luminance), color.rgb, gParams.Saturation), 0.0f);

    return float4(color.rgb, color.a);
}