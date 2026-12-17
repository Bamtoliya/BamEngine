#include "common.hlsli"
// 물 표면 아래 시선(R4b)은 물 패스와 같은 물 조명 값(b1)·하늘(t11·t14)·파도 식을 쓴다. 패스 샘플러는 g_PassSampler(s0, space3)다.
#include "waterSurface.hlsli"

static const uint MAX_LOCAL_FOG_VOLUMES = 8u;

struct LocalFogData
{
    float4 CenterAndRadius;
    float4 ColorAndDensity;
    float4 Falloff;
};

struct AtmosphereParams
{
    float4 FogSettings;
    float4 FogColorAndScattering;
    float4 LightDirectionAndIntensity;
    float4 LightColor; // RGB: directional light color, W: translucent depth available.
    float4 Flare;
    float4 FlareColorAndRadius;
    float4x4 ShadowMatrices[3];
    float4 ShadowSplitsAndBias;
    uint LocalFogCount;
    uint UnderwaterEnabled;
    float GlobalFogNoiseStrength;
    float GlobalFogWindInfluence;
    LocalFogData LocalFogVolumes[MAX_LOCAL_FOG_VOLUMES];
    float4 WaterMinimumAndImmersion;
    float4 WaterMaximumAndDensity;
    float4 WaterScatterColor;
    float4 WaterAbsorption;  // rgb: 흡수(1/m), w: 후방 산란(1/m)
    float4 WaterScatterTint; // rgb: 머티리얼 ScatterTint, w: 1이면 물 표면 광학(아래 ResolveWaterOptics)
    float4 WaterSurface;     // x: 정지 수면 Y, y: 파도 진폭 배율(0이면 파도 없음, R6c-3 수심 감쇠), z: 배율을 곱한 파도 진폭 합(m), w: 음수면 고정 파도 시각 −w
    float4 WaterCausticParams; // x: 커스틱 세기(0이면 잔물결 맵이 묶이지 않음), y: 잔물결 세기
};

struct PSInput
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

Texture2D<float4> gScene : register(t0, space3);
Texture2D<float4> gPosition : register(t1, space3);
Texture2D<float4> gDiffuse : register(t2, space3);
Texture2D<float> gShadow : register(t3, space3);
Texture2D<float> gTranslucentDepth : register(t4, space3);
ConstantBuffer<AtmosphereParams> gAtmosphere : register(b0, space3);

float SampleCascade(float3 worldPosition, uint cascade)
{
    float4 clip = mul(gAtmosphere.ShadowMatrices[cascade], float4(worldPosition, 1.0f));
    float3 projection = clip.xyz / max(clip.w, 0.0001f);
    if (any(abs(projection.xy) > 1.0f) || projection.z < 0.0f || projection.z > 1.0f)
        return 1.0f;

    float2 offset = float2(cascade % 2u, cascade / 2u) * 0.5f;
    float2 uv = projection.xy * float2(0.25f, -0.25f) + 0.25f + offset;
    uint width, height;
    gShadow.GetDimensions(width, height);
    float2 inset = 0.5f / float2(width, height);
    float depth = gShadow.SampleLevel(g_PassSampler, clamp(uv, offset + inset, offset + 0.5f - inset), 0);
    return projection.z - max(gAtmosphere.ShadowSplitsAndBias.w, 0.0001f) <= depth ? 1.0f : 0.0f;
}

float LightVisibility(float3 worldPosition)
{
    float3 splits = gAtmosphere.ShadowSplitsAndBias.xyz;
    float viewDepth = mul(commonData.View, float4(worldPosition, 1.0f)).z;
    if (viewDepth <= 0.0f || viewDepth >= splits.z)
        return 1.0f;

    uint cascade = viewDepth > splits.y ? 2u : (viewDepth > splits.x ? 1u : 0u);
    float visibility = SampleCascade(worldPosition, cascade);
    float blend = smoothstep(splits[cascade] * 0.85f, splits[cascade], viewDepth);
    if (blend > 0.0f)
        visibility = lerp(visibility, cascade < 2u ? SampleCascade(worldPosition, cascade + 1u) : 1.0f, blend);
    return visibility;
}

