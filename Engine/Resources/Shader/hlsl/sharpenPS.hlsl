struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

// 머티리얼 파라미터 상수 버퍼 (b0, space3)
struct SharpenParams
{
    float Sharpness; // 선명화 강도 (기본 0.5, 범위 0.0 ~ 2.0)
    float _pad0;     // 16바이트 정렬 패딩
    float _pad1;
    float _pad2;
};

Texture2D inputTexture : register(t0, space3);
SamplerState inputSampler : register(s0, space3);
ConstantBuffer<SharpenParams> gParams : register(b0, space3);

float4 main(PS_INPUT input) : SV_TARGET
{
    // 텍스처 해상도를 쿼리하여 정확한 1픽셀(Texel) 크기 계산
    uint width = 1u, height = 1u;
    inputTexture.GetDimensions(width, height);
    const float2 texelSize = 1.0f / float2(max(width, 1u), max(height, 1u));

    const float4 center = inputTexture.Sample(inputSampler, input.TexCoord);
    const float3 up     = inputTexture.Sample(inputSampler, input.TexCoord + float2(0.0f, -texelSize.y)).rgb;
    const float3 down   = inputTexture.Sample(inputSampler, input.TexCoord + float2(0.0f,  texelSize.y)).rgb;
    const float3 left   = inputTexture.Sample(inputSampler, input.TexCoord + float2(-texelSize.x, 0.0f)).rgb;
    const float3 right  = inputTexture.Sample(inputSampler, input.TexCoord + float2( texelSize.x, 0.0f)).rgb;

    // 5-tap 대비 적응형 샤프닝(CAS 근사): 고대비 경계에서 과도한 링잉 헤일로를 차단한다.
    const float3 minN = min(center.rgb, min(min(up, down), min(left, right)));
    const float3 maxN = max(center.rgb, max(max(up, down), max(left, right)));
    const float3 contrast = max(maxN - minN, 1e-5f);
    const float3 amp = saturate(min(minN, 1.0f - maxN) / contrast);
    const float3 weight = -0.125f * saturate(gParams.Sharpness * 0.5f) * sqrt(amp);

    const float3 neighborSum = up + down + left + right;
    const float3 sharpened = (center.rgb + neighborSum * weight) / (1.0f + 4.0f * weight);

    return float4(clamp(sharpened, minN, maxN), center.a);
}