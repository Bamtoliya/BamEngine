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
    float _pad1;
    float4 _pad2[2];
};

static const float CLOUD_PI = 3.14159265359f;
static const float CLOUD_DISTANCE_FADE_START = 20000.0f;
static const float CLOUD_DISTANCE_FADE_END = 30000.0f;

float3 GetCloudWindOffset(VolumetricCloudData cloud, float time)
{
    float3 windDirection = cloud.WindDirection / max(length(cloud.WindDirection), 0.0001f);
    return windDirection * (time * cloud.WindSpeed);
}

float GetCloudDistanceWeight(float viewDistance)
{
    return 1.0f - smoothstep(CLOUD_DISTANCE_FADE_START, CLOUD_DISTANCE_FADE_END, viewDistance);
}

bool IntersectSphere(float3 rayOrigin, float3 rayDir, float sphereRadius, out float t0, out float t1)
{
    float b = dot(rayOrigin, rayDir);
    float c = dot(rayOrigin, rayOrigin) - sphereRadius * sphereRadius;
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
    float topFadeStart = cloudTop * lerp(0.50f, 0.75f, smoothstep(0.35f, 0.65f, baseNoise));
    float topRound = 1.0f - smoothstep(topFadeStart, cloudTop, h);
    return baseCut * topRound;
}

// ── 3D 텍스처 및 2D 웨더 맵 기반 볼륨 밀도 샘플링 ──
float SampleCloudDensity(
    float3 pos, float layerBottom, float layerTop,
    VolumetricCloudData cloud, float3 windOffset, float time,
    Texture3D<float4> baseShapeTex, Texture2D<float4> weatherMapTex, SamplerState smp,
    float detailWeight)
{
    float dist = length(pos);
    float h = saturate((dist - layerBottom) / (layerTop - layerBottom));
    if (h <= 0.005f || h >= 0.995f) return 0.0f;
    float3 relPos = float3(pos.x, dist - layerBottom, pos.z);
    float3 advectedPos = relPos - windOffset;
    float2 weatherUV = advectedPos.xz * cloud.WeatherScale;
    float4 weather = weatherMapTex.SampleLevel(smp, weatherUV, 0);
    float weatherMask = 1.0f;
    if (cloud.WeatherMapClearThreshold > 0.0f)
    {
        if (weather.r <= cloud.WeatherMapClearThreshold) return 0.0f;
        weatherMask = smoothstep(cloud.WeatherMapClearThreshold, cloud.WeatherMapClearThreshold + 0.08f, weather.r);
    }
    float3 shapeCoord = advectedPos * cloud.ShapeScale;
    float phase = time * cloud.MorphSpeed;
    float3 evolutionCoord = shapeCoord * 0.25f + phase * float3(0.11f, 0.07f, 0.13f);
    float4 evolution = baseShapeTex.SampleLevel(smp, evolutionCoord, 0);
    float growth = (evolution.r - 0.5f) * 0.5f;
    float localCoverage = saturate(weather.r * (cloud.CloudCoverage * 1.6f) + growth);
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
    float baseShape = baseNoise * CumulusHeightGradient(h, cloudBase, cloudTop, baseNoise);
    // 낮은 밀도가 뭉게구름 덩어리 사이를 잇지 않도록 기본 형상을 더 깊게 깎는다.
    float densityCutoff = (1.0f - localCoverage) * 0.60f;
    float cloudShape = saturate((baseShape - densityCutoff) / (1.0f - densityCutoff));
    if (cloudShape <= 0.0f) return 0.0f;
    // 가중치가 0이면 디테일 텍스처 샘플링을 건너뛴다.
    const float erosionWeight = detailWeight * cloud.DetailErosionStrength;
    if (erosionWeight > 0.0f)
    {
        float3 detailCoord = advectedPos * cloud.DetailScale + warp * 2.0f;
        float3 detailNoise = baseShapeTex.SampleLevel(smp, detailCoord, 0).gba;
        float worley = dot(detailNoise, float3(0.625f, 0.25f, 0.125f));
        float erosion = (1.0f - worley) * 0.20f * (1.0f - cloudShape);
        cloudShape = saturate(cloudShape - erosion * erosionWeight);
    }
    // 실루엣 근처의 밀도를 부드럽게 0으로 줄인다.
    float edgeFade = smoothstep(0.0f, 0.15f, cloudShape);
    return cloudShape * edgeFade * cloud.CloudDensity * weatherMask;
}