bool ClipLocalFog(float3 start, float3 direction, float limit, float4 centerAndRadius, out float2 interval)
{
    interval = 0.0f;
    float radius = centerAndRadius.w;
    float3 fromCenter = start - centerAndRadius.xyz;
    float alongRay = dot(fromCenter, direction);
    float3 closestOffset = fromCenter - direction * alongRay;
    float halfChordSquared = radius * radius - dot(closestOffset, closestOffset);
    if (halfChordSquared <= 0.0f)
        return false;

    float halfChord = sqrt(halfChordSquared);
    interval = clamp(float2(-alongRay - halfChord, -alongRay + halfChord), 0.0f, limit);
    return interval.y > interval.x;
}

float AtmosphereIGN(float2 pixelPos)
{
    const float2 jittered = pixelPos + float2(5.588238f, 5.588238f) * frac(commonData.Time * 60.0f);
    return frac(52.9829189f * frac(dot(jittered, float2(0.06711056f, 0.00583715f))));
}

float FogHash31(float3 p)
{
    p = frac(p * float3(0.1031f, 0.1030f, 0.0973f));
    p += dot(p, p.yxz + 33.33f);
    return frac((p.x + p.y) * p.z);
}

float FogValueNoise3D(float3 p)
{
    const float3 i = floor(p);
    const float3 f = frac(p);
    const float3 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    const float n000 = FogHash31(i + float3(0.0f, 0.0f, 0.0f));
    const float n100 = FogHash31(i + float3(1.0f, 0.0f, 0.0f));
    const float n010 = FogHash31(i + float3(0.0f, 1.0f, 0.0f));
    const float n110 = FogHash31(i + float3(1.0f, 1.0f, 0.0f));
    const float n001 = FogHash31(i + float3(0.0f, 0.0f, 1.0f));
    const float n101 = FogHash31(i + float3(1.0f, 0.0f, 1.0f));
    const float n011 = FogHash31(i + float3(0.0f, 1.0f, 1.0f));
    const float n111 = FogHash31(i + float3(1.0f, 1.0f, 1.0f));
    const float nx00 = lerp(n000, n100, u.x);
    const float nx10 = lerp(n010, n110, u.x);
    const float nx01 = lerp(n001, n101, u.x);
    const float nx11 = lerp(n011, n111, u.x);
    return lerp(lerp(nx00, nx10, u.y), lerp(nx01, nx11, u.y), u.z);
}

float SampleFogClumpNoise3D(float3 p)
{
    const float3 warp = float3(
        FogValueNoise3D(p * 0.72f + float3(3.1f, 5.7f, 1.9f)),
        FogValueNoise3D(p * 0.72f + float3(11.3f, 2.3f, 7.7f)),
        FogValueNoise3D(p * 0.72f + float3(5.9f, 13.1f, 4.3f))
    ) - 0.5f;
    const float3 wp = p + warp * 0.65f;
    const float n = FogValueNoise3D(wp) * 0.65f + FogValueNoise3D(wp * 2.13f + float3(7.1f, 3.7f, 11.3f)) * 0.35f;
    return smoothstep(0.28f, 0.74f, n);
}

float SampleLocalFogDensity(LocalFogData fog, float3 samplePosition, float3 windAdvect, float3 windTiltVec, out float outEdgeWeight)
{
    const float r = max(fog.CenterAndRadius.w, 0.001f);
    const float relY = clamp((samplePosition.y - fog.CenterAndRadius.y) / r, -1.0f, 1.0f);
    const float3 tiltedPos = samplePosition - windTiltVec * (max(relY + 0.35f, 0.0f) * r);
    const float fraction = distance(tiltedPos, fog.CenterAndRadius.xyz) / r;
    const float edgeWeight = 1.0f - smoothstep(1.0f - fog.Falloff.x, 1.0f, fraction);
    outEdgeWeight = edgeWeight;
    if (edgeWeight <= 0.0f)
        return 0.0f;

    float localDensity = edgeWeight * fog.ColorAndDensity.w;
    if (fog.Falloff.y > 0.001f)
    {
        const float3 localAdvect = windAdvect * fog.Falloff.w + float3(0.0f, commonData.Time * 0.45f * fog.Falloff.w, 0.0f);
        const float3 localP = (tiltedPos - localAdvect) * fog.Falloff.z;
        const float ln = SampleFogClumpNoise3D(localP);
        const float eroded = saturate((edgeWeight - (1.0f - ln) * 0.68f * fog.Falloff.y) / max(1.0f - 0.55f * fog.Falloff.y, 0.25f));
        localDensity = lerp(edgeWeight, eroded * (0.20f + 2.10f * ln), fog.Falloff.y) * fog.ColorAndDensity.w;
    }
    return localDensity;
}

