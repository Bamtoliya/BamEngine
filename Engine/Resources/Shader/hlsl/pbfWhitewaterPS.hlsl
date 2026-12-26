// GPU 입자 유체 착수부 Whitewater(Splash + Mist) 소프트 빌보드 픽셀 셰이더 (Phase Q3 + Unified Water Harmony)
// 호수·강·폭포와 동일한 다채널 기포 텍스처(g_WaterFoamCaustics R/G/B), 에메랄드 투과 조명, 통합 태양 산란 안개를 공유한다.
#include "common.hlsli"
#include "worldPosition.hlsli"
#include "waterSurface.hlsli"

cbuffer WhitewaterDrawParams : register(b0, space3)
{
    float4 AbsorptionAndBackscatter; // rgb: 공유 물 Absorption, w: Backscattering
    float4 FogSettings;              // x: density, y: fogHeight, z: heightFalloff, w: maxDistance
    float4 FogColorAndWaterFlag;     // rgb: fogColor, w: +/- (1 + sunScattering)
    float4 SunDirAndIntensity;       // xyz: toSun, w: intensity
    float4 SunColorAndTranslucent;   // rgb: sunColor, w: hasTranslucentDepth (1/0)
};

Texture2D<float> gDepth : register(t1, space3);
Texture2D<float> gTranslucentDepth : register(t4, space3);
Texture2D<float4> g_WhitewaterSplashFlipbook : register(t2, space1);
Texture2D<float4> g_WhitewaterMistFlipbook   : register(t3, space1);

