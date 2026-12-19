#include "cloud.hlsli"

// ── 3D 볼륨 텍스처 및 2D 웨더 맵 바인딩 (Material 영역: space1) ──
Texture3D<float4> baseShapeTex   : register(t0, space1);
Texture2D<float4> weatherMapTex  : register(t1, space1);
SamplerState      cloudSampler   : register(s0, space1);
#if defined(_DX12_) || defined(__spirv__)
Texture2D<float4> transmittanceLut      : register(t12, space3);
Texture2D<float4> multipleScatteringLut : register(t13, space3);
#ifndef BAM_ATMOSPHERE_COMPUTE
Texture2D<float4> skyViewLut : register(t14, space3);
Texture2D<float4> cloudRadianceTarget : register(t22, space3);
SamplerState transmittanceSampler : register(s0, space3);
#endif
#endif

struct SkyAtmosphereData
{
    float3 ZenithColor;     float _pad0;
    float3 HorizonColor;    float _pad1;
    float3 GroundColor;     float _pad2;
    float3 SunDirection;    float HorizonBlend;
    float3 SunColor;        float SunIntensity;
    float SkyIntensity;     float SunSize;      float SkyRadianceScale; float _pad3;

    float3 MoonColor;       float MoonIntensity;
    uint UseTransmittanceLut; uint UseMultipleScatteringLut; uint UseSkyViewLut; uint CloudTargetDivisor;

    VolumetricCloudData Cloud;

    float3 MoonDirection; float MoonAngularRadius;
    float3 MoonTangent; float MoonDiscIntensity;
    float2 MoonPhaseLight; float MoonHaloRadius; float MoonHaloIntensity;
};
ConstantBuffer<SkyAtmosphereData> sky : register(b1, space3);

// 하늘 산란·구름 복사 배율(SkyAtmosphereComponent::SkyRadianceScale). 이전 데이터가 0이면 기본값을 쓴다.
float AtmosphereSkyRadianceScale()
{
    return sky.SkyRadianceScale > 0.001f ? sky.SkyRadianceScale : 3.0f;
}

static const float PI = 3.14159265359f;
static const float PLANET_RADIUS = 6360000.0f;     // 6,360 km (지구 표면)
static const float ATMOS_RADIUS  = 6420000.0f;     // 6,420 km (대기권 상단: 60km 두께)
static const float HR = 8000.0f;                   // Rayleigh 스케일 높이 (8km)
static const float HM = 1200.0f;                   // Mie 스케일 높이 (1.2km)
static const float3 BETA_RAYLEIGH = float3(5.8e-6f, 13.5e-6f, 33.1e-6f); // 680nm, 550nm, 440nm
static const float3 BETA_MIE = float3(2.1e-5f, 2.1e-5f, 2.1e-5f);
static const float MIE_G = 0.78f;                  // Henyey-Greenstein 비대칭 인자

// 광선과 구체의 교차 거리 계산 (tMin, tMax)
bool RaySphereIntersect(float3 rayOrigin, float3 rayDir, float sphereRadius, out float t0, out float t1)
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

// Rayleigh 위상 함수
float PhaseRayleigh(float cosTheta)
{
    return (3.0f / (16.0f * PI)) * (1.0f + cosTheta * cosTheta);
}

// Mie (Henyey-Greenstein) 위상 함수
float PhaseMie(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = 1.0f + g2 - 2.0f * g * cosTheta;
    return (3.0f / (8.0f * PI)) * ((1.0f - g2) * (1.0f + cosTheta * cosTheta)) /
        ((2.0f + g2) * max(denom * sqrt(max(denom, 0.0001f)), 0.0001f));
}

float3 SkyPathTransmittance(float rayleighDepth, float mieDepth)
{
    return exp(-(BETA_RAYLEIGH * rayleighDepth + BETA_MIE * 1.11f * mieDepth));
}

