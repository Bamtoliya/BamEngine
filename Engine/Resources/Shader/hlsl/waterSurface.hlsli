// 새 물 경로(WaterRenderingRebuildPlan R1)의 표면·광학 함수. 스타일라이즈 변형 PS도 이 모듈을 include해 같은 물리 기반 값을 출발점으로 쓴다.
// 장면 바인딩(굴절·위치 버퍼, 하늘, 대기)은 waterLighting.hlsli를 그대로 쓴다.
#ifndef BAM_WATER_SURFACE_HLSLI
#define BAM_WATER_SURFACE_HLSLI

#include "waterLighting.hlsli"
#include "oceanWaves.hlsli"

// 물의 수직 입사 반사율((1.33-1)/(1.33+1))^2.
static const float WATER_F0 = 0.02f;

// 잔물결 기울기 맵(머티리얼 슬롯 0). Tools/Scripts/generate_water_ripple_slope.py가 굽는다(계획 3.5절).
// R·G: 정규화 기울기(∂h/∂u, ∂h/∂v, ±3), B: 평균 제곱 기울기 ÷ 9(밉에서 픽셀 안 분산 계산용), A: 1(유효). 바람 = +u, 전체 평균 제곱 기울기 1.
// 손으로 그린 스타일 맵도 이 형식을 따라야 한다. 비어 있으면(null SRV, A = 0) 잔물결을 건너뛴다.
Texture2D g_WaterRippleSlope : register(t0, space1);
SamplerState g_WaterRippleSampler : register(s0, space1);
// 거품 맵(머티리얼 슬롯 1). Tools/Scripts/generate_water_foam_caustics.py가 굽는다(계획 3.9절).
// R: 거품 밀도 순위(0~1 균등 분포), G·B: 예약(0), A: 1. 비어 있으면(A = 0) 거품을 건너뛴다. 커스틱은 슬롯 0 잔물결 맵의 곡률로 계산한다(3.10절).
Texture2D g_WaterFoamCaustics : register(t1, space1);
SamplerState g_WaterFoamCausticsSampler : register(s1, space1);

// 해수 거품의 가시광 반사율(약 0.5~0.6). 램버트로 본다.
static const float WATER_FOAM_ALBEDO = 0.6f;
// 거품이 덮을 수 있는 최대 면적. 실제 거품은 짙어도 방울 막 사이로 물이 보인다.
static const float WATER_FOAM_MAX_COVERAGE = 0.8f;

// 풍향 기준 층 좌표(u = 진행 방향, v = 수직)로 돌리는 행렬. 잔물결·거품·커스틱이 같은 두 층 배치(풍향 −20°, +26°)를 쓴다.
float2x2 WaterLayerRotation(float2 wind, uint layer)
{
    const float angle = layer == 0 ? -0.349066f : 0.453786f;
    const float2 dir = float2(wind.x * cos(angle) - wind.y * sin(angle), wind.x * sin(angle) + wind.y * cos(angle));
    return float2x2(dir.x, dir.y, -dir.y, dir.x);
}

// 잔물결 세기를 흔드는 큰 덩어리 바람 얼룩(0.35~1.65배, 평균 약 1). 잔물결 법선과 커스틱이 같은 값을 써서 수면 얼룩과 바닥 무늬가 맞는다.
float WaterRippleGust(float2 xz, float2 wind, float time)
{
    const float2 p = xz - wind * (2.0f * time);
    return lerp(0.35f, 1.65f, WaterValueNoise2D(p * 0.03f) * 0.65f + WaterValueNoise2D(p * 0.11f + 17.0f) * 0.35f);
}

// 잔물결 층 UV. 층은 대표 파장(타일/32)의 심해 위상 속도로 층의 +u(풍향 기준 회전) 쪽으로 흐른다.
float2 WaterRippleLayerUV(float2x2 toLayer, float2 xz, float tile, float time)
{
    const float speed = sqrt(9.81f * tile / (32.0f * 6.2831853f));
    return (mul(toLayer, xz) - float2(speed * time, 0.0f)) / tile;
}

struct WaterSurfaceSample
{
    float3 Normal;
    float SlopeVariance; // 화면에서 표현하지 못한 평균 제곱 기울기. WaterEffectiveRoughness로 러프니스에 더한다.
    // 픽셀에서 다시 평가한 정점 대역 파도의 야코비안(1 미만이면 모임)과 정지 수면 대비 높이(m). 파도가 꺼져 있으면 1, 0.
    // 거품은 메시 해상도와 무관하도록 정점 보간값 대신 이 값을 쓴다(꼭짓점 4개 평면에서도 같은 결과).
    float Jacobian;
    float Elevation;
};

