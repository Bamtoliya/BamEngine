// 바다 거스트너 파도. 표는 CPU가 OceanWavesComponent(JONSWAP)로 만들어 waterLighting(b1, space3)에 올린다.
// 식은 Engine/Source/Physics/Public/WaterSurface.h의 EvaluateDisplacement와 같아야 부력이 보이는 수면과 맞는다.
#ifndef BAM_OCEAN_WAVES_HLSLI
#define BAM_OCEAN_WAVES_HLSLI

#include "waterLighting.hlsli"

struct OceanSurface
{
    float3 Offset;    // 월드 변위(수평 + 수직)
    float3 Normal;    // 월드 법선(정규화 전)
    float3 Tangent;   // 월드 접선(정규화 전)
    float Jacobian;   // 수평 변위의 야코비안 행렬식. 1 미만이면 파도가 모이고 0 이하면 마루가 말린다.
    float FilteredSlopeVariance; // 화면 픽셀보다 짧아 끈 파도의 평균 제곱 기울기. 러프니스로 옮긴다.
};

// amplitudeScale: 모든 파도의 진폭 배율(R6c-3 수심 감쇠). 뾰족함 비 q는 원래 진폭으로 정해 모양을 유지하므로 변위·기울기가 배율에 비례한다.
OceanSurface EvaluateOcean(float2 originXZ, float time, float2 footprintDx, float2 footprintDy, float amplitudeScale)
{
    OceanSurface s;
    s.FilteredSlopeVariance = 0.0f;
    s.Offset = float3(0.0f, 0.0f, 0.0f);
    s.Normal = float3(0.0f, 1.0f, 0.0f);
    s.Tangent = float3(1.0f, 0.0f, 0.0f);

    // 야코비안 항: dOx/dx, dOz/dz, dOx/dz(= dOz/dx)
    float jxx = 0.0f;
    float jzz = 0.0f;
    float jxz = 0.0f;

    const uint waveCount = min(waterLighting.OceanWaveCount, (uint)OCEAN_MAX_WAVES);
    [loop]
    for (uint i = 0; i < waveCount; ++i)
    {
        const float4 shape = waterLighting.OceanWaveShape[i];
        const float2 d = normalize(shape.xy);
        const float wavelength = shape.z;
        const float steepness = waterLighting.OceanWaveMotion[i].x;
        const float k = 2.0f * 3.14159265f / wavelength;
        const float c = sqrt(9.81f / k);
        const float f = k * (dot(d, originXZ) - c * time) + waterLighting.OceanWaveMotion[i].y;
        const float q = steepness / (k * shape.w * 4.0f + 0.001f);
        const float a = shape.w * amplitudeScale;
        const float phaseFootprint = k * (abs(dot(d, footprintDx)) + abs(dot(d, footprintDy)));
        const float waveWeight = 1.0f - smoothstep(1.57079633f, 3.14159265f, phaseFootprint);
        const float cosF = cos(f) * waveWeight;
        const float sinF = sin(f) * waveWeight;
        s.FilteredSlopeVariance += (1.0f - waveWeight * waveWeight) * 0.5f * (k * a) * (k * a);

        s.Offset.x += q * a * d.x * cosF;
        s.Offset.y += a * sinF;
        s.Offset.z += q * a * d.y * cosF;

        const float wa = k * a;
        s.Normal.x -= d.x * wa * cosF;
        s.Normal.z -= d.y * wa * cosF;
        s.Normal.y -= q * wa * sinF;

        s.Tangent.x -= q * d.x * d.x * wa * sinF;
        s.Tangent.y += d.x * wa * cosF;
        s.Tangent.z -= q * d.x * d.y * wa * sinF;

        const float qwa = q * wa * sinF;
        jxx -= qwa * d.x * d.x;
        jzz -= qwa * d.y * d.y;
        jxz -= qwa * d.x * d.y;
    }

    s.Jacobian = (1.0f + jxx) * (1.0f + jzz) - jxz * jxz;
    return s;
}

OceanSurface EvaluateOcean(float2 originXZ, float time, float2 footprintDx, float2 footprintDy)
{
    return EvaluateOcean(originXZ, time, footprintDx, footprintDy, 1.0f);
}

OceanSurface EvaluateOcean(float2 originXZ, float time)
{
    return EvaluateOcean(originXZ, time, 0.0f.xx, 0.0f.xx, 1.0f);
}

// 정지 수심 depth(m)에서의 파도 진폭 배율(R6c-3). 쇄파 한계 H ≤ 0.78·d(H = 마루~골 ≈ 2 × 진폭 합)를 넘지 않게 줄인다.
// CPU WaterSurface::DepthWaveScale과 같은 식이다.
float OceanDepthWaveScale(float depth)
{
    float amplitudeSum = 0.0f;
    const uint waveCount = min(waterLighting.OceanWaveCount, (uint)OCEAN_MAX_WAVES);
    [loop]
    for (uint i = 0; i < waveCount; ++i)
        amplitudeSum += waterLighting.OceanWaveShape[i].w;
    return amplitudeSum > 0.0f ? saturate(0.39f * max(depth, 0.0f) / amplitudeSum) : 1.0f;
}

#endif
