// Pre-TAA 3D 입자 액체(SDF / SSFR) 합성 픽셀 셰이더 (UnifiedWaterLiquidPipelinePlan U1-1)
// AtmosphereEffect 후처리에서 적출되어 ForwardTransparent/TranslucentDepth 뒤, Distortion/TAA 앞에서 실행된다.
#include "common.hlsli"
#include "worldPosition.hlsli"
#include "waterSurface.hlsli"
#include "unifiedWater.hlsli"

static const uint MAX_ACTIVE_LIQUID_VOLUMES = 2u;

struct LiquidVolumeData
{
    float4x4 WorldToLocal;
    float4 BoundsAndRadius;  // xyz: BoundsHalfExtents, w: ParticleRadius
    float4 ColorAndAeration; // rgb: LiquidColor, w: EffectiveAeration (0=ClearLiquid .. 1=MaxAerated)
};

struct LiquidSurfaceParams
{
    float4 LightDirectionAndIntensity;
    float4 LightColor; // RGB: 방향광 색상, W: 반투명 깊이 사용 여부 (1/0)
    float4x4 ShadowMatrices[3];
    float4 ShadowSplitsAndBias;
    uint ParticleFluidCount;
    uint SsfrEnabled;
    uint2 _LiquidPad;
    LiquidVolumeData LiquidVolumes[MAX_ACTIVE_LIQUID_VOLUMES];
    float4 SsfrLiquidColor; // w: 1이면 WaterLightingData + 하늘 IBL 활성
    float4 LiquidAbsorption; // rgb: Absorption(1/m), w: Backscattering(1/m)
    float4 LiquidScatterTintAndRoughness; // rgb: ScatterTint, w: Roughness
    float4 SsfrAppearance; // x: SSFR EffectiveAeration (0..1)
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
Texture3D<float2> gLiquidSdf0 : register(t9, space3);
Texture3D<float2> gLiquidSdf1 : register(t10, space3);
Texture2D<float> gSsfrDepth : register(t12, space3);
Texture2D<uint> gSsfrThickness : register(t13, space3);
Texture2D<uint> gSsfrFoam : register(t15, space3);
// Phase Q2: 2회 Bilateral Smooth된 (Thickness, Foam) R16G16F
Texture2D<float2> gSsfrAttr : register(t17, space3);
// waterSurface.hlsli의 g_WaterFoamCausticsSampler와 s1(space1) 슬롯을 공유한다(LinearClamp 바인딩).
#define gFluidLinearClamp g_WaterFoamCausticsSampler
ConstantBuffer<LiquidSurfaceParams> gLiquid : register(b0, space3);

float SampleCascade(float3 worldPosition, uint cascade)
{
    float4 clip = mul(gLiquid.ShadowMatrices[cascade], float4(worldPosition, 1.0f));
    float3 projection = clip.xyz / max(clip.w, 0.0001f);
    if (any(abs(projection.xy) > 1.0f) || projection.z < 0.0f || projection.z > 1.0f)
        return 1.0f;

    float2 offset = float2(cascade % 2u, cascade / 2u) * 0.5f;
    float2 uv = projection.xy * float2(0.25f, -0.25f) + 0.25f + offset;
    uint width, height;
    gShadow.GetDimensions(width, height);
    float2 inset = 0.5f / float2(width, height);
    float depth = gShadow.SampleLevel(g_PassSampler, clamp(uv, offset + inset, offset + 0.5f - inset), 0);
    return projection.z - max(gLiquid.ShadowSplitsAndBias.w, 0.0001f) <= depth ? 1.0f : 0.0f;
}

float LightVisibility(float3 worldPosition)
{
    float3 splits = gLiquid.ShadowSplitsAndBias.xyz;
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

// 호수 waterSurface.hlsli의 U1-4 다채널 거품(R=매크로 레이스, G=미세 포말 알갱이, B=3D 쿠션 높이)과 거리 기반 Mip LOD 공유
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

    const float2 worldPos2D = float2(
        hitWorld.x + hitWorld.z * 0.37f,
        hitWorld.y * lerp(1.0f, 0.28f, verticality) + (hitWorld.z - hitWorld.x) * 0.28f * (1.0f - verticality));
    const float fallFlow = time * (2.60f * verticality);
    const float2 warp = float2(
        WaterOrganicNoise2D(worldPos2D * float2(0.45f, 0.22f) + float2(0.11f, -0.35f - 0.55f * verticality) * time),
        WaterOrganicNoise2D(mul(kWarpRot, worldPos2D * float2(0.52f, 0.26f)) - float2(0.13f, 0.28f) * time + float2(5.1f, 8.7f))) - 0.5f;
    const float2 warpedPos = worldPos2D + warp * (baseTile * float2(0.65f, 1.15f));
    const float mipLod = clamp(log2(max(camDist * 0.26f, 1.0f)) + verticality * 1.15f, 0.0f, 5.0f);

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

    const float streakFbm = WaterOrganicNoise2D(warpedPos * float2(1.45f, 0.42f) + float2(0.0f, -fallFlow * 0.85f)) * 0.62f
        + WaterOrganicNoise2D(warpedPos * float2(2.85f, 0.85f) + float2(7.3f, -fallFlow * 1.35f)) * 0.38f;
    const float organicFbm = lerp(
        WaterOrganicBubbleFbm(warpedPos / max(baseTile * 0.85f, 0.35f) + float2(0.0f, -fallFlow * 0.32f), time * 0.85f),
        streakFbm,
        verticality * 0.85f);
    float density = organicFbm;
    if (hasTexture)
    {
        const float macroLace = saturate(sqrt(max(ch0.r * ch1.r, 0.0f)) * 0.55f + 0.5f * (ch0.r + ch1.r) * 0.45f);
        const float microFroth = lerp(organicFbm, saturate(sqrt(max(ch0.g * ch1.g, 0.0f)) * 0.60f + max(ch0.g, ch1.g) * 0.40f), step(0.01f, ch0.g + ch1.g));
        foamHeight = lerp(macroLace, 0.5f * (ch0.b + ch1.b), step(0.01f, ch0.b + ch1.b));
        const float flatDensity = saturate(macroLace * 0.38f + microFroth * 0.26f + organicFbm * 0.36f);
        const float verticalDensity = saturate(streakFbm * 0.68f + macroLace * 0.32f);
        density = lerp(flatDensity, verticalDensity, verticality * 0.80f);
    }

    const float effCov = saturate(min(coverage, 0.94f));
    const float threshold = lerp(0.72f, 0.16f, sqrt(effCov));
    const float farFactor = saturate(mipLod / 4.0f);
    const float densityFill = max(farFactor, smoothstep(0.42f, 0.85f, effCov) * 0.60f);
    const float softness = 0.14f + 0.22f * densityFill;
    foamThickness = lerp(saturate((density - threshold) / max(1.0f - threshold, 0.08f)), 0.90f, densityFill * 0.65f);
    foamHeight = lerp(foamHeight, 0.82f, densityFill);
    return smoothstep(threshold - softness, threshold + softness, density) * saturate(effCov * 14.0f) * lerp(0.58f, 1.0f, foamThickness);
}

// 3D 액체용 고속 화면 공간 반사(U1-2, 2순위 SSR): 맑은 액체·젖은 수막에서 주변 암벽/지형/오브젝트를 반사한다.
float3 SampleLiquidScreenSpaceReflection(float3 hitWorld, float3 reflDir, float effRoughness, out float outConfidence)
{
    outConfidence = 0.0f;
    const float roughnessFade = 1.0f - smoothstep(0.18f, 0.42f, effRoughness);
    if (roughnessFade <= 0.001f)
        return 0.0f.xxx;

    const float camDist = length(hitWorld - commonData.CameraPos);
    const float maxReach = clamp(camDist * 2.2f + 24.0f, 18.0f, 80.0f);
    const float3 startPos = hitWorld + reflDir * 0.08f;
    float prevT = 0.0f;

    [loop]
    for (uint i = 1u; i <= 16u; ++i)
    {
        const float s = float(i) / 16.0f;
        const float t = maxReach * (0.08f * s + 0.92f * s * s);
        const float3 p = startPos + reflDir * t;
        const float4 clip = mul(commonData.ViewProjection, float4(p, 1.0f));
        if (clip.w <= 1.0e-4f)
            break;
        const float2 sampleUV = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
        if (any(sampleUV <= 0.0f) || any(sampleUV >= 1.0f))
            break;

        const float ndcDepth = gDepth.SampleLevel(g_PassSampler, sampleUV, 0.0f);
        if (ndcDepth >= 0.99999f)
        {
            prevT = t;
            continue;
        }
        const float3 scenePos = ReconstructWorldPosition(sampleUV, ndcDepth);
        const float behind = length(p - commonData.CameraPos) - length(scenePos - commonData.CameraPos);
        if (behind > 0.0f)
        {
            float lo = prevT;
            float hi = t;
            float2 hitUV = sampleUV;
            float hitBehind = behind;
            [unroll]
            for (uint b = 0u; b < 3u; ++b)
            {
                const float mid = 0.5f * (lo + hi);
                const float3 mp = startPos + reflDir * mid;
                const float4 mclip = mul(commonData.ViewProjection, float4(mp, 1.0f));
                if (mclip.w <= 1.0e-4f)
                    break;
                const float2 muv = mclip.xy / mclip.w * float2(0.5f, -0.5f) + 0.5f;
                const float mDepth = gDepth.SampleLevel(g_PassSampler, saturate(muv), 0.0f);
                if (mDepth < 0.99999f)
                {
                    const float3 mScene = ReconstructWorldPosition(saturate(muv), mDepth);
                    const float mBehind = length(mp - commonData.CameraPos) - length(mScene - commonData.CameraPos);
                    if (mBehind > 0.0f)
                    {
                        hi = mid;
                        hitUV = muv;
                        hitBehind = mBehind;
                        continue;
                    }
                }
                lo = mid;
            }
            const float thicknessLimit = 0.65f + 0.08f * hi;
            if (hitBehind > 0.0f && hitBehind < thicknessLimit)
            {
                const float2 edge = min(hitUV, 1.0f - hitUV);
                const float edgeFade = smoothstep(0.02f, 0.12f, min(edge.x, edge.y));
                const float distFade = 1.0f - smoothstep(maxReach * 0.72f, maxReach, hi);
                outConfidence = saturate(edgeFade * distFade * roughnessFade);
                return max(gScene.SampleLevel(gFluidLinearClamp, saturate(hitUV), 0.0f).rgb, 0.0f.xxx);
            }
        }
        prevT = t;
    }
    return 0.0f.xxx;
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
    float isolatedFactor,
    float aerationStrength)
{
    const bool useWaterLighting = (gLiquid.SsfrLiquidColor.w > 0.5f);
    const float aeration = saturate(aerationStrength);
    const float clearness = 1.0f - aeration;
    const float3 absorption = gLiquid.LiquidAbsorption.rgb;
    const float backscattering = gLiquid.LiquidAbsorption.w;
    const float3 extinction = absorption + backscattering;
    const float3 scatterTint = gLiquid.LiquidScatterTintAndRoughness.rgb;
    const float rawRoughness = gLiquid.LiquidScatterTintAndRoughness.w;
    const float baseRoughness = lerp(clamp(rawRoughness, 0.02f, 0.08f), clamp(rawRoughness, 0.02f, 0.42f), aeration);
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);