void IntegrateFogRange(float3 start, float3 direction, float2 interval, uint stepCount, uint localMask,
    float3 globalAmbient, float3 sun, float stepJitter, inout float3 scattering, inout float transmittance)
{
    const bool hasLocalFog = localMask != 0u;
    if (interval.y <= interval.x || (!hasLocalFog && gAtmosphere.FogSettings.x <= 0.0f))
        return;

    const float2 windDir = commonData.FoliageWind.DirectionSpeedStrength.xy;
    const float windSpeed = commonData.FoliageWind.DirectionSpeedStrength.z;
    const float windStr = max(commonData.FoliageWind.DirectionSpeedStrength.w, 0.25f);
    const float3 windAdvect = float3(windDir.x, 0.0f, windDir.y) * (commonData.Time * windSpeed * windStr * 0.35f);
    const float3 windTiltVec = float3(windDir.x, 0.0f, windDir.y) * saturate(windSpeed * windStr * 0.08f) * 0.45f;
    const float3 toSun = normalize(gAtmosphere.LightDirectionAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));

    float previous = interval.x;
    [loop]
    for (uint i = 0; i < stepCount && transmittance >= 0.005f; ++i)
    {
        float t = float(i + 1u) / float(stepCount);
        float end = lerp(interval.x, interval.y, hasLocalFog ? t : t * t);
        float3 samplePosition = start + direction * lerp(previous, end, stepJitter);
        float height = (gAtmosphere.FogSettings.y - samplePosition.y) * gAtmosphere.FogSettings.z;
        float density = min(gAtmosphere.FogSettings.x * exp(clamp(height, -16.0f, 8.0f)), 2.0f);
        if (density > 0.0f && gAtmosphere.GlobalFogNoiseStrength > 0.001f)
        {
            const float3 globalP = (samplePosition - windAdvect * gAtmosphere.GlobalFogWindInfluence) * 0.09f;
            const float gn = SampleFogClumpNoise3D(globalP);
            density *= lerp(1.0f, gn * 2.25f, gAtmosphere.GlobalFogNoiseStrength);
        }
        float3 weightedAmbient = density * globalAmbient;
        float3 weightedSunTint = density * float3(1.0f, 1.0f, 1.0f);
        uint remainingVolumes = localMask;
        [loop]
        while (remainingVolumes != 0u)
        {
            const uint index = firstbitlow(remainingVolumes);
            remainingVolumes &= remainingVolumes - 1u;
            const LocalFogData fog = gAtmosphere.LocalFogVolumes[index];
            float edgeWeight = 0.0f;
            const float localDensity = SampleLocalFogDensity(fog, samplePosition, windAdvect, windTiltVec, edgeWeight);
            if (localDensity > 0.0005f)
            {
                const float r = max(fog.CenterAndRadius.w, 0.001f);
                float unusedEdge = 0.0f;
                const float d0 = SampleLocalFogDensity(fog, samplePosition + toSun * (r * 0.14f), windAdvect, windTiltVec, unusedEdge);
                const float d1 = SampleLocalFogDensity(fog, samplePosition + toSun * (r * 0.34f), windAdvect, windTiltVec, unusedEdge);
                const float d2 = SampleLocalFogDensity(fog, samplePosition + toSun * (r * 0.62f), windAdvect, windTiltVec, unusedEdge);
                const float shadowOD = d0 * (r * 0.18f) + d1 * (r * 0.24f) + d2 * (r * 0.34f);
                const float sunSelfShadow = max(exp(-shadowOD * 2.2f), exp(-shadowOD * 0.55f) * 0.28f);
                const float powder = lerp(0.55f, 1.15f, 1.0f - exp(-localDensity * r * 0.65f));
                const float relYNorm = saturate(((samplePosition.y - fog.CenterAndRadius.y) / r) * 0.5f + 0.5f);
                const float heightShade = lerp(0.45f, 1.15f, relYNorm);
                const float coreAO = lerp(1.0f, 0.38f, saturate(edgeWeight * 0.75f + (1.0f - relYNorm) * 0.35f));

                weightedAmbient += localDensity * fog.ColorAndDensity.rgb * (heightShade * coreAO) * 0.55f;
                weightedSunTint += localDensity * fog.ColorAndDensity.rgb * (sunSelfShadow * powder * 1.35f);
                density += localDensity;
            }
        }
        const float invDensity = 1.0f / max(density, 0.00001f);
        const float3 ambient = hasLocalFog ? weightedAmbient * invDensity : globalAmbient;
        const float3 sunTint = hasLocalFog ? weightedSunTint * invDensity : float3(1.0f, 1.0f, 1.0f);

        float segmentT = exp(-density * (end - previous));
        float visibility = 1.0f;
        if (any(sun > 0.0f) && gAtmosphere.ShadowSplitsAndBias.z > 0.0f)
            visibility = LightVisibility(samplePosition);
        scattering += transmittance * (1.0f - segmentT) * (ambient + sun * sunTint * visibility);
        transmittance *= segmentT;
        previous = end;
    }
}

