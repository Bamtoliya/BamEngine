#ifndef BAM_CLOUD_HLSLI
#define BAM_CLOUD_HLSLI

struct VolumetricCloudData
{
    float LayerBottomAltitude;
    float LayerHeight;
    float TracingMaxDistance;
    float CloudCoverage;

    float CloudDensity;
    float WeatherScale;
    float ShapeScale;
    float DetailScale;

    float3 WindDirection;
    float WindSpeed;
    float3 CloudAlbedo;
    float ExtinctionFactor;

    float MorphSpeed;
    float PowderExtinction;
    uint EnableClouds;
    float DetailErosionStrength;
    
    float WeatherMapClearThreshold;
    float VerticalShapeStrength;
    float AmbientOcclusionStrength;
    int SunTransmittanceMaxSteps;
    int ViewRaySampleMultiplier;
    float MultipleScatteringSoftness;
    float SunShadowConeAngle;
    int CloudDebugView;
    float DebugViewStepMeters;
    float DebugLightStepMeters;
    float WeatherEvolutionStrength;
    float WindShearStrength;
};

static const float CLOUD_PI = 3.14159265359f;
static const float CLOUD_DISTANCE_FADE_START = 20000.0f;
static const float CLOUD_DISTANCE_FADE_END = 30000.0f;
static const int CLOUD_DEBUG_SHADED = 0;
static const int CLOUD_DEBUG_OPACITY = 1;
static const int CLOUD_DEBUG_SUN_TRANSMITTANCE = 2;
static const int CLOUD_DEBUG_SUN_REFERENCE = 3;
static const int CLOUD_DEBUG_DENSE_VIEW_REFERENCE = 4;
static const int CLOUD_REFERENCE_LIGHT_STEPS = 128;
static const int CLOUD_DEBUG_PLANET_SHADOW = 5;
static const int CLOUD_DEBUG_CLOUD_ONLY = 6;
static const int CLOUD_DEBUG_INTEGRATION_A = 7;
static const int CLOUD_DEBUG_INTEGRATION_B = 8;
static const int CLOUD_DEBUG_INTEGRATION_C = 9;
static const int CLOUD_DEBUG_INTEGRATION_D = 10;

float3 GetCloudWindOffset(VolumetricCloudData cloud, float time)
{
    float3 windDirection = cloud.WindDirection / max(length(cloud.WindDirection), 0.0001f);
    return windDirection * (time * cloud.WindSpeed);
}

float GetCloudDistanceWeight(float viewDistance)
{
    return 1.0f - smoothstep(CLOUD_DISTANCE_FADE_START, CLOUD_DISTANCE_FADE_END, viewDistance);
}

// 구름량 또는 강수/적설 날씨에 비례한 먹구름·적층운(Stratus/Nimbostratus) 강도
float GetCloudOvercastFactor(VolumetricCloudData cloud)
{
    float overcast = smoothstep(0.55f, 0.92f, cloud.CloudCoverage);
#ifdef BAM_COMMON_HLSL
    overcast = max(overcast, saturate(max(commonData.WeatherParams.z, commonData.WeatherParams.x * 0.70f)));
#endif
    return overcast;
}

bool IntersectSphere(float3 rayOrigin, float3 rayDir, float sphereRadius, out float t0, out float t1)
{
    float b = dot(rayOrigin, rayDir);
    float radius = length(rayOrigin);
    float c = (radius - sphereRadius) * (radius + sphereRadius);
    float d = b * b - c;
    if (d < 0.0f) { t0 = -1.0f; t1 = -1.0f; return false; }
    float sqrtD = sqrt(d);
    t0 = -b - sqrtD;
    t1 = -b + sqrtD;
    return true;
}

// 대기·구름의 기준 반지름에 대한 불투명 지표의 상대 고도.
// 씬에서 사용할 최저 카메라·지형 높이보다 낮게 설정한다.
static const float PLANET_GROUND_ALTITUDE = -1000.0f;

bool GetPlanetGroundHitDistance(float3 rayOrigin, float3 rayDir, float planetRadius, out float hitDistance)
{
    hitDistance = 0.0f;
    float groundRadius = planetRadius + PLANET_GROUND_ALTITUDE;

    // 불투명 지표 내부에서는 모든 방향이 차폐된다.
    if (length(rayOrigin) < groundRadius)
        return true;

    // 구체 밖에서 바깥쪽으로 향하는 광선은 지표에 진입하지 않는다.
    if (dot(rayOrigin, rayDir) >= 0.0f)
        return false;

    float t0, t1;
    if (!IntersectSphere(rayOrigin, rayDir, groundRadius, t0, t1) || t1 <= 0.0f)
        return false;

    // 표면에서 안쪽으로 향하는 경우의 t0 == 0도 유효한 차폐다.
    hitDistance = max(t0, 0.0f);
    return true;
}

