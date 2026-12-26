#include "common.hlsli"
#include "worldPosition.hlsli"
// 물 표면 아래 시선(R4b)은 물 패스와 같은 물 조명 값(b1)·하늘(t11·t14)·파도 식을 쓴다. 패스 샘플러는 g_PassSampler(s0, space3)다.
#include "waterSurface.hlsli"

static const uint MAX_LOCAL_FOG_VOLUMES = 8u;
static const uint MAX_ACTIVE_FLUID_VOLUMES = 4u;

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
    uint UnderwaterFeatureFlags;      // 1216: bit0=SnellsWindow, bit1=Caustics, bit2=GodRays, bit3=GodRaysTexReady
    float UnderwaterGodRaysIntensity; // 1220
    float UnderwaterGodRaysMaxRange;  // 1224
    float _UnderwaterPad;             // 1228
};

static const uint UNDERWATER_FLAG_SNELLS_WINDOW = 1u << 0u;
static const uint UNDERWATER_FLAG_CAUSTICS = 1u << 1u;
static const uint UNDERWATER_FLAG_GOD_RAYS = 1u << 2u;
static const uint UNDERWATER_FLAG_GOD_RAYS_TEX_READY = 1u << 3u;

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
Texture2D<float4> gUnderwaterGodRays : register(t21, space3);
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
// 반해상도 시간 누적 수중 빛줄기 텍스처(t21, space3)를 깊이 인식 2x2 바이래터럴 업샘플링해 실루엣 번짐을 방지한다.
float3 SampleUnderwaterGodRaysBilateral(float2 uv, float fullRayDist)
{
    uint gw = 0u, gh = 0u;
    gUnderwaterGodRays.GetDimensions(gw, gh);
    if (gw == 0u || gh == 0u)
        return float3(0.0f, 0.0f, 0.0f);

    const float2 p = saturate(uv) * float2(gw, gh) - 0.5f;
    const int2 base = int2(floor(p));
    const float2 f = frac(p);
    const int2 hi = int2(int(gw) - 1, int(gh) - 1);
    const float clampedDist = min(fullRayDist, max(gAtmosphere.UnderwaterGodRaysMaxRange, 1.0f));
    const float depthSigma = max(clampedDist * 0.16f, 0.65f);

    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
    float bestDiff = 1.0e9f;
    float3 nearestTap = float3(0.0f, 0.0f, 0.0f);

    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 off = int2(i & 1, i >> 1);
        const float4 tap = gUnderwaterGodRays.Load(int3(clamp(base + off, int2(0, 0), hi), 0));
        const float diff = abs(tap.a - clampedDist);
        if (diff < bestDiff)
        {
            bestDiff = diff;
            nearestTap = tap.rgb;
        }
        const float2 bi = lerp(1.0f - f, f, float2(off));
        const float w = bi.x * bi.y * exp(-diff / depthSigma);
        sum += tap.rgb * w;
        weightSum += w;
    }

    return (weightSum > 1.0e-4f) ? (sum / weightSum) : nearestTap;
}

float2 UnderwaterCausticHash22(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031f, 0.1030f, 0.0973f));
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float UnderwaterCausticCell(float2 uv, float phase)
{
    const float2 cell = floor(uv);
    const float2 fracUv = frac(uv);
    float d1 = 8.0f;
    float d2 = 8.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const float2 neighbor = float2(float(x), float(y));
            const float2 rnd = UnderwaterCausticHash22(cell + neighbor);
            const float2 pt = neighbor + 0.5f + 0.42f * sin(phase + 6.2831853f * rnd) - fracUv;
            const float d = dot(pt, pt);
            if (d < d1)
            {
                d2 = d1;
                d1 = d;
            }
            else if (d < d2)
            {
                d2 = d;
            }
        }
    }
    const float edge = sqrt(d2) - sqrt(d1);
    return pow(saturate(1.0f - edge * 1.65f), 3.0f);
}

float UnderwaterCausticDualLayer(float2 uv0, float2 uv1, float time)
{
    const float c0 = UnderwaterCausticCell(uv0, time * 0.85f);
    const float c1 = UnderwaterCausticCell(uv1, time * 1.05f + 1.9f);
    return saturate(0.45f * (c0 + c1) + 1.25f * c0 * c1);
}