float3 ResolveVolume(float3 sceneColor, float2 uv, bool hasSurface, float3 surface)
{
    float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    float4 nearPoint = mul(commonData.InvViewProjection, float4(ndc, 0.0f, 1.0f));
    float4 midPoint = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 start = nearPoint.xyz / nearPoint.w;
    float3 direction = normalize(midPoint.xyz / midPoint.w - start);
    float distanceLimit = gAtmosphere.FogSettings.w;
    if (hasSurface)
        distanceLimit = clamp(dot(surface - start, direction), 0.0f, distanceLimit);

    if (gAtmosphere.LightColor.w > 0.5f)
    {
        float depth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        float startZ = mul(commonData.View, float4(start, 1.0f)).z;
        float directionZ = mul(commonData.View, float4(direction, 0.0f)).z;
        // shortcut: the nearest mesh depth also limits fog behind it; use per-layer fog for accurate transmission.
        if (depth > 0.0f && directionZ > 0.0001f)
            distanceLimit = min(distanceLimit, max((depth - startZ) / directionZ, 0.0f));
    }

    const float g = 0.62f;
    float cosine = dot(direction, gAtmosphere.LightDirectionAndIntensity.xyz);
    float phase = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * cosine, 0.05f), 1.5f);
    float strength = gAtmosphere.LightDirectionAndIntensity.w * gAtmosphere.FogColorAndScattering.w;
    float3 sun = gAtmosphere.LightColor.rgb * (phase * strength);
    float3 ambient = gAtmosphere.FogColorAndScattering.rgb * 0.58f;
    float3 scattering = 0.0f;
    float transmittance = 1.0f;
    float2 intervals[MAX_LOCAL_FOG_VOLUMES];
    uint hitMask = 0u;
    [loop]
    for (uint index = 0u; index < gAtmosphere.LocalFogCount; ++index)
    {
        const float4 sphere = gAtmosphere.LocalFogVolumes[index].CenterAndRadius;
        if (ClipLocalFog(start, direction, distanceLimit, sphere, intervals[index]))
            hitMask |= 1u << index;
    }
    uint sceneW, sceneH;
    gScene.GetDimensions(sceneW, sceneH);
    const float stepJitter = AtmosphereIGN(uv * float2(sceneW, sceneH));
    if (hitMask == 0u)
    {
        IntegrateFogRange(start, direction, float2(0.0f, distanceLimit), 16u, 0u, ambient, sun, stepJitter, scattering, transmittance);
        return sceneColor * transmittance + scattering;
    }

    const uint hitCount = countbits(hitMask);
    const uint globalSteps = 16u / (hitCount + 1u);
    const uint localSteps = min(14u, 32u / (2u * hitCount - 1u));
    float intervalStart = 0.0f;
    [loop]
    for (uint segment = 0u; segment <= 2u * hitCount && intervalStart < distanceLimit && transmittance >= 0.005f; ++segment)
    {
        float intervalEnd = distanceLimit;
        uint activeMask = 0u;
        uint remainingHits = hitMask;
        [loop]
        while (remainingHits != 0u)
        {
            const uint index = firstbitlow(remainingHits);
            remainingHits &= remainingHits - 1u;
            const float2 range = intervals[index];
            if (intervalStart < range.x)
                intervalEnd = min(intervalEnd, range.x);
            else if (intervalStart < range.y)
            {
                intervalEnd = min(intervalEnd, range.y);
                activeMask |= 1u << index;
            }
        }
        IntegrateFogRange(start, direction, float2(intervalStart, intervalEnd),
            activeMask != 0u ? localSteps : globalSteps, activeMask, ambient, sun, stepJitter, scattering, transmittance);
        intervalStart = intervalEnd;
    }
    return sceneColor * transmittance + scattering;
}

