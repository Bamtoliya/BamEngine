// 새 물 경로(WaterRenderingRebuildPlan R1)의 표면·광학 함수. 스타일라이즈 변형 PS도 이 모듈을 include해 같은 물리 기반 값을 출발점으로 쓴다.
// 장면 바인딩(굴절·위치 버퍼, 하늘, 대기)은 waterLighting.hlsli를 그대로 쓴다.
#ifndef BAM_WATER_SURFACE_HLSLI
#define BAM_WATER_SURFACE_HLSLI

#include "waterLighting.hlsli"
#include "oceanWaves.hlsli"

// 물의 수직 입사 반사율((1.33-1)/(1.33+1))^2.
static const float WATER_F0 = 0.02f;

// 수면 법선. FFT로 바꿀 때도 이 서명(변위 전 XZ, 시각, 화면 발자국)을 유지한다(계획 4절).
float3 EvaluateWaterSurfaceNormal(float3 vertexNormal, float2 restXZ, float time, bool useWaves)
{
    float3 normal = normalize(vertexNormal);
    const float2 footprintDx = ddx(restXZ);
    const float2 footprintDy = ddy(restXZ);
    [branch] if (useWaves)
        normal = normalize(EvaluateOcean(restXZ, time, footprintDx, footprintDy).Normal);
    return normal;
}

// 시선 경로 길이(m)에 대한 채널별 Beer-Lambert 투과율. extinction = absorption + backscattering(1/m). 전방 산란은 바닥 상을 흐릴 뿐 빛을 거의 잃지 않아 뺀다.
float3 WaterTransmittance(float3 extinction, float pathLength)
{
    return exp(-extinction * max(pathLength, 0.0f));
}

// 물속에서 다시 수면 밖으로 나오는 빛. 해양 광학 근사 R = 0.33 * bb / (a + bb)를 쓴다(bb: 후방 산란 계수).
// 전방으로 흩어진 빛은 대부분 흡수되므로 전체 산란이 아니라 후방 산란만 되돌아온다.
// shortcut: 깊이별 태양 감쇠·위상 함수 없음, R3(VW0)에서 수직 경로 감쇠와 전방 산란으로 바꾼다.
float3 WaterInscatter(float3 absorption, float backscattering, float3 transmittance, float3 legacyZenith)
{
    const float3 albedo = 0.33f * backscattering / max(absorption + backscattering, 1.0e-4f);
    float3 incident = SampleWaterSky(float3(0.0f, 1.0f, 0.0f), 1.0f, legacyZenith) * (1.0f - WATER_F0);
    if (waterLighting.HasSceneLighting != 0u)
        incident += waterLighting.SunColor * (waterLighting.SunIntensity * saturate(waterLighting.SunDirection.y) * (1.0f / 3.14159265f));
    return albedo * incident * (1.0f - transmittance);
}

float WaterFresnel(float nDotV)
{
    return WATER_F0 + (1.0f - WATER_F0) * pow(1.0f - saturate(nDotV), 5.0f);
}

// 태양·달 정반사(GGX + Schlick, Kelemen 가시성 근사). 러프니스가 반짝임 크기를 정한다.
float3 WaterSunSpecular(float3 normal, float3 viewDirection, float roughness)
{
    if (waterLighting.HasSceneLighting == 0u)
        return 0.0f;
    const float alpha = max(roughness * roughness, 0.0025f);
    const float alpha2 = alpha * alpha;
    float3 result = 0.0f;
    [unroll] for (int i = 0; i < 2; ++i)
    {
        const float3 l = i == 0 ? waterLighting.SunDirection : waterLighting.MoonDirection;
        const float3 radiance = i == 0 ? waterLighting.SunColor * waterLighting.SunIntensity : waterLighting.MoonColor * waterLighting.MoonIntensity;
        const float nDotL = saturate(dot(normal, l));
        if (nDotL <= 0.0f)
            continue;
        const float3 h = normalize(l + viewDirection);
        const float nDotH = saturate(dot(normal, h));
        const float lDotH = saturate(dot(l, h));
        const float d = nDotH * nDotH * (alpha2 - 1.0f) + 1.0f;
        const float distribution = alpha2 / (3.14159265f * d * d);
        result += radiance * (distribution * WaterFresnel(lDotH) * nDotL / max(4.0f * lDotH * lDotH, 1.0e-3f));
    }
    return result;
}

#endif
