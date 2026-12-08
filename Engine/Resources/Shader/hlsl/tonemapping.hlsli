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

float3 LinearToSRGB(float3 color)
{
    color = saturate(color);
    return lerp(1.055f * pow(color, 1.0f / 2.4f) - 0.055f, color * 12.92f, step(color, 0.0031308f.xxx));
}

// 노출 -> 톤매퍼 -> 화면 인코딩. srgb가 0이 아니면 표준 sRGB OETF, 아니면 pow(1 / gamma).
float3 ToneMapAndEncode(float3 color, float exposure, float gamma, int mode, int srgb)
{
    color *= exposure;
    if (mode >= 3) color = saturate(color);
    else if (mode == 2) color = saturate(PBRNeutralToneMap(color));
    else if (mode == 1) color = ACESFittedAP1(color);
    else color = ACESFilmic(color);
    return srgb != 0 ? LinearToSRGB(color) : pow(color, 1.0f / gamma);
}

#endif