float2 ComputeCloudSunTransmittance(
    float3 pos, float3 sunDir, float planetRadius, float layerBottom, float layerTop, float extinctionCoeff,
    VolumetricCloudData cloud, float3 windOffset, float time,
    Texture3D<float4> baseShapeTex, Texture2D<float4> weatherMapTex, SamplerState smp)
{
    const float MULTIPLE_EXTINCTION_SCALE = 0.5f;

    float groundHitDistance;
    if (GetPlanetGroundHitDistance(pos, sunDir, planetRadius, groundHitDistance))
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

    const float TARGET_LIGHT_STEP_LENGTH = 600.0f;
    const int MIN_LIGHT_STEPS = 2;
    const int MAX_LIGHT_STEPS = 4;
    int lightSteps = clamp(int(ceil(pathLength / TARGET_LIGHT_STEP_LENGTH)), MIN_LIGHT_STEPS, MAX_LIGHT_STEPS);
    float opticalDepth = 0.0f;
    for (int j = 0; j < lightSteps; ++j)
    {
        float u0 = float(j) / float(lightSteps);
        float u1 = float(j + 1) / float(lightSteps);
        float s0 = pathLength * u0 * u0;
        float s1 = pathLength * u1 * u1;
        float s = (s0 + s1) * 0.5f;
        float t = s < firstLength ? tStart + s : secondStart + (s - firstLength);
        float3 lightPos = pos + sunDir * t;
        float density = SampleCloudDensity(
            lightPos, layerBottom, layerTop, cloud, windOffset, time, baseShapeTex, weatherMapTex, smp, 0.0f);
        opticalDepth += density * extinctionCoeff * (s1 - s0);
        if (opticalDepth * MULTIPLE_EXTINCTION_SCALE >= 8.0f)
            return float2(0.0f, 0.0f);
    }

    // x: 단일 산란용 투과율, y: 다중 산란 근사용 투과율
    return exp(-opticalDepth * float2(1.0f, MULTIPLE_EXTINCTION_SCALE));
}

