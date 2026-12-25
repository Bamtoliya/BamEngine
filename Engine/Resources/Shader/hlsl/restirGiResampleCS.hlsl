// Stage 4 Step 3 (Q6-C): ReSTIR GI Spatiotemporal Indirect Illumination Resampling.
// Generates initial 1-bounce GI samples via screen-space hemisphere marching into
// PrevSceneColor with seamless Probe GI (DDGI irradiance atlas) fallback, then performs
// temporal + spatial reservoir resampling with Jacobian correction & unbiased MIS.
// Uses pure Compute (no RT-only intrinsics) so DXIL, SPIR-V, and WebGPU WGSL all compile cleanly.

#include "common.hlsli"
#include "restirCommon.hlsli"

struct ReSTIRPrevCameraData
{
    float4x4 PrevInvViewProj;
    float4   PrevCameraPosAndPad;
};

ConstantBuffer<ReSTIRParams> gReSTIRParams : register(b0, space3);
ConstantBuffer<ReSTIRPrevCameraData> gReSTIRPrevCamera : register(b1, space3);

Texture2D<float>  gSceneDepth           : register(t0, space3);
Texture2D<float4> gSceneNormal          : register(t1, space3);
Texture2D<float4> gSceneAlbedo          : register(t2, space3);
Texture2D<float2> gMotionVectors        : register(t3, space3);
Texture2D<float>  gPrevSceneDepth       : register(t4, space3);
Texture2D<float4> gPrevSceneNormal      : register(t5, space3);
Texture2D<float4> gPrevSceneColor       : register(t12, space3);
Texture2D<float4> gProbeIrradianceAtlas : register(t13, space3);
StructuredBuffer<ReSTIRGIReservoir> gPrevGIReservoirs : register(t9, space3);

