// Stage 4 Step 3 (Q6-C): ReSTIR DI Initial RIS Candidate Sampling + Temporal Resampling.
// Samples initial light candidates from LightData (gLightBuffer at t6, space3),
// reprojects previous-frame reservoirs via motion vectors with depth/normal/age rejection,
// and combines with unbiased Talbot / Pairwise MIS.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "common.hlsli"
#include "light.hlsli"
#include "restirCommon.hlsli"

struct ReSTIRPrevCameraData
{
    float4x4 PrevInvViewProj;
    float4   PrevCameraPosAndPad;
};

ConstantBuffer<ReSTIRParams> gReSTIRParams : register(b0, space3);
ConstantBuffer<ReSTIRPrevCameraData> gReSTIRPrevCamera : register(b1, space3);

Texture2D<float>  gSceneDepth     : register(t0, space3);
Texture2D<float4> gSceneNormal    : register(t1, space3);
Texture2D<float4> gSceneAlbedo    : register(t2, space3);
Texture2D<float2> gMotionVectors  : register(t3, space3);
Texture2D<float>  gPrevSceneDepth : register(t4, space3);
Texture2D<float4> gPrevSceneNormal : register(t5, space3);
// t6, space3 is gLightBuffer declared in light.hlsli
StructuredBuffer<ReSTIRDIReservoir> gPrevDIReservoirs : register(t8, space3);

RWStructuredBuffer<ReSTIRDIReservoir> gOutDIReservoirs : register(u0, space3);

float3 EvaluateLightRadianceDI(Light light, float3 worldPos, float3 worldNormal, float3 albedo, float3 viewDir)
{
    const uint lightType = GetLightType(light.PackedFlags);
    if (lightType == LIGHT_TYPE_SKY || light.Intensity <= 0.0f)
        return float3(0.0f, 0.0f, 0.0f);

    float3 L = float3(0.0f, 1.0f, 0.0f);
    float attenuation = 1.0f;

    if (lightType == LIGHT_TYPE_DIRECTIONAL)
    {
        L = ReSTIRSafeNormalize(-light.Direction, float3(0.0f, 1.0f, 0.0f));
    }
    else
    {
        const float3 toLight = light.Position - worldPos;
        const float distSq = dot(toLight, toLight);
        if (distSq <= 1.0e-8f)
            return float3(0.0f, 0.0f, 0.0f);
        const float dist = sqrt(distSq);
        if (light.Range > 0.0f && dist >= light.Range)
            return float3(0.0f, 0.0f, 0.0f);
        L = toLight / dist;
        attenuation = CalcAttenuation(light, dist);
        if (lightType == LIGHT_TYPE_SPOT)
            attenuation *= CalcSpotFade(light, L);
    }

    const float ndotl = max(dot(worldNormal, L), 0.0f);
    if (ndotl <= 0.0f || attenuation <= 0.0f)
        return float3(0.0f, 0.0f, 0.0f);

    const float3 H = ReSTIRSafeNormalize(L + viewDir, worldNormal);
    const float ndoth = max(dot(worldNormal, H), 0.0f);
    const float3 diffuseBrdf = max(albedo, float3(0.0f, 0.0f, 0.0f)) / RESTIR_PI;
    const float3 specBrdf = float3(0.04f, 0.04f, 0.04f) * ((18.0f / (8.0f * RESTIR_PI)) * pow(ndoth, 16.0f));
    return (diffuseBrdf + specBrdf) * max(light.Color, float3(0.0f, 0.0f, 0.0f)) * (light.Intensity * attenuation * ndotl);
}