float3 ViewAndSunTransmittance(float3 rayStart, float radius, float3 sunDirection, float rayleighDepth, float mieDepth)
{
#if defined(_DX12_) || defined(__spirv__)
    [branch]
    if (sky.UseTransmittanceLut != 0u)
    {
        // Coordinates match the CPU bake in AtmosphereTransmittance.cpp.
        const float sampleRadius = clamp(radius, PLANET_RADIUS, ATMOS_RADIUS);
        const float remainingRadiusSquared = (ATMOS_RADIUS - sampleRadius) * (ATMOS_RADIUS + sampleRadius);
        const float height = sqrt((ATMOS_RADIUS - PLANET_RADIUS) * (ATMOS_RADIUS + PLANET_RADIUS));
        const float rho = sqrt((sampleRadius - PLANET_RADIUS) * (sampleRadius + PLANET_RADIUS));
        const float alongRay = dot(rayStart, sunDirection);
        const float distanceToTop = sqrt(max(alongRay * alongRay + remainingRadiusSquared, 0.0f)) - alongRay;
        const float minDistance = ATMOS_RADIUS - sampleRadius;
        const float maxDistance = rho + height;
        const float2 coordinate = saturate(float2((distanceToTop - minDistance) / (maxDistance - minDistance), rho / height));
        const float2 size = float2(256.0f, 64.0f);
        const float2 uv = (0.5f + coordinate * (size - 1.0f)) / size;
#ifdef BAM_ATMOSPHERE_COMPUTE
        // The pass sampler table is pixel-only in the DX12 root signature.
        const float3 solarTransmittance = transmittanceLut.SampleLevel(cloudSampler, uv, 0).rgb;
#else
        const float3 solarTransmittance = transmittanceLut.SampleLevel(transmittanceSampler, uv, 0).rgb;
#endif
        return SkyPathTransmittance(rayleighDepth, mieDepth) * solarTransmittance;
    }
#endif
    const int SUN_SAMPLES = 4;
    float nearDistance, farDistance;
    RaySphereIntersect(rayStart, sunDirection, ATMOS_RADIUS, nearDistance, farDistance);
    const float stepSize = max(farDistance, 0.0f) / float(SUN_SAMPLES);
    for (int i = 0; i < SUN_SAMPLES; ++i)
    {
        const float3 samplePoint = rayStart + sunDirection * ((float(i) + 0.5f) * stepSize);
        const float altitude = max(length(samplePoint) - PLANET_RADIUS, 0.0f);
        rayleighDepth += exp(-altitude / HR) * stepSize;
        mieDepth += exp(-altitude / HM) * stepSize;
    }
    return SkyPathTransmittance(rayleighDepth, mieDepth);
}

#if defined(_DX12_) || defined(__spirv__)
float3 SampleMultipleScattering(float sunZenithCosine, float height)
{
    // Match the signed-square zenith coordinate and linear altitude of the CPU bake.
    const float cosine = clamp(sunZenithCosine, -1.0f, 1.0f);
    const float zenith = 0.5f + 0.5f * sign(cosine) * sqrt(abs(cosine));
    const float altitude = saturate(height / (ATMOS_RADIUS - PLANET_RADIUS));
    const float2 uv = (0.5f + float2(zenith, altitude) * 31.0f) / 32.0f;
#ifdef BAM_ATMOSPHERE_COMPUTE
    return multipleScatteringLut.SampleLevel(cloudSampler, uv, 0).rgb;
#else
    return multipleScatteringLut.SampleLevel(transmittanceSampler, uv, 0).rgb;
#endif
}
#endif

float3 AtmosphereSunDirection()
{
    return length(sky.SunDirection) > 0.001f ? normalize(sky.SunDirection) : normalize(float3(0.4f, 0.7f, -0.5f));
}