float HenyeyGreensteinPhase(float cosAngle, float g)
{
    float g2 = g * g;
    return (1.0f - g2) / (4.0f * CLOUD_PI * pow(max(1.0f + g2 - 2.0f * g * cosAngle, 0.0001f), 1.5f));
}

float CumulusHeightGradient(float h, float cloudBase, float cloudTop, float baseNoise)
{
    float baseCut = smoothstep(cloudBase, cloudBase + 0.15f, h);
    // 약한 형상은 윗면에서 먼저 옅어지고, 짙은 봉우리는 밀도를 더 높은 곳까지 유지한다.
    float topFadeStart = cloudTop * lerp(0.58f, 0.82f, smoothstep(0.35f, 0.65f, baseNoise));
    float topRound = 1.0f - smoothstep(topFadeStart, cloudTop, h);
    return baseCut * topRound;
}

float4 SampleDynamicWeatherMap(
    float2 baseUV, VolumetricCloudData cloud, float time,
    Texture2D<float4> weatherMapTex, SamplerState smp)
{
    const float evo = saturate(cloud.WeatherEvolutionStrength);
    if (evo <= 0.001f)
        return weatherMapTex.SampleLevel(smp, baseUV, 0);

    const float2 windRaw = cloud.WindDirection.xz;
    const float windLen = length(windRaw);
    const float2 windDir = windLen > 1e-4f ? (windRaw / windLen) : float2(1.0f, 0.0f);
    const float2 windPerp = float2(-windDir.y, windDir.x);
    const float phase = time * max(cloud.MorphSpeed, 0.005f);

    // 저주파 흐름장 도메인 워프: 바람과 직교 성분으로 천천히 회전·왜곡
    const float2 warpUV = baseUV * 0.55f + windPerp * (phase * 0.06f) + float2(0.19f, 0.61f);
    const float2 flowWarp = (weatherMapTex.SampleLevel(smp, warpUV, 0).rg - 0.5f) * (0.18f * evo);

    const float4 weatherA = weatherMapTex.SampleLevel(smp, baseUV + flowWarp, 0);
    // 2차 교차 레이어: 비축 스케일·속도 차이·직교 이동으로 구름 군집이 만나 뭉치고 갈라지며 흩어지도록 함
    const float2 uvB = baseUV * 1.37f - flowWarp * 0.65f + windPerp * (phase * 0.14f)
        - windDir * (time * cloud.WindSpeed * cloud.WeatherScale * 0.35f) + float2(0.37f, 0.71f);
    const float4 weatherB = weatherMapTex.SampleLevel(smp, uvB, 0);

    // 두 레이어의 간섭 합성: 겹치는 구역은 뭉쳐서 두꺼워지고 어긋나는 구역은 자연스럽게 흩어짐
    const float4 coalesced = saturate(weatherA * 0.68f + weatherB * 0.52f - float4(0.10f, 0.08f, 0.0f, 0.0f));
    return lerp(weatherA, coalesced, evo);
}