// 수면 법선. 정점 대역 거스트너를 픽셀에서 다시 평가하고, 같은 스펙트럼 꼬리로 구운 잔물결 기울기 맵 두 층을 더한다.
// 화면 픽셀보다 짧은 파도의 기울기 분산은 SlopeVariance로 넘긴다(정점 대역은 해석적 페이드, 잔물결은 밉의 B − |RG|²).
// FFT로 바꿀 때도 이 서명(변위 전 XZ, 시각, 화면 발자국은 내부 ddx/ddy)을 유지한다(계획 4절).
// rippleStrength: 잔물결과 표현 밖 물결의 기울기 배율(머티리얼). 1이 스펙트럼 그대로다.
// waveScale: 정점 대역 파도의 진폭 배율(R6c-3 수심 감쇠, VS와 같은 값). 잔물결은 줄이지 않는다.
WaterSurfaceSample EvaluateWaterSurfaceGrad(float3 vertexNormal, float2 restXZ, float time, bool useWaves, float rippleStrength,
    float waveScale, float2 footprintDx, float2 footprintDy)
{
    WaterSurfaceSample result;
    result.Normal = normalize(vertexNormal);
    const float strength = max(rippleStrength, 0.0f);
    result.SlopeVariance = waterLighting.OceanUnresolvedSlopeVariance * strength * strength;
    result.Jacobian = 1.0f;
    result.Elevation = 0.0f;
    [branch] if (useWaves)
    {
        const OceanSurface ocean = EvaluateOcean(restXZ, time, footprintDx, footprintDy, waveScale);
        result.Normal = normalize(ocean.Normal);
        result.SlopeVariance += ocean.FilteredSlopeVariance;
        result.Jacobian = ocean.Jacobian;
        result.Elevation = ocean.Offset.y;
    }
    [branch] if (strength <= 0.0f)
        return result;

    const float4 ripple = waterLighting.OceanRipple;
    const float2 wind = normalize(ripple.xy + float2(1.0e-5f, 0.0f));
    const float amplitude = strength * WaterRippleGust(restXZ, wind, time) * sqrt(max(ripple.z, 0.0f) * 0.5f);

    // 2D 해안선 SDF(절벽·수변 바위): 벽 근접 시 입사 잔물결 감쇠 + 반사 잔물결(Clapotis) + 벽 접선 유동 우회 + 반사 파문
    const float4 shore = SampleWaterShoreSdf(restXZ);
    const float shoreDist = max(shore.x, 0.0f);
    const float2 shoreN = shore.yz; // 벽 → 물 단위 법선
    const float wallProx = (shore.w > 0.001f) ? (smoothstep(5.5f, 0.0f, shoreDist) * shore.w) : 0.0f;
    const float wallFacing = (wallProx > 0.001f) ? saturate(-dot(wind, shoreN)) : 0.0f;
    const float shoreReflStrength = clamp(waterLighting.ShoreReflectStrength, 0.0f, 1.5f);
    const float incidentAtten = 1.0f - wallProx * lerp(0.18f, 0.48f, wallFacing);

    float2 slope = -result.Normal.xz / max(result.Normal.y, 0.05f);
    [unroll] for (uint i = 0; i < 2; ++i)
    {
        const float tile = max(ripple.w, 0.5f) * (i == 0 ? 1.0f : 1.618034f);
        const float2x2 toLayer = WaterLayerRotation(wind, i);
        const float2 uv = WaterRippleLayerUV(toLayer, restXZ, tile, time);
        const float4 texel = g_WaterRippleSlope.SampleGrad(g_WaterRippleSampler, uv, mul(toLayer, footprintDx) / tile,
            mul(toLayer, footprintDy) / tile);
        if (texel.a < 0.5f)
            continue;
        const float2 layerSlope = (texel.rg * 2.0f - 1.0f) * 3.0f;
        const float layerAmp = amplitude * incidentAtten;
        slope += mul(transpose(toLayer), layerSlope) * layerAmp;
        result.SlopeVariance += max(texel.b * 9.0f - dot(layerSlope, layerSlope), 0.0f) * layerAmp * layerAmp;
    }

    // 절벽·바위 근접 반사 잔물결 + 벽 접선 우회 흐름(Dual-Phase 유계 이류로 장시간 구동 시 패턴 왜곡 0%)
    [branch] if (wallProx > 0.01f && shoreReflStrength > 0.01f)
    {
        const float2 rawTangent = float2(-shoreN.y, shoreN.x);
        const float2 shoreT = (dot(wind, rawTangent) >= 0.0f) ? rawTangent : -rawTangent;
        const float2 reflDir = normalize(wind - 2.0f * min(dot(wind, shoreN), 0.0f) * shoreN + shoreN * 0.25f);
        const float2 deflectDir = normalize(lerp(reflDir, shoreT, 0.35f + 0.30f * (1.0f - wallFacing)));

        const float tileRefl = max(ripple.w, 0.5f) * 0.85f;
        const float phaseSpeed = sqrt(9.81f * tileRefl / (32.0f * 6.2831853f)) * 1.15f;
        const float flowPeriod = 2.8f;
        const float ph0 = frac(time / flowPeriod);
        const float ph1 = frac(ph0 + 0.5f);
        const float phW = 0.5f - 0.5f * cos(6.2831853f * ph0);

        const float2 uv0 = (restXZ - deflectDir * (phaseSpeed * ph0 * flowPeriod)) / tileRefl;
        const float2 uv1 = (restXZ - deflectDir * (phaseSpeed * ph1 * flowPeriod)) / tileRefl + float2(0.37f, 0.61f);
        const float4 t0 = g_WaterRippleSlope.SampleGrad(g_WaterRippleSampler, uv0, footprintDx / tileRefl, footprintDy / tileRefl);
        const float4 t1 = g_WaterRippleSlope.SampleGrad(g_WaterRippleSampler, uv1, footprintDx / tileRefl, footprintDy / tileRefl);
        if (t0.a >= 0.5f && t1.a >= 0.5f)
        {
            const float2 s0 = (t0.rg * 2.0f - 1.0f) * 3.0f;
            const float2 s1 = (t1.rg * 2.0f - 1.0f) * 3.0f;
            const float2 reflSlope = lerp(s1, s0, phW);
            const float reflWeight = wallProx * lerp(0.38f, 0.95f, wallFacing) * shoreReflStrength;
            const float reflAmp = amplitude * reflWeight;
            slope += reflSlope * reflAmp;
            const float reflVar = lerp(max(t1.b * 9.0f - dot(s1, s1), 0.0f), max(t0.b * 9.0f - dot(s0, s0), 0.0f), phW);
            result.SlopeVariance += reflVar * reflAmp * reflAmp;
        }

        // 벽면에서 바깥으로 되튕겨 나오는 반사 파문(Outgoing Clapotis) + 벽면 철썩임(Swash) 기울기
        const float nBreak = WaterValueNoise2D(restXZ * 0.48f + shoreT * (time * 0.25f));
        const float nFine = WaterValueNoise2D(restXZ * 1.35f - shoreN * (time * 0.35f) + 11.7f);
        const float distFade = smoothstep(4.6f, 0.0f, shoreDist) * shore.w;
        const float outWave = cos(shoreDist * 4.4f - time * 3.2f + nBreak * 3.4f + nFine * 1.4f);
        const float crossWave = cos(dot(restXZ, shoreT) * 2.1f - time * 1.9f + nBreak * 2.8f) * 0.45f;
        const float swashAmp = distFade * lerp(0.06f, 0.16f, wallFacing) * shoreReflStrength * saturate(strength);
        slope += shoreN * (outWave * swashAmp) + shoreT * (crossWave * swashAmp * 0.45f);
    }

    result.Normal = normalize(float3(-slope.x, 1.0f, -slope.y));
    return result;
}