float3 AccumulateAtmosphere(float3 rayOrigin, float3 rayDir, float3 sunDir, float tStart, float tEnd, float time,
    int sampleCount, inout float opticalDepthRayleigh, inout float opticalDepthMie)
{
    const float rayLength = tEnd - tStart;
    float3 inScatteredLight = 0.0f;

    float cosAngle = dot(rayDir, sunDir);
    float phaseR = PhaseRayleigh(cosAngle);
    float phaseM = PhaseMie(cosAngle, MIE_G);
#ifndef BAM_ATMOSPHERE_COMPUTE
    const bool ENABLE_CLOUD_ATMOSPHERE_SHADOW = true;

    float cloudLayerBottom = PLANET_RADIUS + sky.Cloud.LayerBottomAltitude;
    float cloudLayerTop = cloudLayerBottom + sky.Cloud.LayerHeight;
    float cloudExtinctionCoeff = max(sky.Cloud.ExtinctionFactor, 0.0f) * 0.004f;

    bool cloudShadowEnabled = ENABLE_CLOUD_ATMOSPHERE_SHADOW &&
        sky.Cloud.EnableClouds != 0u && sky.Cloud.CloudCoverage > 0.0f && sky.Cloud.CloudDensity > 0.0f &&
        sky.Cloud.LayerHeight > 0.0f && sky.Cloud.TracingMaxDistance > 0.0f && cloudExtinctionCoeff > 0.0f;

    float cloudWindLength = length(sky.Cloud.WindDirection);
    float3 cloudWindDirection = sky.Cloud.WindDirection / max(cloudWindLength, 0.0001f);
    float3 cloudWindOffset = cloudWindDirection * (time * sky.Cloud.WindSpeed);
#endif

    // 시선 광선을 따라 레이마칭
    for (int i = 0; i < sampleCount; ++i)
    {
        float u0 = float(i) / float(sampleCount);
        float u1 = float(i + 1) / float(sampleCount);
        float intervalStart = tStart + rayLength * u0 * u0;
        float intervalEnd = tStart + rayLength * u1 * u1;
        float stepSize = intervalEnd - intervalStart;
        float t = (intervalStart + intervalEnd) * 0.5f;
        float3 samplePos = rayOrigin + rayDir * t;
        const float sampleRadius = length(samplePos);
        float sampleHeight = max(sampleRadius - PLANET_RADIUS, 0.0f);

        float densityR = exp(-sampleHeight / HR) * stepSize;
        float densityM = exp(-sampleHeight / HM) * stepSize;
        opticalDepthRayleigh += densityR;
        opticalDepthMie += densityM;

        float groundSunDistance;
        bool inEarthShadow = GetPlanetGroundHitDistance(samplePos, sunDir, PLANET_RADIUS, groundSunDistance);

        if (!inEarthShadow)
        {
            const float3 transmittance = ViewAndSunTransmittance(samplePos, sampleRadius, sunDir,
                opticalDepthRayleigh, opticalDepthMie);

            float cloudSunTransmittance = 1.0f;
#ifndef BAM_ATMOSPHERE_COMPUTE
            // shortcut: capture omits atmospheric cloud shadows until their GPU cost is measured.
            // 먼 대기 샘플에서는 구름에 의한 태양광 차폐를 생략한다.
            if (cloudShadowEnabled && (i % 3 == 0) && t < CLOUD_DISTANCE_FADE_END)
            {
                float2 cloudLightTransmittance = ComputeCloudSunTransmittance(
                    samplePos, sunDir, PLANET_RADIUS, cloudLayerBottom, cloudLayerTop, cloudExtinctionCoeff,
                    sky.Cloud, cloudWindOffset, time, sky.Cloud.SunTransmittanceMaxSteps, 0.0f, true,
                    baseShapeTex, weatherMapTex, cloudSampler, 0.0f);
                cloudSunTransmittance = lerp(1.0f, cloudLightTransmittance.x, GetCloudDistanceWeight(t));
            }
#endif

            float3 scattering = densityR * BETA_RAYLEIGH * phaseR + densityM * BETA_MIE * phaseM;
            inScatteredLight += scattering * transmittance * cloudSunTransmittance;
        }
#if defined(_DX12_) || defined(__spirv__)
        [branch]
        if (sky.UseMultipleScatteringLut != 0u)
        {
            // Light scattered elsewhere can reach samples inside the planet's direct shadow.
            const float3 indirectSunlight = SampleMultipleScattering(dot(samplePos, sunDir) / sampleRadius, sampleHeight);
            const float3 scattering = densityR * BETA_RAYLEIGH + densityM * BETA_MIE;
            inScatteredLight += scattering * SkyPathTransmittance(opticalDepthRayleigh, opticalDepthMie) * indirectSunlight;
        }
#endif
    }

    return inScatteredLight;
}

float3 IntegrateAtmosphere(float3 rayOrigin, float3 rayDir, float3 sunDir, float tStart, float tEnd, float time,
    out float opticalDepthRayleigh, out float opticalDepthMie)
{
    opticalDepthRayleigh = 0.0f;
    opticalDepthMie = 0.0f;
    return AccumulateAtmosphere(rayOrigin, rayDir, sunDir, tStart, tEnd, time, 64, opticalDepthRayleigh, opticalDepthMie);
}

#if defined(_DX12_) || defined(__spirv__) || defined(BAM_SKY_VIEW_BAKE)
float SkyViewHorizonAngle(float radius)
{
    return -acos(saturate(PLANET_RADIUS / radius));
}
#endif

