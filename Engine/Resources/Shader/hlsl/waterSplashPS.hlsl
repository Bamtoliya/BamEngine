// Unified GPU Water Splash Pixel Shader with 8x8 Optical Flow Dual-Frame Flipbook Blending (U2-2)
// Bindings match integrator ABI contract:
//   b0, space0: CommonData
//   b0, space3: WaterSplashRenderParams (96 B)
//   b1, space3: WaterLightingData (shared water sky/sun/IBL)
//   t0, space1 + s0, space1: 8x8 Splash Color/Alpha Atlas
//   t1, space1 + s1, space1: 8x8 Optical Flow Motion Vector Map
//   t4, space3 + s0, space3: Scene Depth (NDC)
#include "common.hlsli"
#include "worldPosition.hlsli"
#include "waterLighting.hlsli"
#include "bindlessSpace4.hlsli"

cbuffer WaterSplashRenderParams : register(b0, space3)
{
    float4 AbsorptionAndBackscatter; // 0:  rgb=Absorption, w=Backscattering
    float4 FogSettings;              // 16: x=density, y=fogHeight, z=heightFalloff, w=maxDistance
    float4 FogColorAndWaterFlag;     // 32: rgb=fogColor, w=waterLightingFlag (>0.5 enabled, >=1.5 encodes 2+sunScattering)
    float4 SunDirAndIntensity;       // 48: xyz=toSun, w=intensity
    float4 SunColorAndFlags;         // 64: rgb=sunColor, w=hasSceneDepth (1/0)
    float4 FlipbookParams;           // 80: x=gridDim(8), y=opticalFlowStrength(0.085), z=intensityScale, w=hasAtlas(1/0)
};

Texture2D<float>  gSceneDepth         : register(t4, space3);
Texture2D<float4> g_SplashAtlas8x8    : register(t0, space1);
Texture2D<float4> g_SplashFlowMap8x8  : register(t1, space1);
SamplerState      g_SplashAtlasSampler : register(s0, space1);
SamplerState      g_SplashFlowSampler  : register(s1, space1);

struct PSInput
{
    float4 Position    : SV_POSITION;
    float2 QuadUV      : TEXCOORD0;
    float3 WorldPos    : TEXCOORD1;
    float  ViewZ       : TEXCOORD2;
    float  Life        : TEXCOORD3;
    float  Type        : TEXCOORD4;
    float  Seed        : TEXCOORD5;
    float2 AlphaSource : TEXCOORD6;
};