// ── 3D 텍스처 및 2D 웨더 맵 기반 볼륨 밀도 샘플링 ──
float SampleCloudDensityLod(
    float3 pos, float layerBottom, float layerTop,
    VolumetricCloudData cloud, float3 windOffset, float time,
    Texture3D<float4> baseShapeTex, Texture2D<float4> weatherMapTex, SamplerState smp,
    float detailWeight, float macroDetailWeight)
{
    float dist = length(pos);
    float h = saturate((dist - layerBottom) / (layerTop - layerBottom));
    if (h <= 0.005f || h >= 0.995f) return 0.0f;
    float3 relPos = float3(pos.x, dist - layerBottom, pos.z);
    const float2 windXZ = cloud.WindDirection.xz;
    const float windXZLen = length(windXZ);
    const float2 windDirXZ = windXZLen > 1e-4f ? (windXZ / windXZLen) : float2(1.0f, 0.0f);
    const float3 shearOffset = float3(windDirXZ.x, 0.0f, windDirXZ.y) * (h * h * cloud.LayerHeight * 0.25f * cloud.WindShearStrength);
    float3 advectedPos = relPos - windOffset - shearOffset;
    float2 weatherUV = advectedPos.xz * cloud.WeatherScale;
    float4 weather = SampleDynamicWeatherMap(weatherUV, cloud, time, weatherMapTex, smp);
    float clearFade = 1.0f;
    float weatherMask = 1.0f;
    if (cloud.WeatherMapClearThreshold > 0.0f)
    {
        if (weather.r <= cloud.WeatherMapClearThreshold) return 0.0f;
        const float fadeSpan = min(0.18f, max(1.0f - cloud.WeatherMapClearThreshold, 0.05f));
        clearFade = smoothstep(cloud.WeatherMapClearThreshold, cloud.WeatherMapClearThreshold + fadeSpan, weather.r);
        weatherMask = smoothstep(cloud.WeatherMapClearThreshold, cloud.WeatherMapClearThreshold + 0.06f, weather.r);
    }
    float3 shapeCoord = advectedPos * cloud.ShapeScale;
    shapeCoord.y *= 0.45f;
    float phase = time * cloud.MorphSpeed;
    float3 evolutionCoord = shapeCoord * 0.25f + phase * float3(0.11f, 0.07f, 0.13f);
    float4 evolution = baseShapeTex.SampleLevel(smp, evolutionCoord, 0);
    const float overcast = GetCloudOvercastFactor(cloud);
    float growth = (evolution.r - 0.5f) * 0.5f;
    float localCoverage = saturate(weather.r * (cloud.CloudCoverage * 1.6f) + growth);
    localCoverage = saturate(lerp(localCoverage, max(localCoverage, 0.70f + weather.r * 0.30f), overcast * 0.80f)) * clearFade;
    if (cloud.CloudCoverage <= 0.0f || localCoverage <= 0.04f) return 0.0f;
    float cloudTop = max(weather.g, 0.5f);
    const float peakRise = (1.0f - cloudTop) * (0.65f * cloud.VerticalShapeStrength);
    if (h >= cloudTop + peakRise) return 0.0f;
    float3 warp = (evolution.gba - 0.5f) * 0.15f;
    float baseNoise = baseShapeTex.SampleLevel(smp, shapeCoord + warp, 0).r;
    float cloudBase = 0.0f;
    if (cloud.VerticalShapeStrength > 0.0f)
    {
        const float core = smoothstep(0.48f, 0.85f, lerp(evolution.r, baseNoise, 0.65f));
        cloudBase = (1.0f - core) * (0.18f * cloud.VerticalShapeStrength);
        cloudTop += lerp(-cloudTop * (0.20f * cloud.VerticalShapeStrength), peakRise, core);
    }
    cloudBase = lerp(cloudBase, 0.02f, overcast * 0.70f);
    float baseShape = baseNoise * CumulusHeightGradient(h, cloudBase, cloudTop, baseNoise);
    const float stratusProfile = smoothstep(0.04f, 0.22f, h) * (1.0f - smoothstep(0.52f, 0.92f, h));
    const float noisyStratus = stratusProfile * lerp(0.32f, 1.0f, baseNoise) * (0.45f + 0.55f * weather.r) * clearFade;
    baseShape = lerp(baseShape, max(baseShape, noisyStratus), overcast * 0.55f);
    // 낮은 밀도가 뭉게구름 덩어리 사이를 잇지 않도록 기본 형상을 더 깊게 깎는다.
    float densityCutoff = (1.0f - localCoverage) * 0.60f;
    float cloudShape = saturate((baseShape - densityCutoff) / (1.0f - densityCutoff));
    if (cloudShape <= 0.0f) return 0.0f;
    // 가중치가 0이면 디테일 텍스처 샘플링을 건너뛴다. 원거리에서는 중주파 에로전으로 전환해 도형 실루엣을 파쇄한다.
    const float fineErosionWeight = detailWeight * cloud.DetailErosionStrength;
    const float macroErosionWeight = macroDetailWeight * cloud.DetailErosionStrength;
    if (fineErosionWeight > 0.0f || macroErosionWeight > 0.0f)
    {
        float erosion = 0.0f;
        if (fineErosionWeight > 0.0f)
        {
            float3 detailCoord = advectedPos * cloud.DetailScale + warp * 2.0f;
            float3 detailNoise = baseShapeTex.SampleLevel(smp, detailCoord, 0).gba;
            float worley = dot(detailNoise, float3(0.625f, 0.25f, 0.125f));
            erosion += (1.0f - worley) * 0.20f * fineErosionWeight;
        }
        if (macroErosionWeight > 0.0f)
        {
            float3 macroCoord = advectedPos * (cloud.ShapeScale * 1.25f) + warp * 1.5f;
            float2 macroNoise = baseShapeTex.SampleLevel(smp, macroCoord, 0).gb;
            float macroWorley = dot(macroNoise, float2(0.70f, 0.30f));
            erosion += (1.0f - macroWorley) * 0.24f * macroErosionWeight;
        }
        cloudShape = saturate(cloudShape - erosion * (1.0f - cloudShape));
    }
    // 실루엣 근처의 밀도를 부드럽게 0으로 줄인다.
    float edgeFade = smoothstep(0.0f, 0.15f, cloudShape);
    return cloudShape * edgeFade * cloud.CloudDensity * weatherMask * lerp(1.0f, 1.40f, overcast);
}