RWStructuredBuffer<ReSTIRGIReservoir> gOutGIReservoirs : register(u0, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutIndirectLighting : register(u2, space3);

// Builds an orthonormal basis around worldNormal (Duff et al. 2017)
void BuildOrthonormalBasis(float3 n, out float3 t, out float3 b)
{
    const float s = (n.z >= 0.0f) ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

float3 SampleCosineHemisphere(float3 normal, float2 u, out float outPdf)
{
    // Cap grazing cosine tail (z >= 0.20) so fallback weights never explode when reused by spatial neighbors.
    const float uClamped = saturate(u.x) * 0.96f;
    const float r = sqrt(uClamped);
    const float phi = RESTIR_TWO_PI * u.y;
    const float x = r * cos(phi);
    const float y = r * sin(phi);
    const float z = sqrt(max(0.04f, 1.0f - uClamped));

    float3 t, b;
    BuildOrthonormalBasis(normal, t, b);
    outPdf = max(z / RESTIR_PI, 0.05f);
    return normalize(t * x + b * y + normal * z);
}

float3 SoftClampGIRadiance(float3 rgb, float maxLum)
{
    const float lum = ReSTIRLuminance(rgb);
    if (lum <= maxLum || lum <= 1.0e-6f)
        return max(rgb, float3(0.0f, 0.0f, 0.0f));
    return max(rgb, float3(0.0f, 0.0f, 0.0f)) * (maxLum / lum);
}

// Samples fallback radiance from a single-probe octahedral texture (if enabled) or hemisphere sky gradient
float3 SampleProbeGIFallback(float3 worldNormal)
{
    const float probeBlend = saturate(gReSTIRParams.ProbeGridOriginAndBlend.w);
    if (probeBlend > 0.0f)
    {
        uint atlasW = 1u, atlasH = 1u;
        gProbeIrradianceAtlas.GetDimensions(atlasW, atlasH);
        if (atlasW > 1u && atlasH > 1u)
        {
            const float2 octUV = ReSTIREncodeOctahedral(worldNormal) * 0.5f + 0.5f;
            const int2 texel = clamp(
                int2(floor(octUV * float2(atlasW, atlasH))),
                int2(0, 0),
                int2(int(atlasW) - 1, int(atlasH) - 1));
            const float3 probeRad = SoftClampGIRadiance(gProbeIrradianceAtlas.Load(int3(texel, 0)).rgb, 8.0f);
            return probeRad * probeBlend;
        }
    }

    // Analytic ambient hemisphere bounce fallback when no Probe GI atlas is bound
    const float skyFactor = saturate(worldNormal.y * 0.5f + 0.5f);
    return lerp(float3(0.06f, 0.05f, 0.04f), float3(0.18f, 0.22f, 0.28f), skyFactor);
}

// Screen-space 1-bounce GI sample search into PrevSceneColor with Probe GI fallback
void GenerateInitialGISample(
    int2 pixel,
    uint2 resolution,
    float3 worldPos,
    float3 worldNormal,
    inout uint rng,
    out float3 outSamplePos,
    out float3 outSampleNormal,
    out float3 outSampleRadiance,
    out float outSamplePdf,
    out uint outFlags)
{
    const float2 u = ReSTIRNextRand2(rng);
    const float3 bounceDir = SampleCosineHemisphere(worldNormal, u, outSamplePdf);
    outFlags = RESTIR_FLAG_VALID;

    // 4-step screen-space radial search along jittered disk around pixel
    const float2 invRes = gReSTIRParams.InvResolutionAndFar.xy;
    const float bounceScale = max(gReSTIRParams.ProbeGridSpacingAndScale.w, 0.0f);
    const float baseAngle = ReSTIRNextRand(rng) * RESTIR_TWO_PI;
    const float2 dir2D = float2(cos(baseAngle), sin(baseAngle));

    bool hitFound = false;
    float3 hitPos = worldPos + bounceDir * 4.0f;
    float3 hitNormal = -bounceDir;
    float3 hitRadiance = float3(0.0f, 0.0f, 0.0f);

    [unroll]
    for (uint stepIdx = 1u; stepIdx <= 4u; ++stepIdx)
    {
        const float stepRadius = float(stepIdx * stepIdx) * 4.0f;
        const int2 tapPixel = pixel + int2(round(dir2D * stepRadius));
        if (tapPixel.x < 0 || tapPixel.x >= int(resolution.x) || tapPixel.y < 0 || tapPixel.y >= int(resolution.y))
            break;

        const float tapDepth = gSceneDepth.Load(int3(tapPixel, 0));
        if (tapDepth <= 0.0f || tapDepth >= 0.99999f)
            continue;

        bool tapValidN = false;
        const float3 tapNormal = ReSTIRDecodeNormal(gSceneNormal.Load(int3(tapPixel, 0)), tapValidN);
        if (!tapValidN)
            continue;

        const float2 tapUV = (float2(tapPixel) + 0.5f) * invRes;
        const float3 tapPos = ReSTIRReconstructWorldPosition(tapUV, tapDepth, gReSTIRParams.InvViewProj);
        const float3 delta = tapPos - worldPos;
        const float distSq = dot(delta, delta);
        if (distSq <= 1.0e-4f || distSq > 64.0f)
            continue;

        const float3 wi = delta * rsqrt(distSq);
        const float ndotwi = dot(worldNormal, wi);
        if (ndotwi <= 0.12f || dot(tapNormal, -wi) <= 0.05f)
            continue;

        int2 colorTapPixel = tapPixel;
        if (gReSTIRParams.FrameIndex > 0u)
        {
            const float4 tapPrevClip = mul(gReSTIRParams.PrevViewProj, float4(tapPos, 1.0f));
            if (tapPrevClip.w > 0.0f)
            {
                const float2 tapPrevUV = tapPrevClip.xy / tapPrevClip.w * float2(0.5f, -0.5f) + 0.5f;
                if (all(tapPrevUV >= 0.0f) && all(tapPrevUV < 1.0f))
                    colorTapPixel = clamp(int2(floor(tapPrevUV * float2(resolution))), int2(0, 0), int2(int(resolution.x) - 1, int(resolution.y) - 1));
            }
        }

        const float3 tapColor = SoftClampGIRadiance(gPrevSceneColor.Load(int3(colorTapPixel, 0)).rgb, 8.0f);
        if (ReSTIRLuminance(tapColor) > 1.0e-4f)
        {
            hitFound = true;
            hitPos = tapPos;
            hitNormal = tapNormal;
            hitRadiance = SoftClampGIRadiance(tapColor * bounceScale, 8.0f);
            // Match sample PDF to the actual screen-space hit direction rather than the unused cosine-hemisphere fallback direction.
            outSamplePdf = max(ndotwi, 0.15f) / RESTIR_PI;
            break;
        }
    }

    if (!hitFound)
    {
        hitPos = worldPos + bounceDir * 8.0f;
        hitNormal = -bounceDir;
        hitRadiance = SampleProbeGIFallback(bounceDir) * bounceScale;
        outFlags |= RESTIR_FLAG_PROBE_FALLBACK;
    }

    outSamplePos = hitPos;
    outSampleNormal = hitNormal;
    outSampleRadiance = hitRadiance;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint width = max(gReSTIRParams.Resolution.x, 1u);
    const uint height = max(gReSTIRParams.Resolution.y, 1u);
    if (dispatchId.x >= width || dispatchId.y >= height)
        return;

    const uint pixelIdx = dispatchId.y * width + dispatchId.x;
    if (gReSTIRParams.EnableGI == 0u)
    {
        gOutGIReservoirs[pixelIdx] = InitGIReservoir();
        gOutIndirectLighting[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    const int2 pixel = int2(dispatchId.xy);
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (ndcDepth <= 0.0f || ndcDepth >= 0.99999f)
    {
        gOutGIReservoirs[pixelIdx] = InitGIReservoir();
        gOutIndirectLighting[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    const float2 screenUV = (float2(pixel) + 0.5f) * gReSTIRParams.InvResolutionAndFar.xy;
    const float3 worldPos = ReSTIRReconstructWorldPosition(screenUV, ndcDepth, gReSTIRParams.InvViewProj);
    const float3 camPos = gReSTIRParams.CameraPosAndNear.xyz;
    const float linearDepth = length(camPos - worldPos);

    bool hasNormal = false;
    const float3 worldNormal = ReSTIRDecodeNormal(gSceneNormal.Load(int3(pixel, 0)), hasNormal);
    if (!hasNormal)
    {
        gOutGIReservoirs[pixelIdx] = InitGIReservoir();
        gOutIndirectLighting[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    const float3 albedo = gSceneAlbedo.Load(int3(pixel, 0)).rgb;
    uint rng = ReSTIRInitRng(dispatchId.xy, gReSTIRParams.FrameIndex, 5u);

    // 1. Generate Initial 1-Bounce GI Reservoir
    float3 initPos, initNormal, initRadiance;
    float initPdf = 1.0f;
    uint initFlags = RESTIR_FLAG_VALID;
    GenerateInitialGISample(pixel, uint2(width, height), worldPos, worldNormal, rng, initPos, initNormal, initRadiance, initPdf, initFlags);

    ReSTIRGIReservoir currentRes = InitGIReservoir();
    const float initTargetPdf = EvaluateGITargetPdf(initPos, initRadiance, worldPos, worldNormal, albedo);
    const float initWeight = (initPdf > 0.0f) ? (initTargetPdf / initPdf) : 0.0f;
    const uint initSeed = ReSTIRPcgNext(rng);
    UpdateGIReservoir(currentRes, initPos, initNormal, initRadiance, initTargetPdf, initWeight, initSeed, 1u, rng);
    currentRes.Flags |= initFlags;
    FinalizeGIReservoir(currentRes, false, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);

    // 2. Temporal Reuse via Motion Vectors & Camera Reprojection + Disocclusion Rejection + Jacobian MIS
    // BamEngine _MotionVectors stores (prevUV - currUV) for dynamic objects and NO_MOTION(100.0) for static pixels.
    ReSTIRGIReservoir temporalRes = currentRes;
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

    const bool motionValid = projectedOk && ReSTIRIsFiniteFloat(motion.x) && ReSTIRIsFiniteFloat(motion.y) &&
        (gReSTIRParams.MotionRejectionThreshold <= 0.0f || length(motion) <= gReSTIRParams.MotionRejectionThreshold);
    const float2 prevUV = screenUV + (motionValid ? motion : float2(0.0f, 0.0f));
    int2 spatialCenterPixel = pixel;

    if (motionValid && gReSTIRParams.FrameIndex > 0u &&
        prevUV.x >= 0.0f && prevUV.x < 1.0f && prevUV.y >= 0.0f && prevUV.y < 1.0f)
    {
        const int2 prevPixel = clamp(int2(floor(prevUV * float2(width, height))), int2(0, 0), int2(int(width) - 1, int(height) - 1));
        spatialCenterPixel = prevPixel;
        const float prevDepth = gPrevSceneDepth.Load(int3(prevPixel, 0));
        bool hasPrevNormal = false;
        const float3 prevNormal = ReSTIRDecodeNormal(gPrevSceneNormal.Load(int3(prevPixel, 0)), hasPrevNormal);

        if (prevDepth > 0.0f && prevDepth < 0.99999f && hasPrevNormal)
        {
            const float3 prevWorldPos = ReSTIRReconstructWorldPosition(prevUV, prevDepth, gReSTIRPrevCamera.PrevInvViewProj);
            const float prevLinearDepth = length(camPos - prevWorldPos);

            if (ReSTIRIsNeighborValid(
                linearDepth, prevLinearDepth, worldNormal, prevNormal,
                gReSTIRParams.DepthRejectionThreshold, gReSTIRParams.NormalRejectionCos))
            {
                const uint prevIdx = uint(prevPixel.y) * width + uint(prevPixel.x);
                ReSTIRGIReservoir prevRes = gPrevGIReservoirs[prevIdx];
                SanitizeGIReservoir(prevRes, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);

                if (prevRes.M > 0u && (gReSTIRParams.MaxReservoirAge == 0u || prevRes.Age < gReSTIRParams.MaxReservoirAge))
                {
                    prevRes.M = min(prevRes.M, gReSTIRParams.TemporalHistoryLimit);
                    prevRes.Age += 1u;

                    const float c0 = float(currentRes.M);
                    const float c1 = float(prevRes.M);

                    ReSTIRGIReservoir merged = InitGIReservoir();
                    // Current GI sample
                    const float p0Curr = currentRes.TargetPdf;
                    const float jac0ToPrev = ComputeReSTIRGIJacobian(prevWorldPos, worldPos, currentRes.SamplePosition, currentRes.SampleNormal);
                    const float p0Prev = EvaluateGITargetPdf(currentRes.SamplePosition, currentRes.SampleRadiance, prevWorldPos, prevNormal, albedo) * jac0ToPrev;
                    const float d0 = c0 * p0Curr + c1 * p0Prev;
                    const float m0 = (d0 > 0.0f) ? ((c0 * p0Curr) / d0) : 0.0f;
                    if (UpdateGIReservoir(merged, currentRes.SamplePosition, currentRes.SampleNormal, currentRes.SampleRadiance, p0Curr, m0 * p0Curr * currentRes.FinalWeight, currentRes.SampleSeed, currentRes.M, rng))
                        merged.Age = 0u;

                    // Previous GI sample with Jacobian shift
                    const float p1Curr = EvaluateGITargetPdf(prevRes.SamplePosition, prevRes.SampleRadiance, worldPos, worldNormal, albedo);
                    const float jacPrevToCurr = ComputeReSTIRGIJacobian(worldPos, prevWorldPos, prevRes.SamplePosition, prevRes.SampleNormal);
                    const float p1Shifted = p1Curr * jacPrevToCurr;
                    const float p1Prev = EvaluateGITargetPdf(prevRes.SamplePosition, prevRes.SampleRadiance, prevWorldPos, prevNormal, albedo);
                    const float d1 = c0 * p1Shifted + c1 * p1Prev;
                    const float m1 = (d1 > 0.0f) ? ((c1 * p1Prev) / d1) : 0.0f;
                    if (UpdateGIReservoir(merged, prevRes.SamplePosition, prevRes.SampleNormal, prevRes.SampleRadiance, p1Curr, m1 * p1Shifted * prevRes.FinalWeight, prevRes.SampleSeed, prevRes.M, rng))
                        merged.Age = prevRes.Age;

                    FinalizeGIReservoir(merged, true, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
                    temporalRes = merged;
                }
            }
        }
    }

    // 3. Spatial GI Resampling against previous-frame spatial neighbors (single-pass spatiotemporal GI)
    ReSTIRGIReservoir finalRes = temporalRes;
    const uint spatialCount = min(gReSTIRParams.SpatialNeighborCount, RESTIR_MAX_SPATIAL_NEIGHBORS);
    if (spatialCount > 0u && gReSTIRParams.FrameIndex > 0u)
    {
        const float radius = clamp(gReSTIRParams.SpatialRadius, 1.0f, 64.0f);
        ReSTIRGIReservoir spatialCombined = InitGIReservoir();
        const float invK = rcp(float(spatialCount));
        const float c0Norm = float(temporalRes.M) * invK;
        float m0Accum = 0.0f;
        uint acceptedNeighbors = 0u;

        for (uint n = 0u; n < spatialCount; ++n)
        {
            const float angle = (float(n) + ReSTIRNextRand(rng)) * (RESTIR_TWO_PI / float(spatialCount));
            const float dist = sqrt(ReSTIRNextRand(rng)) * radius;
            const int2 nbrPixel = spatialCenterPixel + int2(int(round(cos(angle) * dist)), int(round(sin(angle) * dist)));
            if (nbrPixel.x < 0 || nbrPixel.x >= int(width) || nbrPixel.y < 0 || nbrPixel.y >= int(height) ||
                (nbrPixel.x == spatialCenterPixel.x && nbrPixel.y == spatialCenterPixel.y))
            {
                continue;
            }

            const float nbrDepth = gPrevSceneDepth.Load(int3(nbrPixel, 0));
            if (nbrDepth <= 0.0f || nbrDepth >= 0.99999f)
                continue;

            bool hasNbrNormal = false;
            const float3 nbrNormal = ReSTIRDecodeNormal(gPrevSceneNormal.Load(int3(nbrPixel, 0)), hasNbrNormal);
            if (!hasNbrNormal)
                continue;

            const float2 nbrUV = (float2(nbrPixel) + 0.5f) * gReSTIRParams.InvResolutionAndFar.xy;
            const float3 nbrPos = ReSTIRReconstructWorldPosition(nbrUV, nbrDepth, gReSTIRPrevCamera.PrevInvViewProj);
            const float nbrLinearDepth = length(camPos - nbrPos);
            if (!ReSTIRIsNeighborValid(
                linearDepth, nbrLinearDepth, worldNormal, nbrNormal,
                gReSTIRParams.DepthRejectionThreshold, gReSTIRParams.NormalRejectionCos))
            {
                continue;
            }

            const uint nbrIdx = uint(nbrPixel.y) * width + uint(nbrPixel.x);
            ReSTIRGIReservoir nbrRes = gPrevGIReservoirs[nbrIdx];
            SanitizeGIReservoir(nbrRes, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
            if (nbrRes.M == 0u || nbrRes.FinalWeight <= 0.0f)
                continue;

            const float ck = float(nbrRes.M);
            const float pHatQk = EvaluateGITargetPdf(nbrRes.SamplePosition, nbrRes.SampleRadiance, worldPos, worldNormal, albedo);
            const float jacKToQ = ComputeReSTIRGIJacobian(worldPos, nbrPos, nbrRes.SamplePosition, nbrRes.SampleNormal);
            const float shiftedQ = pHatQk * jacKToQ;
            const float pHatKk = EvaluateGITargetPdf(nbrRes.SamplePosition, nbrRes.SampleRadiance, nbrPos, nbrNormal, albedo);

            const float mk = ComputePairwiseNeighborMIS(ck, pHatKk, c0Norm, shiftedQ, invK);
            if (UpdateGIReservoir(spatialCombined, nbrRes.SamplePosition, nbrRes.SampleNormal, nbrRes.SampleRadiance, pHatQk, mk * shiftedQ * nbrRes.FinalWeight, nbrRes.SampleSeed, nbrRes.M, rng))
                spatialCombined.Age = nbrRes.Age;

            const float jac0ToK = ComputeReSTIRGIJacobian(nbrPos, worldPos, temporalRes.SamplePosition, temporalRes.SampleNormal);
            const float pHatK0 = EvaluateGITargetPdf(temporalRes.SamplePosition, temporalRes.SampleRadiance, nbrPos, nbrNormal, albedo) * jac0ToK;
            m0Accum += ComputePairwiseCanonicalMIS(ck, pHatK0, c0Norm, temporalRes.TargetPdf, invK);
            acceptedNeighbors += 1u;
        }

        if (acceptedNeighbors > 0u)
        {
            // Scale canonical MIS weight to cover any rejected slots cleanly
            const float rejectedShare = float(spatialCount - acceptedNeighbors) * invK;
            const float m0Final = m0Accum + rejectedShare;
            if (UpdateGIReservoir(spatialCombined, temporalRes.SamplePosition, temporalRes.SampleNormal, temporalRes.SampleRadiance, temporalRes.TargetPdf, m0Final * temporalRes.TargetPdf * temporalRes.FinalWeight, temporalRes.SampleSeed, temporalRes.M, rng))
                spatialCombined.Age = temporalRes.Age;

            FinalizeGIReservoir(spatialCombined, true, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
            finalRes = spatialCombined;
        }
    }

    gOutGIReservoirs[pixelIdx] = finalRes;

    // Final Indirect Lighting evaluation
    float3 indirectLighting = float3(0.0f, 0.0f, 0.0f);
    if (finalRes.TargetPdf > 0.0f && finalRes.FinalWeight > 0.0f)
    {
        const float3 toSample = finalRes.SamplePosition - worldPos;
        const float distSq = dot(toSample, toSample);
        if (distSq > 1.0e-6f)
        {
            const float3 wi = toSample * rsqrt(distSq);
            const float ndotwi = max(dot(worldNormal, wi), 0.0f);
            const float giIntensity = max(gReSTIRParams.InvResolutionAndFar.w, 0.0f);
            indirectLighting = (max(albedo, float3(0.0f, 0.0f, 0.0f)) / RESTIR_PI) * finalRes.SampleRadiance * (ndotwi * finalRes.FinalWeight * giIntensity);
            if (!ReSTIRIsFiniteFloat3(indirectLighting))
                indirectLighting = float3(0.0f, 0.0f, 0.0f);
            else
                indirectLighting = SoftClampGIRadiance(indirectLighting, 6.0f);
        }
    }

    gOutIndirectLighting[dispatchId.xy] = float4(max(indirectLighting, float3(0.0f, 0.0f, 0.0f)), 1.0f);
}