#if (defined(_DX12_) || defined(__spirv__)) && !defined(BAM_ATMOSPHERE_COMPUTE)
float3 SampleSkyView(float3 rayDir, float3 sunDir, float3 rayOrigin, float radius)
{
    const float3 up = rayOrigin / radius;
    const float viewCosine = clamp(dot(rayDir, up), -1.0f, 1.0f);
    const float sunCosine = clamp(dot(sunDir, up), -1.0f, 1.0f);
    const float3 viewHorizontal = rayDir - up * viewCosine;
    const float3 sunHorizontal = sunDir - up * sunCosine;
    const float horizontalLength = length(viewHorizontal) * length(sunHorizontal);
    const float azimuth = horizontalLength > 1e-6f
        ? acos(clamp(dot(viewHorizontal, sunHorizontal) / horizontalLength, -1.0f, 1.0f)) : 0.0f;
    const float horizon = SkyViewHorizonAngle(radius);
    const float elevation = saturate((asin(viewCosine) - horizon) / (0.5f * PI - horizon));
    uint width, height;
    skyViewLut.GetDimensions(width, height);
    const float2 size = float2(width, height);
    const float2 uv = (0.5f + float2(azimuth / PI, sqrt(elevation)) * (size - 1.0f)) / size;
    return skyViewLut.SampleLevel(transmittanceSampler, uv, 0).rgb;
}
#endif

#if !defined(BAM_SKY_VIEW_BAKE) && !defined(BAM_AERIAL_BAKE)
float3 EvaluateMoon(float3 rayDir)
{
    const float moonViewCosine = dot(rayDir, sky.MoonDirection);
    const float illuminated = saturate(0.5f + 0.5f * sky.MoonPhaseLight.y);
    if (illuminated <= 1e-5f || moonViewCosine <= 0.0f || sky.MoonAngularRadius <= 0.0f)
        return 0.0f;

    const float radius = radians(sky.MoonAngularRadius);
    const float haloRadius = radians(sky.MoonHaloRadius);
    const float viewSine = length(cross(rayDir, sky.MoonDirection));
    float disc = 0.0f;
    if (viewSine < sin(radius * 1.133333f) && sky.MoonDiscIntensity > 0.0f)
    {
        const float silhouette = 1.0f - smoothstep(sin(radius * 0.866667f), sin(radius * 1.133333f), viewSine);
        const float sinRadius = sin(radius);
        const float x = dot(rayDir, sky.MoonTangent) / sinRadius;
        const float discDistance = viewSine / sinRadius;
        const float z = sqrt(saturate(1.0f - discDistance * discDistance));
        const float lit = smoothstep(-0.02f, 0.02f, dot(float2(x, z), sky.MoonPhaseLight));
        disc = silhouette * lit * sky.MoonDiscIntensity;
    }

    const float halo = 1.0f - smoothstep(sin(haloRadius * (2.0f / 9.0f)), sin(haloRadius), viewSine);
    const float3 moonTint = float3(0.82f, 0.89f, 1.0f);
    return moonTint * (disc + halo * sky.MoonHaloIntensity * illuminated);
}

static const float3 NIGHT_SKY_COLOR = float3(0.012f, 0.018f, 0.030f);
static const float3 TWILIGHT_BLUE = float3(0.029f, 0.043f, 0.105f);

float AtmosphereTwilightWeight(float sinSunElevation)
{
    return (1.0f - smoothstep(sin(radians(-1.0f)), sin(radians(4.0f)), sinSunElevation)) *
        smoothstep(sin(radians(-16.0f)), sin(radians(-5.0f)), sinSunElevation);
}

float3 AtmosphereTwilightColor(float3 rayDir, float3 localUp, float cosAngle)
{
    const float horizonGlow = 1.0f - smoothstep(0.02f, 0.38f, abs(dot(rayDir, localUp)));
    const float sunwardGlow = smoothstep(0.1f, 0.9f, cosAngle);
    return lerp(TWILIGHT_BLUE, float3(0.16f, 0.053f, 0.036f), horizonGlow * sunwardGlow);
}