    float verticality = saturate(1.0f - abs(worldNormal.y));

    float3 toSun = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? normalize(waterLighting.SunDirection + float3(0.0f, 1e-5f, 0.0f))
        : normalize(gLiquid.LightDirectionAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    float lightIntensity = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? max(waterLighting.SunIntensity, 0.0f)
        : max(gLiquid.LightDirectionAndIntensity.w, 0.0f);
    float3 sunBaseColor = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? waterLighting.SunColor
        : ((lightIntensity > 0.0f) ? gLiquid.LightColor.rgb : float3(1.0f, 0.98f, 0.94f));
    float3 sunColor = sunBaseColor * lightIntensity;
    float shadowVis = (lightIntensity > 0.0f && gLiquid.ShadowSplitsAndBias.z > 0.0f) ? LightVisibility(hitWorld) : 1.0f;

    float effectiveThickness = min(thickness * 0.48f, 2.05f);
    float turbulentAir = saturate(
        foamEnergy * lerp(0.28f, 0.80f, aeration)
        + (1.0f - saturate(effectiveThickness * 0.95f)) * verticality * (0.24f * aeration));

    // ClearLiquid는 선명한 유리 굴절(0.028), 폭포는 난류 굴절(0.014) + 전경 깊이 가드로 앞쪽 바위 번짐 차단
    float refractAmp = lerp(0.014f, 0.028f, clearness);
    float refractStrength = lerp(1.0f, lerp(0.75f, 0.14f, aeration), isolatedFactor);
    float2 refractUV = saturate(uv + viewNormal.xy * float2(refractAmp, -refractAmp) * saturate(effectiveThickness * 0.55f + 0.18f * clearness) * refractStrength);
    float hitViewZ = mul(commonData.View, float4(hitWorld, 1.0f)).z;
    float refractNdcDepth = gDepth.SampleLevel(g_PassSampler, refractUV, 0.0f);
    if (refractNdcDepth < 0.99999f)
    {
        float3 refractWorld = ReconstructWorldPosition(refractUV, refractNdcDepth);
        if (mul(commonData.View, float4(refractWorld, 1.0f)).z < hitViewZ - 0.05f)
            refractUV = uv;
    }
    float3 refractedBg = max(gScene.SampleLevel(gFluidLinearClamp, refractUV, 0.0f).rgb, float3(0.0f, 0.0f, 0.0f));

    float3 trans = float3(1.0f, 1.0f, 1.0f);
    float3 transmitted;
    if (useWaterLighting)
    {
        trans = WaterTransmittance(extinction, effectiveThickness);
        float3 inscatter = WaterInscatter(absorption, max(backscattering, 0.0f), trans, legacyZenith) * scatterTint * lerp(0.75f, 1.0f, shadowVis);
        float aerationWeight = lerp(0.03f, 0.24f, turbulentAir) * saturate(effectiveThickness * 0.88f) * aeration;
        aerationWeight = lerp(aerationWeight, 0.24f * aeration, isolatedFactor);
        float3 aerationScatter = WaterDownwelling(legacyZenith) * lerp(scatterTint, float3(0.92f, 0.97f, 1.0f), lerp(0.55f, 0.86f, max(turbulentAir, isolatedFactor)))
            * aerationWeight * lerp(0.68f, 1.0f, shadowVis);
        float3 aeratedTrans = lerp(trans * lerp(1.0f, 0.68f, saturate(aerationWeight * 1.40f)), float3(0.90f, 0.95f, 0.97f), isolatedFactor * 0.72f * aeration);
        float sssStrength = lerp(0.68f, 0.34f, aeration);
        float3 crestSss = (waterLighting.HasSceneLighting != 0u)
            ? EvaluateUnifiedCrestSSS(saturate(1.1f - effectiveThickness) * 0.55f, worldNormal, viewDir, toSun, sunBaseColor, lightIntensity * lerp(0.35f, 1.0f, shadowVis), scatterTint, sssStrength)
            : 0.0f.xxx;
        transmitted = refractedBg * aeratedTrans + inscatter * (1.0f - isolatedFactor * 0.65f * aeration) + aerationScatter + crestSss;
    }
    else
    {
        float3 fallbackAbs = max(float3(1.0f, 1.0f, 1.0f) - fallbackTint, float3(0.08f, 0.08f, 0.08f)) * 1.15f;
        trans = lerp(exp(-fallbackAbs * effectiveThickness), float3(0.90f, 0.92f, 0.94f), isolatedFactor * 0.72f * aeration);
        transmitted = refractedBg * trans + lerp(fallbackTint, float3(0.88f, 0.93f, 0.96f), isolatedFactor * aeration) * (1.0f - exp(-effectiveThickness * 0.55f)) * 0.42f;
    }

    float aerationFactor = saturate(max(
        turbulentAir * (0.82f * aeration) + verticality * (0.14f * aeration),
        isolatedFactor * (0.85f * aeration)));
    float effRoughness = lerp(baseRoughness, 0.28f, aerationFactor);
    float ndotv = saturate(dot(worldNormal, viewDir));
    float fresnelScaleEff = lerp(1.0f, fresnelScale, aeration);
    float fresnel = (WATER_F0 + (1.0f - WATER_F0) * pow(1.0f - ndotv, 5.0f)) * fresnelScaleEff
        * lerp(1.0f, 0.56f, aerationFactor) * lerp(1.0f, 0.38f, isolatedFactor * aeration);
    float3 reflDir = reflect(-viewDir, worldNormal);
    reflDir = normalize(float3(reflDir.x, max(reflDir.y, lerp(0.04f, 0.20f, aeration)), reflDir.z));
    float3 envRefl = useWaterLighting
        ? SampleWaterSurfaceSky(reflDir, max(effRoughness, lerp(0.02f, 0.055f, aeration)), legacyZenith)
        : lerp(float3(0.48f, 0.56f, 0.64f), float3(0.76f, 0.84f, 0.92f), saturate(reflDir.y * 0.5f + 0.5f));
    // 3단 반사 폴백(U1-2): 3순위 SkyView/IBL -> 2순위 3D 액체 SSR -> 1순위 반해상도 DXR RT 반사
    if (effRoughness < 0.42f && aeration < 0.85f)
    {
        float ssrConf = 0.0f;
        float3 ssrColor = SampleLiquidScreenSpaceReflection(hitWorld, reflDir, effRoughness, ssrConf);
        envRefl = lerp(envRefl, ssrColor, ssrConf * lerp(1.0f, 0.45f, aeration));
    }
    if (useWaterLighting && waterLighting.HasWaterRaytracedReflection != 0u && worldNormal.y > 0.45f)
    {
        float3 viewWaveDelta = mul((float3x3)commonData.View, worldNormal - float3(0.0f, 1.0f, 0.0f));
        float2 rtReflUV = saturate(uv + float2(viewWaveDelta.x, -viewWaveDelta.y) * (0.028f * saturate(1.0f - effRoughness)));
        float rtConf = 0.0f;
        float3 rtColor = SampleWaterRaytracedReflection(rtReflUV, rtConf);
        float rtWeight = rtConf * smoothstep(0.45f, 0.85f, worldNormal.y) * (1.0f - smoothstep(0.28f, 0.65f, effRoughness));
        envRefl = lerp(envRefl, rtColor, rtWeight);
    }
    float reflLuma = dot(envRefl, float3(0.2126f, 0.7152f, 0.0722f));
    envRefl = lerp(envRefl, float3(reflLuma, reflLuma, reflLuma) * float3(0.94f, 0.99f, 1.01f), aerationFactor * 0.42f);

    float3 halfVec = normalize(toSun + viewDir);
    float ndoth = saturate(dot(worldNormal, halfVec));
    float ndotl = saturate(dot(worldNormal, toSun));
    float alpha = max(effRoughness * effRoughness, lerp(0.0004f, 0.0049f, aeration));
    float alpha2 = max(alpha * alpha, 1e-6f);
    float denom = ndoth * ndoth * (alpha2 - 1.0f) + 1.0f;
    float ggxD = alpha2 / (3.14159265f * denom * denom + 1e-6f);
    float spec = min(ggxD * fresnel * ndotl * lerp(0.55f, 0.36f, aeration), lerp(6.5f, 4.5f, aeration));

    float mieBacklit = pow(saturate(dot(-viewDir, toSun)), 3.2f) * saturate(toSun.y * 4.0f);
    float3 forwardScatter = sunColor * lerp(scatterTint, float3(0.96f, 0.99f, 1.0f), aerationFactor)
        * (mieBacklit * lerp(0.10f, 0.20f, aerationFactor) * saturate(effectiveThickness * 1.10f) * lerp(0.40f, 1.0f, shadowVis));

    float3 pointWaterLight = useWaterLighting
        ? EvaluateWaterPointLights(hitWorld, worldNormal, viewDir, effRoughness, scatterTint)
        : 0.0f.xxx;
    float3 liquidColor = lerp(transmitted, envRefl, fresnel) + sunColor * (spec * shadowVis) + forwardScatter + pointWaterLight;

    float camDist = length(hitWorld - commonData.CameraPos);
    float streamAeration = saturate(effectiveThickness * 0.72f) * lerp(0.08f, 0.38f, verticality) * aeration;
    float contactFoam = (surfaceGap < 0.45f) ? (1.0f - smoothstep(0.04f, 0.45f, surfaceGap)) * foamEnergy * lerp(0.06f, 0.28f, aeration) : 0.0f;
    float foamCoverage = saturate((foamEnergy * lerp(0.18f, 0.86f, aeration) + streamAeration + contactFoam)
        * lerp(0.76f, 1.28f, saturate(WaterFoamPatchiness(hitWorld.xz, commonData.Time) * 0.5f)));

    float foamThickness = 0.0f;
    float foamHeight = 0.65f;
    float foamMask = EvaluateUnifiedWaterFoamMask(hitWorld, commonData.Time, verticality, foamCoverage, camDist, foamThickness, foamHeight);

    float3 foamNormal = normalize(lerp(float3(0.0f, 1.0f, 0.0f), worldNormal, 0.22f));
    float3 foamRadiance = useWaterLighting
        ? WaterFoamRadianceShadowed(foamNormal, max(foamThickness, 0.30f), foamHeight, extinction, legacyZenith, shadowVis) * 1.08f + forwardScatter * 0.50f + pointWaterLight * 0.45f
        : float3(0.92f, 0.96f, 1.0f) * (0.60f + 0.40f * saturate(dot(foamNormal, toSun)) * shadowVis) + forwardScatter * 0.50f;

    float3 shaded = max(lerp(liquidColor, foamRadiance, foamMask), float3(0.0f, 0.0f, 0.0f));
    // 수면과 동일한 거리 대기 원근감만 적용(볼류메트릭 포그는 TAA 뒤 AtmosphereEffect가 1회 처리)
    if (useWaterLighting)
    {
        float meanT = dot(trans, 1.0f / 3.0f);
        float surfaceWeight = 1.0f - (1.0f - fresnel) * (1.0f - foamMask) * meanT;
        shaded = ApplyWaterAtmosphere(shaded, hitWorld, commonData.CameraPos, surfaceWeight, transmitted / max(meanT, 1.0e-4f));
    }

    float contactAlpha = smoothstep(0.02f, 0.38f, surfaceGap);
    return lerp(sceneColor, shaded, contactAlpha);
}

float3 ResolveLiquidSdf(float3 sceneColor, float2 uv, inout bool hasSurface, inout float3 surface, inout bool wroteLiquid)
{
    const uint count = min(gLiquid.ParticleFluidCount, MAX_ACTIVE_LIQUID_VOLUMES);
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
    if (gLiquid.LightColor.w > 0.5f)
    {
        float depth = gTranslucentDepth.SampleLevel(g_PassSampler, uv, 0);
        float startZ = mul(commonData.View, float4(start, 1.0f)).z;
        float directionZ = mul(commonData.View, float4(direction, 0.0f)).z;
        if (depth > 0.0f && directionZ > 0.0001f)
            distanceLimit = min(distanceLimit, max((depth - startZ) / directionZ, 0.0f));
    }

    float bestT = distanceLimit;
    bool anyHit = false;
    float3 bestColor = sceneColor;

    [loop]
    for (uint v = 0u; v < count; ++v)
    {
        const LiquidVolumeData vol = gLiquid.LiquidVolumes[v];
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
        float3 worldNormal = normalize(mul(localNormal, (float3x3)vol.WorldToLocal));
        float3 viewDir = -direction;
        if (dot(worldNormal, viewDir) < 0.0f)
            worldNormal = -worldNormal;

        float3 viewNormal = normalize(mul((float3x3)commonData.View, worldNormal));
        float innerDepthNear = saturate(-SampleLiquidSdfAtLocal(v, halfExtents, hitLocal + localDir * (voxelSize * 1.2f)).x / max(voxelSize * 1.6f, 0.04f));
        float innerDepthFar  = saturate(-SampleLiquidSdfAtLocal(v, halfExtents, hitLocal + localDir * (voxelSize * 3.0f)).x / max(voxelSize * 2.4f, 0.06f));
        float thickness = 0.28f + innerDepthNear * 1.15f + innerDepthFar * 1.45f;
        float surfaceGap = hasSurface ? max(distanceLimit - t, 0.0f) : 10.0f;
        bestColor = ShadeUnifiedWaterLiquid(
            sceneColor, uv, hitWorld, worldNormal, viewDir, viewNormal,
            thickness, hitFoam, 1.0f, surfaceGap, vol.ColorAndAeration.rgb, 0.0f, vol.ColorAndAeration.w);
    }

    if (anyHit)
    {
        hasSurface = true;
        surface = start + direction * bestT;
        wroteLiquid = true;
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
    if (readAttributes)
    {
        attr = (gSsfrAttr.Load(int3(clamp(base, int2(0, 0), hi), 0)) * weights.x
            + gSsfrAttr.Load(int3(clamp(base + int2(1, 0), int2(0, 0), hi), 0)) * weights.y
            + gSsfrAttr.Load(int3(clamp(base + int2(0, 1), int2(0, 0), hi), 0)) * weights.z
            + gSsfrAttr.Load(int3(clamp(base + int2(1, 1), int2(0, 0), hi), 0)) * weights.w) * (invWeight * coverage);
    }
    return dot(depths, weights) * invWeight;
}

float3 ResolveLiquidSsfr(float3 sceneColor, float2 uv, inout bool hasSurface, inout float3 surface, inout bool wroteLiquid)
{
    if (gLiquid.SsfrEnabled == 0u)
        return sceneColor;

    uint ssfrW, ssfrH;
    gSsfrDepth.GetDimensions(ssfrW, ssfrH);
    if (ssfrW == 0u || ssfrH == 0u)
        return sceneColor;

    float coverage;
    const uint2 ssfrSize = uint2(ssfrW, ssfrH);
    float2 smoothedAttr;
    float depth = SampleSsfrDepthEdgeAware(uv, ssfrSize, coverage, smoothedAttr, true);
    if (!IsValidSsfrDepth(depth) || coverage <= 0.02f)
        return sceneColor;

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
    if (gLiquid.LightColor.w > 0.5f)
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

    float rawThickness = smoothedAttr.x;
    float thickness = clamp(rawThickness, 0.04f, 6.0f);
    float foam = saturate(smoothedAttr.y);

    float neighborCoverage =
        ((dL > 0.01f && dL < 5000.0f) ? 0.25f : 0.0f) + ((dR > 0.01f && dR < 5000.0f) ? 0.25f : 0.0f) +
        ((dU > 0.01f && dU < 5000.0f) ? 0.25f : 0.0f) + ((dD > 0.01f && dD < 5000.0f) ? 0.25f : 0.0f);
    float edgeJump = max(max(IsValidSsfrDepth(dL) ? abs(dL - depth) : 0.0f, IsValidSsfrDepth(dR) ? abs(dR - depth) : 0.0f),
        max(IsValidSsfrDepth(dU) ? abs(dU - depth) : 0.0f, IsValidSsfrDepth(dD) ? abs(dD - depth) : 0.0f));
    float isolatedFactor = saturate(1.0f - smoothstep(0.08f, 0.55f, rawThickness) * smoothstep(0.50f, 0.95f, neighborCoverage));
    float foamKeep = foam * 0.72f;
    float edgeSoft = (1.0f - smoothstep(0.14f, 0.70f, edgeJump)) * neighborCoverage * (1.0f - isolatedFactor * lerp(0.78f, 0.28f, foamKeep));
    worldNormal = normalize(lerp(float3(0.0f, 1.0f, 0.0f), worldNormal, saturate(max(edgeSoft * 1.1f, foamKeep * 0.55f))));
    viewNormal = normalize(mul((float3x3)commonData.View, worldNormal));

    float3 viewDir = normalize(mul(-normalize(posC), (float3x3)commonData.View));
    float3 hitWorld = commonData.CameraPos - viewDir * length(posC);
    float fresnelScale = lerp(0.15f, 1.0f, edgeSoft);

    float3 shaded = ShadeUnifiedWaterLiquid(
        sceneColor, uv, hitWorld, worldNormal, viewDir, viewNormal,
        thickness, foam, fresnelScale, surfaceGap, gLiquid.SsfrLiquidColor.rgb, isolatedFactor * (1.0f - foamKeep * 0.45f), gLiquid.SsfrAppearance.x);

    // 얇은 단독 외곽 입자가 반투명 회색 알약처럼 보이지 않도록 두께·고립도 기반 소프트 알파를 완만히 감쇠
    float softAlpha = smoothstep(0.12f, 0.78f, rawThickness) * lerp(0.14f, 1.0f, neighborCoverage) * lerp(1.0f, lerp(0.14f, 0.52f, foam), isolatedFactor)
        * smoothstep(0.04f, 0.94f, coverage) * occlusionFade;
    if (softAlpha <= 0.001f)
        return sceneColor;

    wroteLiquid = true;
    if (softAlpha > 0.65f)
    {
        hasSurface = true;
        surface = hitWorld;
    }
    return lerp(sceneColor, shaded, softAlpha);
}

float4 main(PSInput input) : SV_TARGET
{
    const bool liquid = gLiquid.ParticleFluidCount != 0u;
    const bool ssfr = gLiquid.SsfrEnabled != 0u;
    if (!liquid && !ssfr)
        discard;

    float4 source = gScene.SampleLevel(g_PassSampler, input.TexCoord, 0);
    const float ndcDepth = gDepth.SampleLevel(g_PassSampler, input.TexCoord, 0);
    const bool hasDepth = ndcDepth >= 0.0f && ndcDepth < 1.0f;
    bool hasSurface = gDiffuse.SampleLevel(g_PassSampler, input.TexCoord, 0).a >= 0.01f && ndcDepth < 0.99999f;
    float3 surface = hasDepth ? ReconstructWorldPosition(input.TexCoord, ndcDepth) : float3(0.0f, 0.0f, 0.0f);

    bool wroteLiquid = false;
    if (liquid)
        source.rgb = ResolveLiquidSdf(source.rgb, input.TexCoord, hasSurface, surface, wroteLiquid);
    if (ssfr)
        source.rgb = ResolveLiquidSsfr(source.rgb, input.TexCoord, hasSurface, surface, wroteLiquid);

    if (!wroteLiquid)
        discard;
    return source;
}
