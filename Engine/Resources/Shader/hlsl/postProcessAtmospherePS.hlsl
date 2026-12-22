#include "common.hlsli"
#include "worldPosition.hlsli"
// 물 표면 아래 시선(R4b)은 물 패스와 같은 물 조명 값(b1)·하늘(t11·t14)·파도 식을 쓴다. 패스 샘플러는 g_PassSampler(s0, space3)다.
#include "waterSurface.hlsli"
#include "unifiedWater.hlsli"
#include "unifiedWater.hlsli"

static const uint MAX_LOCAL_FOG_VOLUMES = 8u;
static const uint MAX_ACTIVE_FLUID_VOLUMES = 4u;
static const uint MAX_ACTIVE_LIQUID_VOLUMES = 2u;

struct LocalFogData
{
    float4 CenterAndRadius;
    float4 ColorAndDensity;
    float4 Falloff;
};

struct FluidVolumeData
{
    float4x4 WorldToLocal;
    float4 BoundsAndDensity; // xyz: BoundsHalfExtents, w: DensityScale
    float4 ColorAndGrid;     // rgb: FogColor, w: GridDimension
};

struct LiquidVolumeData
{
    float4x4 WorldToLocal;
    float4 BoundsAndRadius; // xyz: BoundsHalfExtents, w: ParticleRadius
    float4 ColorAndMode;    // rgb: LiquidColor, w: SurfaceMode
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
    uint FluidVolumeCount;
    uint3 _FluidPad;
    FluidVolumeData FluidVolumes[MAX_ACTIVE_FLUID_VOLUMES];
    uint ParticleFluidCount;
    uint SsfrEnabled;
    uint2 _LiquidPad;
    LiquidVolumeData LiquidVolumes[MAX_ACTIVE_LIQUID_VOLUMES];
    float4 SsfrLiquidColor; // w: 1이면 WaterLightingData + 하늘 IBL 활성
    float4 LiquidAbsorption; // rgb: Absorption(1/m), w: Backscattering(1/m)
    float4 LiquidScatterTintAndRoughness; // rgb: ScatterTint, w: Roughness
};

struct PSInput
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

Texture2D<float4> gScene : register(t0, space3);
Texture2D<float> gDepth : register(t1, space3);
Texture2D<float4> gDiffuse : register(t2, space3);
Texture2D<float> gShadow : register(t3, space3);
Texture2D<float> gTranslucentDepth : register(t4, space3);
Texture3D<float2> gFluidDensity0 : register(t5, space3);
Texture3D<float2> gFluidDensity1 : register(t6, space3);
Texture3D<float2> gFluidDensity2 : register(t7, space3);
Texture3D<float2> gFluidDensity3 : register(t8, space3);
Texture3D<float2> gLiquidSdf0 : register(t9, space3);
Texture3D<float2> gLiquidSdf1 : register(t10, space3);
Texture2D<float> gSsfrDepth : register(t12, space3);
Texture2D<uint> gSsfrThickness : register(t13, space3);
Texture2D<uint> gSsfrFoam : register(t15, space3);
// Phase Q2: 2회 Bilateral Smooth된 (Thickness, Foam) R16G16F
Texture2D<float2> gSsfrAttr : register(t17, space3);
// waterSurface.hlsli의 g_WaterFoamCausticsSampler와 s1(space1) 슬롯을 공유한다(AtmosphereEffect가 슬롯 1에 LinearClamp 바인딩).
#define gFluidLinearClamp g_WaterFoamCausticsSampler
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