float SunVisibility(float2 uv, float radius, float aspect)
{
    static const float2 offsets[5] = {
        float2(0, 0), float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1)
    };
    float visibility = 0.0f;
    [unroll]
    for (uint i = 0; i < 5u; ++i)
    {
        float2 sampleUV = uv + offsets[i] * radius * 0.48f / float2(aspect, 1);
        float3 color = gScene.SampleLevel(g_PassSampler, sampleUV, 0).rgb;
        float sky = 1.0f - step(0.01f, gDiffuse.SampleLevel(g_PassSampler, sampleUV, 0).a);
        visibility += sky * smoothstep(0.48f, 0.91f, max(color.r, max(color.g, color.b)));
    }
    return visibility * 0.2f;
}

float3 ResolveFlare(float2 uv)
{
    float2 sun = gAtmosphere.Flare.xy;
    float2 aspect = float2(gAtmosphere.Flare.w, 1.0f);
    float sunRadius = gAtmosphere.FlareColorAndRadius.w;
    float visibility = SunVisibility(sun, sunRadius, aspect.x);
    float2 axis = float2(0.5f, 0.5f) - sun;
    float glow = exp(-length((uv - sun) * aspect) / (sunRadius + 0.016f));
    float ghost1 = 1.0f - smoothstep(0.016f, 0.048f, length((uv - (sun + axis * 1.29f)) * aspect));
    float ghost2 = 1.0f - smoothstep(0.007f, 0.027f, length((uv - (sun + axis * 1.7f)) * aspect));
    float halo = exp(-abs(length((uv - (sun + axis * 2.0f)) * aspect) - 0.10f) * 72.0f);
    return (glow * gAtmosphere.FlareColorAndRadius.rgb + ghost1 * float3(0.28f, 0.53f, 0.45f) +
        ghost2 * float3(0.6f, 0.3f, 0.14f) + halo * float3(0.30f, 0.19f, 0.12f)) *
        (gAtmosphere.Flare.z * visibility);
}

float WaterExitDistance(float origin, float direction, float minimum, float maximum)
{
    if (abs(direction) < 1e-5f)
        return 1e6f;
    return ((direction > 0.0f ? maximum : minimum) - origin) / direction;
}

// 부력(WaterSurface::SampleOcean)과 같은 고정점 4회로, 변위 뒤 XZ가 xz인 수면의 정지 수면 대비 높이를 찾는다.
// scale: 진폭 배율(R6c-3). shortcut: 카메라 지점 수심의 배율 하나를 화면 전체에 쓴다, 물속 수면선이 해안에서 어긋나면 픽셀마다 수심을 구한다.
float WaterWaveHeightAt(float2 xz, float time, float scale)
{
    float2 origin = xz;
    [loop]
    for (uint i = 0u; i < 4u; ++i)
        origin = xz - EvaluateOcean(origin, time, 0.0f.xx, 0.0f.xx, scale).Offset.xz;
    return EvaluateOcean(origin, time, 0.0f.xx, 0.0f.xx, scale).Offset.y;
}

// 물속 햇빛 단일 산란(빛줄기, 계획 3.13절 R4c). 굴절된 햇빛이 시선 위 점까지 수심만큼 감쇠하고, 태양 그림자 맵으로 가려지며,
// 그 점의 R5b 곡률 커스틱으로 밝기가 바뀐다. 커스틱은 수면 점을 햇빛 진행 방향으로 투영해 읽으므로 그 방향으로 늘어진 기둥이 된다.
// 산란 계수 b는 머티리얼 후방 산란 bb에서 해양 입자의 후방 산란 비율(약 2%)로 추정하고, 위상은 전방이 강한 Henyey-Greenstein이다.
// 전방 산란은 감쇠(c = a + bb)에서 뺐으므로(WaterTransmittance) 여기서 더하는 빛과 겹치지 않는다.
// shortcut: 60 m까지 16단계만 적분한다(그 너머 햇빛 산란 없음), 맑은 물에서 먼 빛기둥이 끊겨 보이면 범위를 늘린다.
// shortcut: 표본 잡음을 시간·공간으로 거르지 않는다(TAA 뒤 패스), 잡음이 여전히 거슬리면 빛줄기만 반 해상도로 그려 흐림·시간 누적한다.
// shortcut: 수면 굴절 투과율은 평평한 수면의 프레넬로 본다(파도 기울기 무시).
static const uint WATER_SHAFT_STEPS = 16u;
static const float WATER_SHAFT_RANGE = 60.0f;
static const float WATER_SCATTER_PER_BACKSCATTER = 50.0f;
static const float WATER_SHAFT_PHASE_G = 0.85f;

