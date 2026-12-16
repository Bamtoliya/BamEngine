struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

struct BloomPrefilterParams
{
    float Threshold; // 빛 번짐 임계값 (기본 1.0, 범위 0.0 ~ 5.0)
    float SoftKnee;  // 부드러운 전이 폭 (기본 0.5, 범위 0.0 ~ 1.0)
    float _pad0;     // 16바이트 패딩
    float _pad1;
};

Texture2D inputTexture : register(t0, space3);
SamplerState inputSampler : register(s0, space3);
ConstantBuffer<BloomPrefilterParams> gParams : register(b0, space3);

float3 SanitizeHdrColor(float3 c)
{
    return (any(isnan(c)) || any(isinf(c))) ? float3(0.0f, 0.0f, 0.0f) : clamp(c, 0.0f, 65000.0f);
}

float KarisWeight(float3 c)
{
    const float peak = max(c.r, max(c.g, c.b));
    return 1.0f / (1.0f + peak);
}

float4 main(PS_INPUT input) : SV_TARGET
{
    uint width = 1u, height = 1u;
    inputTexture.GetDimensions(width, height);
    const float2 halfTexel = 0.5f / float2(max(width, 1u), max(height, 1u));

    const float3 c0 = SanitizeHdrColor(inputTexture.Sample(inputSampler, input.TexCoord + float2(-halfTexel.x, -halfTexel.y)).rgb);
    const float3 c1 = SanitizeHdrColor(inputTexture.Sample(inputSampler, input.TexCoord + float2( halfTexel.x, -halfTexel.y)).rgb);
    const float3 c2 = SanitizeHdrColor(inputTexture.Sample(inputSampler, input.TexCoord + float2(-halfTexel.x,  halfTexel.y)).rgb);
    const float3 c3 = SanitizeHdrColor(inputTexture.Sample(inputSampler, input.TexCoord + float2( halfTexel.x,  halfTexel.y)).rgb);

    // Karis 역휘도 가중 평균으로 단일 고휘도 픽셀 Firefly 번쩍임을 억제한다.
    const float w0 = KarisWeight(c0);
    const float w1 = KarisWeight(c1);
    const float w2 = KarisWeight(c2);
    const float w3 = KarisWeight(c3);
    const float weightSum = max(w0 + w1 + w2 + w3, 1e-5f);
    const float3 color = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / weightSum;

    // 최대 채널 기반 Soft Knee 커브 적용
    const float brightness = max(color.r, max(color.g, color.b));
    const float knee = gParams.Threshold * gParams.SoftKnee;
    float soft = brightness - gParams.Threshold + knee;
    soft = clamp(soft, 0.0f, 2.0f * knee);
    soft = (soft * soft) / (4.0f * knee + 1e-5f);

    float contribution = max(soft, brightness - gParams.Threshold);
    contribution /= max(brightness, 1e-5f);

    return float4(color * max(0.0f, contribution), 1.0f);
}