// TAA 이후(ScenePostProcess) 단계에서 템포럴 누적 없이 매 프레임 Time*60 지터를 주면 정지 화면에서도 산란광이 60Hz로 자글거린다.
// 공간적으로 안정된 Interleaved Gradient Noise 디더링을 사용해 TAA 이후 깜빡임을 원천 차단한다.
float AtmosphereIGN(float2 pixelPos)
{
    return frac(52.9829189f * frac(dot(pixelPos, float2(0.06711056f, 0.00583715f))));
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
        IntegrateFogRange(start, direction, float2(0.0f, distanceLimit), 24u, 0u, ambient, sun, stepJitter, scattering, transmittance);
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

float SampleFluidDensityRaw(uint volumeIndex, float3 uvw)
{
    if (volumeIndex == 0u) return gFluidDensity0.SampleLevel(gFluidLinearClamp, uvw, 0.0f).x;
    if (volumeIndex == 1u) return gFluidDensity1.SampleLevel(gFluidLinearClamp, uvw, 0.0f).x;
    if (volumeIndex == 2u) return gFluidDensity2.SampleLevel(gFluidLinearClamp, uvw, 0.0f).x;
    return gFluidDensity3.SampleLevel(gFluidLinearClamp, uvw, 0.0f).x;
}

bool IntersectFluidOBB(float3 localOrigin, float3 localDir, float3 halfExtents, float maxDist, out float2 interval)
{
    interval = float2(0.0f, 0.0f);
    float3 safeDir = float3(
        abs(localDir.x) < 1e-6f ? (localDir.x >= 0.0f ? 1e-6f : -1e-6f) : localDir.x,
        abs(localDir.y) < 1e-6f ? (localDir.y >= 0.0f ? 1e-6f : -1e-6f) : localDir.y,
        abs(localDir.z) < 1e-6f ? (localDir.z >= 0.0f ? 1e-6f : -1e-6f) : localDir.z);
    float3 invDir = 1.0f / safeDir;
    float3 t0 = (-halfExtents - localOrigin) * invDir;
    float3 t1 = ( halfExtents - localOrigin) * invDir;
    float3 tMinV = min(t0, t1);
    float3 tMaxV = max(t0, t1);
    float tNear = max(max(tMinV.x, tMinV.y), tMinV.z);
    float tFar = min(min(tMaxV.x, tMaxV.y), tMaxV.z);
    interval = float2(max(tNear, 0.0f), min(tFar, maxDist));
    return interval.y > interval.x;
}

float SampleFluidVolumeDensity(uint volumeIndex, FluidVolumeData vol, float3 localPos, bool applyDetail, out float outEdgeWeight)
{
    const float3 halfExtents = max(vol.BoundsAndDensity.xyz, float3(0.05f, 0.05f, 0.05f));
    const float3 normAbs = abs(localPos) / halfExtents;
    const float maxAxis = max(normAbs.x, max(normAbs.y, normAbs.z));
    // 볼륨 경계 외곽 12% 소프트 페이드로 박스 절단면 방지
    const float edgeWeight = 1.0f - smoothstep(0.88f, 1.0f, maxAxis);
    outEdgeWeight = edgeWeight;
    if (edgeWeight <= 0.0f)
        return 0.0f;

    const float3 uvw = saturate(localPos / (halfExtents * 2.0f) + 0.5f);
    const float rawDensity = max(SampleFluidDensityRaw(volumeIndex, uvw), 0.0f);
    if (rawDensity <= 0.002f)
        return 0.0f;

    float sculpted = rawDensity;
    if (applyDetail)
    {
        // 격자 해상도 이상의 미세 연기 말림 가장자리 침식 (저밀도 외곽일수록 선명하게 조각)
        const float3 detailP = localPos * 0.95f + float3(0.0f, -commonData.Time * 0.55f, 0.0f);
        const float detailN = SampleFogClumpNoise3D(detailP);
        const float erosion = (1.0f - detailN) * 0.32f * (1.0f - saturate(rawDensity * 0.9f));
        sculpted = max(rawDensity - erosion, 0.0f) * lerp(0.72f, 1.32f, detailN);
    }
    return sculpted * vol.BoundsAndDensity.w * edgeWeight;
}

float3 ResolveFluidSmoke(float3 sceneColor, float2 uv, bool hasSurface, float3 surface)
{
    const uint count = min(gAtmosphere.FluidVolumeCount, MAX_ACTIVE_FLUID_VOLUMES);
    if (count == 0u)
        return sceneColor;

    float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    float4 nearPoint = mul(commonData.InvViewProjection, float4(ndc, 0.0f, 1.0f));
    float4 midPoint = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 start = nearPoint.xyz / nearPoint.w;
    float3 direction = normalize(midPoint.xyz / midPoint.w - start);

    float distanceLimit = 1000.0f;
    if (hasSurface)
        distanceLimit = clamp(dot(surface - start, direction), 0.0f, distanceLimit);
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        float depth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        float startZ = mul(commonData.View, float4(start, 1.0f)).z;
        float directionZ = mul(commonData.View, float4(direction, 0.0f)).z;
        if (depth > 0.0f && directionZ > 0.0001f)
            distanceLimit = min(distanceLimit, max((depth - startZ) / directionZ, 0.0f));
    }

    uint sceneW, sceneH;
    gScene.GetDimensions(sceneW, sceneH);
    const float stepJitter = AtmosphereIGN(uv * float2(sceneW, sceneH));

    const float3 toSun = normalize(gAtmosphere.LightDirectionAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    const float g = 0.58f;
    const float cosine = dot(direction, toSun);
    const float phase = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * cosine, 0.05f), 1.5f);
    const float lightIntensity = max(gAtmosphere.LightDirectionAndIntensity.w, 0.0f);
    const float3 sunLight = (lightIntensity > 0.0f)
        ? gAtmosphere.LightColor.rgb * (lightIntensity * lerp(0.65f, 1.45f, saturate(phase * 0.50f)))
        : float3(0.82f, 0.85f, 0.90f);

    float3 scattering = float3(0.0f, 0.0f, 0.0f);
    float transmittance = 1.0f;

    [loop]
    for (uint v = 0u; v < count && transmittance >= 0.005f; ++v)
    {
        const FluidVolumeData vol = gAtmosphere.FluidVolumes[v];
        const float3 halfExtents = max(vol.BoundsAndDensity.xyz, float3(0.05f, 0.05f, 0.05f));
        const float3 localOrigin = mul(vol.WorldToLocal, float4(start, 1.0f)).xyz;
        const float3 localDir = mul((float3x3)vol.WorldToLocal, direction);

        float2 interval;
        if (!IntersectFluidOBB(localOrigin, localDir, halfExtents, distanceLimit, interval))
            continue;

        // 카메라 거리 기반 레이마칭 스텝 LOD (근거리 24 / 중거리 18 / 원거리 12)
        const float radiusScale = max(halfExtents.x, max(halfExtents.y, halfExtents.z));
        const float distRatio = interval.x / max(radiusScale, 0.5f);
        const uint stepCount = (distRatio < 4.0f) ? 24u : ((distRatio < 10.0f) ? 18u : 12u);
        const bool useDetailNoise = distRatio < 12.0f;

        const float stepLen = (interval.y - interval.x) / float(stepCount);
        const float3 localSunDir = normalize(mul((float3x3)vol.WorldToLocal, toSun) + float3(0.0f, 1e-5f, 0.0f));
        const float3 albedo = vol.ColorAndGrid.rgb;

        [loop]
        for (uint s = 0u; s < stepCount && transmittance >= 0.005f; ++s)
        {
            const float t = interval.x + (float(s) + stepJitter) * stepLen;
            const float3 localPos = localOrigin + localDir * t;
            float edgeWeight = 0.0f;
            const float density = SampleFluidVolumeDensity(v, vol, localPos, useDetailNoise, edgeWeight);
            if (density <= 0.001f)
                continue;

            // 3-step 태양 자가 그림자 + Dual-lobe Beer-Lambert + Powder (입체 명암 대비 강화)
            float unusedEdge = 0.0f;
            const float d0 = SampleFluidVolumeDensity(v, vol, localPos + localSunDir * (radiusScale * 0.12f), false, unusedEdge);
            const float d1 = SampleFluidVolumeDensity(v, vol, localPos + localSunDir * (radiusScale * 0.30f), false, unusedEdge);
            const float d2 = SampleFluidVolumeDensity(v, vol, localPos + localSunDir * (radiusScale * 0.58f), false, unusedEdge);
            const float shadowOD = d0 * (radiusScale * 0.22f) + d1 * (radiusScale * 0.28f) + d2 * (radiusScale * 0.38f);
            const float sunSelfShadow = max(exp(-shadowOD * 2.6f), exp(-shadowOD * 0.65f) * 0.24f);
            const float powder = lerp(0.50f, 1.25f, 1.0f - exp(-density * stepLen * 2.1f));

            const float relYNorm = saturate((localPos.y / halfExtents.y) * 0.5f + 0.5f);
            const float heightShade = lerp(0.36f, 1.12f, relYNorm);
            const float coreAO = lerp(1.0f, 0.42f, saturate(density * 0.45f) * (1.0f - relYNorm * 0.45f));
            const float3 worldPos = start + direction * t;
            const float cascadeVis = (lightIntensity > 0.0f && gAtmosphere.ShadowSplitsAndBias.z > 0.0f)
                ? LightVisibility(worldPos)
                : 1.0f;

            const float3 ambientTerm = albedo * (heightShade * coreAO * 0.38f);
            const float3 sunTerm = albedo * sunLight * (sunSelfShadow * powder * cascadeVis * 1.25f);
            const float segmentT = exp(-density * stepLen);
            scattering += transmittance * (1.0f - segmentT) * (ambientTerm + sunTerm);
            transmittance *= segmentT;
        }
    }

    return sceneColor * transmittance + scattering;
}