// ── 언리얼 엔진 규격의 볼류메트릭 클라우드 레이마칭 ──
float4 RenderCloudLayer(
    float3 rayOrigin, float3 rayDir, float3 sunDir, float3 sunColor, float sunIntensity, float3 ambientRadiance,
    float3 moonDir, float3 moonRadiance, float time, float planetRadius, VolumetricCloudData cloud, float jitter,
    bool hitPlanet, float tPlanet0,
    Texture3D<float4> baseShapeTex, Texture2D<float4> weatherMapTex, SamplerState smp)
{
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

    float maxTraceDist = min(cloud.TracingMaxDistance, 25000.0f);
    tEnd = min(tEnd, min(tStart + maxTraceDist, CLOUD_DISTANCE_FADE_END));
    if (tEnd <= tStart)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    // 2. 카메라와의 거리에 따른 적응형 스텝 수 (가까운 구름: 최대 48스텝, 먼 지평선 구름: 20~24스텝)
    float distanceFactor = saturate(tStart / 15000.0f);
    int maxSteps = int(lerp(48.0f, 24.0f, distanceFactor));
    int minSteps = int(lerp(24.0f, 16.0f, distanceFactor));
    const float TARGET_STEP_LENGTH = lerp(60.0f, 150.0f, distanceFactor);
    float rayLength = tEnd - tStart;
    int marchSteps = clamp(int(ceil(rayLength / TARGET_STEP_LENGTH)), minSteps, maxSteps);
    float stepSize = rayLength / float(marchSteps);
    // 한 스텝이 디테일 타일 크기에 가까워지면 미세한 밀도 변화를 해상할 수 없다.
    float detailTileStep = stepSize * cloud.DetailScale;
    float stepDetailWeight = 1.0f - smoothstep(0.5f, 1.0f, detailTileStep);
    float cosAngle = dot(rayDir, sunDir);
    float phase = lerp(HenyeyGreensteinPhase(cosAngle, 0.76f), HenyeyGreensteinPhase(cosAngle, -0.2f), 0.30f);
    float multiplePhase = lerp(HenyeyGreensteinPhase(cosAngle, 0.38f), HenyeyGreensteinPhase(cosAngle, -0.1f), 0.30f);
    const float MULTIPLE_SCATTERING_STRENGTH = 0.35f;
    float transmittance = 1.0f;
    float3 cloudScattering = float3(0.0f, 0.0f, 0.0f);
    float3 sunLight = sunColor * (sunIntensity * 24.0f) * cloud.CloudAlbedo;
    float3 ambientLight = ambientRadiance * cloud.CloudAlbedo;
    const float3 moonLight = moonRadiance * cloud.CloudAlbedo * (2.0f * HenyeyGreensteinPhase(dot(rayDir, moonDir), 0.45f));
    const bool moonEnabled = any(moonLight > 0.0001f);
    float extinctionCoeff = max(cloud.ExtinctionFactor, 0.0f) * 0.004f;
    float3 windOffset = GetCloudWindOffset(cloud, time);
    // 3. Space-Skipping 레이마칭 루프
    float currentT = tStart + jitter * stepSize;
    for (int i = 0; i < marchSteps && currentT < tEnd; ++i)
    {
        float3 pos = rayOrigin + rayDir * currentT;
        float detailWeight = stepDetailWeight * (1.0f - smoothstep(12000.0f, CLOUD_DISTANCE_FADE_START, currentT));
        float distanceWeight = GetCloudDistanceWeight(currentT);
        float sampleDensity = SampleCloudDensity(
            pos, layerBottom, layerTop, cloud, windOffset, time, baseShapeTex, weatherMapTex, smp, detailWeight);
        sampleDensity *= distanceWeight;
        // 빈 공간은 1.5배 보폭으로 건너뜀 (Space Skipping)
        if (sampleDensity <= 0.001f)
        {
            currentT += stepSize * 1.5f;
            continue;
        }
        // 태양광 투과 마칭 (경량 2~4 스텝)
        float2 lightTransmittance = ComputeCloudSunTransmittance(
            pos, sunDir, planetRadius, layerBottom, layerTop, extinctionCoeff,
            cloud, windOffset, time, baseShapeTex, weatherMapTex, smp);
        float powderSugar = 1.0f - exp(-sampleDensity * max(cloud.PowderExtinction, 0.0f) * 1.25f);
        float3 singleScattering = sunLight * (lightTransmittance.x * phase * (1.0f + powderSugar));
        float multipleWeight = MULTIPLE_SCATTERING_STRENGTH * (1.0f - lightTransmittance.x);
        float3 multipleScattering = sunLight * cloud.CloudAlbedo *
            (lightTransmittance.y * multiplePhase * multipleWeight);
        // Local density approximates how much ambient light reaches the cloud interior.
        const float ambientVisibility = lerp(1.0f, rcp(1.0f + 2.0f * sampleDensity), cloud.AmbientOcclusionStrength);
        float3 stepLight = singleScattering + multipleScattering + ambientLight * ambientVisibility;
        if (moonEnabled)
        {
            const float2 moonTransmittance = ComputeCloudSunTransmittance(
                pos, moonDir, planetRadius, layerBottom, layerTop, extinctionCoeff,
                cloud, windOffset, time, baseShapeTex, weatherMapTex, smp);
            stepLight += moonLight * moonTransmittance.x;
        }
        float stepExtinction = sampleDensity * extinctionCoeff * stepSize;
        float stepTransmittance = exp(-stepExtinction);
        cloudScattering += stepLight * (1.0f - stepTransmittance) * transmittance;
        transmittance *= stepTransmittance;
        currentT += stepSize;
        if (transmittance < 0.01f) break;
    }
    float cloudAlpha = saturate(1.0f - transmittance);
    if (cloudAlpha <= 0.001f) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 finalCloudColor = cloudScattering / cloudAlpha;
    return float4(finalCloudColor, cloudAlpha);
}

#endif // BAM_CLOUD_HLSLI
