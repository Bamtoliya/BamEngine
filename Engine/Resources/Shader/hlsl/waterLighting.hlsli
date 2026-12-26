#ifndef BAM_WATER_LIGHTING_HLSLI
#define BAM_WATER_LIGHTING_HLSLI

#define BAM_FOG_NO_GLOBAL_BUFFER
#include "fog.hlsli"
#undef BAM_FOG_NO_GLOBAL_BUFFER
#include "aerialPerspective.hlsli"
#include "normalMapDecode.hlsli"
#include "shading_flags.hlsli"
#include "worldPosition.hlsli"

// Engine::WaterSurface::kMaxOceanWaves와 같아야 한다.
#define OCEAN_MAX_WAVES 16
#define WATER_MAX_POINT_LIGHTS 8

struct WaterLightingData
{
    FogData Fog;
    float3 SunDirection; float SunIntensity;
    float3 SunColor; float MoonIntensity;
    float3 MoonColor; float IBLIntensity;
    float3 SkyZenith; uint HasPrefilteredMap;
    float3 SkyHorizon; uint HasSceneLighting;
    float3 MoonDirection; float UnderwaterImmersion;
    AerialPerspectiveData Aerial;
    uint OceanWaveCount; float OceanUnresolvedSlopeVariance; uint HasWaterRaytracedReflection; float OceanPadding;
    float4 OceanWaveShape[OCEAN_MAX_WAVES];  // 방향 XZ, 파장(m), 진폭(m)
    float4 OceanWaveMotion[OCEAN_MAX_WAVES]; // 뾰족함, 위상(rad)
    float4 OceanRipple; // 잔물결 기울기 맵: xy 풍향, z 잔물결 평균 제곱 기울기, w 첫 층 타일 크기(m)
    float4 SkyViewSun;      // LUT를 구운 태양 방향, w: LUT가 묶였으면 1
    float4 SkyViewRadiance; // LUT 값에 곱할 태양 복사, w: 행성 중심~카메라 거리(m)
    float4 FoamHistory;     // 거품 지속성 버퍼(R5c-1, t15): xy 버퍼 최소 정지 XZ(m), z 한 변 길이(m, 0이면 없음), w 버퍼의 파도 시각
    float4 WakeHeight;      // 물체 항적 높이장(B1, t18): xy 버퍼 최소 월드 XZ(m), z 한 변 길이(m, 0이면 없음), w 예약
    uint PointLightCount; uint3 PointLightPad;
    float4 PointLightPosRange[WATER_MAX_POINT_LIGHTS];       // xyz = 월드 위치, w = 반경(m)
    float4 PointLightColorIntensity[WATER_MAX_POINT_LIGHTS]; // rgb = 색상, w = 세기
    uint OceanFftDispTex; uint OceanFftNormJacTex; float OceanFftPatchSize; float OceanFftBlend;
    float4 ShallowWaterDomain; // xy = OriginXZ, zw = ExtentXZ (z <= 0이면 비활성)
    uint ShallowWaterSurfaceTex; float ShallowWaterCellSize; float ShallowWaterRestY; float ShallowWaterPad;
    float4 ShoreSdfDomain; // xy = OriginXZ, z = Span(m, <=0이면 비활성), w = WaterY(m)
    uint ShoreSdfTex; float ShoreSdfCellSize; float ShoreReflectStrength; float ShoreSdfPad;
    float4 RiverFlowDomain; // xy = OriginXZ(m), z = Span(m, <=0이면 비활성), w = MaxSpeed(m/s)
    uint RiverFlowTex; float RiverFlowStrength; uint SplashAtlasTex; uint SplashFlowMapTex;
    float WetnessFilmStrength; float WetnessStreakSpeed; float WetnessPorosityDarken; float WetnessPad;
};
ConstantBuffer<WaterLightingData> waterLighting : register(b1, space3);
#if defined(_DX12_) || defined(__spirv__)
TextureCube<float4> waterPrefiltered : register(t11, space3);
Texture2D<float4> waterSkyViewLut : register(t14, space3);
Texture2D<float4> waterRaytracedReflection : register(t19, space3);
#endif
SamplerState g_PassSampler : register(s0, space3);