float2 SampleLiquidSdfRaw(uint volumeIndex, float3 uvw)
{
    if (volumeIndex == 0u) return gLiquidSdf0.SampleLevel(gFluidLinearClamp, uvw, 0.0f);
    return gLiquidSdf1.SampleLevel(gFluidLinearClamp, uvw, 0.0f);
}

float2 SampleLiquidSdfAtLocal(uint volumeIndex, float3 halfExtents, float3 localPos)
{
    float3 uvw = saturate(localPos / (halfExtents * 2.0f) + 0.5f);
    return SampleLiquidSdfRaw(volumeIndex, uvw);
}

float3 ComputeLiquidSdfNormal(uint volumeIndex, float3 halfExtents, float3 localPos)
{
    const float3 eps = (halfExtents * 2.0f) / 64.0f;
    float dx = SampleLiquidSdfAtLocal(volumeIndex, halfExtents, localPos + float3(eps.x, 0.0f, 0.0f)).x
             - SampleLiquidSdfAtLocal(volumeIndex, halfExtents, localPos - float3(eps.x, 0.0f, 0.0f)).x;
    float dy = SampleLiquidSdfAtLocal(volumeIndex, halfExtents, localPos + float3(0.0f, eps.y, 0.0f)).x
             - SampleLiquidSdfAtLocal(volumeIndex, halfExtents, localPos - float3(0.0f, eps.y, 0.0f)).x;
    float dz = SampleLiquidSdfAtLocal(volumeIndex, halfExtents, localPos + float3(0.0f, 0.0f, eps.z)).x
             - SampleLiquidSdfAtLocal(volumeIndex, halfExtents, localPos - float3(0.0f, 0.0f, eps.z)).x;
    return normalize(float3(dx, dy, dz) + float3(0.0f, 1e-5f, 0.0f));
}

// 호수 waterSurface.hlsli의 U1-4 다채널 거품(R=매크로 레이스, G=미세 포말 알갱이, B=3D 쿠션 높이)과 거리 기반 Mip LOD를 공유해
// 폭포 낙하 수막과 호수 착수부 거품이 이질감이나 보로노이 격자 없이 한 몸처럼 이어지게 한다.
float EvaluateUnifiedWaterFoamMask(float3 hitWorld, float time, float verticality, float coverage, float camDist,
    out float foamThickness, out float foamHeight)
{
    foamThickness = 0.0f;
    foamHeight = 0.6f;
    if (coverage <= 0.0f)
        return 0.0f;

    static const float2x2 kWarpRot = float2x2(0.80f, -0.60f, 0.60f, 0.80f);
    const float2 wind = normalize(waterLighting.OceanRipple.xy + float2(1.0e-5f, 0.0f));
    const float baseTile = max(waterLighting.OceanRipple.w, 0.5f) * 0.52f;

    // 낙하 수직면에서는 중력 방향(Y)으로 비등방성 수포 실타래가 자연스럽게 늘어나도록 투영
    const float2 worldPos2D = float2(
        hitWorld.x + hitWorld.z * 0.37f,
        hitWorld.y * lerp(1.0f, 0.58f, verticality) + (hitWorld.z - hitWorld.x) * 0.28f * (1.0f - verticality));
    const float fallFlow = time * (2.15f * verticality);
    const float2 warp = float2(
        WaterOrganicNoise2D(worldPos2D * 0.36f + float2(0.11f, -0.22f - 0.45f * verticality) * time),
        WaterOrganicNoise2D(mul(kWarpRot, worldPos2D * 0.44f) - float2(0.13f, 0.25f) * time + float2(5.1f, 8.7f))) - 0.5f;
    const float2 warpedPos = worldPos2D + warp * (baseTile * 0.92f);
    const float mipLod = clamp(log2(max(camDist * 0.26f, 1.0f)), 0.0f, 5.0f);

    float3 ch0 = 0.0f.xxx;
    float3 ch1 = 0.0f.xxx;
    bool hasTexture = true;
    [unroll]
    for (uint i = 0u; i < 2u; ++i)
    {
        const float tile = baseTile * (i == 0u ? 1.0f : 1.7320508f);
        const float2x2 toLayer = WaterLayerRotation(wind, i);
        const float2 drift = float2((i == 0u ? 0.22f : -0.17f) * time, (i == 0u ? -0.07f : 0.26f) * time - fallFlow);
        const float2 uv = (mul(toLayer, warpedPos) - drift) / tile;
        const float4 texel = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, uv, mipLod);
        if (texel.a < 0.5f)
        {
            hasTexture = false;
            break;
        }
        if (i == 0u) ch0 = texel.rgb;
        else         ch1 = texel.rgb;
    }

    const float organicFbm = WaterOrganicBubbleFbm(warpedPos / max(baseTile * 0.85f, 0.35f) + float2(0.0f, -fallFlow * 0.32f), time * 0.85f);
    float density = organicFbm;
    if (hasTexture)
    {
        const float macroLace = saturate(sqrt(max(ch0.r * ch1.r, 0.0f)) * 0.55f + 0.5f * (ch0.r + ch1.r) * 0.45f);
        const float microFroth = lerp(organicFbm, saturate(sqrt(max(ch0.g * ch1.g, 0.0f)) * 0.60f + max(ch0.g, ch1.g) * 0.40f), step(0.01f, ch0.g + ch1.g));
        foamHeight = lerp(macroLace, 0.5f * (ch0.b + ch1.b), step(0.01f, ch0.b + ch1.b));
        density = saturate(macroLace * 0.38f + microFroth * 0.26f + organicFbm * 0.36f);
    }

    const float effCov = saturate(min(coverage, 0.90f));
    const float threshold = lerp(0.74f, 0.16f, sqrt(effCov));
    const float farFactor = saturate(mipLod / 4.0f);
    const float softness = 0.095f + 0.24f * farFactor;
    foamThickness = lerp(saturate((density - threshold) / max(1.0f - threshold, 0.08f)), 0.88f, farFactor * 0.65f);
    foamHeight = lerp(foamHeight, 0.80f, farFactor);
    return smoothstep(threshold - softness, threshold + softness, density) * saturate(effCov * 14.0f) * lerp(0.45f, 0.98f, foamThickness);
}

