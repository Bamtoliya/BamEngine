// Stage 4 Step 3 (Q6-C): ReSTIR DI Spatial Neighbor Resampling + Final DI Shading.
// Gathers spatially proximate reservoirs within SpatialRadius with depth/normal rejection,
// applies unbiased Talbot or Pairwise MIS weights, writes final spatial reservoirs,
// and outputs direct lighting radiance to gOutDirectLighting.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "light.hlsli"
#include "restirCommon.hlsli"

ConstantBuffer<ReSTIRParams> gReSTIRParams : register(b0, space3);

Texture2D<float>  gSceneDepth  : register(t0, space3);
Texture2D<float4> gSceneNormal : register(t1, space3);
Texture2D<float4> gSceneAlbedo : register(t2, space3);
// t6, space3 is gLightBuffer declared in light.hlsli
StructuredBuffer<ReSTIRDIReservoir> gTemporalDIReservoirs : register(t7, space3);

RWStructuredBuffer<ReSTIRDIReservoir> gOutSpatialDIReservoirs : register(u0, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutDirectLighting : register(u2, space3);

struct SpatialNeighborSample
{
    ReSTIRDIReservoir Reservoir;
    float3 WorldPos;
    float3 WorldNormal;
    float3 Albedo;
    float3 ViewDir;
};

float3 EvaluateLightRadianceDISpatial(Light light, float3 worldPos, float3 worldNormal, float3 albedo, float3 viewDir)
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

float EvaluateDITargetPdfSpatial(uint lightIndex, uint lightCount, float3 worldPos, float3 worldNormal, float3 albedo, float3 viewDir)
{
    if (lightIndex >= lightCount)
        return 0.0f;
    return ReSTIRLuminance(EvaluateLightRadianceDISpatial(LoadLight(lightIndex), worldPos, worldNormal, albedo, viewDir));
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
        gOutSpatialDIReservoirs[pixelIdx] = InitDIReservoir();
        gOutDirectLighting[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    const int2 pixel = int2(dispatchId.xy);
    const float ndcDepth = gSceneDepth.Load(int3(pixel, 0));
    if (ndcDepth <= 0.0f || ndcDepth >= 0.99999f)
    {
        gOutSpatialDIReservoirs[pixelIdx] = InitDIReservoir();
        gOutDirectLighting[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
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
        gOutSpatialDIReservoirs[pixelIdx] = InitDIReservoir();
        gOutDirectLighting[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    const float3 albedo = gSceneAlbedo.Load(int3(pixel, 0)).rgb;
    const uint headerLightCount = gLightBuffer.Load(0u);
    const uint lightCount = (gReSTIRParams.LightCount > 0u) ? min(gReSTIRParams.LightCount, headerLightCount) : headerLightCount;

    ReSTIRDIReservoir canonical = gTemporalDIReservoirs[pixelIdx];
    SanitizeDIReservoir(canonical, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);

    if (lightCount == 0u)
    {
        gOutSpatialDIReservoirs[pixelIdx] = InitDIReservoir();
        gOutDirectLighting[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    uint rng = ReSTIRInitRng(dispatchId.xy, gReSTIRParams.FrameIndex, 3u);
    const uint maxNeighbors = min(gReSTIRParams.SpatialNeighborCount, RESTIR_MAX_SPATIAL_NEIGHBORS);
    const float radius = clamp(gReSTIRParams.SpatialRadius, 1.0f, 64.0f);

    // Gather canonical + valid spatial neighbors into fixed local array (index 0 = canonical)
    SpatialNeighborSample samples[RESTIR_MAX_SPATIAL_NEIGHBORS + 1u];
    samples[0].Reservoir = canonical;
    samples[0].WorldPos = worldPos;
    samples[0].WorldNormal = worldNormal;
    samples[0].Albedo = albedo;
    samples[0].ViewDir = viewDir;
    uint sampleCount = 1u;

    for (uint n = 0u; n < maxNeighbors; ++n)
    {
        const float angle = (float(n) + ReSTIRNextRand(rng)) * (RESTIR_TWO_PI / float(max(maxNeighbors, 1u)));
        const float dist = sqrt(ReSTIRNextRand(rng)) * radius;
        const int2 offset = int2(int(round(cos(angle) * dist)), int(round(sin(angle) * dist)));
        const int2 nbrPixel = pixel + offset;

        if (nbrPixel.x < 0 || nbrPixel.x >= int(width) || nbrPixel.y < 0 || nbrPixel.y >= int(height) ||
            (nbrPixel.x == pixel.x && nbrPixel.y == pixel.y))
        {
            continue;
        }

        const float nbrDepth = gSceneDepth.Load(int3(nbrPixel, 0));
        if (nbrDepth <= 0.0f || nbrDepth >= 0.99999f)
            continue;

        bool hasNbrNormal = false;
        const float3 nbrNormal = ReSTIRDecodeNormal(gSceneNormal.Load(int3(nbrPixel, 0)), hasNbrNormal);
        if (!hasNbrNormal)
            continue;

        const float2 nbrUV = (float2(nbrPixel) + 0.5f) * gReSTIRParams.InvResolutionAndFar.xy;
        const float3 nbrPos = ReSTIRReconstructWorldPosition(nbrUV, nbrDepth, gReSTIRParams.InvViewProj);
        const float nbrLinearDepth = length(camPos - nbrPos);

        if (!ReSTIRIsNeighborValid(
            linearDepth,
            nbrLinearDepth,
            worldNormal,
            nbrNormal,
            gReSTIRParams.DepthRejectionThreshold,
            gReSTIRParams.NormalRejectionCos))
        {
            continue;
        }

        const uint nbrIdx = uint(nbrPixel.y) * width + uint(nbrPixel.x);
        ReSTIRDIReservoir nbrRes = gTemporalDIReservoirs[nbrIdx];
        SanitizeDIReservoir(nbrRes, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
        if (nbrRes.M == 0u)
            continue;

        samples[sampleCount].Reservoir = nbrRes;
        samples[sampleCount].WorldPos = nbrPos;
        samples[sampleCount].WorldNormal = nbrNormal;
        samples[sampleCount].Albedo = gSceneAlbedo.Load(int3(nbrPixel, 0)).rgb;
        samples[sampleCount].ViewDir = ReSTIRSafeNormalize(camPos - nbrPos, viewDir);
        sampleCount += 1u;
    }

    ReSTIRDIReservoir combined = InitDIReservoir();
    const uint validNeighbors = (sampleCount > 1u) ? (sampleCount - 1u) : 0u;

    if (validNeighbors == 0u)
    {
        combined = canonical;
    }
    else if (gReSTIRParams.BiasCorrectionMode == RESTIR_BIAS_MODE_BASIC)
    {
        for (uint i = 0u; i < sampleCount; ++i)
        {
            const ReSTIRDIReservoir r = samples[i].Reservoir;
            const float pHatQ = EvaluateDITargetPdfSpatial(r.SelectedLightIndex, lightCount, worldPos, worldNormal, albedo, viewDir);
            if (UpdateDIReservoir(combined, r.SelectedLightIndex, pHatQ, pHatQ * r.FinalWeight * float(r.M), r.SampleSeed, r.M, rng))
                combined.Age = r.Age;
        }
        FinalizeDIReservoir(combined, false, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
    }
    else if (gReSTIRParams.BiasCorrectionMode == RESTIR_BIAS_MODE_TALBOT)
    {
        for (uint i = 0u; i < sampleCount; ++i)
        {
            const ReSTIRDIReservoir r = samples[i].Reservoir;
            if (r.SelectedLightIndex >= lightCount || r.FinalWeight <= 0.0f)
            {
                combined.M += r.M;
                continue;
            }
            const float pHatQ = EvaluateDITargetPdfSpatial(r.SelectedLightIndex, lightCount, worldPos, worldNormal, albedo, viewDir);
            if (pHatQ <= 0.0f)
            {
                combined.M += r.M;
                continue;
            }
            const float pHatSelf = EvaluateDITargetPdfSpatial(
                r.SelectedLightIndex, lightCount,
                samples[i].WorldPos, samples[i].WorldNormal, samples[i].Albedo, samples[i].ViewDir);

            float misDenom = 0.0f;
            for (uint j = 0u; j < sampleCount; ++j)
            {
                const float pHatJ = EvaluateDITargetPdfSpatial(
                    r.SelectedLightIndex, lightCount,
                    samples[j].WorldPos, samples[j].WorldNormal, samples[j].Albedo, samples[j].ViewDir);
                misDenom += float(samples[j].Reservoir.M) * pHatJ;
            }
            const float misW = (misDenom > 0.0f) ? ((float(r.M) * pHatSelf) / misDenom) : 0.0f;
            if (UpdateDIReservoir(combined, r.SelectedLightIndex, pHatQ, misW * pHatQ * r.FinalWeight, r.SampleSeed, r.M, rng))
                combined.Age = r.Age;
        }
        FinalizeDIReservoir(combined, true, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
    }
    else
    {
        // O(K) Pairwise MIS (Bitterli 2022)
        const float invK = rcp(float(validNeighbors));
        const float c0Norm = float(canonical.M) * invK;
        const bool hasCanonical = (canonical.SelectedLightIndex < lightCount) && (canonical.FinalWeight > 0.0f);
        const float pHatQ0 = hasCanonical
            ? EvaluateDITargetPdfSpatial(canonical.SelectedLightIndex, lightCount, worldPos, worldNormal, albedo, viewDir)
            : 0.0f;
        float m0 = 0.0f;

        for (uint k = 1u; k < sampleCount; ++k)
        {
            const ReSTIRDIReservoir rk = samples[k].Reservoir;
            const float ck = float(rk.M);
            if (rk.SelectedLightIndex < lightCount && rk.FinalWeight > 0.0f)
            {
                const float pHatQk = EvaluateDITargetPdfSpatial(rk.SelectedLightIndex, lightCount, worldPos, worldNormal, albedo, viewDir);
                const float pHatKk = EvaluateDITargetPdfSpatial(
                    rk.SelectedLightIndex, lightCount,
                    samples[k].WorldPos, samples[k].WorldNormal, samples[k].Albedo, samples[k].ViewDir);
                const float mk = ComputePairwiseNeighborMIS(ck, pHatKk, c0Norm, pHatQk, invK);
                if (UpdateDIReservoir(combined, rk.SelectedLightIndex, pHatQk, mk * pHatQk * rk.FinalWeight, rk.SampleSeed, rk.M, rng))
                    combined.Age = rk.Age;
            }
            else
            {
                combined.M += rk.M;
            }

            if (hasCanonical && pHatQ0 > 0.0f)
            {
                const float pHatK0 = EvaluateDITargetPdfSpatial(
                    canonical.SelectedLightIndex, lightCount,
                    samples[k].WorldPos, samples[k].WorldNormal, samples[k].Albedo, samples[k].ViewDir);
                m0 += ComputePairwiseCanonicalMIS(ck, pHatK0, c0Norm, pHatQ0, invK);
            }
        }

        if (hasCanonical && pHatQ0 > 0.0f)
        {
            if (UpdateDIReservoir(combined, canonical.SelectedLightIndex, pHatQ0, m0 * pHatQ0 * canonical.FinalWeight, canonical.SampleSeed, canonical.M, rng))
                combined.Age = canonical.Age;
        }
        else
        {
            combined.M += canonical.M;
        }
        FinalizeDIReservoir(combined, true, gReSTIRParams.TemporalHistoryLimit, gReSTIRParams.MaxWeightClamp);
    }

    gOutSpatialDIReservoirs[pixelIdx] = combined;

    // Final Direct Lighting shading from selected reservoir sample
    float3 directRadiance = float3(0.0f, 0.0f, 0.0f);
    if (combined.SelectedLightIndex < lightCount && combined.FinalWeight > 0.0f)
    {
        const Light selectedLight = LoadLight(combined.SelectedLightIndex);
        directRadiance = EvaluateLightRadianceDISpatial(selectedLight, worldPos, worldNormal, albedo, viewDir) * combined.FinalWeight;
        if (!ReSTIRIsFiniteFloat3(directRadiance))
            directRadiance = float3(0.0f, 0.0f, 0.0f);
    }

    gOutDirectLighting[dispatchId.xy] = float4(max(directRadiance, float3(0.0f, 0.0f, 0.0f)), 1.0f);
}