float4 EvaluateAtmosphereClouds(float3 rayOrigin, float3 rayDir, float3 sunDir, float3 sunColor, float sunIntensity,
    float skyIntensity, float time, float2 pixel, bool hitPlanet, float tPlanet0, int cloudDebugView,
    bool trackDistance, out float cloudDistance)
{
    const float3 localUp = normalize(rayOrigin);
    const float sinSunElevation = dot(sunDir, localUp);
    const float twilightWeight = AtmosphereTwilightWeight(sinSunElevation);
    const float3 twilightSky = AtmosphereTwilightColor(rayDir, localUp, dot(rayDir, sunDir));
    const float cloudDayWeight = smoothstep(sin(radians(-5.0f)), sin(radians(7.0f)), sinSunElevation);
    const float3 dayCloudAmbient = float3(0.38f, 0.46f, 0.60f) * 0.75f;
    const float3 cloudTwilight = lerp(TWILIGHT_BLUE, twilightSky, 0.35f);
    const float3 cloudAmbient = lerp(NIGHT_SKY_COLOR + twilightWeight * cloudTwilight, dayCloudAmbient, cloudDayWeight) * skyIntensity;
    const float3 cloudSunTint = lerp(float3(0.56f, 0.20f, 0.10f), float3(1.0f, 1.0f, 1.0f),
        smoothstep(sin(radians(-2.0f)), sin(radians(12.0f)), sinSunElevation));
#ifdef BAM_SKY_IBL_CAPTURE
    const float cloudJitter = 0.5f;
#else
    const float cloudJitter = frac(52.9829189f * frac(dot(floor(pixel), float2(0.06711056f, 0.00583715f))));
#endif
    return RenderCloudLayer(rayOrigin, rayDir, sunDir, sunColor * cloudSunTint, sunIntensity * (AtmosphereSkyRadianceScale() / 20.0f), cloudAmbient,
        sky.MoonDirection, sky.MoonColor * sky.MoonIntensity, time,
        PLANET_RADIUS, sky.Cloud, cloudJitter, hitPlanet, tPlanet0, cloudDebugView, trackDistance, cloudDistance,
        baseShapeTex, weatherMapTex, cloudSampler);
}