// 반해상도 DXR 수면 반사(U1-2, t19, space3) 알파 가중 2x2 샘플링(히트/미스 경계 어두운 헤일로 방지)
float3 SampleWaterRaytracedReflection(float2 uv, out float confidence)
{
    confidence = 0.0f;
#if defined(_DX12_) || defined(__spirv__)
    if (waterLighting.HasWaterRaytracedReflection == 0u)
        return 0.0f.xxx;
    uint rtW = 0u, rtH = 0u;
    waterRaytracedReflection.GetDimensions(rtW, rtH);
    if (rtW == 0u || rtH == 0u)
        return 0.0f.xxx;

    const float2 p = saturate(uv) * float2(rtW, rtH) - 0.5f;
    const int2 base = int2(floor(p));
    const float2 f = frac(p);
    const int2 hi = int2(rtW, rtH) - 1;
    const float4 s00 = waterRaytracedReflection.Load(int3(clamp(base, int2(0, 0), hi), 0));
    const float4 s10 = waterRaytracedReflection.Load(int3(clamp(base + int2(1, 0), int2(0, 0), hi), 0));
    const float4 s01 = waterRaytracedReflection.Load(int3(clamp(base + int2(0, 1), int2(0, 0), hi), 0));
    const float4 s11 = waterRaytracedReflection.Load(int3(clamp(base + int2(1, 1), int2(0, 0), hi), 0));
    const float w00 = (1.0f - f.x) * (1.0f - f.y);
    const float w10 = f.x * (1.0f - f.y);
    const float w01 = (1.0f - f.x) * f.y;
    const float w11 = f.x * f.y;
    const float aSum = s00.a * w00 + s10.a * w10 + s01.a * w01 + s11.a * w11;
    if (aSum <= 1.0e-4f)
        return 0.0f.xxx;
    const float3 colorSum = s00.rgb * (s00.a * w00) + s10.rgb * (s10.a * w10) + s01.rgb * (s01.a * w01) + s11.rgb * (s11.a * w11);
    confidence = saturate(aSum);
    return colorSum / aSum;
#else
    return 0.0f.xxx;
#endif
}

// Bitmask for repeatable captures of normal detail (1), foam (2), caustics (4) and sun/moon glints (8).
static const uint WATER_DETAIL_CAPTURE_MASK = 15u;
static const bool WATER_MICRO_NORMALS = (WATER_DETAIL_CAPTURE_MASK & 1u) != 0u;
static const bool WATER_FOAM = (WATER_DETAIL_CAPTURE_MASK & 2u) != 0u;
static const bool WATER_CAUSTICS = (WATER_DETAIL_CAPTURE_MASK & 4u) != 0u;
static const bool WATER_GLINTS = (WATER_DETAIL_CAPTURE_MASK & 8u) != 0u;

float WaterPhaseWeight(float phaseFootprint)
{
    return 1.0f - smoothstep(0.7f, 3.14159265f, phaseFootprint);
}

float WaterFilteredSin(float phase)
{
    return sin(phase) * WaterPhaseWeight(fwidth(phase));
}

float WaterFilteredCos(float phase)
{
    return cos(phase) * WaterPhaseWeight(fwidth(phase));
}

float WaterHash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float WaterValueNoise2D(float2 p)
{
    const float2 i = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0f - 2.0f * f);
    const float a = WaterHash21(i);
    const float b = WaterHash21(i + float2(1.0f, 0.0f));
    const float c = WaterHash21(i + float2(0.0f, 1.0f));
    const float d = WaterHash21(i + float2(1.0f, 1.0f));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float WaterFoamPattern(float2 worldXZ, float frequency, float time)
{
    if (!WATER_FOAM) return 0.0f;
    const float2 uv = worldXZ * (frequency * 0.35f);
    const float n1 = WaterValueNoise2D(uv + float2(0.4f, -0.25f) * time);
    const float n2 = WaterValueNoise2D(uv * 2.17f + float2(-0.3f, 0.5f) * time);
    const float2 footprint = fwidth(uv);
    const float fade = 1.0f - smoothstep(0.35f, 1.2f, max(footprint.x, footprint.y));
    return lerp(0.5f, n1 * 0.65f + n2 * 0.35f, fade);

}