float3 WaterSunShafts(float3 origin, float3 ray, float rayLength, float3 extinction, float restLevel, float time, float pixelAngle,
    float jitter)
{
    const float3 sunDirection = waterLighting.SunDirection;
    if (waterLighting.HasSceneLighting == 0u || waterLighting.SunIntensity <= 0.0f || sunDirection.y <= 0.0f)
        return 0.0f;

    const float3 travel = refract(-sunDirection, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f); // 물속 햇빛 진행 방향
    const float sunCosine = max(-travel.y, 0.2f);
    const float g = WATER_SHAFT_PHASE_G;
    const float phase = (1.0f - g * g) / (4.0f * 3.14159265f * pow(max(1.0f + g * g - 2.0f * g * dot(travel, -ray), 1.0e-4f), 1.5f));
    const float scattering = gAtmosphere.WaterAbsorption.w * WATER_SCATTER_PER_BACKSCATTER;
    const float3 source = waterLighting.SunColor * (waterLighting.SunIntensity * (1.0f - WaterFresnel(sunDirection.y)) * scattering * phase);
    const bool shadows = gAtmosphere.ShadowSplitsAndBias.z > 0.0f;
    const float range = min(rayLength, WATER_SHAFT_RANGE);
    float3 result = 0.0f;
    float3 viewTransmittance = 1.0f;
    float previous = 0.0f;
    [loop]
    for (uint i = 0u; i < WATER_SHAFT_STEPS; ++i)
    {
        // 가까운 곳을 촘촘히(제곱 분포), 구간 안 표본 위치는 픽셀마다 흔들어 계단 무늬를 잡음으로 바꾼다.
        // 단계마다 지터를 황금비만큼 어긋나게 해(R1 수열) 모든 단계가 같이 움직이며 잡음의 격자 구조가 드러나는 것을 막는다
        // (이 패스는 TAA 뒤라 시간으로 평균되지 않는다, 사용자 보고 2026-12-16).
        const float fraction = float(i + 1u) / float(WATER_SHAFT_STEPS);
        const float end = range * fraction * fraction;
        const float s = lerp(previous, end, frac(jitter + 0.618034f * float(i)));
        const float3 p = origin + ray * s;
        const float depth = max(restLevel - p.y, 0.0f);
        float light = shadows ? LightVisibility(p) : 1.0f;
        [branch] if (light > 0.0f && gAtmosphere.WaterCausticParams.x > 0.0f)
        {
            const float footprint = pixelAngle * max(s, 0.1f);
            light *= WaterCaustics(p, depth, time, gAtmosphere.WaterCausticParams.x, gAtmosphere.WaterCausticParams.y,
                float2(footprint, 0.0f), float2(0.0f, footprint));
        }
        const float3 segmentTransmittance = exp(-extinction * (end - previous));
        result += viewTransmittance * (1.0f - segmentTransmittance) / extinction * exp(-extinction * (depth / sunCosine)) * light;
        viewTransmittance *= segmentTransmittance;
        previous = end;
    }
    return result * source;
}