// Feature (5): 이중 파도 굴절 해저 커스틱 (RGB 미세 색분산 + 수심/태양/법선/거리 감쇠).
float3 EvaluateSeafloorCausticsRGB(float3 surface, float3 surfaceNormal, float surfaceDepth, float surfaceDistance,
    float time, float3 sunDir, float sunIntensity, float2 windDir, float2 surfaceDx, float2 surfaceDy, bool hasRippleMap)
{
    if (sunIntensity <= 0.0f || sunDir.y <= 0.01f || surfaceDepth <= 0.0f)
        return float3(1.0f, 1.0f, 1.0f);

    const float3 sunTravel = refract(-sunDir, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
    const float sunCosine = max(-sunTravel.y, 0.25f);
    const float sunFacing = saturate(dot(surfaceNormal, -sunTravel) / sunCosine);
    if (sunFacing <= 0.001f)
        return float3(1.0f, 1.0f, 1.0f);

    const float sunlit = gAtmosphere.ShadowSplitsAndBias.z > 0.0f ? LightVisibility(surface + sunDir * 0.05f) : 1.0f;
    if (sunlit <= 0.001f)
        return float3(1.0f, 1.0f, 1.0f);

    const float depthEnvelope = smoothstep(0.0f, 0.22f, surfaceDepth) * exp(-surfaceDepth * 0.065f);
    const float distFade = 1.0f - smoothstep(28.0f, 75.0f, surfaceDistance);
    const float elevFade = smoothstep(0.01f, 0.22f, sunDir.y);
    const float modulation = sunlit * sunFacing * depthEnvelope * distFade * elevFade;
    if (modulation <= 0.001f)
        return float3(1.0f, 1.0f, 1.0f);

    const float2 dispDir = normalize(sunTravel.xz + float2(1.0e-4f, 0.0f));
    const float dispScale = min(surfaceDepth, 8.0f) * 0.014f;

    if (hasRippleMap && gAtmosphere.WaterCausticParams.x > 0.0f)
    {
        const float strength = gAtmosphere.WaterCausticParams.x;
        const float rippleStr = gAtmosphere.WaterCausticParams.y;
        const float3 dispOffset = float3(dispDir.x, 0.0f, dispDir.y) * dispScale;
        const float cR = WaterCaustics(surface + dispOffset, surfaceDepth, time, strength, rippleStr, surfaceDx, surfaceDy);
        const float cG = WaterCaustics(surface, surfaceDepth, time, strength, rippleStr, surfaceDx, surfaceDy);
        const float cB = WaterCaustics(surface - dispOffset, surfaceDepth, time, strength, rippleStr, surfaceDx, surfaceDy);
        return lerp(float3(1.0f, 1.0f, 1.0f), float3(cR, cG, cB), sunlit * sunFacing * distFade);
    }

    // 절차적 이중 레이어 파도 간섭 커스틱 (잔물결 맵 미바인딩 / UnderwaterVolumeComponent 경로 포함)
    const float2 surfaceXZ = surface.xz - sunTravel.xz * (min(surfaceDepth, 35.0f) / sunCosine);
    const float2x2 r0 = WaterLayerRotation(windDir, 0u);
    const float2x2 r1 = WaterLayerRotation(windDir, 1u);
    const float2 base0 = mul(r0, surfaceXZ) * 0.42f - float2(time * 0.34f, time * 0.09f);
    const float2 base1 = mul(r1, surfaceXZ) * 0.61f + float2(time * 0.24f, -time * 0.29f);
    const float2 uvDisp0 = mul(r0, dispDir) * (dispScale * 0.42f);
    const float2 uvDisp1 = mul(r1, dispDir) * (dispScale * 0.61f);

    const float fR = UnderwaterCausticDualLayer(base0 + uvDisp0, base1 + uvDisp1, time);
    const float fG = UnderwaterCausticDualLayer(base0, base1, time);
    const float fB = UnderwaterCausticDualLayer(base0 - uvDisp0, base1 - uvDisp1, time);

    const float3 causticBoost = float3(fR, fG, fB) * (1.35f * min(sunIntensity, 3.0f) * 0.45f);
    return float3(1.0f, 1.0f, 1.0f) + causticBoost * modulation;
}

// Feature (5): 스넬 창(Snell's Window) — 물속에서 올려다볼 때 임계각 ~48.6° 경계의 굴절 하늘·태양 원뿔과
// 외곽 전반사(Total Internal Reflection) 수중 천장을 파도 기울기·미세 색분산 링과 함께 합성한다.
float3 ApplySnellsWindow(float3 surfaceColor, float3 origin, float3 ray, float waterSurfaceY, float waveReach,
    float immersion, float time, float3 sunDir, float3 sunColor, float sunIntensity, float2 windDir,
    float3 deepWaterColor, bool hasWaterLighting, bool undersideAlreadyDrawn)
{
    if ((gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_SNELLS_WINDOW) == 0u || ray.y <= 0.01f)
        return surfaceColor;

    const float windowWeight = saturate(immersion * 1.25f);
    if (windowWeight <= 0.001f)
        return surfaceColor;

    const float tSurface = max(waterSurfaceY - origin.y, 0.0f) / max(ray.y, 1.0e-4f);
    const float2 hitXZ = origin.xz + ray.xz * min(tSurface, 200.0f);

    // 파도 굴곡으로 흔들리는 수면 법선 (스넬 창 가장자리가 살아 움직이도록 변조)
    const float2x2 r0 = WaterLayerRotation(windDir, 0u);
    const float2x2 r1 = WaterLayerRotation(windDir, 1u);
    const float2 w0 = mul(r0, hitXZ) * 0.38f - float2(time * 0.72f, time * 0.19f);
    const float2 w1 = mul(r1, hitXZ) * 0.71f + float2(time * 0.48f, -time * 0.56f);
    const float2 waveSlope = float2(
        cos(w0.x) * 0.042f + cos(w1.x + 1.3f) * 0.026f + (WaterValueNoise2D(hitXZ * 0.45f + windDir * time * 0.4f) - 0.5f) * 0.055f,
        sin(w0.y) * 0.042f + sin(w1.y + 2.1f) * 0.026f + (WaterValueNoise2D(hitXZ * 0.45f - windDir * time * 0.35f + 7.3f) - 0.5f) * 0.055f);
    const float slopeScale = lerp(0.65f, 1.35f, saturate(waveReach * 1.5f + 0.35f));
    const float3 surfNormal = normalize(float3(-waveSlope.x * slopeScale, 1.0f, -waveSlope.y * slopeScale));

    // 물(n=1.333) -> 공기(n=1.0) 임계각 θc = arcsin(1/1.333) ≈ 48.6°, RGB 채널별 굴절률 색분산
    const float cosI = saturate(dot(ray, surfNormal));
    const float sinI2 = max(1.0f - cosI * cosI, 0.0f);
    const float3 eta = float3(1.330f, 1.333f, 1.339f);
    const float3 sinT2 = eta * eta * sinI2;
    const float3 cosT = sqrt(max(1.0f - sinT2, 0.0f));
    // 임계각 바깥(sinT2 >= 1)은 전반사(F = 1), 안쪽은 공기측 각도 기준 프레넬 반사율
    const float3 fresnelInside = WATER_F0 + (1.0f - WATER_F0) * pow(1.0f - saturate(cosT), 5.0f);
    const float3 tirMask = smoothstep(0.955f, 1.015f, sinT2);
    const float3 fresnelRGB = lerp(fresnelInside, float3(1.0f, 1.0f, 1.0f), tirMask);
    const float3 transmitRGB = max(float3(1.0f, 1.0f, 1.0f) - fresnelRGB, float3(0.0f, 0.0f, 0.0f));

    // 임계각 경계(~48.6°)의 미세 프리즘 링
    const float3 ringBand = exp(-pow((sinT2 - 0.985f) / 0.055f, 2.0f));

    // 굴절된 하늘 방향 및 태양 광채
    const float3 refrDir = refract(ray, -surfNormal, 1.333f);
    const bool insideCone = dot(refrDir, refrDir) > 1.0e-5f;
    const float3 skyDir = insideCone ? normalize(float3(refrDir.x, max(refrDir.y, 0.02f), refrDir.z)) : float3(0.0f, 1.0f, 0.0f);

    float3 refractedSky = surfaceColor;
    if (hasWaterLighting)
    {
        const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);
        refractedSky = SampleWaterSurfaceSky(skyDir, 0.06f, legacyZenith);
    }
    else
    {
        const float up = saturate(skyDir.y);
        const float daylight = smoothstep(-0.14f, 0.25f, sunDir.y);
        const float3 daySky = lerp(float3(0.55f, 0.72f, 0.88f), float3(0.24f, 0.48f, 0.82f), pow(up, 0.65f));
        const float3 nightSky = lerp(float3(0.015f, 0.025f, 0.045f), float3(0.025f, 0.040f, 0.075f), up);
        refractedSky = lerp(nightSky, daySky, daylight);
    }

    float3 sunGlow = float3(0.0f, 0.0f, 0.0f);
    if (insideCone && sunIntensity > 0.0f && sunDir.y > 0.0f)
    {
        const float sunCos = saturate(dot(skyDir, sunDir));
        const float sunDisc = pow(sunCos, 160.0f) * 2.4f + pow(sunCos, 14.0f) * 0.35f;
        sunGlow = sunColor * (sunIntensity * sunDisc * 0.65f);
    }

    // 전반사(TIR) 영역: 깊은 수중 산란색 + 미세한 수면 하부 반사 파문(은청색 거울 천장)
    const float rippleShimmer = 0.86f + 0.28f * WaterValueNoise2D(hitXZ * 0.65f + windDir * (time * 0.55f));
    const float3 tirColor = deepWaterColor * rippleShimmer * lerp(0.75f, 1.05f, saturate(1.0f - ray.y));
    const float3 chromaticRim = ringBand * (refractedSky * 0.35f + sunColor * (sunIntensity * 0.08f)) * float3(1.12f, 1.00f, 0.92f);

    if (undersideAlreadyDrawn)
    {
        // waterSurfacePS가 이미 아랫면을 그린 경우: 수면 위 굴절 지오메트리는 보존하면서
        // 임계각 외곽 TIR 대비와 파도 색분산 스넬 링을 보강한다.
        const float outerTir = tirMask.g;
        const float3 enhanced = lerp(surfaceColor + sunGlow * transmitRGB * 0.35f, lerp(surfaceColor, tirColor, 0.42f), outerTir) + chromaticRim * 0.55f;
        return lerp(surfaceColor, enhanced, windowWeight);
    }

    // 수면 아랫면 메시가 없는 경로(UnderwaterVolumeComponent / 열린 수면): 완전 물리 스넬 창 합성
    const float3 windowInside = lerp(refractedSky, surfaceColor, 0.25f) * transmitRGB + sunGlow * transmitRGB;
    const float3 snellResult = windowInside + tirColor * fresnelRGB + chromaticRim * 0.75f;
    return lerp(surfaceColor, snellResult, windowWeight);
}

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
    const float surfaceDistance = max(dot(surface - origin, ray), 0.0f);
    // 표면 법선은 위치의 화면 미분으로 근사한다. 실루엣 깊이 불연속 스파이크는 위쪽 법선으로 완화한다.
    float3 surfaceNormal = normalize(cross(surfaceDy3, surfaceDx3) + float3(0.0f, 1.0e-6f, 0.0f));
    if (dot(surfaceNormal, -ray) < 0.0f)
        surfaceNormal = -surfaceNormal;
    const float maxDeriv = max(length(surfaceDx3), length(surfaceDy3));
    const float silhouetteGuard = smoothstep(max(surfaceDistance * 0.08f, 0.25f), max(surfaceDistance * 0.22f, 0.80f), maxDeriv);
    surfaceNormal = normalize(lerp(surfaceNormal, float3(0.0f, 1.0f, 0.0f), silhouetteGuard));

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
    if (hasSurface)
        distance = surfaceDistance;
    float translucentHitDist = 1.0e9f;
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        const float translucentDepth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        const float viewRayZ = mul((float3x3)commonData.View, ray).z;
        if (translucentDepth > 0.0f && viewRayZ > 0.0001f)
        {
            translucentHitDist = translucentDepth / viewRayZ;
            distance = min(distance, translucentHitDist);
        }
    }
    const float tSurfaceExit = (ray.y > 1.0e-4f) ? (max(water.x + water.z - origin.y, 0.0f) / ray.y) : 1.0e9f;
    if (ray.y > 1.0e-4f)
        distance = min(distance, tSurfaceExit);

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

    const float2 windDir = normalize(waterLighting.OceanRipple.xy + float2(1.0e-5f, 0.0f));
    const float3 sunDir = (waterLighting.HasSceneLighting != 0u) ? waterLighting.SunDirection : normalize(gAtmosphere.LightDirectionAndIntensity.xyz + float3(0.0f, 1.0e-5f, 0.0f));
    const float3 sunColor = (waterLighting.HasSceneLighting != 0u) ? waterLighting.SunColor : gAtmosphere.LightColor.rgb;
    const float sunIntensity = (waterLighting.HasSceneLighting != 0u) ? waterLighting.SunIntensity : gAtmosphere.LightDirectionAndIntensity.w;

    float3 bottomColor = sceneColor;
    // 스넬 창: 시선이 물속 불투명 지오메트리에 가리지 않고 수면(위쪽)에 도달할 때 적용
    const bool hitsWaterCeiling = (ray.y > 0.01f) && (!hasSurface || (surfaceDistance > tSurfaceExit - water.z - 0.12f && surface.y >= water.x - water.z - 0.15f));
    [branch] if (hitsWaterCeiling && (gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_SNELLS_WINDOW) != 0u)
    {
        const bool undersideDrawn = abs(translucentHitDist - tSurfaceExit) <= (water.z + 1.25f);
        bottomColor = ApplySnellsWindow(bottomColor, origin, ray, water.x, water.z,
            gAtmosphere.WaterMinimumAndImmersion.w, time, sunDir, sunColor, sunIntensity, windDir,
            deepWater * exp(-kd * cameraDepth), true, undersideDrawn);
    }

    // 물속 표면 커스틱: 가장 앞이 G-Buffer 표면(물 표면 아랫면·마루 높이가 앞을 막지 않음)이고 수면 아래일 때만.
    const float surfaceDepth = water.x - surface.y;
    [branch] if (hasSurface && distance >= surfaceDistance - 0.05f && surfaceDepth > 0.0f &&
        (gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_CAUSTICS) != 0u)
    {
        const float3 causticsRGB = EvaluateSeafloorCausticsRGB(surface, surfaceNormal, surfaceDepth, surfaceDistance,
            time, sunDir, sunIntensity, windDir, surfaceDx, surfaceDy, gAtmosphere.WaterCausticParams.x > 0.0f);
        bottomColor *= causticsRGB;
    }

    // 수중 볼류메트릭 빛줄기: 반해상도 시간 누적 Compute 결과(t21)를 바이래터럴 업샘플링.
    // immersion <= 0.001f 또는 CVar OFF일 때는 플래그가 0이므로 0.00 ms 비용.
    float3 shafts = float3(0.0f, 0.0f, 0.0f);
    [branch] if ((gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_GOD_RAYS) != 0u)
    {
        if ((gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_GOD_RAYS_TEX_READY) != 0u)
        {
            shafts = SampleUnderwaterGodRaysBilateral(uv, distance);
        }
        else
        {
            shafts = WaterSunShafts(origin, ray, distance, extinction, water.x, time, pixelAngle, jitter) *
                gAtmosphere.WaterScatterTint.rgb * gAtmosphere.UnderwaterGodRaysIntensity;
        }
    }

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
    const float3 surfaceDx3 = ddx(surface);
    const float3 surfaceDy3 = ddy(surface);
    const float surfaceDistance = max(dot(surface - origin, ray), 0.0f);
    float3 surfaceNormal = normalize(cross(surfaceDy3, surfaceDx3) + float3(0.0f, 1.0e-6f, 0.0f));
    if (dot(surfaceNormal, -ray) < 0.0f)
        surfaceNormal = -surfaceNormal;
    const float maxDeriv = max(length(surfaceDx3), length(surfaceDy3));
    const float silhouetteGuard = smoothstep(max(surfaceDistance * 0.08f, 0.25f), max(surfaceDistance * 0.22f, 0.80f), maxDeriv);
    surfaceNormal = normalize(lerp(surfaceNormal, float3(0.0f, 1.0f, 0.0f), silhouetteGuard));

    const float3 lower = gAtmosphere.WaterMinimumAndImmersion.xyz;
    const float3 upper = gAtmosphere.WaterMaximumAndDensity.xyz;
    const float x = WaterExitDistance(origin.x, ray.x, lower.x, upper.x);
    const float y = WaterExitDistance(origin.y, ray.y, lower.y, upper.y);
    const float z = WaterExitDistance(origin.z, ray.z, lower.z, upper.z);
    float distance = min(min(x, y), z);
    if (hasSurface)
        distance = min(distance, surfaceDistance);
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        const float translucentDepth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        const float viewRayZ = mul((float3x3)commonData.View, ray).z;
        if (translucentDepth > 0.0f && viewRayZ > 0.0001f)
            distance = min(distance, translucentDepth / viewRayZ);
    }

    const float immersion = gAtmosphere.WaterMinimumAndImmersion.w;
    const float2 windRaw = commonData.FoliageWind.DirectionSpeedStrength.xy;
    const float2 windDir = (length(windRaw) > 1.0e-4f) ? normalize(windRaw) : float2(1.0f, 0.0f);
    const float3 sunDir = normalize(gAtmosphere.LightDirectionAndIntensity.xyz + float3(0.0f, 1.0e-5f, 0.0f));
    const float sunIntensity = gAtmosphere.LightDirectionAndIntensity.w;
    const float3 sunColor = gAtmosphere.LightColor.rgb;

    float3 baseColor = sceneColor;
    const float waterTopY = upper.y;
    const float tTopExit = (ray.y > 1.0e-4f) ? (max(waterTopY - origin.y, 0.0f) / ray.y) : 1.0e9f;
    const bool hitsWaterCeiling = (ray.y > 0.01f) && (!hasSurface || (surfaceDistance > tTopExit - 0.10f && surface.y >= waterTopY - 0.15f));
    [branch] if (hitsWaterCeiling && (gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_SNELLS_WINDOW) != 0u)
    {
        baseColor = ApplySnellsWindow(baseColor, origin, ray, waterTopY, 0.25f, immersion,
            commonData.Time, sunDir, sunColor, sunIntensity, windDir,
            gAtmosphere.WaterScatterColor.rgb, false, false);
    }

    const float surfaceDepth = waterTopY - surface.y;
    [branch] if (hasSurface && distance >= surfaceDistance - 0.05f && surfaceDepth > 0.0f &&
        (gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_CAUSTICS) != 0u)
    {
        const float3 causticsRGB = EvaluateSeafloorCausticsRGB(surface, surfaceNormal, surfaceDepth, surfaceDistance,
            commonData.Time, sunDir, sunIntensity, windDir, surfaceDx3.xz, surfaceDy3.xz, false);
        baseColor *= causticsRGB;
    }

    float3 shafts = float3(0.0f, 0.0f, 0.0f);
    [branch] if ((gAtmosphere.UnderwaterFeatureFlags & UNDERWATER_FLAG_GOD_RAYS_TEX_READY) != 0u)
        shafts = SampleUnderwaterGodRaysBilateral(uv, max(distance, 0.0f));

    const float path = max(distance, 0.0f) * gAtmosphere.WaterMaximumAndDensity.w;
    const float3 transmission = exp(-path * float3(1.9f, 0.85f, 0.55f));
    const float3 submerged = baseColor * transmission + gAtmosphere.WaterScatterColor.rgb * (1.0f - transmission) + shafts;
    return lerp(sceneColor, submerged, immersion);
}