float SampleCloudDensity(
    float3 pos, float layerBottom, float layerTop,
    VolumetricCloudData cloud, float3 windOffset, float time,
    Texture3D<float4> baseShapeTex, Texture2D<float4> weatherMapTex, SamplerState smp,
    float detailWeight)
{
    return SampleCloudDensityLod(pos, layerBottom, layerTop, cloud, windOffset, time, baseShapeTex, weatherMapTex, smp, detailWeight, 0.0f);
}

float2 ComputeCloudSunTransmittance(
    float3 pos, float3 sunDir, float planetRadius, float layerBottom, float layerTop, float extinctionCoeff,
    VolumetricCloudData cloud, float3 windOffset, float time, int maxLightSteps, float coneSlope, bool includePlanetShadow,
    Texture3D<float4> baseShapeTex, Texture2D<float4> weatherMapTex, SamplerState smp, float referenceStepMeters)
{
    const float MULTIPLE_EXTINCTION_SCALE = 0.5f;

    float groundHitDistance;
    if (includePlanetShadow && GetPlanetGroundHitDistance(pos, sunDir, planetRadius, groundHitDistance))
        return float2(0.0f, 0.0f);

    float tTop0, tTop1;
    if (!IntersectSphere(pos, sunDir, layerTop, tTop0, tTop1) || tTop1 <= 0.0f)
        return float2(1.0f, 1.0f);

    float tStart = max(tTop0, 0.0f);
    float firstEnd = tTop1;
    float secondStart = tTop1;

    float tBottom0, tBottom1;
    if (IntersectSphere(pos, sunDir, layerBottom, tBottom0, tBottom1) &&
        tBottom1 > tStart && tBottom0 < tTop1)
    {
        firstEnd = clamp(tBottom0, tStart, tTop1);
        secondStart = clamp(tBottom1, tStart, tTop1);
    }

    float firstLength = firstEnd - tStart;
    float pathLength = firstLength + (tTop1 - secondStart);
    if (pathLength <= 0.0f || extinctionCoeff <= 0.0f) return float2(1.0f, 1.0f);

    const int lightSteps = max(maxLightSteps, 2);
    float3 coneRight = float3(0.0f, 0.0f, 0.0f);
    float3 coneUp = float3(0.0f, 0.0f, 0.0f);
    if (coneSlope > 0.0f)
    {
        const float3 axis = abs(sunDir.y) < 0.95f ? float3(0, 1, 0) : float3(1, 0, 0);
        coneRight = normalize(cross(sunDir, axis));
        coneUp = cross(coneRight, sunDir);
    }
    float opticalDepth = 0.0f;
    // Keep samples within each continuous shell interval.
    for (int segment = 0; segment < 2; ++segment)
    {
        const float segmentStart = segment == 0 ? tStart : secondStart;
        const float segmentLength = segment == 0 ? firstLength : tTop1 - secondStart;
        if (segmentLength <= 0.0f) continue;
        const bool fixedStep = referenceStepMeters > 0.0f;
        const int segmentSteps = fixedStep ? int(ceil(segmentLength / max(referenceStepMeters, 1.0f))) : lightSteps;
        const float sampledLength = fixedStep ? segmentLength : min(segmentLength, 6000.0f);
        float lastDensity = 0.0f;
        [loop]
        for (int j = 0; j < segmentSteps; ++j)
        {
            float u0 = float(j) / float(lightSteps);
            float u1 = float(j + 1) / float(lightSteps);
            float s0 = sampledLength * u0 * u0;
            float s1 = sampledLength * u1 * u1;
            if (fixedStep)
            {
                s0 = float(j) * referenceStepMeters;
                s1 = min(float(j + 1) * referenceStepMeters, segmentLength);
            }
            float s = (s0 + s1) * 0.5f;
            float t = segmentStart + s;
            float3 lightPos = pos + sunDir * t;
            if (coneSlope > 0.0f)
            {
                float sinAngle, cosAngle;
                sincos(float(j) * 2.39996323f, sinAngle, cosAngle);
                const float radius = min(t * coneSlope, 300.0f) * sqrt((u0 + u1) * 0.5f);
                lightPos += radius * (cosAngle * coneRight + sinAngle * coneUp);
            }
            float density = SampleCloudDensity(
                lightPos, layerBottom, layerTop, cloud, windOffset, time, baseShapeTex, weatherMapTex, smp, 0.0f);
            lastDensity = density;
            opticalDepth += density * extinctionCoeff * (s1 - s0);
            if (opticalDepth * MULTIPLE_EXTINCTION_SCALE >= 8.0f)
                return float2(0.0f, 0.0f);
        }
        if (!fixedStep && segmentLength > sampledLength)
        {
            opticalDepth += lastDensity * 0.25f * extinctionCoeff * (segmentLength - sampledLength);
        }

    }

    // x: 단일 산란용 투과율, y: 다중 산란 근사용 투과율
    return exp(-opticalDepth * float2(1.0f, MULTIPLE_EXTINCTION_SCALE));
}