float4 SampleSplashFlipbook8x8OpticalFlow(float2 quadUV, float life, float seed, out bool valid)
{
    valid = false;
    if (FlipbookParams.w < 0.5f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    uint atlasW = 0u, atlasH = 0u;
    g_SplashAtlas8x8.GetDimensions(atlasW, atlasH);
    if (atlasW < 128u || atlasH < 128u)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    valid = true;
    const uint gridDim = max(uint(FlipbookParams.x + 0.5f), 2u);
    const uint totalFrames = gridDim * gridDim;
    const float invGrid = 1.0f / float(gridDim);

    float2 cellUV = clamp(quadUV * 0.5f + 0.5f, float2(0.02f, 0.02f), float2(0.98f, 0.98f));
    const float flipSignX = (seed > 0.5f) ? -1.0f : 1.0f;
    if (flipSignX < 0.0f)
        cellUV.x = 1.0f - cellUV.x;

    const float startOffset = frac(seed * 7.13f) * 3.0f;
    const float framePos = clamp(life * float(totalFrames - 1u) + startOffset, 0.0f, float(totalFrames - 1u));
    const uint f0 = min(uint(floor(framePos)), totalFrames - 1u);
    const uint f1 = min(f0 + 1u, totalFrames - 1u);
    const float blend = frac(framePos);

    const float2 cell0 = float2(float(f0 % gridDim), float(f0 / gridDim));
    const float2 cell1 = float2(float(f1 % gridDim), float(f1 / gridDim));
    const float2 uv0Base = (cell0 + cellUV) * invGrid;
    const float2 uv1Base = (cell1 + cellUV) * invGrid;

    float2 advUV0 = uv0Base;
    float2 advUV1 = uv1Base;

    uint flowW = 0u, flowH = 0u;
    g_SplashFlowMap8x8.GetDimensions(flowW, flowH);
    const float flowStrength = max(FlipbookParams.y, 0.0f);
    if (flowW >= 64u && flowH >= 64u && flowStrength > 1.0e-4f)
    {
        const float4 flow0 = g_SplashFlowMap8x8.SampleLevel(g_SplashFlowSampler, uv0Base, 0.0f);
        const float4 flow1 = g_SplashFlowMap8x8.SampleLevel(g_SplashFlowSampler, uv1Base, 0.0f);
        if (flow0.a >= 0.5f && flow1.a >= 0.5f)
        {
            float2 v0 = (flow0.rg * 2.0f - 1.0f) * flowStrength * flow0.b;
            float2 v1 = (flow1.rg * 2.0f - 1.0f) * flowStrength * flow1.b;
            v0.x *= flipSignX;
            v1.x *= flipSignX;
            const float2 cUV0 = clamp(cellUV - v0 * blend, float2(0.02f, 0.02f), float2(0.98f, 0.98f));
            const float2 cUV1 = clamp(cellUV + v1 * (1.0f - blend), float2(0.02f, 0.02f), float2(0.98f, 0.98f));
            advUV0 = (cell0 + cUV0) * invGrid;
            advUV1 = (cell1 + cUV1) * invGrid;
        }
    }

    const float4 s0 = g_SplashAtlas8x8.SampleLevel(g_SplashAtlasSampler, advUV0, 0.0f);
    const float4 s1 = g_SplashAtlas8x8.SampleLevel(g_SplashAtlasSampler, advUV1, 0.0f);
    return lerp(s0, s1, blend);
}

float3 EvaluateSplashFog(float3 color, float3 worldPos, float3 toSun, float3 sunColor, float sunIntensity, float sunScattering)
{
    if (FogSettings.x <= 0.0f)
        return color;
    const float3 rayVec = worldPos - commonData.CameraPos;
    const float rawDist = length(rayVec);
    if (rawDist <= 1.0e-4f)
        return color;
    const float3 rayDir = rayVec / rawDist;
    const float fogDist = min(rawDist, max(FogSettings.w, 0.0f));
    const float3 endPos = commonData.CameraPos + rayDir * fogDist;
    const float yNear = lerp(commonData.CameraPos.y, endPos.y, 0.25f);
    const float yFar = lerp(commonData.CameraPos.y, endPos.y, 0.75f);
    const float dNear = min(FogSettings.x * exp(clamp((FogSettings.y - yNear) * FogSettings.z, -16.0f, 8.0f)), 2.0f);
    const float dFar = min(FogSettings.x * exp(clamp((FogSettings.y - yFar) * FogSettings.z, -16.0f, 8.0f)), 2.0f);
    const float fogT = saturate(exp(-0.5f * (dNear + dFar) * fogDist));
    const float g = 0.62f;
    const float cosine = dot(rayDir, normalize(toSun + float3(0.0f, 1.0e-5f, 0.0f)));
    const float phase = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * cosine, 0.05f), 1.5f);
    const float3 ambient = FogColorAndWaterFlag.rgb * 0.58f;
    const float3 sunInscatter = sunColor * (phase * max(sunIntensity, 0.0f) * max(sunScattering, 0.0f));
    return color * fogT + (ambient + sunInscatter) * (1.0f - fogT);
}