float4 main(PSInput input) : SV_TARGET
{
    float4 source = gScene.SampleLevel(g_PassSampler, input.TexCoord, 0);
    const bool fog = gAtmosphere.FogSettings.x > 0.0f || gAtmosphere.LocalFogCount != 0u;
    const bool fluid = gAtmosphere.FluidVolumeCount != 0u;
    const bool underwater = gAtmosphere.UnderwaterEnabled != 0u;
    if (fog || fluid || underwater)
    {
        const float ndcDepth = gDepth.SampleLevel(g_PassSampler, input.TexCoord, 0);
        // Forward opaque draws can write depth without writing deferred diffuse alpha.
        // The scene depth clear value is 1. Keep the existing material mask for smoke.
        const bool hasDepth = ndcDepth >= 0.0f && ndcDepth < 1.0f;
        bool hasSurface = gDiffuse.SampleLevel(g_PassSampler, input.TexCoord, 0).a >= 0.01f && ndcDepth < 0.99999f;
        float3 surface = hasDepth ? ReconstructWorldPosition(input.TexCoord, ndcDepth) : float3(0.0f, 0.0f, 0.0f);
        if (fog)
            source.rgb = ResolveVolume(source.rgb, input.TexCoord, hasDepth, surface);
        if (fluid)
            source.rgb = ResolveFluidSmoke(source.rgb, input.TexCoord, hasSurface, surface);
        if (underwater)
            source.rgb = ResolveUnderwater(source.rgb, input.TexCoord, hasSurface, surface);
    }
    if (gAtmosphere.Flare.z > 0.0f)
        source.rgb += ResolveFlare(input.TexCoord);
    return source;
}
