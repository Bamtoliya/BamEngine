#include "pbfSsfr.hlsli"

Texture2D<uint>  gDepthU32In   : register(t0, space3);
Texture2D<float> gDepthFloatIn : register(t1, space3);
RWTexture2D<float> gDepthOut   : register(u2, space3);

float ReadInputDepth(int2 px)
{
    int2 clamped = clamp(px, int2(0, 0), int2(int(ScreenWidth) - 1, int(ScreenHeight) - 1));
    if (PassIndex == 0u)
    {
        uint bits = gDepthU32In.Load(int3(clamped, 0));
        return (bits == SSFR_MAX_DEPTH_U32) ? 1.0e6f : asfloat(bits);
    }
    return gDepthFloatIn.Load(int3(clamped, 0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= ScreenWidth || id.y >= ScreenHeight)
        return;

    int2 center = int2(id.xy);
    float centerDepth = ReadInputDepth(center);
    if (centerDepth >= SSFR_SKY_DEPTH)
    {
        gDepthOut[id.xy] = 1.0e6f;
        return;
    }

    // Narrow-Range Bilateral Filter: 같은 물줄기 입자는 매끄럽게 융합하고 배경/전경 깊이 점프는 보존
    const int filterRadius = 8;
    const float sigmaSpatial = 4.5f;
    const float invTwoSigmaS2 = 1.0f / (2.0f * sigmaSpatial * sigmaSpatial);
    const float rangeThreshold = max(ParticleRadius * 7.5f, 0.55f);
    const float invTwoSigmaR2 = 1.0f / (2.0f * (rangeThreshold * 0.50f) * (rangeThreshold * 0.50f));

    int2 dir = int2(int(round(BlurDirX)), int(round(BlurDirY)));
    float sum = 0.0f;
    float weightSum = 0.0f;

    [unroll]
    for (int k = -filterRadius; k <= filterRadius; ++k)
    {
        float sampleDepth = ReadInputDepth(center + dir * k);
        if (sampleDepth >= SSFR_SKY_DEPTH)
            continue;

        float dz = sampleDepth - centerDepth;
        if (abs(dz) > rangeThreshold)
            continue;

        float wSpatial = exp(-float(k * k) * invTwoSigmaS2);
        float wRange = exp(-(dz * dz) * invTwoSigmaR2);
        float w = wSpatial * wRange;
        sum += sampleDepth * w;
        weightSum += w;
    }

    gDepthOut[id.xy] = (weightSum > 1e-5f) ? (sum / weightSum) : centerDepth;
}