#ifdef BAM_CLOUD_SUN_CACHE_LOOKUP
float LookupCloudSunCache(float3 worldPosition, SamplerState smp, out float opticalDepth)
{
    opticalDepth = 0.0f;
    if (SunCache.CenterAndEnabled.w == 0.0f) return 0.0f;

    const float3 offset = worldPosition - SunCache.CenterAndEnabled.xyz;
    const float3 uvw = float3(dot(offset, SunCache.RightAndWidth.xyz) / SunCache.RightAndWidth.w,
        dot(offset, SunCache.UpAndHeight.xyz) / SunCache.UpAndHeight.w,
        dot(offset, SunCache.DepthAndLength.xyz) / SunCache.DepthAndLength.w) + 0.5f;
    const float3 edgeTexels = min(uvw, 1.0f - uvw) *
        float3(CLOUD_SUN_CACHE_WIDTH, CLOUD_SUN_CACHE_HEIGHT, CLOUD_SUN_CACHE_SLICES - 1u);
    const float weight = smoothstep(0.0f, 2.0f, min(edgeTexels.x, min(edgeTexels.y, edgeTexels.z)));
    if (weight <= 0.0f) return 0.0f;

    const float slice = uvw.z * float(CLOUD_SUN_CACHE_SLICES - 1u);
    const float first = floor(slice);
    const float second = min(first + 1.0f, float(CLOUD_SUN_CACHE_SLICES - 1u));
    const float row = clamp(uvw.y * float(CLOUD_SUN_CACHE_HEIGHT), 0.5f, float(CLOUD_SUN_CACHE_HEIGHT) - 0.5f);
    const float x = clamp(uvw.x, 0.5f / CLOUD_SUN_CACHE_WIDTH, 1.0f - 0.5f / CLOUD_SUN_CACHE_WIDTH);
    const float scale = 1.0f / float(CLOUD_SUN_CACHE_HEIGHT * CLOUD_SUN_CACHE_SLICES);
    const float a = CloudSunCache.SampleLevel(smp, float2(x, (row + first * CLOUD_SUN_CACHE_HEIGHT) * scale), 0);
    const float b = CloudSunCache.SampleLevel(smp, float2(x, (row + second * CLOUD_SUN_CACHE_HEIGHT) * scale), 0);
    opticalDepth = lerp(a, b, frac(slice));
    return weight;
}
#endif