WaterSurfaceSample EvaluateWaterSurface(float3 vertexNormal, float2 restXZ, float time, bool useWaves, float rippleStrength, float waveScale)
{
    return EvaluateWaterSurfaceGrad(vertexNormal, restXZ, time, useWaves, rippleStrength, waveScale, ddx(restXZ), ddy(restXZ));
}

// 머티리얼 러프니스에 표현하지 못한 기울기 분산을 더한다. GGX α ≈ Beckmann 기울기 RMS로 보고 α² = α_material² + 분산.
float WaterEffectiveRoughness(float roughness, float slopeVariance)
{
    const float alpha = roughness * roughness;
    return sqrt(sqrt(alpha * alpha + max(slopeVariance, 0.0f)));
}

// 시선 경로 길이(m)에 대한 채널별 Beer-Lambert 투과율. extinction = absorption + backscattering(1/m). 전방 산란은 바닥 상을 흐릴 뿐 빛을 거의 잃지 않아 뺀다.
float3 WaterTransmittance(float3 extinction, float pathLength)
{
    return exp(-extinction * max(pathLength, 0.0f));
}

// 수심 z(m)에 있는 바닥이 보이기까지 빛이 물속을 지나는 길이(R3): 햇빛이 z까지 내려오는 길(z / μ_down) + 바닥에서 굴절된 시선을 따라 올라오는 길(z / μ_view).
// 굴절된 햇빛은 임계각(48.6°) 안으로 들어와 μ_down ≥ 0.66이다. 하늘빛도 같은 값으로 본다.
// 수심이 같으면 경로도 같으므로, 같은 깊이의 산란 몫도 이 경로의 투과율 T로 (1 - T)만큼 쌓인다(WaterInscatter).
// shortcut: 내려오는 빛은 태양 방향 하나로 본다(하늘 확산광의 평균 코사인 약 0.8과의 차이 무시), 흐린 날 하늘빛 비중이 크면 섞는다.
float WaterTwoWayPath(float3 normal, float3 viewDirection, float verticalDepth)
{
    const float eta = 1.0f / 1.333f;
    const float viewCosine = max(-refract(-viewDirection, normal, eta).y, 0.2f);
    const float sunCosine = waterLighting.HasSceneLighting != 0u ? saturate(waterLighting.SunDirection.y) : 1.0f;
    const float downCosine = sqrt(1.0f - (1.0f - sunCosine * sunCosine) * eta * eta);
    return max(verticalDepth, 0.0f) * (1.0f / viewCosine + 1.0f / downCosine);
}