float3 ShadeUnifiedWaterLiquid(
    float3 sceneColor,
    float2 uv,
    float3 hitWorld,
    float3 worldNormal,
    float3 viewDir,
    float3 viewNormal,
    float thickness,
    float foamEnergy,
    float fresnelScale,
    float surfaceGap,
    float3 fallbackTint,
    float isolatedFactor)
{
    const bool useWaterLighting = (gAtmosphere.SsfrLiquidColor.w > 0.5f);
    const float3 absorption = gAtmosphere.LiquidAbsorption.rgb;
    const float backscattering = gAtmosphere.LiquidAbsorption.w;
    const float3 extinction = absorption + backscattering;
    const float3 scatterTint = gAtmosphere.LiquidScatterTintAndRoughness.rgb;
    const float roughness = clamp(gAtmosphere.LiquidScatterTintAndRoughness.w, 0.02f, 0.65f);
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);

    float verticality = saturate(1.0f - abs(worldNormal.y));

    float3 toSun = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? normalize(waterLighting.SunDirection + float3(0.0f, 1e-5f, 0.0f))
        : normalize(gAtmosphere.LightDirectionAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    float lightIntensity = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? max(waterLighting.SunIntensity, 0.0f)
        : max(gAtmosphere.LightDirectionAndIntensity.w, 0.0f);
    float3 sunBaseColor = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? waterLighting.SunColor
        : ((lightIntensity > 0.0f) ? gAtmosphere.LightColor.rgb : float3(1.0f, 0.98f, 0.94f));
    float3 sunColor = sunBaseColor * lightIntensity;
    float shadowVis = (lightIntensity > 0.0f && gAtmosphere.ShadowSplitsAndBias.z > 0.0f) ? LightVisibility(hitWorld) : 1.0f;

    float effectiveThickness = min(thickness * 0.48f, 2.05f);
    float turbulentAir = saturate(foamEnergy * 0.80f + (1.0f - saturate(effectiveThickness * 0.95f)) * verticality * 0.24f);
    float refractStrength = lerp(1.0f, 0.12f, isolatedFactor);
    float2 refractUV = saturate(uv + viewNormal.xy * float2(0.009f, -0.009f) * saturate(effectiveThickness * 0.50f) * refractStrength);
    float3 rawBgAtUv = max(gScene.SampleLevel(gFluidLinearClamp, uv, 0.0f).rgb, float3(0.0f, 0.0f, 0.0f));
    float3 bgFogAdd = sceneColor - rawBgAtUv;
    float3 refractedBg = max(gScene.SampleLevel(gFluidLinearClamp, refractUV, 0.0f).rgb + bgFogAdd, float3(0.0f, 0.0f, 0.0f));

    float3 trans = float3(1.0f, 1.0f, 1.0f);
    float3 transmitted;
    if (useWaterLighting)
    {
        trans = WaterTransmittance(extinction, effectiveThickness);
        float3 inscatter = WaterInscatter(absorption, max(backscattering, 0.0f), trans, legacyZenith) * scatterTint * lerp(0.75f, 1.0f, shadowVis);
        float aerationWeight = lerp(0.035f, 0.28f, turbulentAir) * saturate(effectiveThickness * 0.88f);
        aerationWeight = lerp(aerationWeight, 0.30f, isolatedFactor);
        float3 aeration = WaterDownwelling(legacyZenith) * lerp(scatterTint, float3(0.92f, 0.97f, 1.0f), lerp(0.58f, 0.88f, max(turbulentAir, isolatedFactor)))
            * aerationWeight * lerp(0.68f, 1.0f, shadowVis);
        float3 aeratedTrans = lerp(trans * lerp(1.0f, 0.64f, saturate(aerationWeight * 1.45f)), float3(0.90f, 0.95f, 0.97f), isolatedFactor * 0.80f);
        float3 crestSss = (waterLighting.HasSceneLighting != 0u)
            ? EvaluateUnifiedCrestSSS(saturate(1.1f - effectiveThickness) * 0.45f, worldNormal, viewDir, toSun, sunBaseColor, lightIntensity * lerp(0.35f, 1.0f, shadowVis), scatterTint, 0.32f)
            : 0.0f.xxx;
        transmitted = refractedBg * aeratedTrans + inscatter * (1.0f - isolatedFactor * 0.72f) + aeration + crestSss;
    }
    else
    {
        float3 fallbackAbs = max(float3(1.0f, 1.0f, 1.0f) - fallbackTint, float3(0.08f, 0.08f, 0.08f)) * 1.15f;
        trans = lerp(exp(-fallbackAbs * effectiveThickness), float3(0.90f, 0.92f, 0.94f), isolatedFactor * 0.72f);
        transmitted = refractedBg * trans + lerp(fallbackTint, float3(0.88f, 0.93f, 0.96f), isolatedFactor) * (1.0f - exp(-effectiveThickness * 0.55f)) * 0.42f;
    }

    float aerationFactor = saturate(max(turbulentAir * 0.82f + verticality * 0.18f, isolatedFactor * 0.95f));
    float effRoughness = lerp(roughness, 0.36f, aerationFactor);
    float ndotv = saturate(dot(worldNormal, viewDir));
    float fresnel = (WATER_F0 + (1.0f - WATER_F0) * pow(1.0f - ndotv, 5.0f)) * fresnelScale * lerp(1.0f, 0.48f, aerationFactor) * lerp(1.0f, 0.30f, isolatedFactor);
    float3 reflDir = reflect(-viewDir, worldNormal);
    reflDir = normalize(float3(reflDir.x, max(reflDir.y, 0.20f), reflDir.z));
    float3 skyRefl = useWaterLighting
        ? SampleWaterSurfaceSky(reflDir, max(effRoughness, 0.055f), legacyZenith)
        : lerp(float3(0.48f, 0.56f, 0.64f), float3(0.76f, 0.84f, 0.92f), saturate(reflDir.y * 0.5f + 0.5f));
    float reflLuma = dot(skyRefl, float3(0.2126f, 0.7152f, 0.0722f));
    skyRefl = lerp(skyRefl, float3(reflLuma, reflLuma, reflLuma) * float3(0.94f, 0.99f, 1.01f), aerationFactor * 0.48f);

    float3 halfVec = normalize(toSun + viewDir);
    float ndoth = saturate(dot(worldNormal, halfVec));
    float ndotl = saturate(dot(worldNormal, toSun));
    float alpha = max(effRoughness * effRoughness, 0.0064f);
    float alpha2 = max(alpha * alpha, 1e-4f);
    float denom = ndoth * ndoth * (alpha2 - 1.0f) + 1.0f;
    float ggxD = alpha2 / (3.14159265f * denom * denom + 1e-5f);
    float spec = min(ggxD * fresnel * ndotl * 0.34f, 4.2f);

    float mieBacklit = pow(saturate(dot(-viewDir, toSun)), 3.2f) * saturate(toSun.y * 4.0f);
    float3 forwardScatter = sunColor * lerp(scatterTint, float3(0.96f, 0.99f, 1.0f), aerationFactor)
        * (mieBacklit * lerp(0.08f, 0.20f, aerationFactor) * saturate(effectiveThickness * 1.10f) * lerp(0.40f, 1.0f, shadowVis));

    float3 liquidColor = lerp(transmitted, skyRefl, fresnel) + sunColor * (spec * shadowVis) + forwardScatter;

    float camDist = length(hitWorld - commonData.CameraPos);
    float streamAeration = saturate(effectiveThickness * 0.64f) * lerp(0.12f, 0.30f, verticality);
    float contactFoam = (surfaceGap < 0.35f) ? (1.0f - smoothstep(0.04f, 0.35f, surfaceGap)) * foamEnergy * 0.20f : 0.0f;
    float foamCoverage = saturate((foamEnergy * 0.68f + streamAeration + contactFoam) * lerp(0.72f, 1.26f, saturate(WaterFoamPatchiness(hitWorld.xz, commonData.Time) * 0.5f)));

    float foamThickness = 0.0f;
    float foamHeight = 0.65f;
    float foamMask = EvaluateUnifiedWaterFoamMask(hitWorld, commonData.Time, verticality, foamCoverage, camDist, foamThickness, foamHeight);

    float3 foamNormal = normalize(lerp(float3(0.0f, 1.0f, 0.0f), worldNormal, 0.16f));
    float3 foamRadiance = useWaterLighting
        ? WaterFoamRadianceShadowed(foamNormal, max(foamThickness, 0.22f), foamHeight, extinction, legacyZenith, shadowVis) * 0.92f + forwardScatter * 0.45f
        : float3(0.86f, 0.91f, 0.96f) * (0.55f + 0.45f * saturate(dot(foamNormal, toSun)) * shadowVis) + forwardScatter * 0.45f;

    float3 shaded = max(lerp(liquidColor, foamRadiance, foamMask), float3(0.0f, 0.0f, 0.0f));

    shaded = ApplyUnifiedVolumetricFog(
        shaded, hitWorld, commonData.CameraPos,
        gAtmosphere.FogSettings, gAtmosphere.FogColorAndScattering.rgb,
        toSun, sunBaseColor, lightIntensity, gAtmosphere.FogColorAndScattering.w);

    if (gAtmosphere.LocalFogCount > 0u && camDist > 0.05f)
    {
        const float3 rayDir = (hitWorld - commonData.CameraPos) / camDist;
        const float2 windDir = commonData.FoliageWind.DirectionSpeedStrength.xy;
        const float windSpeed = commonData.FoliageWind.DirectionSpeedStrength.z;
        const float windStr = max(commonData.FoliageWind.DirectionSpeedStrength.w, 0.25f);
        const float3 windAdvect = float3(windDir.x, 0.0f, windDir.y) * (commonData.Time * windSpeed * windStr * 0.35f);
        const float3 windTiltVec = float3(windDir.x, 0.0f, windDir.y) * saturate(windSpeed * windStr * 0.08f) * 0.45f;
        const float g = 0.62f;
        const float phase = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * dot(rayDir, toSun), 0.05f), 1.5f);
        const float3 sunPhase = gAtmosphere.LightColor.rgb * (phase * gAtmosphere.LightDirectionAndIntensity.w * gAtmosphere.FogColorAndScattering.w);

        float localT = 1.0f;
        float3 localScatter = 0.0f.xxx;
        [loop]
        for (uint lf = 0u; lf < min(gAtmosphere.LocalFogCount, MAX_LOCAL_FOG_VOLUMES); ++lf)
        {
            float2 lfRange;
            if (!ClipLocalFog(commonData.CameraPos, rayDir, camDist, gAtmosphere.LocalFogVolumes[lf].CenterAndRadius, lfRange))
                continue;
            const LocalFogData fogVol = gAtmosphere.LocalFogVolumes[lf];
            const float segLen = (lfRange.y - lfRange.x) * 0.25f;
            [unroll]
            for (uint s = 0u; s < 4u; ++s)
            {
                const float3 sp = commonData.CameraPos + rayDir * (lfRange.x + (float(s) + 0.5f) * segLen);
                float edgeW = 0.0f;
                const float ld = SampleLocalFogDensity(fogVol, sp, windAdvect, windTiltVec, edgeW);
                if (ld > 0.0005f)
                {
                    const float segT = exp(-ld * segLen);
                    const float3 lfInscatter = fogVol.ColorAndDensity.rgb * 0.58f + sunPhase * fogVol.ColorAndDensity.rgb * lerp(0.55f, 1.05f, shadowVis);
                    localScatter += localT * (1.0f - segT) * lfInscatter;
                    localT *= segT;
                }
            }
        }
        shaded = shaded * localT + localScatter;
    }

    float contactAlpha = smoothstep(0.02f, 0.38f, surfaceGap);
    return lerp(sceneColor, shaded, contactAlpha);
}