// ── 언리얼 엔진 규격의 볼류메트릭 클라우드 레이마칭 ──
float4 RenderCloudLayer(
    float3 rayOrigin, float3 rayDir, float3 sunDir, float3 sunColor, float sunIntensity, float3 ambientRadiance,
    float3 moonDir, float3 moonRadiance, float time, float planetRadius, VolumetricCloudData cloud, float jitter,
    bool hitPlanet, float tPlanet0, int debugView, bool trackDistance, out float cloudDistance,
    Texture3D<float4> baseShapeTex, Texture2D<float4> weatherMapTex, SamplerState smp)
{
    cloudDistance = 0.0f;
    if (cloud.EnableClouds == 0u || cloud.CloudCoverage <= 0.0f || cloud.CloudDensity <= 0.0f ||
        cloud.LayerHeight <= 0.0f || cloud.TracingMaxDistance <= 0.0f)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }

    float layerBottom = planetRadius + cloud.LayerBottomAltitude;
    float layerTop = layerBottom + cloud.LayerHeight;

    // 바깥 구체에서 카메라 앞쪽에 존재하는 구간을 구한다.
    float tTop0, tTop1;
    if (!IntersectSphere(rayOrigin, rayDir, layerTop, tTop0, tTop1) || tTop1 <= 0.0f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float tStart = max(tTop0, 0.0f);
    float tEnd = tTop1;

    // 안쪽 구체를 제외하여 가장 가까운 연속 구름 구간을 선택한다.
    float tBottom0, tBottom1;
    if (IntersectSphere(rayOrigin, rayDir, layerBottom, tBottom0, tBottom1) && tBottom1 > tStart)
    {
        if (tBottom0 > tStart)
        {
            // 구름층 위 또는 내부에서 안쪽 구체로 들어가는 경우
            tEnd = min(tEnd, tBottom0);
        }
        else
        {
            // 구름층 아래에서 안쪽 구체를 빠져나오는 경우
            tStart = max(tStart, tBottom1);
        }
    }

    // 행성 표면 뒤에 있는 구름 구간을 제외한다.
    if (hitPlanet)
        tEnd = min(tEnd, tPlanet0);

    float maxTraceDist = min(cloud.TracingMaxDistance, CLOUD_DISTANCE_FADE_END);
    tEnd = min(tEnd, min(tStart + maxTraceDist, CLOUD_DISTANCE_FADE_END));
    if (tEnd <= tStart)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    // 2. 카메라와의 거리에 따른 적응형 스텝 수 (가까운 구름: 최대 48스텝, 먼 지평선 구름: 최대 36스텝)
    float distanceFactor = saturate(tStart / 15000.0f);
    int maxSteps = int(lerp(48.0f, 36.0f, distanceFactor));
    int minSteps = int(lerp(24.0f, 20.0f, distanceFactor));
    const float TARGET_STEP_LENGTH = lerp(60.0f, 120.0f, distanceFactor);
    float rayLength = tEnd - tStart;
    int baseSteps = clamp(int(ceil(rayLength / TARGET_STEP_LENGTH)), minSteps, maxSteps);
    const bool denseViewSampling = cloud.ViewRaySampleMultiplier > 1;
    const bool debugDenseView = debugView == CLOUD_DEBUG_DENSE_VIEW_REFERENCE;
    int marchSteps = baseSteps * (denseViewSampling ? 2 : 1) * (debugDenseView ? 2 : 1);
    float stepSize = rayLength / float(marchSteps);
    const bool integrationDebug = debugView >= CLOUD_DEBUG_INTEGRATION_A && debugView <= CLOUD_DEBUG_INTEGRATION_D;
    const bool referenceView = debugView == CLOUD_DEBUG_INTEGRATION_B || debugView == CLOUD_DEBUG_INTEGRATION_D;
    const bool referenceLight = debugView == CLOUD_DEBUG_INTEGRATION_C || debugView == CLOUD_DEBUG_INTEGRATION_D;
    if (referenceView)
    {
        stepSize = clamp(cloud.DebugViewStepMeters, 25.0f, 1000.0f);
        marchSteps = int(ceil(rayLength / stepSize));
    }
    const bool useEmptySpaceSkip = !denseViewSampling && !integrationDebug;
    const float emptyStepSize = useEmptySpaceSkip ? stepSize * 1.5f : stepSize;
    // 한 스텝이 디테일 타일 크기에 가까워지면 미세한 밀도 변화를 해상할 수 없으므로 중주파 에로전으로 전환한다.
    // Keep the detail filter comparable when changing the sample count.
    const float baseStepLength = rayLength / float(baseSteps);
    float detailTileStep = baseStepLength * cloud.DetailScale;
    float stepDetailWeight = 1.0f - smoothstep(0.5f, 1.1f, detailTileStep);
    float macroTileStep = baseStepLength * (cloud.ShapeScale * 1.25f);
    float stepMacroWeight = 1.0f - smoothstep(0.65f, 1.25f, macroTileStep);
    float cosAngle = dot(rayDir, sunDir);
    float phase = lerp(HenyeyGreensteinPhase(cosAngle, 0.76f), HenyeyGreensteinPhase(cosAngle, -0.2f), 0.30f);
    float multiplePhase = lerp(HenyeyGreensteinPhase(cosAngle, 0.38f), HenyeyGreensteinPhase(cosAngle, -0.1f), 0.30f);
    const float MULTIPLE_SCATTERING_STRENGTH = 0.35f;
    const float overcast = GetCloudOvercastFactor(cloud);
    float transmittance = 1.0f;
    float3 cloudScattering = float3(0.0f, 0.0f, 0.0f);
    float3 sunLight = sunColor * (sunIntensity * 24.0f) * cloud.CloudAlbedo * lerp(1.0f, 0.68f, overcast);
    float3 ambientLight = ambientRadiance * cloud.CloudAlbedo * lerp(1.0f, 0.50f, overcast);
    const float3 moonLight = moonRadiance * cloud.CloudAlbedo * (2.0f * HenyeyGreensteinPhase(dot(rayDir, moonDir), 0.45f));
    const bool moonEnabled = any(moonLight > 0.0001f);
    float extinctionCoeff = max(cloud.ExtinctionFactor, 0.0f) * 0.004f * lerp(1.0f, 1.45f, overcast);
    float3 windOffset = GetCloudWindOffset(cloud, time);
    const bool debugReference = debugView == CLOUD_DEBUG_SUN_REFERENCE || debugDenseView || debugView == CLOUD_DEBUG_CLOUD_ONLY;
    const int sunMaxSteps = debugReference ? CLOUD_REFERENCE_LIGHT_STEPS : cloud.SunTransmittanceMaxSteps;
    const float coneSlope = debugReference || integrationDebug ? 0.0f : tan(radians(cloud.SunShadowConeAngle));
    const float lightStepMeters = referenceLight ? clamp(cloud.DebugLightStepMeters, 25.0f, 1000.0f) : 0.0f;
    // 3. Space-Skipping 레이마칭 루프
    float currentT = integrationDebug ? tStart : tStart + jitter * stepSize;
    bool prevWasEmpty = false;
    [loop]
    for (int i = 0; i < marchSteps && currentT < tEnd; ++i)
    {
        float integrationLength = integrationDebug ? min(stepSize, tEnd - currentT) : stepSize;
        float sampleT = integrationDebug ? currentT + 0.5f * integrationLength : currentT;
        float3 pos = rayOrigin + rayDir * sampleT;
        const float distanceWeight = GetCloudDistanceWeight(sampleT);
        float detailWeight = stepDetailWeight * (1.0f - smoothstep(12000.0f, CLOUD_DISTANCE_FADE_START, sampleT));
        float macroDetailWeight = (1.0f - detailWeight) * stepMacroWeight * distanceWeight;
        float sampleDensity = SampleCloudDensityLod(
            pos, layerBottom, layerTop, cloud, windOffset, time, baseShapeTex, weatherMapTex, smp, detailWeight, macroDetailWeight);
        sampleDensity *= distanceWeight;
        if (sampleDensity <= 0.001f)
        {
            prevWasEmpty = useEmptySpaceSkip;
            currentT += emptyStepSize;
            continue;
        }
        if (prevWasEmpty)
        {
            // 빈 공간 큰 스텝 직후 구름에 진입했으면 중간 지점을 한 번 재확인해 앞면 슬라이싱을 완화한다.
            const float refinedT = currentT - 0.5f * emptyStepSize;
            const float3 refinedPos = rayOrigin + rayDir * refinedT;
            const float refinedDistWeight = GetCloudDistanceWeight(refinedT);
            const float refinedFineWeight = stepDetailWeight * (1.0f - smoothstep(12000.0f, CLOUD_DISTANCE_FADE_START, refinedT));
            const float refinedMacroWeight = (1.0f - refinedFineWeight) * stepMacroWeight * refinedDistWeight;
            const float refinedDensity = SampleCloudDensityLod(refinedPos, layerBottom, layerTop, cloud, windOffset, time,
                baseShapeTex, weatherMapTex, smp, refinedFineWeight, refinedMacroWeight) * refinedDistWeight;
            if (refinedDensity > 0.001f)
            {
                currentT = refinedT;
                sampleT = refinedT;
                pos = refinedPos;
                sampleDensity = refinedDensity;
            }
            else
            {
                integrationLength = 0.5f * emptyStepSize;
            }
            prevWasEmpty = false;
        }
        const float stepTransmittance = exp(-sampleDensity * extinctionCoeff * integrationLength);
        const float stepOpacity = (1.0f - stepTransmittance) * transmittance;
        if (trackDistance) cloudDistance += stepOpacity * sampleT;
        transmittance *= stepTransmittance;
        currentT += stepSize;
        if (debugView == CLOUD_DEBUG_OPACITY)
        {
            if (transmittance < 0.01f) break;
            continue;
        }
        // 광로 길이에 따라 태양광 투과 마칭 스텝 수를 정한다.
        if (debugView == CLOUD_DEBUG_PLANET_SHADOW)
        {
            float groundDistance;
            const float visibility = GetPlanetGroundHitDistance(pos, sunDir, planetRadius, groundDistance) ? 0.0f : 1.0f;
            cloudScattering += visibility * stepOpacity;
            if (transmittance < 0.01f) break;
            continue;
        }
        float2 lightTransmittance;
#ifdef BAM_CLOUD_SUN_CACHE_LOOKUP
        float cachedOpticalDepth;
        const float cacheWeight = LookupCloudSunCache(pos - float3(0.0f, planetRadius, 0.0f), smp, cachedOpticalDepth);
        float2 cachedTransmittance = 0.0f;
        if (cacheWeight > 0.0f)
        {
            float planetDistance;
            if (!GetPlanetGroundHitDistance(pos, sunDir, planetRadius, planetDistance))
                cachedTransmittance = exp(-cachedOpticalDepth * float2(1.0f, 0.5f));
        }
        [branch]
        if (cacheWeight >= 1.0f)
            lightTransmittance = cachedTransmittance;
        else
#endif
        {
            lightTransmittance = ComputeCloudSunTransmittance(
                pos, sunDir, planetRadius, layerBottom, layerTop, extinctionCoeff,
                cloud, windOffset, time, sunMaxSteps, coneSlope, debugView != CLOUD_DEBUG_CLOUD_ONLY,
                baseShapeTex, weatherMapTex, smp, lightStepMeters);
#ifdef BAM_CLOUD_SUN_CACHE_LOOKUP
            lightTransmittance = lerp(lightTransmittance, cachedTransmittance, cacheWeight);
#endif
        }
        if (debugView != CLOUD_DEBUG_SHADED)
        {
            cloudScattering += lightTransmittance.x * stepOpacity;
            if (transmittance < (integrationDebug ? 0.00001f : 0.01f)) break;
            continue;
        }
        float powderSugar = 1.0f - exp(-sampleDensity * max(cloud.PowderExtinction, 0.0f) * 1.25f);
        float3 singleScattering = sunLight * (lightTransmittance.x * phase * (1.0f + powderSugar));
        float multipleWeight = MULTIPLE_SCATTERING_STRENGTH * (1.0f - lightTransmittance.x) * lerp(1.0f, 0.65f, overcast);
        // The square root halves the optical depth of the diffuse multiple-scattering term.
        const float softTransmittance = lerp(lightTransmittance.y, sqrt(lightTransmittance.y), cloud.MultipleScatteringSoftness);
        float3 multipleScattering = sunLight * cloud.CloudAlbedo *
            (softTransmittance * multiplePhase * multipleWeight);
        // Local density approximates how much ambient light reaches the cloud interior.
        const float ambientVisibility = lerp(1.0f, rcp(1.0f + 2.0f * sampleDensity), cloud.AmbientOcclusionStrength);
        float3 stepLight = singleScattering + multipleScattering + ambientLight * ambientVisibility;
        if (moonEnabled)
        {
            const float2 moonTransmittance = ComputeCloudSunTransmittance(
                pos, moonDir, planetRadius, layerBottom, layerTop, extinctionCoeff,
                cloud, windOffset, time, 4, 0.0f, true, baseShapeTex, weatherMapTex, smp, 0.0f);
            stepLight += moonLight * moonTransmittance.x;
        }
        cloudScattering += stepLight * stepOpacity;
        if (transmittance < 0.01f) break;
    }
    float cloudAlpha = saturate(1.0f - transmittance);
    if (cloudAlpha <= 0.001f) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (trackDistance) cloudDistance /= cloudAlpha;
    float3 finalCloudColor = cloudScattering / cloudAlpha;
    return float4(finalCloudColor, cloudAlpha);
}

#endif // BAM_CLOUD_HLSLI