// 물속에서 다시 수면 밖으로 나오는 빛. 해양 광학 근사 R = 0.33 * bb / (a + bb)를 쓴다(bb: 후방 산란 계수).
// 전방으로 흩어진 빛은 대부분 흡수되므로 전체 산란이 아니라 후방 산란만 되돌아온다.
// transmittance는 WaterTwoWayPath의 왕복 경로 투과율이다. 얕을수록 산란이 적고 깊을수록 R로 수렴한다.
// shortcut: 위상 함수 없음(등방 후방 산란), 태양 쪽 전방 산란 광채가 필요해지면 추가한다.
// 수평면에 내리는 하늘·태양 복사를 π로 나눈 값. 램버트 면(반사율 ρ)의 밝기는 ρ × 이 값이다. 하늘은 천정 방향 하나로 근사한다.
float3 WaterDownwelling(float3 legacyZenith)
{
    float3 incident = SampleWaterSurfaceSky(float3(0.0f, 1.0f, 0.0f), 1.0f, legacyZenith);
    if (waterLighting.HasSceneLighting != 0u)
        incident += waterLighting.SunColor * (waterLighting.SunIntensity * saturate(waterLighting.SunDirection.y) * (1.0f / 3.14159265f));
    return incident;
}

// 거품 층의 밝기(R5c-2 & U1-4). 햇빛은 수면 법선에 감싼 램버트(wrap 0.32)·직사광 차폐(sunShadow) + 3D 기포 쿠션 높이장(foamHeight) 틈새 AO를 반영한다.
float3 WaterFoamRadianceShadowed(float3 normal, float thickness, float foamHeight, float3 extinction, float3 legacyZenith, float sunShadow)
{
    const float vis = saturate(sunShadow);
    float3 incident = SampleWaterSurfaceSky(float3(0.0f, 1.0f, 0.0f), 1.0f, legacyZenith) * lerp(0.80f, 1.0f, vis);
    if (waterLighting.HasSceneLighting != 0u)
    {
        const float wrap = 0.32f;
        const float sun = saturate((dot(normal, waterLighting.SunDirection) + wrap) / (1.0f + wrap)) * saturate(waterLighting.SunDirection.y * 4.0f);
        incident += waterLighting.SunColor * (waterLighting.SunIntensity * sun * vis * (1.0f / 3.14159265f));
    }
    const float creviceAO = lerp(1.0f, lerp(0.84f, 1.06f, saturate(foamHeight)), saturate(thickness * 1.15f));
    return WATER_FOAM_ALBEDO * incident * lerp(exp(-extinction * 0.22f), 1.0f.xxx, saturate(thickness)) * creviceAO;
}

float3 WaterFoamRadiance(float3 normal, float thickness, float foamHeight, float3 extinction, float3 legacyZenith)
{
    return WaterFoamRadianceShadowed(normal, thickness, foamHeight, extinction, legacyZenith, 1.0f);
}

float3 WaterFoamRadiance(float3 normal, float thickness, float3 extinction, float3 legacyZenith)
{
    return WaterFoamRadianceShadowed(normal, thickness, lerp(0.55f, 0.92f, saturate(thickness)), extinction, legacyZenith, 1.0f);
}

// 호수·강(ResolveVolume)과 폭포·수막·물보라 패스가 100% 동일한 고도 감쇠 및 태양 전방 산란(Henyey-Greenstein g=0.62) 안개 색감을 공유하도록 하는 통합 헬퍼
float3 ApplyUnifiedVolumetricFog(
    float3 color,
    float3 worldPos,
    float3 cameraPos,
    float4 fogSettings,
    float3 fogBaseColor,
    float3 toSun,
    float3 sunColor,
    float sunIntensity,
    float sunScattering)
{
    if (fogSettings.x <= 0.0f)
        return color;

    const float3 rayVec = worldPos - cameraPos;
    const float rawDist = length(rayVec);
    if (rawDist <= 1.0e-4f)
        return color;

    const float3 rayDir = rayVec / rawDist;
    const float fogDist = min(rawDist, max(fogSettings.w, 0.0f));
    const float3 endPos = cameraPos + rayDir * fogDist;

    // ResolveVolume(IntegrateFogRange)와 동일한 (FogHeight - sampleY) * HeightFalloff 고도 적분(2점 평균)
    const float yNear = lerp(cameraPos.y, endPos.y, 0.25f);
    const float yFar = lerp(cameraPos.y, endPos.y, 0.75f);
    const float dNear = min(fogSettings.x * exp(clamp((fogSettings.y - yNear) * fogSettings.z, -16.0f, 8.0f)), 2.0f);
    const float dFar = min(fogSettings.x * exp(clamp((fogSettings.y - yFar) * fogSettings.z, -16.0f, 8.0f)), 2.0f);
    const float fogT = saturate(exp(-0.5f * (dNear + dFar) * fogDist));

    const float g = 0.62f;
    const float cosine = dot(rayDir, normalize(toSun + float3(0.0f, 1.0e-5f, 0.0f)));
    const float phase = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * cosine, 0.05f), 1.5f);
    const float3 ambient = fogBaseColor * 0.58f;
    const float3 sunInscatter = sunColor * (phase * max(sunIntensity, 0.0f) * max(sunScattering, 0.0f));
    return color * fogT + (ambient + sunInscatter) * (1.0f - fogT);
}