float4 SampleFlipbook4x4Blended(Texture2D<float4> atlas, float2 quadUV, float life, float seed, out bool valid)
{
    uint w, h;
    atlas.GetDimensions(w, h);
    if (w < 64u || h < 64u)
    {
        valid = false;
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    valid = true;
    // 입자 시드별 미세 도메인 왜곡 + 랜덤 위상 오프셋으로 도장(Stamp) 반복 패턴 해체
    float2 noiseP = quadUV * 2.1f + float2(seed * 11.3f, seed * 7.9f);
    float2 warp = float2(
        WaterValueNoise2D(noiseP + float2(1.7f, -2.1f)) - 0.5f,
        WaterValueNoise2D(noiseP + float2(-3.4f, 4.3f)) - 0.5f) * 0.16f;
    float2 cellUV = clamp((quadUV + warp) * 0.5f + 0.5f, float2(0.03f, 0.03f), float2(0.97f, 0.97f));
    if (seed > 0.5f)
        cellUV.x = 1.0f - cellUV.x;
    if (frac(seed * 3.7f) > 0.5f)
        cellUV.y = 1.0f - cellUV.y;

    float frameOffset = frac(seed * 5.3f) * 3.0f;
    float framePos = clamp(life * 13.0f + frameOffset, 0.0f, 15.0f);
    uint f0 = min(uint(floor(framePos)), 15u);
    uint f1 = min(f0 + 1u, 15u);
    float blend = frac(framePos);

    float2 uv0 = (float2(float(f0 % 4u), float(f0 / 4u)) + cellUV) * 0.25f;
    float2 uv1 = (float2(float(f1 % 4u), float(f1 / 4u)) + cellUV) * 0.25f;
    float4 s0 = atlas.SampleLevel(g_WaterFoamCausticsSampler, uv0, 0.5f);
    float4 s1 = atlas.SampleLevel(g_WaterFoamCausticsSampler, uv1, 0.5f);
    return lerp(s0, s1, blend);
}

// U2-2: Optional 8x8 Optical Flow dual-frame blended flipbook via space4 Bindless (SplashAtlasTex / SplashFlowMapTex)
float4 SampleFlipbook8x8OpticalFlowBindless(uint atlasTexIdx, uint flowTexIdx, float2 quadUV, float life, float seed, out bool valid)
{
    valid = false;
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    if (atlasTexIdx == 0xFFFFFFFFu)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    uint atlasW = 0u, atlasH = 0u;
    g_BindlessTextures2D[NonUniformResourceIndex(atlasTexIdx)].GetDimensions(atlasW, atlasH);
    if (atlasW < 128u || atlasH < 128u)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    valid = true;
    float2 cellUV = clamp(quadUV * 0.5f + 0.5f, float2(0.02f, 0.02f), float2(0.98f, 0.98f));
    const float flipSignX = (seed > 0.5f) ? -1.0f : 1.0f;
    if (flipSignX < 0.0f)
        cellUV.x = 1.0f - cellUV.x;

    const float frameOffset = frac(seed * 7.13f) * 3.0f;
    const float framePos = clamp(life * 63.0f + frameOffset, 0.0f, 63.0f);
    const uint f0 = min(uint(floor(framePos)), 63u);
    const uint f1 = min(f0 + 1u, 63u);
    const float blend = frac(framePos);

    const float2 cell0 = float2(float(f0 % 8u), float(f0 / 8u));
    const float2 cell1 = float2(float(f1 % 8u), float(f1 / 8u));
    float2 advUV0 = (cell0 + cellUV) * 0.125f;
    float2 advUV1 = (cell1 + cellUV) * 0.125f;

    if (flowTexIdx != 0xFFFFFFFFu)
    {
        uint flowW = 0u, flowH = 0u;
        g_BindlessTextures2D[NonUniformResourceIndex(flowTexIdx)].GetDimensions(flowW, flowH);
        if (flowW >= 64u && flowH >= 64u)
        {
            const float4 flow0 = g_BindlessTextures2D[NonUniformResourceIndex(flowTexIdx)].SampleLevel(g_BindlessLinearSampler, advUV0, 0.0f);
            const float4 flow1 = g_BindlessTextures2D[NonUniformResourceIndex(flowTexIdx)].SampleLevel(g_BindlessLinearSampler, advUV1, 0.0f);
            if (flow0.a >= 0.5f && flow1.a >= 0.5f)
            {
                const float flowStrength = 0.085f;
                float2 v0 = (flow0.rg * 2.0f - 1.0f) * flowStrength * flow0.b;
                float2 v1 = (flow1.rg * 2.0f - 1.0f) * flowStrength * flow1.b;
                v0.x *= flipSignX;
                v1.x *= flipSignX;
                advUV0 = (cell0 + clamp(cellUV - v0 * blend, float2(0.02f, 0.02f), float2(0.98f, 0.98f))) * 0.125f;
                advUV1 = (cell1 + clamp(cellUV + v1 * (1.0f - blend), float2(0.02f, 0.02f), float2(0.98f, 0.98f))) * 0.125f;
            }
        }
    }

    const float4 s0 = g_BindlessTextures2D[NonUniformResourceIndex(atlasTexIdx)].SampleLevel(g_BindlessLinearSampler, advUV0, 0.25f);
    const float4 s1 = g_BindlessTextures2D[NonUniformResourceIndex(atlasTexIdx)].SampleLevel(g_BindlessLinearSampler, advUV1, 0.25f);
    return lerp(s0, s1, blend);
#else
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
#endif
}

struct PSInput
{
    float4 Position : SV_POSITION;
    float2 QuadUV   : TEXCOORD0;
    float3 WorldPos : TEXCOORD1;
    float  ViewZ    : TEXCOORD2;
    float  Life     : TEXCOORD3;
    float  Type     : TEXCOORD4;
    float  Seed     : TEXCOORD5;
};

float4 main(PSInput input) : SV_TARGET
{
    float r2 = dot(input.QuadUV, input.QuadUV);
    if (r2 >= 1.0f)
        discard;

    uint depthW, depthH;
    gDepth.GetDimensions(depthW, depthH);
    if (depthW == 0u || depthH == 0u)
        discard;

    float2 screenUV = input.Position.xy / float2(depthW, depthH);
    bool isMist = (input.Type >= 0.5f);

    // 1. Soft Depth-Fade: 불투명 지형/바위 및 호수 수면(gTranslucentDepth)과의 교차선 0%
    float sceneViewZ = 1.0e5f;
    float ndcDepth = gDepth.SampleLevel(g_PassSampler, screenUV, 0.0f);
    if (ndcDepth < 0.99999f)
    {
        float3 opaqueWorld = ReconstructWorldPosition(screenUV, ndcDepth);
        sceneViewZ = min(sceneViewZ, mul(commonData.View, float4(opaqueWorld, 1.0f)).z);
    }
    if (SunColorAndTranslucent.w > 0.5f)
    {
        float transZ = gTranslucentDepth.SampleLevel(g_PassSampler, screenUV, 0.0f);
        if (transZ > 0.0f)
            sceneViewZ = min(sceneViewZ, transZ);
    }

    float depthDiff = sceneViewZ - input.ViewZ;
    float fadeRange = isMist ? 0.85f : 0.30f;
    if (depthDiff <= -0.08f)
        discard;
    float depthFade = smoothstep(-0.08f, fadeRange, depthDiff);

    // 2. 수명 페이드 인/아웃
    float lifeFadeIn = smoothstep(0.0f, isMist ? 0.22f : 0.12f, input.Life);
    float lifeFadeOut = 1.0f - smoothstep(isMist ? 0.35f : 0.45f, 1.0f, input.Life);
    float lifeAlpha = lifeFadeIn * lifeFadeOut;

    // 3. Sub-UV 8x8 Optical Flow 플립북(우선) -> 4x4 플립북 -> 다채널 절차적 폴백
    bool hasFlipbook = false;
    float4 fbSample = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (!isMist && FogColorAndWaterFlag.w > 0.5f)
    {
        fbSample = SampleFlipbook8x8OpticalFlowBindless(
            waterLighting.SplashAtlasTex, waterLighting.SplashFlowMapTex,
            input.QuadUV, input.Life, input.Seed, hasFlipbook);
    }
    if (!hasFlipbook)
    {
        fbSample = isMist
            ? SampleFlipbook4x4Blended(g_WhitewaterMistFlipbook, input.QuadUV, input.Life, input.Seed, hasFlipbook)
            : SampleFlipbook4x4Blended(g_WhitewaterSplashFlipbook, input.QuadUV, input.Life, input.Seed, hasFlipbook);
    }

    float shapeAlpha = 0.0f;
    float detailHighlight = 0.0f;
    float foamThickness = isMist ? 0.68f : 0.82f;
    float foamPillow = 0.76f;
    float hemiTop = saturate(input.QuadUV.y * 0.5f + 0.5f);

    float2 sharedFoamUV = (input.QuadUV * 0.5f + 0.5f) * (isMist ? 0.52f : 0.92f)
        + float2(input.Seed * 3.7f, input.Seed * 5.3f + commonData.Time * (isMist ? 0.07f : 0.14f));
    float4 sharedTex0 = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, sharedFoamUV, isMist ? 1.5f : 0.8f);
    float4 sharedTex1 = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, sharedFoamUV * 1.63f + float2(0.31f, -0.47f), isMist ? 1.8f : 1.0f);
    const bool hasSharedFoam = (sharedTex0.a >= 0.5f && sharedTex1.a >= 0.5f);
    const float sharedMacro = hasSharedFoam ? sqrt(max(sharedTex0.r * sharedTex1.r, 0.0f)) : 0.65f;
    const float sharedMicro = hasSharedFoam ? (0.55f * max(sharedTex0.g, sharedTex1.g) + 0.45f * sqrt(max(sharedTex0.g * sharedTex1.g, 0.0f))) : 0.65f;
    foamPillow = hasSharedFoam ? (0.5f * (sharedTex0.b + sharedTex1.b)) : 0.76f;

    if (hasFlipbook)
    {
        float softRadial = smoothstep(1.0f, 0.12f, r2);
        if (!isMist)
        {
            const float laceMod = lerp(0.75f, 1.32f, saturate(sharedMicro * 0.58f + sharedMacro * 0.42f));
            shapeAlpha = pow(saturate(fbSample.a), 0.84f) * softRadial * laceMod * 0.62f;
            detailHighlight = saturate(fbSample.g * 0.65f + sharedMicro * 0.35f) * 0.50f;
            foamThickness = clamp(fbSample.a * 0.62f + sharedMacro * 0.38f, 0.42f, 0.96f);
        }
        else
        {
            const float wispMod = lerp(0.76f, 1.18f, sharedMacro);
            shapeAlpha = fbSample.a * softRadial * wispMod * 0.017f;
            detailHighlight = fbSample.g * 0.30f;
            foamThickness = clamp(0.50f + fbSample.a * 0.36f, 0.46f, 0.88f);
        }
        hemiTop = lerp(0.62f, 1.0f, saturate(lerp(hemiTop, fbSample.b, 0.38f)));
    }
    else
    {
        float warpX = WaterValueNoise2D(sharedFoamUV * 3.2f + float2(1.7f, -2.3f)) - 0.5f;
        float warpY = WaterValueNoise2D(sharedFoamUV * 3.2f + float2(-4.1f, 3.9f)) - 0.5f;
        float2 warpedQuad = input.QuadUV + float2(warpX, warpY) * (isMist ? 0.42f : 0.58f);
        float wr2 = dot(warpedQuad, warpedQuad);
        if (wr2 >= 1.0f)
            discard;

        if (!isMist)
        {
            float radial = pow(saturate(1.0f - wr2), 1.75f);
            float dropletBreakup = smoothstep(0.26f, 0.76f, sharedMicro * 0.55f + sharedMacro * 0.35f + radial * 0.34f);
            shapeAlpha = radial * dropletBreakup * 0.62f;
            detailHighlight = dropletBreakup * 0.44f;
            foamThickness = lerp(0.42f, 0.96f, dropletBreakup);
        }
        else
        {
            float softCloud = exp(-wr2 * 3.3f) * (1.0f - smoothstep(0.45f, 1.0f, wr2));
            float wisp = lerp(0.58f, 1.22f, sharedMacro * 0.65f + sharedMicro * 0.35f);
            shapeAlpha = softCloud * wisp * 0.012f;
            foamThickness = 0.66f;
        }
    }

    float finalAlpha = saturate(shapeAlpha * lifeAlpha * depthFade);
    if (finalAlpha <= 0.003f)
        discard;

    // 4. 호수 착수부 거품 및 폭포 수포와 동일한 에메랄드 투과·반구 조명 + Mie 전방 산란
    const bool useWaterLighting = (FogColorAndWaterFlag.w > 0.5f);
    const float sunScattering = (abs(FogColorAndWaterFlag.w) >= 1.5f)
        ? max(abs(FogColorAndWaterFlag.w) - 2.0f, 0.0f)
        : 0.35f;
    const float3 extinction = AbsorptionAndBackscatter.rgb + AbsorptionAndBackscatter.w;
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);
    const float3 toSun = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? normalize(waterLighting.SunDirection + float3(0.0f, 1e-5f, 0.0f))
        : normalize(SunDirAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    const float lightIntensity = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? max(waterLighting.SunIntensity, 0.0f)
        : max(SunDirAndIntensity.w, 0.0f);
    const float3 sunBaseColor = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? waterLighting.SunColor
        : SunColorAndTranslucent.rgb;
    const float3 viewDir = normalize(commonData.CameraPos - input.WorldPos);

    const float3 hemiNormal = normalize(float3(input.QuadUV.x * 0.32f, lerp(0.28f, 1.0f, hemiTop), 0.32f));

    float3 color;
    if (useWaterLighting)
    {
        float brightnessBoost = (isMist ? 0.92f : 1.24f) + detailHighlight * 0.18f;
        float3 litTop = WaterFoamRadiance(hemiNormal, foamThickness, foamPillow, extinction, legacyZenith) * brightnessBoost;
        float3 lakeBounceTint = lerp(exp(-extinction * 0.30f) * float3(0.86f, 0.98f, 0.97f), float3(1.0f, 1.0f, 1.0f), hemiTop);
        color = litTop * lakeBounceTint;
        float forwardScatter = pow(saturate(dot(-viewDir, toSun)), 3.5f) * saturate(toSun.y * 4.0f);
        color += sunBaseColor * (lightIntensity * forwardScatter * (isMist ? 0.09f : 0.08f));
    }
    else
    {
        color = float3(0.88f, 0.92f, 0.96f) * lerp(0.68f, 1.0f, hemiTop) * (0.65f + 0.35f * saturate(toSun.y));
    }

    // 5. 호수·강·폭포와 100% 동일한 통합 고도·태양 산란 안개
    color = ApplyUnifiedVolumetricFog(
        color, input.WorldPos, commonData.CameraPos,
        FogSettings, FogColorAndWaterFlag.rgb,
        toSun, sunBaseColor, lightIntensity, sunScattering);

    return float4(max(color, float3(0.0f, 0.0f, 0.0f)), finalAlpha);
}
