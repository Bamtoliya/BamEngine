// Unified Water & Liquid Pipeline (U1~U3) shared optical, multi-channel foam,
// refraction, animated caustics, and wave-crest SSS functions.
// Compatible with Slang across DXIL (_DX12_), SPIR-V (__spirv__), and WebGPU (_WEBGPU_).
#ifndef BAM_UNIFIED_WATER_HLSLI
#define BAM_UNIFIED_WATER_HLSLI

static const float UNIFIED_WATER_PI = 3.14159265359f;
static const float UNIFIED_WATER_DEFAULT_F0 = 0.02f;

// Matches Engine::UnifiedWaterParams (64 bytes, 16-byte aligned).
struct UnifiedWaterParams
{
    float3 Absorption;
    float Backscattering;

    float3 ScatterTint;
    float RefractionStrength;

    float ShoreFoamWidth;
    float CrestFoamThreshold;
    float FoamStrength;
    float CausticStrength;

    float CausticChromaticAberration;
    float CrestSssStrength;
    float FoamAdvectionDecay;
    float WaterF0;
};

// Multi-channel Beer-Lambert transmittance: T(d) = exp(-(absorption + backscattering) * d).
float3 EvaluateUnifiedBeerLambert(float3 absorption, float backscattering, float pathLength)
{
    const float3 extinction = max(absorption, 0.0f.xxx) + max(backscattering, 0.0f);
    return exp(-extinction * max(pathLength, 0.0f));
}

// Schlick Fresnel for air-water interface (F0 ~= 0.02 for IOR 1.333).
float EvaluateUnifiedFresnel(float nDotV, float f0)
{
    const float x = 1.0f - saturate(nDotV);
    const float x2 = x * x;
    return f0 + (1.0f - f0) * (x2 * x2 * x);
}

// Wave-crest subsurface scattering (U1): backlit thin wave crests transmit emerald/cyan light.
float3 EvaluateUnifiedCrestSSS(
    float elevation,
    float3 normal,
    float3 viewDir,
    float3 sunDir,
    float3 sunColor,
    float sunIntensity,
    float3 scatterTint,
    float crestSssStrength)
{
    if (crestSssStrength <= 0.0f || sunIntensity <= 0.0f || sunDir.y <= -0.05f)
        return 0.0f.xxx;

    const float3 distortedLight = normalize(sunDir + normal * 0.45f);
    const float backLight = pow(saturate(dot(viewDir, -distortedLight)), 4.0f);
    const float grazing = pow(1.0f - saturate(dot(normal, viewDir)), 2.0f);
    const float crestHeight = saturate(elevation * 0.85f + 0.15f);
    const float slopeMask = saturate(1.0f - normal.y) * 1.6f;
    const float sunLift = smoothstep(-0.05f, 0.25f, sunDir.y);

    const float3 emeraldTint = float3(0.08f, 0.62f, 0.54f) * max(scatterTint, 0.0f.xxx);
    const float scatter = (backLight * 0.78f + grazing * 0.22f) * saturate(crestHeight + slopeMask * 0.5f) * crestSssStrength * sunLift;
    return emeraldTint * sunColor * (sunIntensity * scatter * 0.35f);
}

// Multi-channel foam decomposition (U1):
// returns float4(crestMask, shoreMask, wakeSplashMask, combinedCoverage)
float4 EvaluateUnifiedFoamChannels(
    float jacobian,
    float verticalDepth,
    float historyCrestFold,
    float wakeFoam,
    float splashFoam,
    float crestFoamThreshold,
    float shoreFoamWidth,
    float foamStrength)
{
    const float threshold = clamp(crestFoamThreshold, 0.05f, 0.99f);
    const float fold = max(1.0f - jacobian, max(historyCrestFold, 0.0f));
    const float crestMask = saturate((fold - (1.0f - threshold)) / max(threshold, 0.05f));
    const float shoreMask = 1.0f - smoothstep(0.0f, max(shoreFoamWidth, 0.02f), max(verticalDepth, 0.0f));
    const float wakeSplashMask = saturate(max(wakeFoam, splashFoam));
    const float combined = saturate((crestMask + shoreMask + wakeSplashMask) * max(foamStrength, 0.0f));
    return float4(crestMask, shoreMask, wakeSplashMask, combined);
}

// 3-stage wet foam shading enhancement (U1-4): stabilized world-space micro-normal wet bubble specular glint.
float3 EvaluateUnifiedWetFoamSpecular(
    float3 surfaceNormal,
    float2 foamGrad,
    float3 viewDir,
    float3 sunDir,
    float3 sunColor,
    float sunIntensity,
    float foamThickness)
{
    if (sunIntensity <= 0.0f || sunDir.y <= 0.0f)
        return 0.0f.xxx;

    const float2 clampedGrad = clamp(foamGrad, -1.25f.xx, 1.25f.xx);
    const float3 foamNormal = normalize(surfaceNormal + float3(-clampedGrad.x, 0.0f, -clampedGrad.y) * (0.38f * saturate(foamThickness)));
    const float3 H = normalize(viewDir + sunDir);
    const float nDotH = saturate(dot(foamNormal, H));
    const float nDotL = saturate(dot(foamNormal, sunDir));
    // Wet bubble sheen peaks on thin-to-medium foam transitions and softens on thick cream.
    const float wetness = lerp(0.46f, 0.16f, saturate(foamThickness));
    const float specPower = lerp(64.0f, 22.0f, saturate(foamThickness));
    const float spec = pow(nDotH, specPower) * wetness * nDotL;
    return sunColor * (sunIntensity * spec * 0.22f);
}

