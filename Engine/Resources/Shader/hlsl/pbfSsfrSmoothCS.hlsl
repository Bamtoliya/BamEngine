#include "pbfSsfr.hlsli"

Texture2D<uint>   gDepthU32In     : register(t0, space3);
Texture2D<float>  gDepthFloatIn   : register(t1, space3);
Texture2D<uint>   gThicknessU32In : register(t2, space3);
Texture2D<uint>   gFoamU32In      : register(t3, space3);
Texture2D<float2> gAttrFloatIn    : register(t4, space3);
RWTexture2D<float>  gDepthOut     : register(u2, space3);
[[vk::image_format("rg16f")]]
RWTexture2D<float2> gAttrOut      : register(u3, space3);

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

float2 ReadInputAttr(int2 px)
{
    int2 clamped = clamp(px, int2(0, 0), int2(int(ScreenWidth) - 1, int(ScreenHeight) - 1));
    if (PassIndex == 0u)
    {
        float thickness = float(gThicknessU32In.Load(int3(clamped, 0))) / 256.0f;
        float foam = saturate(float(gFoamU32In.Load(int3(clamped, 0))) / 65535.0f);
        return float2(thickness, foam);
    }
    return gAttrFloatIn.Load(int3(clamped, 0));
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
        // Close only small interior gaps bracketed by compatible liquid samples.
        // Never extrapolate a silhouette into empty sky.
        const int2 dir = int2(int(round(BlurDirX)), int(round(BlurDirY)));
        const float maxGapDepth = max(ParticleRadius * 6.5f, 0.35f);
        [unroll]
        for (int gap = 1; gap <= 4; ++gap)
        {
            const int2 lo = center - dir * gap;
            const int2 hi = center + dir * gap;
            const float z0 = ReadInputDepth(lo);
            const float z1 = ReadInputDepth(hi);
            if (z0 > 0.01f && z0 < SSFR_SKY_DEPTH && z1 > 0.01f && z1 < SSFR_SKY_DEPTH && abs(z0 - z1) < maxGapDepth)
            {
                const float2 a0 = ReadInputAttr(lo);
                const float2 a1 = ReadInputAttr(hi);
                if (min(a0.x, a1.x) > 0.06f)
                {
                    gDepthOut[id.xy] = 0.5f * (z0 + z1);
                    gAttrOut[id.xy] = float2(min(a0.x, a1.x) * 0.68f, 0.5f * (a0.y + a1.y));
                    return;
                }
            }
        }
        gDepthOut[id.xy] = 1.0e6f;
        gAttrOut[id.xy] = float2(0.0f, 0.0f);
        return;
    }

    float2 centerAttr = ReadInputAttr(center);

    // Narrow-Range Bilateral Filter: 깊이 + 두께·거품(R16G16F)을 단일 패스로 동시 스무딩 (낙하 입자 융합 범위 확대)
    const int filterRadius = 10;
    const float sigmaSpatial = 5.6f;
    const float invTwoSigmaS2 = 1.0f / (2.0f * sigmaSpatial * sigmaSpatial);
    const float rangeThreshold = max(ParticleRadius * 9.5f, 0.72f);
    const float invTwoSigmaR2 = 1.0f / (2.0f * (rangeThreshold * 0.52f) * (rangeThreshold * 0.52f));

    int2 dir = int2(int(round(BlurDirX)), int(round(BlurDirY)));
    float depthSum = 0.0f;
    float2 attrSum = float2(0.0f, 0.0f);
    float weightSum = 0.0f;

    [unroll]
    for (int k = -filterRadius; k <= filterRadius; ++k)
    {
        int2 samplePx = center + dir * k;
        float sampleDepth = ReadInputDepth(samplePx);
        if (sampleDepth >= SSFR_SKY_DEPTH)
            continue;

        float dz = sampleDepth - centerDepth;
        if (abs(dz) > rangeThreshold)
            continue;

        float wSpatial = exp(-float(k * k) * invTwoSigmaS2);
        float wRange = exp(-(dz * dz) * invTwoSigmaR2);
        float w = wSpatial * wRange;
        depthSum += sampleDepth * w;
        attrSum += ReadInputAttr(samplePx) * w;
        weightSum += w;
    }

    gDepthOut[id.xy] = (weightSum > 1e-5f) ? (depthSum / weightSum) : centerDepth;
    gAttrOut[id.xy] = (weightSum > 1e-5f) ? (attrSum / weightSum) : centerAttr;
}