// 물 표면 머티리얼 아래 시선(물 렌더링 계획 3.13절 R4b). 소산 c = a + bb로 감쇠하고, 경로 산란은 물 표면 아랫면의
// 깊은 물 색(ShadeWaterUnderside의 deepWater)을 수심에 따라 exp(−Kd·수심)으로 줄인 값에서 받는다.
// 시선 위 산란: ∫₀ᴰ c·e^(−c·s)·L₀·e^(−Kd·(z₀ − s·ray.y)) ds = L₀·c·(e^(−Kd·z₀) − e^(−Kd·z₀ − k·D)) / k, k = c − Kd·ray.y.
// 수평으로 멀리 보면 L₀·e^(−Kd·z₀)로 수렴해 수면 바로 아래에서는 전반사 천장 색과 이어진다.
// R4c: 햇빛 단일 산란(WaterSunShafts)을 더하고, 물속 표면(G-Buffer)에는 햇빛이 닿는 곳에 곡률 커스틱을 곱한다.
float3 ResolveWaterOptics(float3 sceneColor, float2 uv, bool hasSurface, float3 surface)
{
    const float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    const float4 nearPoint = mul(commonData.InvViewProjection, float4(ndc, 0.0f, 1.0f));
    const float4 target = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    const float3 lens = nearPoint.xyz / nearPoint.w;
    const float3 origin = commonData.CameraPos;
    const float3 ray = normalize(target.xyz / target.w - origin);
    const float4 water = gAtmosphere.WaterSurface;
    const float time = water.w < 0.0f ? -water.w : commonData.Time;
    // 미분은 분기 전에 구한다: 픽셀 하나의 시선 각도(빛줄기 커스틱 밉), 표면 위치의 픽셀 간 변화(표면 커스틱 밉).
    const float pixelAngle = max(length(ddx(ray)), length(ddy(ray)));
    const float3 surfaceDx3 = ddx(surface);
    const float3 surfaceDy3 = ddy(surface);
    const float2 surfaceDx = surfaceDx3.xz;
    const float2 surfaceDy = surfaceDy3.xz;
    // 표면 법선은 위치의 화면 미분으로 근사한다(G-Buffer 법선을 묶지 않음). 카메라 쪽을 향하게 뒤집는다.
    float3 surfaceNormal = normalize(cross(surfaceDy3, surfaceDx3) + float3(0.0f, 1.0e-6f, 0.0f));
    if (dot(surfaceNormal, -ray) < 0.0f)
        surfaceNormal = -surfaceNormal;
    uint width, height;
    gScene.GetDimensions(width, height);
    const float2 pixel = uv * float2(width, height);
    const float jitter = frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f)))); // 교차 기울기 잡음

    // 수면선: 근평면 점이 그 위치의 파도 수면보다 아래인 픽셀만 물속이다. 경계는 근평면에서 약 1픽셀 폭으로 거르며,
    // 미분은 분기 밖에서 구한다. 파도 마루보다 아래면 파도를 계산하지 않는다.
    const float pixelHeight = max(abs(ddx(lens.y)) + abs(ddy(lens.y)), 1.0e-6f);
    float submerged = 1.0f;
    [branch] if (lens.y > water.x - water.z)
    {
        const float height = water.x + (water.y > 0.0f ? WaterWaveHeightAt(lens.xz, time, water.y) : 0.0f);
        submerged = saturate((height - lens.y) / pixelHeight + 0.5f);
    }
    [branch] if (submerged <= 0.0f)
        return sceneColor;

    // 시선이 물속을 지나는 길이: G-Buffer 표면, 가장 앞 반투명 면(물 표면 아랫면), 파도 마루 높이 중 가장 가까운 곳까지.
    // 아무것도 없으면(아래로 열린 깊은 물) 충분히 먼 물로 본다.
    float distance = 1.0e4f;
    const float surfaceDistance = max(dot(surface - origin, ray), 0.0f);
    if (hasSurface)
        distance = surfaceDistance;
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        const float translucentDepth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        const float viewRayZ = mul((float3x3)commonData.View, ray).z;
        if (translucentDepth > 0.0f && viewRayZ > 0.0001f)
            distance = min(distance, translucentDepth / viewRayZ);
    }
    if (ray.y > 1.0e-4f)
        distance = min(distance, max(water.x + water.z - origin.y, 0.0f) / ray.y);

    const float3 absorption = gAtmosphere.WaterAbsorption.rgb;
    const float backscattering = gAtmosphere.WaterAbsorption.w;
    const float3 extinction = max(absorption + backscattering, 1.0e-4f);
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);
    const float3 deepWater = WaterInscatter(absorption, backscattering, 0.0f, legacyZenith) * gAtmosphere.WaterScatterTint.rgb;
    // 하향 확산 감쇠 Kd ≈ c / 평균 코사인 0.8(WaterTwoWayPath의 하향 경로와 같은 근사).
    const float3 kd = extinction / 0.8f;
    const float cameraDepth = max(water.x - origin.y, 0.0f);
    const float3 k = extinction - kd * ray.y;
    const float3 safeK = max(abs(k), 1.0e-4f) * (step(0.0f, k) * 2.0f - 1.0f);
    // 두 지수를 합쳐 계산한다(위를 볼 때 k < 0이라 따로 계산하면 깊은 곳에서 넘친다).
    const float3 inscatter = deepWater * extinction *
        (exp(-kd * cameraDepth) - exp(-kd * cameraDepth - safeK * distance)) / safeK;

    // 물속 표면 커스틱: 가장 앞이 G-Buffer 표면(물 표면 아랫면·마루 높이가 앞을 막지 않음)이고 수면 아래일 때만.
    float3 bottomColor = sceneColor;
    const float surfaceDepth = water.x - surface.y;
    [branch] if (hasSurface && distance >= surfaceDistance - 0.05f && surfaceDepth > 0.0f && gAtmosphere.WaterCausticParams.x > 0.0f)
    {
        const float sunlit = gAtmosphere.ShadowSplitsAndBias.z > 0.0f ? LightVisibility(surface + waterLighting.SunDirection * 0.05f) : 1.0f;
        const float caustics = WaterCaustics(surface, surfaceDepth, time, gAtmosphere.WaterCausticParams.x, gAtmosphere.WaterCausticParams.y,
            surfaceDx, surfaceDy);
        // 커스틱은 햇빛 몫에만 생기므로 햇빛을 비스듬히 받는 면(벽)일수록 약하게 한다. 바닥(수평면)은 1이라 R5b와 같다.
        // shortcut: 햇빛 몫을 굴절 햇빛과 법선의 코사인 비로 근사한다(하늘빛 비중 무시), 조명 버퍼를 나눠 받으면 햇빛 몫에만 곱한다.
        const float3 sunTravel = refract(-waterLighting.SunDirection, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
        const float sunFacing = saturate(dot(surfaceNormal, -sunTravel) / max(-sunTravel.y, 0.2f));
        bottomColor *= lerp(1.0f, caustics, sunlit * sunFacing);
    }
    const float3 shafts = WaterSunShafts(origin, ray, distance, extinction, water.x, time, pixelAngle, jitter) * gAtmosphere.WaterScatterTint.rgb;
    const float3 submergedColor = bottomColor * exp(-extinction * distance) + inscatter + shafts;
    return lerp(sceneColor, submergedColor, submerged);
}

