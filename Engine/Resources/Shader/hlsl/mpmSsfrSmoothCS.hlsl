#include "mpmFluid.hlsli"

Texture2D<uint>   gDepthU32In     : register(t0, space3);
Texture2D<float>  gDepthFloatIn   : register(t1, space3);
Texture2D<uint>   gThicknessU32In : register(t2, space3);
Texture2D<uint>   gStrainU32In    : register(t3, space3);
Texture2D<float2> gAttrFloatIn    : register(t4, space3);

RWTexture2D<float> gDepthOut : register(u2, space3);
[[vk::image_format("rg16f")]]
RWTexture2D<float2> gAttrOut : register(u3, space3);

float ReadDepth(int2 px)
{
    int2 c = clamp(px, int2(0, 0), int2(int(ScreenWidth) - 1, int(ScreenHeight) - 1));
    if (PassIndex == 0u)
    {
        uint bits = gDepthU32In.Load(int3(c, 0));
        return (bits == MPM_SSFR_MAX_DEPTH_U32) ? 1.0e6f : asfloat(bits);
    }
    return gDepthFloatIn.Load(int3(c, 0));
}

float2 ReadAttr(int2 px)
{
    int2 c = clamp(px, int2(0, 0), int2(int(ScreenWidth) - 1, int(ScreenHeight) - 1));
    if (PassIndex == 0u)
    {
        float thickness = float(gThicknessU32In.Load(int3(c, 0))) / 256.0f;
        float strain = saturate(float(gStrainU32In.Load(int3(c, 0))) / 65535.0f);
        return float2(thickness, strain);
    }
    return gAttrFloatIn.Load(int3(c, 0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= ScreenWidth || id.y >= ScreenHeight)
        return;

    int2 center = int2(id.xy);
    float centerDepth = ReadDepth(center);
    int2 dir = int2(int(round(BlurDirX)), int(round(BlurDirY)));

    if (centerDepth >= MPM_SSFR_SKY_DEPTH)
    {
        // 인접한 동일 표면 입자 사이의 1~2px 미세 공백만 메움 (외곽 팽창 방지)
        float maxGap = max(ParticleRenderRadius * 4.5f, 0.24f);
        [unroll]
        for (int gap = 1; gap <= 2; ++gap)
        {
            float z0 = ReadDepth(center - dir * gap);
            float z1 = ReadDepth(center + dir * gap);
            if (z0 > 0.01f && z0 < MPM_SSFR_SKY_DEPTH && z1 > 0.01f && z1 < MPM_SSFR_SKY_DEPTH && abs(z0 - z1) < maxGap)
            {
                float2 a0 = ReadAttr(center - dir * gap);
                float2 a1 = ReadAttr(center + dir * gap);
                gDepthOut[id.xy] = 0.5f * (z0 + z1);
                gAttrOut[id.xy] = float2(0.5f * (a0.x + a1.x), 0.5f * (a0.y + a1.y));
                return;
            }
        }
        gDepthOut[id.xy] = 1.0e6f;
        gAttrOut[id.xy] = float2(0.0f, 0.0f);
        return;
    }

    float2 centerAttr = ReadAttr(center);

    // Narrow-Range Bilateral Filter: 세밀한 오밀조밀 곡률과 젖은 젤로 실루엣을 살리는 촘촘한 커널
    const int filterRadius = 6;
    const float sigmaS = 3.1f;
    const float invTwoSigmaS2 = 1.0f / (2.0f * sigmaS * sigmaS);
    const float rangeClamp = max(ParticleRenderRadius * 3.8f, 0.18f);
    const float sigmaR = rangeClamp * 0.45f;
    const float invTwoSigmaR2 = 1.0f / (2.0f * sigmaR * sigmaR);

    float depthSum = 0.0f;
    float2 attrSum = float2(0.0f, 0.0f);
    float weightSum = 0.0f;

    [unroll]
    for (int k = -filterRadius; k <= filterRadius; ++k)
    {
        int2 sPx = center + dir * k;
        float sDepth = ReadDepth(sPx);
        if (sDepth >= MPM_SSFR_SKY_DEPTH)
            continue;

        float dz = sDepth - centerDepth;
        // 깊이 점프가 큰 앞면은 배제, 약간 먼 뒷면은 클램프하여 매끄러운 곡률 유지
        if (dz < -rangeClamp)
            continue;
        float clampedDz = min(dz, rangeClamp);
        float wS = exp(-float(k * k) * invTwoSigmaS2);
        float wR = exp(-(clampedDz * clampedDz) * invTwoSigmaR2);
        float w = wS * wR;

        depthSum += (centerDepth + clampedDz) * w;
        attrSum += ReadAttr(sPx) * w;
        weightSum += w;
    }

    gDepthOut[id.xy] = (weightSum > 1e-5f) ? (depthSum / weightSum) : centerDepth;
    gAttrOut[id.xy] = (weightSum > 1e-5f) ? (attrSum / weightSum) : centerAttr;
}