float4 ReadWaterBackground(Texture2D<float> depthBuffer, float2 uv)
{
    uint width, height;
    depthBuffer.GetDimensions(width, height);
    const uint2 size = uint2(width, height);
    const uint2 pixel = min(uint2(saturate(uv) * float2(size)), size - 1u);
    const float ndcDepth = depthBuffer.Load(int3(pixel, 0));
    if (ndcDepth >= 0.99999f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float3 worldPos = ReconstructWorldPositionFromPixel(int2(pixel), 1.0f / float2(max(size.x, 1u), max(size.y, 1u)), ndcDepth);
    return float4(worldPos, 1.0f);
}

bool HasWaterBackground(float4 background)
{
    return any(background != 0.0f);
}

struct WaterDepthSample
{
    float4 BackgroundPosition;
    bool HasBackground;
    bool IsOccluded;
    float WaterDistance;
    float OpticalDepth;
    float VerticalDepth;
    float DepthFactor;
};

WaterDepthSample EvaluateWaterDepth(Texture2D<float> depthBuffer, float2 screenUV, float3 worldPos,
    float3 cameraPos, float fadeDistance)
{
    WaterDepthSample result;
    result.BackgroundPosition = ReadWaterBackground(depthBuffer, screenUV);
    result.HasBackground = HasWaterBackground(result.BackgroundPosition);
    result.WaterDistance = length(worldPos - cameraPos);

    const float bgDist = result.HasBackground
        ? length(result.BackgroundPosition.xyz - cameraPos)
        : (result.WaterDistance + 50.0f);
    result.IsOccluded = result.HasBackground && (bgDist < result.WaterDistance - 0.02f);
    result.OpticalDepth = result.IsOccluded ? 0.0f : max(0.0f, bgDist - result.WaterDistance);
    result.VerticalDepth = (result.HasBackground && !result.IsOccluded)
        ? max(0.0f, worldPos.y - result.BackgroundPosition.y)
        : 1.0e3f;
    result.DepthFactor = saturate(result.OpticalDepth / max(fadeDistance, 0.001f));
    return result;
}

float WaterShorelineAlpha(WaterDepthSample depth, float fadeDepth)
{
    if (!depth.HasBackground || depth.IsOccluded)
        return 1.0f;
    return smoothstep(0.0f, max(fadeDepth, 0.001f), depth.VerticalDepth);
}

float4 ResolveWaterRefraction(Texture2D<float> depthBuffer, float2 screenUV, float4 originalBackground,
    float3 cameraPosition, float waterDistance, inout float2 refractedUV)
{
    const float4 refractedBackground = ReadWaterBackground(depthBuffer, refractedUV);
    if (HasWaterBackground(refractedBackground) && length(refractedBackground.xyz - cameraPosition) < waterDistance - 0.02f)
    {
        refractedUV = screenUV;
        return originalBackground;
    }
    return refractedBackground;
}

float3 ApplyWaterCaustics(float3 backgroundColor, float4 bottom, float waterHeight, float3 cameraPosition, float time)
{
    const float depth = waterHeight - bottom.y;
    const float sunElevation = waterLighting.SunDirection.y;
    // The scene-light test is uniform for this draw. Derivatives are taken before per-pixel depth tests.
    if (!WATER_CAUSTICS || waterLighting.HasSceneLighting == 0u || waterLighting.SunIntensity <= 0.0f || sunElevation <= 0.0f)
        return backgroundColor;

    const float2 projected = bottom.xz + waterLighting.SunDirection.xz * (clamp(depth, 0.0f, 2.5f) / max(sunElevation, 0.2f));
    const float2 footprint = fwidth(projected);
    if (!HasWaterBackground(bottom) || cameraPosition.y <= waterHeight ||
        depth <= 0.0f || depth >= 2.5f)
        return backgroundColor;

    const float rangeFade = 1.0f - smoothstep(35.0f, 80.0f, length(bottom.xyz - cameraPosition));
    if (rangeFade <= 0.0f)
        return backgroundColor;

    // shortcut: stylized light ridges, use shadowed light transport when per-floor visibility is available.
    const float2 p = projected * 4.5f + float2(0.7f, -0.45f) * time;
    const float2 q = projected * 5.8f + float2(-0.35f, 0.55f) * time;
    const float ridgeA = saturate(1.0f - abs(sin(p.x + 0.75f * sin(p.y))));
    const float ridgeB = saturate(1.0f - abs(sin(q.y + 0.65f * sin(q.x))));
    const float weightA = 1.0f - smoothstep(0.2f, 0.9f, 4.5f * (footprint.x + 0.75f * footprint.y));
    const float weightB = 1.0f - smoothstep(0.2f, 0.9f, 5.8f * (footprint.y + 0.65f * footprint.x));
    const float ridge = max(pow(ridgeA, 6.0f) * weightA, pow(ridgeB, 6.0f) * weightB);
    const float depthFade = 1.0f - smoothstep(0.5f, 3.2f, depth);
    const float sunlight = min(waterLighting.SunIntensity * 0.28f, 0.55f) * smoothstep(0.0f, 0.25f, sunElevation);
    return backgroundColor * (1.0f + waterLighting.SunColor * (ridge * depthFade * rangeFade * sunlight));
}

float3 SampleWaterSky(float3 reflectionDir, float roughness, float3 legacyZenith)
{
#if defined(_DX12_) || defined(__spirv__)
    if (waterLighting.HasPrefilteredMap != 0u)
    {
        uint prefW = 0u, prefH = 0u, prefMips = 1u;
        waterPrefiltered.GetDimensions(0, prefW, prefH, prefMips);
        const float maxReflectionLod = max((float)prefMips - 1.0f, 0.0f);
        return waterPrefiltered.SampleLevel(g_PassSampler, reflectionDir, roughness * maxReflectionLod).rgb * waterLighting.IBLIntensity;
    }
#endif
    const float up = saturate(reflectionDir.y);
    if (waterLighting.HasSceneLighting == 0u)
        return lerp(float3(0.35f, 0.48f, 0.65f), legacyZenith, up);
    const float day = smoothstep(-0.16f, 0.10f, waterLighting.SunDirection.y);
    const float3 night = lerp(float3(0.010f, 0.015f, 0.024f), float3(0.018f, 0.027f, 0.046f), up);
    return lerp(night, lerp(waterLighting.SkyHorizon, waterLighting.SkyZenith, up), day) * waterLighting.IBLIntensity;
}

// 화면에 그린 물리 대기 하늘과 같은 SkyView LUT로 하늘을 본다(IBL이 없을 때, 새 물 경로 전용). 태양 원반·구름은 들어 있지 않다.
// 매개화는 atmosphereSkyRadiance.hlsli의 SampleSkyView와 같아야 한다(그 파일은 b1, space3를 하늘 상수로 써서 include할 수 없다).
// shortcut: 위 방향을 (0, 1, 0)으로 둔다(카메라가 원점에서 수 km 안이면 차이 1e-3 rad 미만), 더 멀어지면 카메라 위치를 넘긴다.
float3 SampleWaterSurfaceSky(float3 dir, float roughness, float3 legacyZenith)
{
#if defined(_DX12_) || defined(__spirv__)
    if (waterLighting.HasPrefilteredMap == 0u && waterLighting.SkyViewSun.w > 0.5f)
    {
        const float pi = 3.14159265f;
        const float3 sunDir = waterLighting.SkyViewSun.xyz;
        const float viewCosine = clamp(dir.y, -1.0f, 1.0f);
        const float3 viewHorizontal = float3(dir.x, 0.0f, dir.z);
        const float3 sunHorizontal = float3(sunDir.x, 0.0f, sunDir.z);
        const float horizontalLength = length(viewHorizontal) * length(sunHorizontal);
        const float azimuth = horizontalLength > 1e-6f ? acos(clamp(dot(viewHorizontal, sunHorizontal) / horizontalLength, -1.0f, 1.0f)) : 0.0f;
        const float horizon = -acos(saturate(6360000.0f / waterLighting.SkyViewRadiance.w));
        const float elevation = saturate((asin(viewCosine) - horizon) / (0.5f * pi - horizon));
        uint width, height;
        waterSkyViewLut.GetDimensions(width, height);
        const float2 size = float2(width, height);
        const float2 uv = (0.5f + float2(azimuth / pi, sqrt(elevation)) * (size - 1.0f)) / size;
        const float3 day = waterSkyViewLut.SampleLevel(g_PassSampler, uv, 0).rgb * waterLighting.SkyViewRadiance.rgb;
        // LUT는 해가 지면 0이 된다. 밤하늘은 SampleWaterSky와 같은 값을 더한다.
        const float night = 1.0f - smoothstep(-0.16f, 0.10f, sunDir.y);
        const float3 nightSky = lerp(float3(0.010f, 0.015f, 0.024f), float3(0.018f, 0.027f, 0.046f), saturate(dir.y));
        return (day + nightSky * night) * waterLighting.IBLIntensity;
    }
#endif
    return SampleWaterSky(dir, roughness, legacyZenith);
}

float3 WaterAmbientScale(float3 legacyZenith)
{
    if (waterLighting.HasSceneLighting == 0u)
        return float3(1.0f, 1.0f, 1.0f);
    return clamp(SampleWaterSky(float3(0.0f, 1.0f, 0.0f), 0.85f, legacyZenith) * 1.5f, 0.035f, 1.25f);
}

bool WaterVisibleFace(bool frontFace, float restWaterLevel)
{
    // Pool and ocean meshes use a horizontal rest level. Underwater volumes also supply the view state.
    const bool underwater = waterLighting.UnderwaterImmersion > 0.0f || commonData.CameraPos.y < restWaterLevel - 0.015f;
    return frontFace != underwater;
}

float3 SampleWaveNormal(Texture2D normalMap, SamplerState materialSampler, float2 worldXZ, float time, bool isBC5)
{
    const float2 uv = worldXZ * 1.5f;
    const float2 scrollA = uv + float2(0.04f, 0.03f) * (time * 0.8f);
    const float2 scrollB = uv * 1.5f + float2(-0.03f, 0.045f) * (time * 0.8f);
    const float3 a = DecodeTangentNormal(normalMap.Sample(materialSampler, scrollA).xyz, isBC5);
    const float3 b = DecodeTangentNormal(normalMap.Sample(materialSampler, scrollB).xyz, isBC5);
    return normalize(float3(a.xy + b.xy, max(a.z * b.z, 0.1f)));
}

float WaterGlint(float3 normal, float3 viewDirection, float3 lightDirection, float power)
{
    const float3 halfVector = lightDirection + viewDirection;
    const float halfLengthSquared = dot(halfVector, halfVector);
    const float nDotH = saturate(dot(normal, halfVector) * rsqrt(max(halfLengthSquared, 0.0001f)));
    return step(0.0001f, halfLengthSquared) * pow(nDotH, power) * saturate(dot(normal, lightDirection) * 8.0f);
}

float3 WaterDirectGlints(float3 normal, float3 viewDirection, float power = 256.0f)
{
    if (!WATER_GLINTS)
        return 0.0f;
    if (waterLighting.HasSceneLighting == 0u)
        return float3(1.0f, 0.96f, 0.88f) * WaterGlint(normal, viewDirection, normalize(float3(0.4f, 0.85f, 0.35f)), power);

    const float3 sunDirection = waterLighting.SunDirection;
    return waterLighting.SunColor * waterLighting.SunIntensity * WaterGlint(normal, viewDirection, sunDirection, power) +
        waterLighting.MoonColor * waterLighting.MoonIntensity * WaterGlint(normal, viewDirection, waterLighting.MoonDirection, power);
}

float3 EvaluateWaterPointLights(float3 worldPos, float3 normal, float3 viewDir, float roughness, float3 scatterTint)
{
    const uint count = min(waterLighting.PointLightCount, (uint)WATER_MAX_POINT_LIGHTS);
    if (count == 0u)
        return 0.0f.xxx;

    const float specPower = lerp(220.0f, 18.0f, saturate(roughness));
    const float specNorm = lerp(0.95f, 0.25f, saturate(roughness));
    float3 total = 0.0f.xxx;

    [loop]
    for (uint i = 0u; i < count; ++i)
    {
        const float4 posRange = waterLighting.PointLightPosRange[i];
        const float4 colInt = waterLighting.PointLightColorIntensity[i];
        const float range = max(posRange.w, 0.05f);
        const float3 toLight = posRange.xyz - worldPos;
        const float distSq = dot(toLight, toLight);
        const float dist = sqrt(max(distSq, 1.0e-5f));
        if (dist >= range)
            continue;

        const float3 L = toLight / dist;
        const float smoothFalloff = saturate(1.0f - (dist / range));
        const float atten = (smoothFalloff * smoothFalloff) / (1.0f + 0.06f * distSq);
        const float3 radiance = colInt.rgb * colInt.w * atten;

        // 수면 위 물결 정반사(글린트) + 수중 산란 글로우
        const float3 H = normalize(L + viewDir);
        const float ndoth = saturate(dot(normal, H));
        const float ndotl = saturate(dot(normal, L));
        const float spec = pow(ndoth, specPower) * specNorm * (0.25f + 0.75f * ndotl);
        const float glow = (0.16f + 0.34f * ndotl) * saturate(1.0f - abs(posRange.y - worldPos.y) / range);
        total += radiance * (spec + glow * lerp(float3(0.45f, 0.85f, 0.90f), scatterTint, 0.5f));
    }
    return total;
}

float3 ApplyWaterAtmosphere(float3 color, float3 worldPosition, float3 cameraPosition, float surfaceWeight, float3 tintedRefraction)
{
    // Scene color already contains aerial perspective from the opaque pass.
    color = ApplyAerialPerspective(color, worldPosition, cameraPosition, waterLighting.Aerial, g_PassSampler,
        tintedRefraction * (1.0f - surfaceWeight), surfaceWeight);
    const float4 fog = CalculateFog(waterLighting.Fog, worldPosition, cameraPosition);
    // The refracted scene color already contains fog from the opaque lighting pass.
    return lerp(color, fog.rgb, fog.a * saturate(surfaceWeight));
}

#endif