float4 main(PSInput input) : SV_TARGET
{
    const float r2 = dot(input.QuadUV, input.QuadUV);
    if (r2 >= 1.0f)
        discard;

    const bool isDroplet = (input.Type < 0.5f);
    const bool isCrown   = (input.Type >= 0.5f && input.Type < 1.5f);
    const bool isMist    = (input.Type >= 1.5f);

    // 1. Soft Depth-Fade against Scene Depth (t4, space3)
    float depthFade = 1.0f;
    if (SunColorAndFlags.w > 0.5f)
    {
        uint depthW = 0u, depthH = 0u;
        gSceneDepth.GetDimensions(depthW, depthH);
        if (depthW > 0u && depthH > 0u)
        {
            const float2 screenUV = input.Position.xy / float2(depthW, depthH);
            const float ndcDepth = gSceneDepth.SampleLevel(g_PassSampler, screenUV, 0.0f);
            if (ndcDepth < 0.99999f)
            {
                const float3 opaqueWorld = ReconstructWorldPosition(screenUV, ndcDepth);
                const float sceneViewZ = mul(commonData.View, float4(opaqueWorld, 1.0f)).z;
                const float depthDiff = sceneViewZ - input.ViewZ;
                const float fadeRange = isMist ? 0.85f : (isCrown ? 0.35f : 0.16f);
                if (depthDiff <= -0.06f)
                    discard;
                depthFade = smoothstep(-0.06f, fadeRange, depthDiff);
            }
        }
    }

    // 2. Lifetime fade envelope
    const float fadeIn = smoothstep(0.0f, isMist ? 0.24f : (isCrown ? 0.08f : 0.05f), input.Life);
    const float fadeOut = 1.0f - smoothstep(isMist ? 0.32f : (isCrown ? 0.52f : 0.62f), 1.0f, input.Life);
    const float lifeAlpha = fadeIn * fadeOut;

    // 3. Shape evaluation: 8x8 Optical Flow Flipbook + Crisp Procedural Droplet/Fallback
    bool hasAtlas = false;
    const float4 fbSample = isDroplet
        ? float4(0.0f, 0.0f, 0.0f, 0.0f)
        : SampleSplashFlipbook8x8OpticalFlow(input.QuadUV, input.Life, input.Seed, hasAtlas);

    float shapeAlpha = 0.0f;
    float detailHighlight = 0.0f;
    float thickness = 0.75f;
    float hemiTop = saturate(input.QuadUV.y * 0.5f + 0.5f);

    if (isDroplet)
    {
        // Crisp teardrop/streak core with micro-breakup and sharp rim (no mushy fog blob)
        const float2 pNoise = input.QuadUV * 3.4f + float2(input.Seed * 17.3f, input.Seed * 11.1f);
        const float n = WaterValueNoise2D(pNoise) * 0.65f + WaterValueNoise2D(pNoise * 2.3f + 4.7f) * 0.35f;
        const float taper = lerp(1.15f, 0.72f, saturate(input.QuadUV.y * 0.5f + 0.5f));
        const float2 dropUV = float2(input.QuadUV.x * taper, input.QuadUV.y);
        const float d2 = dot(dropUV, dropUV);
        const float core = 1.0f - smoothstep(0.28f, 0.86f, d2 + (n - 0.5f) * 0.28f);
        shapeAlpha = core * 0.86f;
        detailHighlight = saturate(core * 0.7f + (1.0f - saturate(d2)) * 0.45f);
        thickness = lerp(0.55f, 0.96f, core);
    }
    else if (hasAtlas)
    {
        const float edgeMask = smoothstep(1.0f, 0.16f, r2);
        if (isCrown)
        {
            shapeAlpha = pow(saturate(fbSample.a), 0.82f) * edgeMask * 0.78f;
            detailHighlight = saturate(fbSample.g * 0.75f + fbSample.r * 0.25f);
            thickness = clamp(fbSample.r * 0.65f + fbSample.a * 0.35f, 0.38f, 0.98f);
            hemiTop = lerp(0.50f, 1.0f, saturate(lerp(hemiTop, fbSample.b, 0.55f)));
        }
        else
        {
            // Fine Mist: wispy translucent spray layer
            shapeAlpha = fbSample.a * edgeMask * 0.11f;
            detailHighlight = fbSample.g * 0.30f;
            thickness = clamp(0.45f + fbSample.a * 0.35f, 0.40f, 0.85f);
            hemiTop = lerp(0.58f, 1.0f, saturate(lerp(hemiTop, fbSample.b, 0.35f)));
        }
    }
    else
    {
        // Procedural fallback when atlas is absent
        const float2 np = input.QuadUV * (isMist ? 2.1f : 3.2f) + float2(input.Seed * 13.7f, input.Seed * 9.3f + input.Life * 1.6f);
        const float warpX = WaterValueNoise2D(np + float2(1.7f, -2.3f)) - 0.5f;
        const float warpY = WaterValueNoise2D(np + float2(-4.1f, 3.9f)) - 0.5f;
        const float2 wq = input.QuadUV + float2(warpX, warpY) * (isMist ? 0.38f : 0.46f);
        const float wr2 = dot(wq, wq);
        if (wr2 >= 1.0f)
            discard;

        const float nFine = WaterValueNoise2D(np * 2.4f + 5.1f);
        if (isCrown)
        {
            const float radial = pow(saturate(1.0f - wr2), 1.45f);
            const float breakup = smoothstep(0.22f, 0.74f, nFine * 0.65f + radial * 0.50f);
            shapeAlpha = radial * breakup * 0.72f;
            detailHighlight = breakup * 0.55f;
            thickness = lerp(0.42f, 0.94f, breakup);
        }
        else
        {
            const float softCloud = exp(-wr2 * 3.1f) * (1.0f - smoothstep(0.45f, 1.0f, wr2));
            shapeAlpha = softCloud * lerp(0.55f, 1.15f, nFine) * 0.08f;
            thickness = 0.62f;
        }
    }

    const float intensityScale = clamp(FlipbookParams.z * input.AlphaSource.x, 0.1f, 2.0f);
    const float finalAlpha = saturate(shapeAlpha * lifeAlpha * depthFade * intensityScale);
    if (finalAlpha <= 0.003f)
        discard;

    // 4. Water-harmonized hemisphere lighting, emerald subsurface bounce, GGX droplet glint & Mie forward scatter
    const bool useWaterLighting = (FogColorAndWaterFlag.w > 0.5f);
    const float sunScattering = (abs(FogColorAndWaterFlag.w) >= 1.5f)
        ? max(abs(FogColorAndWaterFlag.w) - 2.0f, 0.0f)
        : 0.35f;
    const float3 extinction = AbsorptionAndBackscatter.rgb + AbsorptionAndBackscatter.w;
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);
    const float3 toSun = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? normalize(waterLighting.SunDirection + float3(0.0f, 1.0e-5f, 0.0f))
        : normalize(SunDirAndIntensity.xyz + float3(0.0f, 1.0e-5f, 0.0f));
    const float lightIntensity = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? max(waterLighting.SunIntensity, 0.0f)
        : max(SunDirAndIntensity.w, 0.0f);
    const float3 sunBaseColor = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? waterLighting.SunColor
        : SunColorAndFlags.rgb;
    const float3 viewDir = normalize(commonData.CameraPos - input.WorldPos);

    const float3 hemiNormal = normalize(float3(input.QuadUV.x * 0.38f, lerp(0.24f, 1.0f, hemiTop), 0.36f));
    const float wrapSun = saturate((dot(hemiNormal, toSun) + 0.35f) / 1.35f) * saturate(toSun.y * 4.0f);
    const float3 skyIrrad = useWaterLighting
        ? SampleWaterSurfaceSky(float3(0.0f, 1.0f, 0.0f), 0.95f, legacyZenith)
        : lerp(float3(0.32f, 0.44f, 0.58f), legacyZenith, hemiTop);
    const float3 incident = skyIrrad + sunBaseColor * (lightIntensity * wrapSun * (1.0f / 3.14159265f));
    const float3 emeraldTint = lerp(exp(-extinction * 0.28f) * float3(0.84f, 0.98f, 0.96f), float3(1.0f, 1.0f, 1.0f), hemiTop);

    const float brightnessBoost = isDroplet ? 1.28f : (isCrown ? (1.16f + detailHighlight * 0.22f) : 0.92f);
    float3 color = (0.64f * incident) * lerp(exp(-extinction * 0.20f), float3(1.0f, 1.0f, 1.0f), thickness) * emeraldTint * brightnessBoost;

    // Forward Mie scatter (sunlight glowing through airborne droplets and spray)
    const float forwardScatter = pow(saturate(dot(-viewDir, toSun)), 3.2f) * saturate(toSun.y * 4.0f);
    color += sunBaseColor * (lightIntensity * forwardScatter * (isDroplet ? 0.14f : (isCrown ? 0.11f : 0.09f)));

    // Crisp sun specular sparkle + silver Fresnel rim on Type 0 droplets
    if (isDroplet)
    {
        const float3 halfVec = normalize(toSun + viewDir);
        const float glint = pow(saturate(dot(hemiNormal, halfVec)), 96.0f) * saturate(toSun.y * 4.0f);
        const float rim = pow(saturate(r2), 1.6f) * 0.30f;
        color += sunBaseColor * (lightIntensity * glint * 0.55f) + skyIrrad * rim;
    }

    // 5. Unified volumetric fog
    color = EvaluateSplashFog(color, input.WorldPos, toSun, sunBaseColor, lightIntensity, sunScattering);

    return float4(max(color, float3(0.0f, 0.0f, 0.0f)), finalAlpha);
}