float EvaluateUnifiedFoamCreviceAO(float foamHeight, float foamThickness)
{
    return lerp(1.0f, lerp(0.84f, 1.06f, saturate(foamHeight)), saturate(foamThickness * 1.20f));
}

// Procedural hash/value noise local to unifiedWater.hlsli (standalone for compute & pixel shaders).
float UnifiedWaterHash21(float2 p)
{
    p = frac(p * float2(127.1f, 311.7f));
    p += dot(p, p + 34.5f);
    return frac(p.x * p.y);
}

float UnifiedWaterNoise2D(float2 p)
{
    const float2 i = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0f - 2.0f * f);
    const float a = UnifiedWaterHash21(i);
    const float b = UnifiedWaterHash21(i + float2(1.0f, 0.0f));
    const float c = UnifiedWaterHash21(i + float2(0.0f, 1.0f));
    const float d = UnifiedWaterHash21(i + float2(1.0f, 1.0f));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// 2D divergence-free Curl Noise for swirling vortex foam advection (U1).
float2 EvaluateUnifiedCurlNoise(float2 worldXZ, float time)
{
    const float eps = 0.15f;
    const float2 p = worldXZ * 0.22f + float2(0.07f, -0.05f) * time;
    const float nY1 = UnifiedWaterNoise2D(p + float2(0.0f, eps));
    const float nY0 = UnifiedWaterNoise2D(p - float2(0.0f, eps));
    const float nX1 = UnifiedWaterNoise2D(p + float2(eps, 0.0f));
    const float nX0 = UnifiedWaterNoise2D(p - float2(eps, 0.0f));
    const float dNdy = (nY1 - nY0) / (2.0f * eps);
    const float dNdx = (nX1 - nX0) / (2.0f * eps);
    return float2(dNdy, -dNdx);
}

// Chromatically-dispersed animated caustics (U1): projects refracted sunlight and evaluates
// dual counter-drifting interference ridges with subtle RGB dispersion.
float UnifiedCausticLayer(float2 uv, float time)
{
    const float2 p0 = uv * 1.45f + float2(0.32f, -0.21f) * time;
    const float2 p1 = float2(uv.x * 0.8f - uv.y * 0.6f, uv.x * 0.6f + uv.y * 0.8f) * 1.92f + float2(-0.27f, 0.35f) * time;
    const float w0 = abs(sin(p0.x + 0.65f * sin(p0.y * 1.15f + 0.4f * time)));
    const float w1 = abs(sin(p1.y + 0.65f * sin(p1.x * 1.10f - 0.35f * time)));
    const float ridge = 1.0f - saturate(min(w0, w1));
    return ridge * ridge * ridge;
}

float3 EvaluateUnifiedAnimatedCaustics(
    float3 bottomWorldPos,
    float bottomDepth,
    float time,
    float3 sunDir,
    float causticStrength,
    float chromaticAberration)
{
    if (causticStrength <= 0.0f || sunDir.y <= 0.0f || bottomDepth <= 0.0f)
        return 1.0f.xxx;

    const float sunFade = smoothstep(0.0f, 0.22f, sunDir.y);
    const float depthRamp = smoothstep(0.02f, 0.35f, bottomDepth) * (1.0f - smoothstep(6.0f, 18.0f, bottomDepth));
    const float weight = causticStrength * sunFade * depthRamp;
    if (weight <= 1.0e-4f)
        return 1.0f.xxx;

    const float3 refracted = refract(-sunDir, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
    const float2 projected = bottomWorldPos.xz - refracted.xz * (min(bottomDepth, 16.0f) / max(-refracted.y, 0.45f));
    const float disp = clamp(chromaticAberration, 0.0f, 0.08f) * (1.0f + min(bottomDepth, 6.0f) * 0.15f);

    const float cR = UnifiedCausticLayer(projected + float2(disp, -disp * 0.5f), time);
    const float cG = UnifiedCausticLayer(projected, time);
    const float cB = UnifiedCausticLayer(projected - float2(disp, -disp * 0.5f), time);
    const float3 pattern = float3(cR, cG, cB);
    return max(1.0f.xxx + weight * (pattern * 1.45f - 0.32f), 0.25f.xxx);
}

// Combines FFT ocean displacement/normal (U2) with 2D SWE shallow water delta/normal (U3).
float3 BlendUnifiedWaterNormal(float3 baseNormal, float2 extraSlopeXZ)
{
    const float2 baseSlope = -baseNormal.xz / max(baseNormal.y, 0.05f);
    const float2 totalSlope = baseSlope + extraSlopeXZ;
    return normalize(float3(-totalSlope.x, 1.0f, -totalSlope.y));
}

#endif