float3 WaterInscatter(float3 absorption, float backscattering, float3 transmittance, float3 legacyZenith)
{
    const float3 albedo = 0.33f * backscattering / max(absorption + backscattering, 1.0e-4f);
    return albedo * WaterDownwelling(legacyZenith) * (1.0f - WATER_F0) * (1.0f - transmittance);
}

float WaterOrganicHash21(float2 p)
{
    // Use exact integer lattice corners rather than context-dependent float hashes.
    const uint2 cell = asuint(int2(p));
    uint h = cell.x * 0x8da6b343u ^ cell.y * 0xd8163841u;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    h ^= h >> 16u;
    return float(h >> 8u) * (1.0f / 16777216.0f);
}

float WaterOrganicNoise2D(float2 p)
{
    const float2 i = floor(p);
    const float2 u = frac(p);
    const float2 f = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
    const float a = WaterOrganicHash21(i);
    const float b = WaterOrganicHash21(i + float2(1.0f, 0.0f));
    const float c = WaterOrganicHash21(i + float2(0.0f, 1.0f));
    const float d = WaterOrganicHash21(i + float2(1.0f, 1.0f));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float WaterOrganicBubbleFbm(float2 p, float time)
{
    static const float2x2 kRot = float2x2(0.80f, -0.60f, 0.60f, 0.80f);
    float2 q = p;
    const float n0 = WaterOrganicNoise2D(q + float2(0.14f, -0.11f) * time);
    q = mul(kRot, q * 2.07f) + float2(5.3f, 2.7f);
    const float n1 = WaterOrganicNoise2D(q - float2(0.21f, 0.16f) * time);
    q = mul(kRot, q * 2.13f) + float2(11.9f, 7.1f);
    const float n2 = WaterOrganicNoise2D(q + float2(0.29f, 0.24f) * time);
    q = mul(kRot, q * 1.97f) + float2(3.7f, 16.3f);
    const float n3 = WaterOrganicNoise2D(q - float2(0.35f, -0.27f) * time);
    return n0 * 0.40f + n1 * 0.30f + n2 * 0.19f + n3 * 0.11f;
}

// 해안·접촉·쇄파 거품의 덮임 배율(0~2, 평균 약 1). 3개 비조화 스케일(약 8 m, 2.7 m, 0.9 m)이 서로 다른 방향으로 흘러 반복 타일을 깬다.
float WaterFoamPatchiness(float2 xz, float time)
{
    static const float2x2 kRot = float2x2(0.80f, -0.60f, 0.60f, 0.80f);
    const float nMacro = WaterOrganicNoise2D(xz * 0.13f + float2(0.04f, -0.03f) * time);
    const float nMid   = WaterOrganicNoise2D(mul(kRot, xz * 0.37f) + float2(0.09f, 0.06f) * time + 4.3f);
    const float nFine  = WaterOrganicNoise2D(xz * 1.07f - float2(0.06f, 0.15f) * time + 11.7f);
    const float n = nMacro * 0.44f + nMid * 0.36f + nFine * 0.20f;
    return 2.0f * smoothstep(0.24f, 0.76f, n);
}

// U1-4 다채널 3단계 유기적 거품 마스크(Thick Cream -> Tearing Lace -> Dispersing Micro Flecks):
// R(와류 워프된 매크로 기포 군집), G(외곽 미세 포말 알갱이), B(3D 거품 쿠션 높이장)를 결합한다.
float WaterFoamMaskGrad(float2 restXZ, float time, float coverage, float2 footprintDx, float2 footprintDy,
    out float thickness, out float foamHeight)
{
    thickness = 0.0f;
    foamHeight = 0.5f;
    static const float2x2 kWarpRot = float2x2(0.80f, -0.60f, 0.60f, 0.80f);
    const float2 wind = normalize(waterLighting.OceanRipple.xy + float2(1.0e-5f, 0.0f));
    const float baseTile = max(waterLighting.OceanRipple.w, 0.5f) * 0.52f;

    const float2 warpMacro = float2(
        WaterOrganicNoise2D(restXZ * 0.19f + float2(0.06f, -0.045f) * time),
        WaterOrganicNoise2D(mul(kWarpRot, restXZ * 0.26f) + float2(-0.055f, 0.075f) * time + float2(4.1f, 8.3f))) - 0.5f;
    const float2 warpMicro = float2(
        WaterOrganicNoise2D(restXZ * 0.74f - float2(0.11f, 0.09f) * time + float2(11.7f, 2.9f)),
        WaterOrganicNoise2D(mul(kWarpRot, restXZ * 0.89f) + float2(0.10f, -0.12f) * time + float2(6.4f, 15.2f))) - 0.5f;
    const float2 warpedXZ = restXZ + warpMacro * (baseTile * 1.20f) + warpMicro * (baseTile * 0.36f);

    float3 ch0 = 0.0f.xxx;
    float3 ch1 = 0.0f.xxx;
    float texels = 0.0f;
    [unroll] for (uint i = 0; i < 2; ++i)
    {
        const float tile = baseTile * (i == 0 ? 1.0f : 1.7320508f);
        const float2x2 toLayer = WaterLayerRotation(wind, i);
        const float2 drift = (i == 0) ? float2(0.21f * time, -0.06f * time) : float2(-0.17f * time, 0.27f * time);
        const float2 uv = (mul(toLayer, warpedXZ) - drift) / tile;
        const float2 dx = mul(toLayer, footprintDx) / tile;
        const float2 dy = mul(toLayer, footprintDy) / tile;
        const float4 texel = g_WaterFoamCaustics.SampleGrad(g_WaterFoamCausticsSampler, uv, dx, dy);
        if (texel.a < 0.5f)
            return 0.0f;
        if (i == 0u) ch0 = texel.rgb;
        else         ch1 = texel.rgb;
        texels = max(texels, max(length(dx), length(dy)) * 512.0f);
    }
    if (coverage <= 0.0f)
        return 0.0f;

    const float organicFbm = WaterOrganicBubbleFbm(warpedXZ / max(baseTile * 0.88f, 0.35f), time * 0.80f);
    const float macroClump = smoothstep(0.14f, 0.86f,
        WaterOrganicNoise2D(warpedXZ * 0.15f + float2(0.032f, -0.024f) * time) * 0.58f +
        WaterOrganicNoise2D(mul(kWarpRot, warpedXZ * 0.47f) - float2(0.050f, 0.042f) * time + 9.2f) * 0.42f);

    const float effCoverage = saturate(min(coverage, WATER_FOAM_MAX_COVERAGE) * lerp(0.45f, 1.35f, macroClump));
    if (effCoverage <= 1.0e-4f)
        return 0.0f;

    const float macroLace = saturate(sqrt(max(ch0.r * ch1.r, 0.0f)) * 0.56f + (0.5f * (ch0.r + ch1.r)) * 0.44f);
    const float hasMicro = step(0.01f, ch0.g + ch1.g);
    const float microFroth = lerp(organicFbm, saturate(sqrt(max(ch0.g * ch1.g, 0.0f)) * 0.62f + max(ch0.g, ch1.g) * 0.38f), hasMicro);
    const float pillowHeight = lerp(macroLace, 0.5f * (ch0.b + ch1.b), step(0.01f, ch0.b + ch1.b));

    const float far = saturate(log2(max(texels, 1.0f)) / 5.5f);
    const float creamBlend = smoothstep(0.36f, 0.76f, effCoverage);
    const float laceBlend  = smoothstep(0.08f, 0.44f, effCoverage);

    const float stageDensity = lerp(
        microFroth * 0.58f + organicFbm * 0.42f,
        lerp(macroLace * 0.52f + organicFbm * 0.48f, pillowHeight * 0.45f + macroLace * 0.35f + organicFbm * 0.20f, creamBlend),
        laceBlend);

    const float threshold = lerp(0.78f, 0.20f, sqrt(effCoverage));
    const float softness = 0.095f + 0.32f * far;
    thickness = lerp(saturate((stageDensity - threshold) / max(1.0f - threshold, 0.08f)), 0.85f, far);
    foamHeight = lerp(saturate(pillowHeight * 0.68f + microFroth * 0.32f), 0.78f, far);
    return smoothstep(threshold - softness, threshold + softness, stageDensity) * saturate(effCoverage * 14.0f) * lerp(0.36f, 0.96f, thickness);
}

float WaterFoamMask(float2 restXZ, float time, float coverage, out float thickness, out float foamHeight)
{
    return WaterFoamMaskGrad(restXZ, time, coverage, ddx(restXZ), ddy(restXZ), thickness, foamHeight);
}

float WaterFoamMask(float2 restXZ, float time, float coverage, out float thickness)
{
    float unusedHeight = 0.5f;
    return WaterFoamMaskGrad(restXZ, time, coverage, ddx(restXZ), ddy(restXZ), thickness, unusedHeight);
}

// 잔물결 맵 밉 L에서 한 텍셀 차분으로 잰 곡률 RMS의 log2(층 UV 단위). generate_water_ripple_slope.py 맵에서 잰 값이다(계획 3.10절).
// 0~4번 밉은 약 300 · 2^-L이고, 그 위는 맵의 저주파 자름(타일당 4주기) 때문에 빨리 줄어든다.
static const float WATER_RIPPLE_CURVATURE_LOG2[8] = { 8.21f, 7.37f, 6.31f, 5.26f, 4.21f, 2.93f, 1.07f, -1.74f };
// 커스틱 목표 대비 κ(두 층을 합친 굴절 야코비안 편차의 RMS 추정). 0.5면 밝기 표준편차 약 1(이전 구운 무늬와 비슷), 접힘 1% 미만이다.
static const float WATER_CAUSTIC_FOCUS = 0.5f;

float WaterRippleCurvature(float lod)
{
    const float l = clamp(lod, 0.0f, 7.0f);
    const uint i = min((uint)l, 6u);
    return exp2(lerp(WATER_RIPPLE_CURVATURE_LOG2[i], WATER_RIPPLE_CURVATURE_LOG2[i + 1], l - (float)i));
}

// 바닥에 맺히는 커스틱 배율(평균 1). 수면 기울기 s는 굴절된 햇빛을 바닥(수심 z)에서 수평으로 0.25·z·s만큼 옮기므로(η = 1.333, 수직 입사 근사)
// 바닥 밝기는 1 / |det(I + 0.25·z·H)|다(H: 수면 높이의 곡률). H는 잔물결 법선과 같은 두 층(크기·방향·속도·바람 얼룩)의 기울기 맵을
// 한 텍셀 차분해 더한다. 두 층이 서로 다르게 흐르므로 합친 곡률의 행렬식이 비선형으로 바뀌어 무늬가 미끄러지지 않고 모양이 변한다.
// 깊을수록 초점 거리가 긴(파장이 긴) 대역이 맺히므로 대비가 WATER_CAUSTIC_FOCUS가 되는 밉을 골라 그 대역만 읽는다.
// 얕으면 0번 밉에서도 대비가 작아 약하고, 화면에서 작으면 발자국 밉이 더 거칠어 평균 1로 수렴한다.
// 발자국을 넘기지 않는 형은 균일한 흐름에서 부른다(내부에서 ddx/ddy를 쓴다).
// shortcut: 광선 하나 근사(초점을 지나 겹친 광선의 합 없음, 바닥점 = 출발점이라 무늬가 변위만큼 어긋남), 깊은 물 무늬가 부족하면 광자 뿌리기로 바꾼다.
// shortcut: 바닥 밝기 전체(하늘빛·그림자 포함)에 곱한다(햇빛 몫만 골라내지 못함), 조명 버퍼를 나눠 받으면 햇빛에만 곱한다.
// shortcut: 정점 대역(거스트너) 파도의 곡률은 넣지 않는다, 얕은 해안에서 큰 파도의 커스틱이 필요하면 해석적 곡률을 더한다.
// footprintDx·Dy: 화면 한 픽셀이 덮는 수면 XZ 변화(m). 미분을 못 쓰는 곳(반복문·분기, 대기 패스의 빛줄기)에서 직접 넘긴다.
float WaterCaustics(float3 bottomPosition, float bottomDepth, float time, float strength, float rippleStrength,
    float2 footprintDx, float2 footprintDy)
{
    const float3 sun = waterLighting.SunDirection;
    const float3 refracted = refract(-sun, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
    const float2 surfaceXZ = bottomPosition.xz - refracted.xz * (bottomDepth / max(-refracted.y, 0.5f));
    if (strength <= 0.0f || waterLighting.HasSceneLighting == 0u || waterLighting.SunIntensity <= 0.0f || sun.y <= 0.0f)
        return 1.0f;

    const float4 ripple = waterLighting.OceanRipple;
    const float2 wind = normalize(ripple.xy + float2(1.0e-5f, 0.0f));
    const float meanAmplitude = max(rippleStrength, 0.0f) * sqrt(max(ripple.z, 0.0f) * 0.5f);
    const float amplitude = meanAmplitude * WaterRippleGust(surfaceXZ, wind, time);
    const float reach = 0.25f * min(bottomDepth, 100.0f); // 기울기 1당 바닥에서의 수평 변위(m)
    const float footprint = max(length(footprintDx), length(footprintDy)) * 512.0f;
    float2x2 curvature = 0.0f;
    float contrast = 0.0f; // 층별 κ²의 합
    [unroll] for (uint i = 0; i < 2; ++i)
    {
        const float tile = max(ripple.w, 0.5f) * (i == 0 ? 1.0f : 1.618034f);
        const float2x2 toLayer = WaterLayerRotation(wind, i);
        const float2 uv = WaterRippleLayerUV(toLayer, surfaceXZ, tile, time);
        // 층마다 κ가 목표의 1/√2가 되는 밉(곡률 RMS ≈ 300 · 2^-L). 화면 발자국 밉보다 세밀하게 읽지 않는다.
        const float focusLod = log2(max(300.0f * 1.41421356f * reach * meanAmplitude / (WATER_CAUSTIC_FOCUS * tile), 1.0e-6f));
        const float lod = clamp(max(focusLod, log2(max(footprint / tile, 1.0e-6f))), 0.0f, 7.0f);
        const float texelStep = exp2(lod) / 512.0f;
        const float4 center = g_WaterRippleSlope.SampleLevel(g_WaterRippleSampler, uv, lod);
        if (center.a < 0.5f)
            return 1.0f;
        const float2 alongU = g_WaterRippleSlope.SampleLevel(g_WaterRippleSampler, uv + float2(texelStep, 0.0f), lod).rg;
        const float2 alongV = g_WaterRippleSlope.SampleLevel(g_WaterRippleSampler, uv + float2(0.0f, texelStep), lod).rg;
        const float2 du = (alongU - center.rg) * (6.0f / texelStep); // 디코드 (rg · 2 − 1) · 3의 차분 = 6 · Δrg
        const float2 dv = (alongV - center.rg) * (6.0f / texelStep);
        const float twist = 0.5f * (du.y + dv.x);
        // 층 UV → 월드: 기울기는 transpose(toLayer)로 돌리고, uv = toLayer · xz / tile이라 미분에 toLayer / tile이 붙는다.
        curvature += mul(transpose(toLayer), mul(float2x2(du.x, twist, twist, dv.y), toLayer)) * (amplitude / tile);
        const float kappa = reach * amplitude * WaterRippleCurvature(lod) / tile;
        contrast += kappa * kappa;
    }
    const float intensity = 1.0f / max(abs(determinant(float2x2(1.0f, 0.0f, 0.0f, 1.0f) + curvature * reach)), 0.1f);
    // 같은 κ에서 1/|det|의 평균(이 함수를 CPU로 옮겨 잰 값에 맞춘 다항식, 오차 10% 이내). 나눠서 바닥 평균 밝기를 보존한다.
    const float kappa = min(sqrt(contrast), 0.85f);
    const float mean = 1.0f + kappa * kappa * (-0.203f + kappa * (6.69f - 4.65f * kappa));
    const float amount = strength * smoothstep(0.0f, 0.2f, sun.y);
    return max(1.0f + amount * (intensity / mean - 1.0f), 0.0f);
}

float WaterCaustics(float3 bottomPosition, float bottomDepth, float time, float strength, float rippleStrength)
{
    const float3 refracted = refract(-waterLighting.SunDirection, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
    const float2 surfaceXZ = bottomPosition.xz - refracted.xz * (bottomDepth / max(-refracted.y, 0.5f));
    return WaterCaustics(bottomPosition, bottomDepth, time, strength, rippleStrength, ddx(surfaceXZ), ddy(surfaceXZ));
}

float WaterFresnel(float nDotV)
{
    return WATER_F0 + (1.0f - WATER_F0) * pow(1.0f - saturate(nDotV), 5.0f);
}

// 태양·달 정반사(GGX + Schlick, Kelemen 가시성 근사). 태양 시직경(0.53°) 하한을 반영해 서브픽셀 TAA 반짝임 깜빡임을 막는다.
float3 WaterSunSpecular(float3 normal, float3 viewDirection, float roughness)
{
    if (waterLighting.HasSceneLighting == 0u)
        return 0.0f;
    const float alpha = max(roughness * roughness, 0.0064f);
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

// 물속에서 수면을 지나 들어오는 햇빛(R4a, 물속 시점의 태양 광채). 거친 경계면 투과 BTDF(Walter 2007, 그림자 항 G = 1).
// 광원 쪽이 공기(η = 1), 카메라 쪽이 물(η = 1.333)이다. 반벡터 h ∝ L + 1.333·V이고, 밀한 매질로 들어오며 복사휘도가 η²배가 된다.
// V는 수면에서 카메라(물속) 방향이라 N(위쪽)과의 내적이 음수다.
float3 WaterSunTransmission(float3 normal, float3 viewDirection, float roughness)
{
    if (waterLighting.HasSceneLighting == 0u)
        return 0.0f;
    const float3 l = waterLighting.SunDirection;
    const float lDotN = dot(l, normal);
    const float vDotN = dot(viewDirection, normal);
    if (lDotN <= 0.0f || vDotN >= 0.0f)
        return 0.0f;
    const float3 h = normalize(l + 1.333f * viewDirection);
    const float lDotH = dot(l, h);
    const float vDotH = dot(viewDirection, h);
    if (lDotH * vDotH >= 0.0f) // 두 방향이 반벡터의 같은 쪽이면 굴절로 이어질 수 없다
        return 0.0f;
    const float alpha = max(roughness * roughness, 0.0025f);
    const float alpha2 = alpha * alpha;
    const float nDotH = dot(normal, h);
    const float d = nDotH * nDotH * (alpha2 - 1.0f) + 1.0f;
    const float distribution = alpha2 / (3.14159265f * d * d);
    const float denominator = lDotH + 1.333f * vDotH;
    const float btdf = abs(lDotH * vDotH) / (lDotN * -vDotN) * (1.333f * 1.333f) * (1.0f - WaterFresnel(abs(lDotH))) * distribution
        / max(denominator * denominator, 1.0e-4f);
    return waterLighting.SunColor * (waterLighting.SunIntensity * btdf * lDotN);
}

#endif