float3 ResolveUnderwater(float3 sceneColor, float2 uv, bool hasSurface, float3 surface)
{
    if (gAtmosphere.WaterScatterTint.w > 0.5f)
        return ResolveWaterOptics(sceneColor, uv, hasSurface, surface);

    const float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    const float4 target = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    const float3 origin = commonData.CameraPos;
    const float3 ray = normalize(target.xyz / target.w - origin);
    const float3 lower = gAtmosphere.WaterMinimumAndImmersion.xyz;
    const float3 upper = gAtmosphere.WaterMaximumAndDensity.xyz;
    const float x = WaterExitDistance(origin.x, ray.x, lower.x, upper.x);
    const float y = WaterExitDistance(origin.y, ray.y, lower.y, upper.y);
    const float z = WaterExitDistance(origin.z, ray.z, lower.z, upper.z);
    float distance = min(min(x, y), z);
    if (hasSurface)
        distance = min(distance, dot(surface - origin, ray));
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        const float translucentDepth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        const float viewRayZ = mul((float3x3)commonData.View, ray).z;
        if (translucentDepth > 0.0f && viewRayZ > 0.0001f)
            distance = min(distance, translucentDepth / viewRayZ);
    }

    const float path = max(distance, 0.0f) * gAtmosphere.WaterMaximumAndDensity.w;
    const float3 transmission = exp(-path * float3(1.9f, 0.85f, 0.55f));
    const float3 submerged = sceneColor * transmission + gAtmosphere.WaterScatterColor.rgb * (1.0f - transmission);
    return lerp(sceneColor, submerged, gAtmosphere.WaterMinimumAndImmersion.w);
}

float4 main(PSInput input) : SV_TARGET
{
    float4 source = gScene.SampleLevel(g_PassSampler, input.TexCoord, 0);
    const bool fog = gAtmosphere.FogSettings.x > 0.0f || gAtmosphere.LocalFogCount != 0u;
    const bool underwater = gAtmosphere.UnderwaterEnabled != 0u;
    if (fog || underwater)
    {
        bool hasSurface = gDiffuse.SampleLevel(g_PassSampler, input.TexCoord, 0).a >= 0.01f;
        float3 surface = gPosition.SampleLevel(g_PassSampler, input.TexCoord, 0).xyz;
        if (fog)
            source.rgb = ResolveVolume(source.rgb, input.TexCoord, hasSurface, surface);
        if (underwater)
            source.rgb = ResolveUnderwater(source.rgb, input.TexCoord, hasSurface, surface);
    }
    if (gAtmosphere.Flare.z > 0.0f)
        source.rgb += ResolveFlare(input.TexCoord);
    return source;
}