float3 ResolveLiquidSdf(float3 sceneColor, float2 uv, inout bool hasSurface, inout float3 surface)
{
    const uint count = min(gAtmosphere.ParticleFluidCount, MAX_ACTIVE_LIQUID_VOLUMES);
    if (count == 0u)
        return sceneColor;

    float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    float4 nearPoint = mul(commonData.InvViewProjection, float4(ndc, 0.0f, 1.0f));
    float4 midPoint = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 start = nearPoint.xyz / nearPoint.w;
    float3 direction = normalize(midPoint.xyz / midPoint.w - start);

    float distanceLimit = 1000.0f;
    if (hasSurface)
        distanceLimit = clamp(dot(surface - start, direction), 0.0f, distanceLimit);
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        float depth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        float startZ = mul(commonData.View, float4(start, 1.0f)).z;
        float directionZ = mul(commonData.View, float4(direction, 0.0f)).z;
        if (depth > 0.0f && directionZ > 0.0001f)
            distanceLimit = min(distanceLimit, max((depth - startZ) / directionZ, 0.0f));
    }

    const float3 toSun = normalize(gAtmosphere.LightDirectionAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    const float lightIntensity = max(gAtmosphere.LightDirectionAndIntensity.w, 0.0f);
    const float3 sunColor = (lightIntensity > 0.0f) ? gAtmosphere.LightColor.rgb * lightIntensity : float3(1.0f, 0.98f, 0.94f);

    float bestT = distanceLimit;
    bool anyHit = false;
    float3 bestColor = sceneColor;

    [loop]
    for (uint v = 0u; v < count; ++v)
    {
        const LiquidVolumeData vol = gAtmosphere.LiquidVolumes[v];
        const float3 halfExtents = max(vol.BoundsAndRadius.xyz, float3(0.25f, 0.25f, 0.25f));
        const float3 localOrigin = mul(vol.WorldToLocal, float4(start, 1.0f)).xyz;
        const float3 localDir = mul((float3x3)vol.WorldToLocal, direction);

        float2 interval;
        if (!IntersectFluidOBB(localOrigin, localDir, halfExtents, bestT, interval))
            continue;

        const float maxExtent = max(halfExtents.x, max(halfExtents.y, halfExtents.z));
        const float voxelSize = (maxExtent * 2.0f) / 64.0f;
        const float maxStep = voxelSize * 1.35f;
        const float minStep = voxelSize * 0.18f;

        float t = interval.x;
        float prevT = t;
        bool hit = false;
        float hitFoam = 0.0f;

        [loop]
        for (uint s = 0u; s < 56u && t < interval.y; ++s)
        {
            float3 localPos = localOrigin + localDir * t;
            float2 sampleVal = SampleLiquidSdfAtLocal(v, halfExtents, localPos);
            float sdf = sampleVal.x;
            if (sdf <= 0.005f)
            {
                // 3회 이분법으로 등위면 정밀 보정
                float lo = prevT;
                float hi = t;
                [unroll]
                for (uint b = 0u; b < 3u; ++b)
                {
                    float mid = 0.5f * (lo + hi);
                    float midSdf = SampleLiquidSdfAtLocal(v, halfExtents, localOrigin + localDir * mid).x;
                    if (midSdf <= 0.0f)
                        hi = mid;
                    else
                        lo = mid;
                }
                t = hi;
                hitFoam = SampleLiquidSdfAtLocal(v, halfExtents, localOrigin + localDir * t).y;
                hit = true;
                break;
            }
            prevT = t;
            t += clamp(sdf * 0.85f, minStep, maxStep);
        }

        if (!hit || t >= bestT)
            continue;

        bestT = t;
        anyHit = true;

        float3 hitLocal = localOrigin + localDir * t;
        float3 hitWorld = start + direction * t;
        float3 localNormal = ComputeLiquidSdfNormal(v, halfExtents, hitLocal);
        // WorldToLocal의 전치로 로컬 법선을 월드 법선으로 변환
        float3 worldNormal = normalize(mul(localNormal, (float3x3)vol.WorldToLocal));
        float3 viewDir = -direction;
        if (dot(worldNormal, viewDir) < 0.0f)
            worldNormal = -worldNormal;

        float3 viewNormal = normalize(mul((float3x3)commonData.View, worldNormal));
        // 2-스텝 내부 깊이 추정으로 3D SDF 근경 물덩어리·슬라임의 두께 기반 Beer-Lambert 흡수 입체감 강화
        float innerDepthNear = saturate(-SampleLiquidSdfAtLocal(v, halfExtents, hitLocal + localDir * (voxelSize * 1.2f)).x / max(voxelSize * 1.6f, 0.04f));
        float innerDepthFar  = saturate(-SampleLiquidSdfAtLocal(v, halfExtents, hitLocal + localDir * (voxelSize * 3.0f)).x / max(voxelSize * 2.4f, 0.06f));
        float thickness = 0.28f + innerDepthNear * 1.15f + innerDepthFar * 1.45f;
        float surfaceGap = hasSurface ? max(distanceLimit - t, 0.0f) : 10.0f;
        bestColor = ShadeUnifiedWaterLiquid(
            sceneColor, uv, hitWorld, worldNormal, viewDir, viewNormal,
            thickness, hitFoam, 1.0f, surfaceGap, vol.ColorAndMode.rgb, 0.0f);
    }

    if (anyHit)
    {
        hasSurface = true;
        surface = start + direction * bestT;
    }
    return anyHit ? bestColor : sceneColor;
}