float3 EvaluateAtmosphereSky(float3 rayDir, float3 cameraPos, float time, float2 pixel, out bool tracedAtmosphere)
{
    tracedAtmosphere = false;

    // C++ 버퍼 미바인딩(0) 대비 Fallback 기본값 설정
    const float3 sunDir = AtmosphereSunDirection();
    float3 sunColor = length(sky.SunColor) > 0.001f ? sky.SunColor : float3(1.0f, 0.95f, 0.85f);
    float sunIntensity = sky.SunIntensity > 0.001f ? sky.SunIntensity : 2.5f;
    float skyIntensity = sky.SkyIntensity > 0.001f ? sky.SkyIntensity : 1.0f;
    float sunSize = sky.SunSize > 0.001f ? sky.SunSize : 0.035f;
    float3 groundColor = length(sky.GroundColor) > 0.001f ? sky.GroundColor : float3(0.12f, 0.10f, 0.09f);

    // 월드 좌표는 미터 단위이며, 월드 원점은 행성 표면에 놓인다.
    float3 planetCenter = float3(0.0f, -PLANET_RADIUS, 0.0f);

    // 구체 교차 함수는 중심이 원점인 좌표를 받으므로 행성 기준으로 변환한다.
    float3 rayOrigin = cameraPos - planetCenter;

    float tAtmos0, tAtmos1;
    if (!RaySphereIntersect(rayOrigin, rayDir, ATMOS_RADIUS, tAtmos0, tAtmos1) || tAtmos1 <= 0.0f)
        return 0.0f;

    float tPlanet0;
    bool hitPlanet = GetPlanetGroundHitDistance(rayOrigin, rayDir, PLANET_RADIUS, tPlanet0);

    float tStart = max(tAtmos0, 0.0f);
    float tEnd = hitPlanet ? min(tAtmos1, tPlanet0) : tAtmos1;

    // 지표 내부 또는 표면에서 지표 안쪽을 보는 경우에는 추적하지 않는다.
    if (tEnd <= tStart)
        return groundColor * skyIntensity * 0.2f;

    tracedAtmosphere = true;

    const float cosAngle = dot(rayDir, sunDir);
    const float sunEdge = 1.0f - sunSize * 0.25f;
    const float sunMask = hitPlanet ? 0.0f : smoothstep(sunEdge - 0.001f, sunEdge + 0.001f, cosAngle);
    float opticalDepthRayleigh = 0.0f;
    float opticalDepthMie = 0.0f;
    float3 inScatteredLight;
#if (defined(_DX12_) || defined(__spirv__)) && !defined(BAM_ATMOSPHERE_COMPUTE)
    // shortcut: cache the open sky only, extend the parameterization when ground rays need acceleration.
    const float radius = length(rayOrigin);
    [branch]
    if (sky.UseSkyViewLut != 0u && !hitPlanet && sunMask == 0.0f && radius >= PLANET_RADIUS && radius < ATMOS_RADIUS)
        inScatteredLight = SampleSkyView(rayDir, sunDir, rayOrigin, radius);
    else
#endif
        inScatteredLight = IntegrateAtmosphere(rayOrigin, rayDir, sunDir, tStart, tEnd, time, opticalDepthRayleigh, opticalDepthMie);

    // 하늘 산란 복사 배율은 컴포넌트 속성(SkyRadianceScale)이다. 표면 직접광은 SunIntensity ×1이라 이 배율이 크면 하늘·동적 IBL 환경광이 태양을 압도한다.
    // 태양 원반은 배율과 무관하게 sunColor × sunIntensity(이전 20 × 0.05 = 1배)로 따로 그린다.
    float3 sunRadiance = sunColor * sunIntensity * AtmosphereSkyRadianceScale();
    float3 color = inScatteredLight * sunRadiance;

    // 지표면에 닿았을 경우 대지 색상과 대기 감쇠 합성
    if (hitPlanet)
    {
        float3 groundExtinction = SkyPathTransmittance(opticalDepthRayleigh, opticalDepthMie);
        float groundLight = saturate(dot(normalize(rayOrigin + rayDir * tPlanet0), sunDir));
        color += groundColor * groundLight * groundExtinction * 0.2f;
    }
    else if (sunMask > 0.0f)
    {
        float3 sunTransmittance = SkyPathTransmittance(opticalDepthRayleigh, opticalDepthMie);
        color += sunColor * sunIntensity * sunMask * sunTransmittance;
    }

    const float3 localUp = normalize(rayOrigin);
    const float sinSunElevation = dot(sunDir, localUp);
    // Retain the authored twilight colors for the transition into night.
    const float twilightWeight = AtmosphereTwilightWeight(sinSunElevation);
    const float nightWeight = 1.0f - smoothstep(sin(radians(-12.0f)), sin(radians(-3.0f)), sunDir.y);
    const float3 twilightSky = AtmosphereTwilightColor(rayDir, localUp, cosAngle);
    color += hitPlanet ? groundColor * (0.03f * nightWeight + 0.025f * twilightWeight)
        : nightWeight * NIGHT_SKY_COLOR + twilightWeight * twilightSky;

    if (!hitPlanet && nightWeight > 0.0f)
        color += nightWeight * EvaluateMoon(rayDir);
    color *= skyIntensity;

#if (defined(_DX12_) || defined(__spirv__)) && !defined(BAM_ATMOSPHERE_COMPUTE)
    [branch]
    if (sky.CloudTargetDivisor != 0u)
    {
        if (sky.CloudTargetDivisor == 1u)
        {
            const float4 cloud = cloudRadianceTarget.Load(int3(int2(pixel), 0));
            return cloud.rgb + color * (1.0f - cloud.a);
        }
        uint width, height;
        cloudRadianceTarget.GetDimensions(width, height);
        const float2 size = float2(width, height);
        const float2 texel = clamp(pixel / float(sky.CloudTargetDivisor), 0.5f, size - 0.5f);
        const float4 cloud = cloudRadianceTarget.SampleLevel(transmittanceSampler, texel / size, 0);
        return cloud.rgb + color * (1.0f - cloud.a);
    }
#endif
#ifdef BAM_SKY_IBL_CAPTURE
    const int cloudDebugView = CLOUD_DEBUG_SHADED;
#else
    const int cloudDebugView = sky.Cloud.CloudDebugView;
#endif
    float unusedCloudDistance;
    const float4 clouds = EvaluateAtmosphereClouds(rayOrigin, rayDir, sunDir, sunColor, sunIntensity, skyIntensity,
        time, pixel, hitPlanet, tPlanet0, cloudDebugView, false, unusedCloudDistance);
    if (cloudDebugView != CLOUD_DEBUG_SHADED)
    {
        tracedAtmosphere = false;
        const float value = cloudDebugView == CLOUD_DEBUG_OPACITY ? clouds.a : (clouds.a > 0.01f ? clouds.r : 0.15f);
        return float3(value, value, value);
    }
    return lerp(color, clouds.rgb, clouds.a);
}
#endif