float EvaluateDITargetPdfGPU(uint lightIndex, uint lightCount, float3 worldPos, float3 worldNormal, float3 albedo, float3 viewDir)
{
    if (lightIndex >= lightCount)
        return 0.0f;
    const Light light = LoadLight(lightIndex);
    return ReSTIRLuminance(EvaluateLightRadianceDI(light, worldPos, worldNormal, albedo, viewDir));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint width = max(gReSTIRParams.Resolution.x, 1u);
    const uint height = max(gReSTIRParams.Resolution.y, 1u);
    if (dispatchId.x >= width || dispatchId.y >= height)
        return;

    const uint pixelIdx = dispatchId.y * width + dispatchId.x;
    if (gReSTIRParams.EnableDI == 0u)
    {
        gOutDIReservoirs[pixelIdx] = InitDIReservoir();
        return;
    }

    const int2 pixel = int2(dispatchId.xy);
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (ndcDepth <= 0.0f || ndcDepth >= 0.99999f)
    {
        gOutDIReservoirs[pixelIdx] = InitDIReservoir();
        return;
    }

    const float2 screenUV = (float2(pixel) + 0.5f) * gReSTIRParams.InvResolutionAndFar.xy;
    const float3 worldPos = ReSTIRReconstructWorldPosition(screenUV, ndcDepth, gReSTIRParams.InvViewProj);
    const float3 camPos = gReSTIRParams.CameraPosAndNear.xyz;
    const float3 viewVec = camPos - worldPos;
    const float linearDepth = length(viewVec);
    const float3 viewDir = ReSTIRSafeNormalize(viewVec, float3(0.0f, 0.0f, -1.0f));

    bool hasNormal = false;
    const float3 worldNormal = ReSTIRDecodeNormal(gSceneNormal.Load(int3(pixel, 0)), hasNormal);
    if (!hasNormal)
    {
        gOutDIReservoirs[pixelIdx] = InitDIReservoir();
        return;
    }

    const float3 albedo = gSceneAlbedo.Load(int3(pixel, 0)).rgb;

    const uint headerLightCount = gLightBuffer.Load(0u);
    const uint lightCount = (gReSTIRParams.LightCount > 0u) ? min(gReSTIRParams.LightCount, headerLightCount) : headerLightCount;
    if (lightCount == 0u)
    {
        gOutDIReservoirs[pixelIdx] = InitDIReservoir();
        return;
    }

    uint rng = ReSTIRInitRng(dispatchId.xy, gReSTIRParams.FrameIndex, 1u);

    // 1. Initial RIS Candidate Sampling from LightData
    ReSTIRDIReservoir initialRes = InitDIReservoir();
    const uint candidateCount = clamp(gReSTIRParams.InitialCandidateCount, 1u, RESTIR_MAX_INITIAL_CANDIDATES);
    const float invSourcePdf = float(lightCount);

    for (uint c = 0u; c < candidateCount; ++c)
    {
        const uint chosen = min(uint(ReSTIRNextRand(rng) * float(lightCount)), lightCount - 1u);
        const float pHat = EvaluateDITargetPdfGPU(chosen, lightCount, worldPos, worldNormal, albedo, viewDir);
        const float risWeight = pHat * invSourcePdf;
        const uint seed = ReSTIRPcgNext(rng);
        UpdateDIReservoir(initialRes, chosen, pHat, risWeight, seed, 1u, rng);
    }
    FinalizeDIReservoir(initialRes, false, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);

    // 2. Motion-Vector & Camera Temporal Reprojection + Disocclusion Rejection
    // BamEngine _MotionVectors stores (prevUV - currUV) for dynamic objects and NO_MOTION(100.0) for static pixels.
    // For static pixels, project worldPos with current/previous ViewProjection so camera motion and TAA jitter reproject cleanly.
    const float2 rawMotion = gMotionVectors.Load(int3(pixel, 0));
    const bool isStaticSentinel = (abs(rawMotion.x) >= 50.0f || abs(rawMotion.y) >= 50.0f);
    float2 motion = float2(0.0f, 0.0f);
    bool projectedOk = true;
    if (isStaticSentinel)
    {
        const float4 currClip = mul(commonData.ViewProjection, float4(worldPos, 1.0f));
        const float4 prevClip = mul(gReSTIRParams.PrevViewProj, float4(worldPos, 1.0f));
        if (currClip.w > 0.0f && prevClip.w > 0.0f)
            motion = (prevClip.xy / prevClip.w - currClip.xy / currClip.w) * float2(0.5f, -0.5f);
        else
            projectedOk = false;
    }
    else
    {
        motion = rawMotion;
    }

    const float motionLen = length(motion);
    const bool motionValid = projectedOk && ReSTIRIsFiniteFloat(motion.x) && ReSTIRIsFiniteFloat(motion.y) &&
        (gReSTIRParams.MotionRejectionThreshold <= 0.0f || motionLen <= gReSTIRParams.MotionRejectionThreshold);

    const float2 prevUV = screenUV + (motionValid ? motion : float2(0.0f, 0.0f));
    const bool inBounds = motionValid &&
        prevUV.x >= 0.0f && prevUV.x < 1.0f &&
        prevUV.y >= 0.0f && prevUV.y < 1.0f;

    if (!inBounds || gReSTIRParams.FrameIndex == 0u)
    {
        initialRes.Flags |= RESTIR_FLAG_DISOCCLUDED;
        initialRes.Age = 0u;
        gOutDIReservoirs[pixelIdx] = initialRes;
        return;
    }

    const int2 prevPixel = clamp(int2(floor(prevUV * float2(width, height))), int2(0, 0), int2(int(width) - 1, int(height) - 1));
    const float prevNdcDepth = gPrevSceneDepth.Load(int3(prevPixel, 0));
    bool hasPrevNormal = false;
    const float3 prevNormal = ReSTIRDecodeNormal(gPrevSceneNormal.Load(int3(prevPixel, 0)), hasPrevNormal);

    if (prevNdcDepth <= 0.0f || prevNdcDepth >= 0.99999f || !hasPrevNormal)
    {
        initialRes.Flags |= RESTIR_FLAG_DISOCCLUDED;
        initialRes.Age = 0u;
        gOutDIReservoirs[pixelIdx] = initialRes;
        return;
    }

    const float3 prevWorldPos = ReSTIRReconstructWorldPosition(prevUV, prevNdcDepth, gReSTIRPrevCamera.PrevInvViewProj);
    const float prevLinearDepth = length(camPos - prevWorldPos);

    if (!ReSTIRIsNeighborValid(
        linearDepth,
        prevLinearDepth,
        worldNormal,
        prevNormal,
        gReSTIRParams.DepthRejectionThreshold,
        gReSTIRParams.NormalRejectionCos))
    {
        initialRes.Flags |= RESTIR_FLAG_DISOCCLUDED;
        initialRes.Age = 0u;
        gOutDIReservoirs[pixelIdx] = initialRes;
        return;
    }

    const uint prevIdx = uint(prevPixel.y) * width + uint(prevPixel.x);
    ReSTIRDIReservoir prevRes = gPrevDIReservoirs[prevIdx];
    SanitizeDIReservoir(prevRes, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);

    if (prevRes.M == 0u || (gReSTIRParams.MaxReservoirAge > 0u && prevRes.Age >= gReSTIRParams.MaxReservoirAge))
    {
        initialRes.Flags |= RESTIR_FLAG_DISOCCLUDED;
        initialRes.Age = 0u;
        gOutDIReservoirs[pixelIdx] = initialRes;
        return;
    }

    // Clamp previous history M so historical weight never swamps current frame samples.
    prevRes.M = min(prevRes.M, gReSTIRParams.TemporalHistoryLimit);
    prevRes.Age += 1u;

    // 3. Unbiased Temporal Combination (Basic / Talbot MIS / Pairwise MIS)
    ReSTIRDIReservoir combined = InitDIReservoir();
    const float3 prevViewDir = ReSTIRSafeNormalize(camPos - prevWorldPos, viewDir);

    if (gReSTIRParams.BiasCorrectionMode == RESTIR_BIAS_MODE_BASIC)
    {
        const float p0 = initialRes.TargetPdf;
        if (UpdateDIReservoir(combined, initialRes.SelectedLightIndex, p0, p0 * initialRes.FinalWeight * float(initialRes.M), initialRes.SampleSeed, initialRes.M, rng))
            combined.Age = 0u;

        const float pPrevAtCurr = EvaluateDITargetPdfGPU(prevRes.SelectedLightIndex, lightCount, worldPos, worldNormal, albedo, viewDir);
        if (UpdateDIReservoir(combined, prevRes.SelectedLightIndex, pPrevAtCurr, pPrevAtCurr * prevRes.FinalWeight * float(prevRes.M), prevRes.SampleSeed, prevRes.M, rng))
            combined.Age = prevRes.Age;

        FinalizeDIReservoir(combined, false, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
    }
    else
    {
        // For 2 domains (current + temporal), Talbot MIS and Pairwise MIS are identical balance heuristic MIS.
        const float c0 = float(initialRes.M);
        const float c1 = float(prevRes.M);

        // Current candidate
        const float p0Curr = initialRes.TargetPdf;
        const float p0Prev = EvaluateDITargetPdfGPU(initialRes.SelectedLightIndex, lightCount, prevWorldPos, prevNormal, albedo, prevViewDir);
        const float denom0 = c0 * p0Curr + c1 * p0Prev;
        const float m0 = (denom0 > 0.0f) ? ((c0 * p0Curr) / denom0) : 0.0f;
        if (UpdateDIReservoir(combined, initialRes.SelectedLightIndex, p0Curr, m0 * p0Curr * initialRes.FinalWeight, initialRes.SampleSeed, initialRes.M, rng))
            combined.Age = 0u;

        // Previous candidate
        const float p1Curr = EvaluateDITargetPdfGPU(prevRes.SelectedLightIndex, lightCount, worldPos, worldNormal, albedo, viewDir);
        const float p1Prev = EvaluateDITargetPdfGPU(prevRes.SelectedLightIndex, lightCount, prevWorldPos, prevNormal, albedo, prevViewDir);
        const float denom1 = c0 * p1Curr + c1 * p1Prev;
        const float m1 = (denom1 > 0.0f) ? ((c1 * p1Prev) / denom1) : 0.0f;
        if (UpdateDIReservoir(combined, prevRes.SelectedLightIndex, p1Curr, m1 * p1Curr * prevRes.FinalWeight, prevRes.SampleSeed, prevRes.M, rng))
            combined.Age = prevRes.Age;

        FinalizeDIReservoir(combined, true, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
    }

    gOutDIReservoirs[pixelIdx] = combined;
}