float3 ReconstructViewPosFromLinearZ(float2 uv, float linearZ)
{
    float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    float4 farWorld = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 worldRay = normalize(farWorld.xyz / farWorld.w - commonData.CameraPos);
    float3 viewRay = mul((float3x3)commonData.View, worldRay);
    return viewRay * (linearZ / max(viewRay.z, 1e-4f));
}

// Reconstruct only from valid, depth-compatible low-resolution liquid samples.
bool IsValidSsfrDepth(float depth)
{
    return depth > 0.01f && depth < 5000.0f;
}

float SampleSsfrDepthEdgeAware(float2 uv, uint2 size, out float coverage, out float2 attr, bool readAttributes)
{
    const float2 pixel = uv * float2(size) - 0.5f;
    const int2 base = int2(floor(pixel));
    const float2 f = frac(pixel);
    const int2 hi = int2(size) - 1;
    float4 depths;
    depths.x = gSsfrDepth.Load(int3(clamp(base, int2(0, 0), hi), 0));
    depths.y = gSsfrDepth.Load(int3(clamp(base + int2(1, 0), int2(0, 0), hi), 0));
    depths.z = gSsfrDepth.Load(int3(clamp(base + int2(0, 1), int2(0, 0), hi), 0));
    depths.w = gSsfrDepth.Load(int3(clamp(base + int2(1, 1), int2(0, 0), hi), 0));
    float4 weights = float4((1.0f - f.x) * (1.0f - f.y), f.x * (1.0f - f.y),
        (1.0f - f.x) * f.y, f.x * f.y);
    float bestWeight = 0.0f;
    float referenceDepth = 0.0f;
    coverage = 0.0f;
    attr = 0.0f.xx;
    [unroll]
    for (uint i = 0u; i < 4u; ++i)
    {
        if (!IsValidSsfrDepth(depths[i]))
        {
            weights[i] = 0.0f;
            depths[i] = 0.0f;
        }
        coverage += weights[i];
        if (weights[i] > bestWeight)
        {
            bestWeight = weights[i];
            referenceDepth = depths[i];
        }
    }
    if (coverage <= 1e-5f)
        return 0.0f;

    const float tolerance = max(0.12f, referenceDepth * 0.0025f);
    weights *= 1.0f - smoothstep(tolerance * 0.5f, tolerance * 2.0f, abs(depths - referenceDepth));
    const float invWeight = 1.0f / max(dot(weights, 1.0f.xxxx), 1e-5f);
    // Thickness and foam must come from the same visible depth layer.
    if (readAttributes)
    {
        attr = (gSsfrAttr.Load(int3(clamp(base, int2(0, 0), hi), 0)) * weights.x
            + gSsfrAttr.Load(int3(clamp(base + int2(1, 0), int2(0, 0), hi), 0)) * weights.y
            + gSsfrAttr.Load(int3(clamp(base + int2(0, 1), int2(0, 0), hi), 0)) * weights.z
            + gSsfrAttr.Load(int3(clamp(base + int2(1, 1), int2(0, 0), hi), 0)) * weights.w) * (invWeight * coverage);
    }
    return dot(depths, weights) * invWeight;
}

