// 바다 거스트너 파도 표. Engine/Source/Physics/Public/WaterSurface.h의 OceanWaves와 같은 값·같은 식이어야 한다.
// CPU(부력)와 GPU(정점 변위)가 같은 수면 높이를 계산해야 하므로 한쪽만 고치지 않는다.
#ifndef BAM_OCEAN_WAVES_HLSLI
#define BAM_OCEAN_WAVES_HLSLI

static const int OCEAN_WAVE_COUNT = 6;
// x, y: 진행 방향(XZ, 정규화 전), z: 파장(m), w: 진폭(m)
static const float4 OCEAN_WAVE_SHAPE[OCEAN_WAVE_COUNT] = {
    float4(0.80f, 0.60f, 96.0f, 1.40f),
    float4(0.95f, -0.30f, 57.0f, 0.80f),
    float4(0.50f, 0.85f, 31.0f, 0.42f),
    float4(-0.30f, 0.95f, 17.0f, 0.20f),
    float4(0.70f, -0.70f, 8.5f, 0.09f),
    float4(-0.90f, 0.40f, 4.2f, 0.04f)
};
// x: 뾰족함(steepness), y: 위상 속도 배율
static const float2 OCEAN_WAVE_MOTION[OCEAN_WAVE_COUNT] = {
    float2(0.55f, 1.0f),
    float2(0.50f, 1.0f),
    float2(0.50f, 1.0f),
    float2(0.45f, 1.0f),
    float2(0.40f, 1.0f),
    float2(0.35f, 1.0f)
};

struct OceanSurface
{
    float3 Offset;    // 월드 변위(수평 + 수직)
    float3 Normal;    // 월드 법선(정규화 전)
    float3 Tangent;   // 월드 접선(정규화 전)
    float Jacobian;   // 수평 변위의 야코비안 행렬식. 1 미만이면 파도가 모이고 0 이하면 마루가 말린다.
};

OceanSurface EvaluateOcean(float2 originXZ, float time, float2 footprintDx, float2 footprintDy)
{
    OceanSurface s;
    s.Offset = float3(0.0f, 0.0f, 0.0f);
    s.Normal = float3(0.0f, 1.0f, 0.0f);
    s.Tangent = float3(1.0f, 0.0f, 0.0f);

    // 야코비안 항: dOx/dx, dOz/dz, dOx/dz(= dOz/dx)
    float jxx = 0.0f;
    float jzz = 0.0f;
    float jxz = 0.0f;

    [unroll]
    for (int i = 0; i < OCEAN_WAVE_COUNT; ++i)
    {
        const float2 d = normalize(OCEAN_WAVE_SHAPE[i].xy);
        const float wavelength = OCEAN_WAVE_SHAPE[i].z;
        const float a = OCEAN_WAVE_SHAPE[i].w;
        const float steepness = OCEAN_WAVE_MOTION[i].x;
        const float k = 2.0f * 3.14159265f / wavelength;
        const float c = sqrt(9.81f / k) * OCEAN_WAVE_MOTION[i].y;
        const float f = k * (dot(d, originXZ) - c * time);
        const float q = steepness / (k * a * 4.0f + 0.001f);
        const float phaseFootprint = k * (abs(dot(d, footprintDx)) + abs(dot(d, footprintDy)));
        const float waveWeight = 1.0f - smoothstep(1.57079633f, 3.14159265f, phaseFootprint);
        const float cosF = cos(f) * waveWeight;
        const float sinF = sin(f) * waveWeight;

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

OceanSurface EvaluateOcean(float2 originXZ, float time)
{
    return EvaluateOcean(originXZ, time, 0.0f.xx, 0.0f.xx);
}

#endif
