#ifndef BAM_TONEMAPPING_HLSLI
#define BAM_TONEMAPPING_HLSLI

float3 ACESFilmic(float3 color)
{
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;

    return saturate((color * (a * color + b)) / (color * (c * color + d) + e));
}

// ── 선택형 톤매퍼와 출력 변환 ──
// 톤매퍼 모드: 0 기존 ACES(Narkowicz, 색역 변환 없음), 1 ACES Fitted(AP1 색역 + RRT·ODT 근사), 2 Khronos PBR Neutral(색상 보존), 3 없음(출력 변환만).
// 톤매핑을 하지 않아도 화면 인코딩(감마 또는 sRGB)은 항상 적용된다. 그래서 인코딩이 필요한 경로에서 이 효과를 끄는 대신 모드 3을 쓴다.
float3 ACESFittedAP1(float3 color)
{
    static const float3x3 inputMat = float3x3(0.59719f, 0.35458f, 0.04823f, 0.07600f, 0.90834f, 0.01566f, 0.02840f, 0.13383f, 0.83777f);
    static const float3x3 outputMat = float3x3(1.60475f, -0.53108f, -0.07367f, -0.10208f, 1.10813f, -0.00605f, -0.00327f, -0.07276f, 1.07602f);
    color = mul(inputMat, color);
    const float3 a = color * (color + 0.0245786f) - 0.000090537f;
    const float3 b = color * (0.983729f * color + 0.4329510f) + 0.238081f;
    return saturate(mul(outputMat, a / b));
}

float3 PBRNeutralToneMap(float3 color)
{
    const float startCompression = 0.8f - 0.04f;
    const float desaturation = 0.15f;
    const float x = min(color.r, min(color.g, color.b));
    const float offset = x < 0.08f ? x - 6.25f * x * x : 0.04f;
    color -= offset;
    const float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) return color;
    const float d = 1.0f - startCompression;
    const float newPeak = 1.0f - d * d / (peak + d - startCompression);
    color *= newPeak / peak;
    const float g = 1.0f - 1.0f / (desaturation * (peak - newPeak) + 1.0f);
    return lerp(color, newPeak.xxx, g);
}

float3 AgXDefaultContrastApprox(float3 x)
{
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    return +15.5f * x4 * x2
           -40.14f * x4 * x
           +31.96f * x4
           -6.868f * x2 * x
           +0.4298f * x2
           +0.1191f * x
           -0.00232f;
}

// Troy Sobotka AgX 톤매퍼 (Base / Punchy). 선형 sRGB를 입력받아 선형 [0, 1] 출력으로 반환한다.
float3 AgXToneMap(float3 color, bool punchy)
{
    static const float3x3 agxInset = float3x3(
        0.842479062253094f, 0.0784335999999992f, 0.0792237451477643f,
        0.0423282422610123f, 0.878468636469772f,  0.0791661274605434f,
        0.0423756549057051f, 0.0784336f,          0.879142973793104f);
    static const float3x3 agxOutset = float3x3(
         1.19687900512017f,   -0.0980208811401368f, -0.0990297440797205f,
        -0.0528968517574562f,  1.15190312990417f,   -0.0989611768448433f,
        -0.0529716355144438f, -0.0980434501171241f,  1.15107367264116f);

    const float minEv = -12.47393f;
    const float maxEv = 4.026069f;

    float3 v = mul(agxInset, max(color, 0.0f));
    v = clamp(log2(max(v, 1e-6f)), minEv, maxEv);
    v = (v - minEv) / (maxEv - minEv);
    v = AgXDefaultContrastApprox(v);
    v = saturate(mul(agxOutset, v));

    if (punchy)
    {
        const float3 lumaWeights = float3(0.2126729f, 0.7151522f, 0.0721750f);
        const float luma = dot(v, lumaWeights);
        v = pow(max(v, 0.0f), 1.35f);
        v = saturate(luma + 1.4f * (v - luma));
    }

    // ToneMapAndEncode 끝단에서 sRGB/Gamma 인코딩을 공통 적용하므로 선형 공간으로 되돌린다.
    return pow(max(v, 0.0f), 2.2f);
}

float3 LinearToSRGB(float3 color)
{
    color = saturate(color);
    return lerp(1.055f * pow(color, 1.0f / 2.4f) - 0.055f, color * 12.92f, step(color, 0.0031308f.xxx));
}

// 노출 -> 톤매퍼 -> 화면 인코딩. Mode: 0 기존 ACES, 1 ACES Fitted, 2 PBR Neutral, 3 없음, 4 AgX Base, 5 AgX Punchy.
float3 ToneMapAndEncode(float3 color, float exposure, float gamma, int mode, int srgb)
{
    color *= exposure;
    if (mode == 5) color = AgXToneMap(color, true);
    else if (mode == 4) color = AgXToneMap(color, false);
    else if (mode == 3) color = saturate(color);
    else if (mode == 2) color = saturate(PBRNeutralToneMap(color));
    else if (mode == 1) color = ACESFittedAP1(color);
    else color = ACESFilmic(color);
    return srgb != 0 ? LinearToSRGB(color) : pow(color, 1.0f / gamma);
}

#endif