float3 ResolveLiquidSsfr(float3 sceneColor, float2 uv, inout bool hasSurface, inout float3 surface)
{
    if (gAtmosphere.SsfrEnabled == 0u)
        return sceneColor;

    uint ssfrW, ssfrH;
    gSsfrDepth.GetDimensions(ssfrW, ssfrH);
    if (ssfrW == 0u || ssfrH == 0u)
        return sceneColor;

    // 깊이는 배경(1e6)과의 선형 보간으로 인한 30km 좌표 폭발·검은 점(Black Speckles) 방지를 위해 반드시 Point 샘플링(g_PassSampler)
    float coverage;
    const uint2 ssfrSize = uint2(ssfrW, ssfrH);
    float2 smoothedAttr;
    float depth = SampleSsfrDepthEdgeAware(uv, ssfrSize, coverage, smoothedAttr, true);
    if (!IsValidSsfrDepth(depth) || coverage <= 0.02f)
        return sceneColor;

    // 불투명/반투명 깊이 클리핑 (씬 표면보다 뒤에 있는 물 픽셀 기각)
    float surfaceGap = 10.0f;
    float occlusionFade = 1.0f;
    if (hasSurface)
    {
        float surfaceViewZ = mul(commonData.View, float4(surface, 1.0f)).z;
        if (depth > surfaceViewZ + 0.025f)
            return sceneColor;
        occlusionFade *= smoothstep(-0.025f, 0.12f, surfaceViewZ - depth);
        surfaceGap = min(surfaceGap, max(surfaceViewZ - depth, 0.0f));
    }
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        float translucentZ = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0.0f);
        if (translucentZ > 0.0f)
        {
            if (depth > translucentZ + 0.025f)
                return sceneColor;
            occlusionFade *= smoothstep(-0.025f, 0.12f, translucentZ - depth);
            surfaceGap = min(surfaceGap, max(translucentZ - depth, 0.0f));
        }
    }

    float2 texel = 1.0f / float2(ssfrW, ssfrH);
    float neighborWeight;
    float2 unusedAttr;
    float dL = SampleSsfrDepthEdgeAware(uv - float2(texel.x, 0.0f), ssfrSize, neighborWeight, unusedAttr, false);
    float dR = SampleSsfrDepthEdgeAware(uv + float2(texel.x, 0.0f), ssfrSize, neighborWeight, unusedAttr, false);
    float dU = SampleSsfrDepthEdgeAware(uv - float2(0.0f, texel.y), ssfrSize, neighborWeight, unusedAttr, false);
    float dD = SampleSsfrDepthEdgeAware(uv + float2(0.0f, texel.y), ssfrSize, neighborWeight, unusedAttr, false);

    float3 posC = ReconstructViewPosFromLinearZ(uv, depth);
    float3 posL = (dL > 0.01f && dL < 5000.0f) ? ReconstructViewPosFromLinearZ(uv - float2(texel.x, 0.0f), dL) : posC;
    float3 posR = (dR > 0.01f && dR < 5000.0f) ? ReconstructViewPosFromLinearZ(uv + float2(texel.x, 0.0f), dR) : posC;
    float3 posU = (dU > 0.01f && dU < 5000.0f) ? ReconstructViewPosFromLinearZ(uv - float2(0.0f, texel.y), dU) : posC;
    float3 posD = (dD > 0.01f && dD < 5000.0f) ? ReconstructViewPosFromLinearZ(uv + float2(0.0f, texel.y), dD) : posC;

    float3 ddx1 = posR - posC;
    float3 ddx2 = posC - posL;
    float3 ddx = IsValidSsfrDepth(dR) && (!IsValidSsfrDepth(dL) || abs(ddx1.z) < abs(ddx2.z)) ? ddx1 : ddx2;

    float3 ddy1 = posD - posC;
    float3 ddy2 = posC - posU;
    float3 ddy = IsValidSsfrDepth(dD) && (!IsValidSsfrDepth(dU) || abs(ddy1.z) < abs(ddy2.z)) ? ddy1 : ddy2;

    float3 viewNormal = normalize(cross(ddy, ddx) + float3(0.0f, 0.0f, -1e-4f));
    if (viewNormal.z > 0.0f)
        viewNormal = -viewNormal;
    float3 worldNormal = normalize(mul(viewNormal, (float3x3)commonData.View));

    // Phase Q2: 2회 Bilateral Smooth + 선형 보간된 두께·거품(R16G16F) 샘플링 (낱알/원형 고리 경계 근본 제거)
    float rawThickness = smoothedAttr.x;
    float thickness = clamp(rawThickness, 0.04f, 6.0f);
    float foam = saturate(smoothedAttr.y);

    // 1. 배경 인접 외곽 + 내부 깊이 점프(edgeJump) 경계 + 고립된 얇은 입자(isolatedFactor) 구분
    float neighborCoverage =
        ((dL > 0.01f && dL < 5000.0f) ? 0.25f : 0.0f) + ((dR > 0.01f && dR < 5000.0f) ? 0.25f : 0.0f) +
        ((dU > 0.01f && dU < 5000.0f) ? 0.25f : 0.0f) + ((dD > 0.01f && dD < 5000.0f) ? 0.25f : 0.0f);
    float edgeJump = max(max(IsValidSsfrDepth(dL) ? abs(dL - depth) : 0.0f, IsValidSsfrDepth(dR) ? abs(dR - depth) : 0.0f),
        max(IsValidSsfrDepth(dU) ? abs(dU - depth) : 0.0f, IsValidSsfrDepth(dD) ? abs(dD - depth) : 0.0f));
    float isolatedFactor = saturate(1.0f - smoothstep(0.08f, 0.55f, rawThickness) * smoothstep(0.50f, 0.95f, neighborCoverage));
    float edgeSoft = (1.0f - smoothstep(0.14f, 0.70f, edgeJump)) * neighborCoverage * (1.0f - isolatedFactor * 0.78f);
    worldNormal = normalize(lerp(float3(0.0f, 1.0f, 0.0f), worldNormal, saturate(edgeSoft * 1.1f)));
    viewNormal = normalize(mul((float3x3)commonData.View, worldNormal));

    float3 viewDir = normalize(mul(-normalize(posC), (float3x3)commonData.View));
    float3 hitWorld = commonData.CameraPos - viewDir * length(posC);
    float fresnelScale = lerp(0.15f, 1.0f, edgeSoft);

    float3 shaded = ShadeUnifiedWaterLiquid(
        sceneColor, uv, hitWorld, worldNormal, viewDir, viewNormal,
        thickness, foam, fresnelScale, surfaceGap, gAtmosphere.SsfrLiquidColor.rgb, isolatedFactor);

    // 2. 바람에 날린 외곽·하단 고립 입자는 가벼운 물보라 분무로 페이드하고, 두꺼운 수막 코어만 surface 갱신
    float softAlpha = smoothstep(0.08f, 0.72f, rawThickness) * lerp(0.10f, 1.0f, neighborCoverage) * lerp(1.0f, 0.24f, isolatedFactor)
        * smoothstep(0.02f, 0.95f, coverage) * occlusionFade;
    if (softAlpha > 0.65f)
    {
        hasSurface = true;
        surface = hitWorld;
    }
    return lerp(sceneColor, shaded, softAlpha);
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
    const bool fluid = gAtmosphere.FluidVolumeCount != 0u;
    const bool liquid = gAtmosphere.ParticleFluidCount != 0u;
    const bool ssfr = gAtmosphere.SsfrEnabled != 0u;
    const bool underwater = gAtmosphere.UnderwaterEnabled != 0u;
    if (fog || fluid || liquid || ssfr || underwater)
    {
        const float ndcDepth = gDepth.SampleLevel(g_PassSampler, input.TexCoord, 0);
        // Forward opaque draws can write depth without writing deferred diffuse alpha.
        // The scene depth clear value is 1. Keep the existing material mask for liquid and smoke.
        const bool hasDepth = ndcDepth >= 0.0f && ndcDepth < 1.0f;
        bool hasSurface = gDiffuse.SampleLevel(g_PassSampler, input.TexCoord, 0).a >= 0.01f && ndcDepth < 0.99999f;
        float3 surface = hasDepth ? ReconstructWorldPosition(input.TexCoord, ndcDepth) : float3(0.0f, 0.0f, 0.0f);
        // 배경·원경에 ResolveVolume 안개를 먼저 온전히 적용한 뒤 액체(SDF/SSFR)를 합성해
        // 투명한 폭포 너머의 배경이 안개 없이 쨍한 초록 유리창처럼 튀는 현상을 방지한다.
        if (fog)
            source.rgb = ResolveVolume(source.rgb, input.TexCoord, hasDepth, surface);
        if (liquid)
            source.rgb = ResolveLiquidSdf(source.rgb, input.TexCoord, hasSurface, surface);
        if (ssfr)
            source.rgb = ResolveLiquidSsfr(source.rgb, input.TexCoord, hasSurface, surface);
        if (fluid)
            source.rgb = ResolveFluidSmoke(source.rgb, input.TexCoord, hasSurface, surface);
        if (underwater)
            source.rgb = ResolveUnderwater(source.rgb, input.TexCoord, hasSurface, surface);
    }
    if (gAtmosphere.Flare.z > 0.0f)
        source.rgb += ResolveFlare(input.TexCoord);
    return source;
}
