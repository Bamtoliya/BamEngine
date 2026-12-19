#ifndef BAM_RESTIR_COMMON_HLSLI
#define BAM_RESTIR_COMMON_HLSLI

// Stage 4 Step 3 (Q6-C): ReSTIR DI & ReSTIR GI shared GPU contracts, RNG,
// target PDFs, unbiased MIS weights (Talbot / Pairwise), and neighbor validation.
// All struct layouts and offsets match Engine/Source/Render/GlobalIllumination/Public/ReSTIRManager.h 1:1.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

static const uint RESTIR_INVALID_LIGHT_INDEX   = 0xFFFFFFFFu;
static const uint RESTIR_MAX_INITIAL_CANDIDATES = 64u;
static const uint RESTIR_MAX_SPATIAL_NEIGHBORS = 8u;
static const uint RESTIR_MAX_TEMPORAL_HISTORY  = 64u;
static const float RESTIR_PI                   = 3.14159265359f;
static const float RESTIR_TWO_PI               = 6.28318530718f;

static const uint RESTIR_BIAS_MODE_BASIC       = 0u;
static const uint RESTIR_BIAS_MODE_TALBOT      = 1u;
static const uint RESTIR_BIAS_MODE_PAIRWISE    = 2u;

static const uint RESTIR_FLAG_VALID            = (1u << 0u);
static const uint RESTIR_FLAG_VISIBILITY_TESTED = (1u << 1u);
static const uint RESTIR_FLAG_DISOCCLUDED      = (1u << 2u);
static const uint RESTIR_FLAG_PROBE_FALLBACK   = (1u << 3u);

// 32 bytes; matches Engine::ReSTIRDIReservoir.
struct ReSTIRDIReservoir
{
    uint  SelectedLightIndex; // offset 0
    float WeightSum;          // offset 4
    float TargetPdf;          // offset 8
    uint  M;                  // offset 12
    uint  SampleSeed;         // offset 16
    uint  Age;                // offset 20
    float FinalWeight;        // offset 24 (unbiased contribution weight W)
    uint  Flags;              // offset 28
};

// 64 bytes; matches Engine::ReSTIRGIReservoir.
struct ReSTIRGIReservoir
{
    float3 SamplePosition;    // offset 0
    float  WeightSum;         // offset 12
    float3 SampleNormal;      // offset 16
    float  TargetPdf;         // offset 28
    float3 SampleRadiance;    // offset 32
    uint   M;                 // offset 44
    uint   Age;               // offset 48
    float  FinalWeight;       // offset 52 (unbiased contribution weight W)
    uint   SampleSeed;        // offset 56
    uint   Flags;             // offset 60
};

// 256 bytes; matches Engine::ReSTIRParams.
struct ReSTIRParams
{
    float4x4 InvViewProj;              // offset 0   (64B)
    float4x4 PrevViewProj;             // offset 64  (64B)
    float4   CameraPosAndNear;         // offset 128 (16B): xyz = cameraPos, w = nearZ
    float4   InvResolutionAndFar;      // offset 144 (16B): xy = invRes, z = farZ, w = giIntensity
    uint2    Resolution;               // offset 160 (8B)
    uint     FrameIndex;               // offset 168 (4B)
    uint     InitialCandidateCount;    // offset 172 (4B)
    uint     TemporalHistoryLimit;     // offset 176 (4B)
    uint     SpatialNeighborCount;     // offset 180 (4B)
    float    SpatialRadius;            // offset 184 (4B)
    float    DepthRejectionThreshold;  // offset 188 (4B)
    float    NormalRejectionCos;       // offset 192 (4B)
    uint     BiasCorrectionMode;       // offset 196 (4B)
    uint     EnableDI;                 // offset 200 (4B)
    uint     EnableGI;                 // offset 204 (4B)
    uint     LightCount;               // offset 208 (4B)
    uint     MaxReservoirAge;          // offset 212 (4B)
    float    MaxWeightClamp;           // offset 216 (4B)
    float    MotionRejectionThreshold; // offset 220 (4B)
    float4   ProbeGridOriginAndBlend;  // offset 224 (16B): xyz = origin, w = probe GI blend
    float4   ProbeGridSpacingAndScale; // offset 240 (16B): xyz = spacing, w = GI bounce scale
};

// -----------------------------------------------------------------------------
// Numeric Safety & Deterministic PCG / Wang Hash RNG (matches ReSTIRManager.h)
// -----------------------------------------------------------------------------
bool ReSTIRIsFiniteFloat(float v)
{
    return (v == v) && (abs(v) < 3.4e38f);
}

bool ReSTIRIsFiniteFloat3(float3 v)
{
    return ReSTIRIsFiniteFloat(v.x) && ReSTIRIsFiniteFloat(v.y) && ReSTIRIsFiniteFloat(v.z);
}

float ReSTIRLuminance(float3 rgb)
{
    if (!ReSTIRIsFiniteFloat3(rgb))
        return 0.0f;
    const float3 c = max(rgb, float3(0.0f, 0.0f, 0.0f));
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 ReSTIRSafeNormalize(float3 v, float3 fallback)
{
    if (!ReSTIRIsFiniteFloat3(v))
        return fallback;
    const float lenSq = dot(v, v);
    if (!ReSTIRIsFiniteFloat(lenSq) || lenSq <= 1.0e-12f)
        return fallback;
    return v * rsqrt(lenSq);
}

uint ReSTIRWangHash(uint seed)
{
    seed = (seed ^ 61u) ^ (seed >> 16u);
    seed *= 9u;
    seed = seed ^ (seed >> 4u);
    seed *= 0x27D4EB2Du;
    seed = seed ^ (seed >> 15u);
    return seed;
}

uint ReSTIRInitRng(uint2 pixel, uint frameIndex, uint passSalt)
{
    const uint s = pixel.x * 1973u + pixel.y * 9277u + frameIndex * 26699u + passSalt * 104729u + 1u;
    return ReSTIRWangHash(s);
}

uint ReSTIRPcgNext(inout uint state)
{
    state = state * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float ReSTIRNextRand(inout uint state)
{
    const uint bits = ReSTIRPcgNext(state);
    return float(bits >> 8u) * (1.0f / 16777216.0f);
}

float2 ReSTIRNextRand2(inout uint state)
{
    return float2(ReSTIRNextRand(state), ReSTIRNextRand(state));
}

// -----------------------------------------------------------------------------
// World Reconstruction, G-Buffer Decoding & Neighbor Validation
// -----------------------------------------------------------------------------
float3 ReSTIRReconstructWorldPosition(float2 screenUV, float ndcDepth, float4x4 invViewProj)
{
    const float2 ndcXY = float2(screenUV.x * 2.0f - 1.0f, 1.0f - screenUV.y * 2.0f);
    const float4 worldH = mul(invViewProj, float4(ndcXY, ndcDepth, 1.0f));
    const float safeW = max(abs(worldH.w), 1.0e-6f) * (worldH.w < 0.0f ? -1.0f : 1.0f);
    return worldH.xyz / safeW;
}

float3 ReSTIRDecodeNormal(float4 encodedNormal, out bool outValid)
{
    const float3 n = encodedNormal.xyz * 2.0f - 1.0f;
    const float lenSq = dot(n, n);
    outValid = (lenSq > 1.0e-4f);
    return outValid ? (n * rsqrt(lenSq)) : float3(0.0f, 1.0f, 0.0f);
}

bool ReSTIRIsNeighborValid(
    float currLinearDepth,
    float neighborLinearDepth,
    float3 currNormal,
    float3 neighborNormal,
    float depthThreshold,
    float normalCosThreshold)
{
    if (!ReSTIRIsFiniteFloat(currLinearDepth) || !ReSTIRIsFiniteFloat(neighborLinearDepth))
        return false;
    if (currLinearDepth <= 0.0f || neighborLinearDepth <= 0.0f)
        return false;

    const float relDepth = abs(currLinearDepth - neighborLinearDepth) / max(currLinearDepth, 1.0e-4f);
    if (relDepth > max(depthThreshold, 0.0f))
        return false;

    if (dot(currNormal, neighborNormal) < normalCosThreshold)
        return false;

    return true;
}

// -----------------------------------------------------------------------------
// Reservoir Initialization, Sanitization & Weighted Reservoir Sampling
// -----------------------------------------------------------------------------
ReSTIRDIReservoir InitDIReservoir()
{
    ReSTIRDIReservoir r;
    r.SelectedLightIndex = RESTIR_INVALID_LIGHT_INDEX;
    r.WeightSum = 0.0f;
    r.TargetPdf = 0.0f;
    r.M = 0u;
    r.SampleSeed = 0u;
    r.Age = 0u;
    r.FinalWeight = 0.0f;
    r.Flags = 0u;
    return r;
}

ReSTIRGIReservoir InitGIReservoir()
{
    ReSTIRGIReservoir r;
    r.SamplePosition = float3(0.0f, 0.0f, 0.0f);
    r.WeightSum = 0.0f;
    r.SampleNormal = float3(0.0f, 1.0f, 0.0f);
    r.TargetPdf = 0.0f;
    r.SampleRadiance = float3(0.0f, 0.0f, 0.0f);
    r.M = 0u;
    r.Age = 0u;
    r.FinalWeight = 0.0f;
    r.SampleSeed = 0u;
    r.Flags = 0u;
    return r;
}

void SanitizeDIReservoir(inout ReSTIRDIReservoir r, uint temporalHistoryLimit, float maxWeightClamp)
{
    const uint clampedLimit = clamp(temporalHistoryLimit, 1u, RESTIR_MAX_TEMPORAL_HISTORY);
    if (!ReSTIRIsFiniteFloat(r.WeightSum) || r.WeightSum < 0.0f)
        r.WeightSum = 0.0f;
    if (!ReSTIRIsFiniteFloat(r.TargetPdf) || r.TargetPdf < 0.0f)
        r.TargetPdf = 0.0f;
    if (!ReSTIRIsFiniteFloat(r.FinalWeight) || r.FinalWeight < 0.0f)
        r.FinalWeight = 0.0f;

    if (r.SelectedLightIndex == RESTIR_INVALID_LIGHT_INDEX || r.TargetPdf <= 0.0f || r.M == 0u)
    {
        r.SelectedLightIndex = RESTIR_INVALID_LIGHT_INDEX;
        r.WeightSum = 0.0f;
        r.TargetPdf = 0.0f;
        r.FinalWeight = 0.0f;
        r.M = min(r.M, clampedLimit);
        r.Flags &= ~RESTIR_FLAG_VALID;
        return;
    }

    r.M = min(r.M, clampedLimit);
    if (maxWeightClamp > 0.0f)
    {
        r.FinalWeight = min(r.FinalWeight, maxWeightClamp);
        const float maxSum = maxWeightClamp * max(r.TargetPdf, 1.0e-6f) * float(max(r.M, 1u));
        r.WeightSum = min(r.WeightSum, maxSum);
    }
    r.Flags |= RESTIR_FLAG_VALID;
}

void SanitizeGIReservoir(inout ReSTIRGIReservoir r, uint temporalHistoryLimit, float maxWeightClamp)
{
    const uint clampedLimit = clamp(temporalHistoryLimit, 1u, RESTIR_MAX_TEMPORAL_HISTORY);
    if (!ReSTIRIsFiniteFloat3(r.SamplePosition))
        r.SamplePosition = float3(0.0f, 0.0f, 0.0f);
    r.SampleNormal = ReSTIRSafeNormalize(r.SampleNormal, float3(0.0f, 1.0f, 0.0f));
    if (!ReSTIRIsFiniteFloat3(r.SampleRadiance))
        r.SampleRadiance = float3(0.0f, 0.0f, 0.0f);
    else
        r.SampleRadiance = max(r.SampleRadiance, float3(0.0f, 0.0f, 0.0f));

    if (!ReSTIRIsFiniteFloat(r.WeightSum) || r.WeightSum < 0.0f)
        r.WeightSum = 0.0f;
    if (!ReSTIRIsFiniteFloat(r.TargetPdf) || r.TargetPdf < 0.0f)
        r.TargetPdf = 0.0f;
    if (!ReSTIRIsFiniteFloat(r.FinalWeight) || r.FinalWeight < 0.0f)
        r.FinalWeight = 0.0f;

    if (r.TargetPdf <= 0.0f || r.M == 0u)
    {
        r.WeightSum = 0.0f;
        r.TargetPdf = 0.0f;
        r.FinalWeight = 0.0f;
        r.M = min(r.M, clampedLimit);
        r.Flags &= ~RESTIR_FLAG_VALID;
        return;
    }

    r.M = min(r.M, clampedLimit);
    if (maxWeightClamp > 0.0f)
    {
        r.FinalWeight = min(r.FinalWeight, maxWeightClamp);
        const float maxSum = maxWeightClamp * max(r.TargetPdf, 1.0e-6f) * float(max(r.M, 1u));
        r.WeightSum = min(r.WeightSum, maxSum);
    }
    r.Flags |= RESTIR_FLAG_VALID;
}

bool UpdateDIReservoir(
    inout ReSTIRDIReservoir r,
    uint lightIndex,
    float targetPdf,
    float weight,
    uint sampleSeed,
    uint candidateM,
    inout uint rngState)
{
    r.M += candidateM;
    if (lightIndex == RESTIR_INVALID_LIGHT_INDEX || !ReSTIRIsFiniteFloat(weight) || weight <= 0.0f ||
        !ReSTIRIsFiniteFloat(targetPdf) || targetPdf <= 0.0f)
    {
        return false;
    }

    r.WeightSum += weight;
    const float u = ReSTIRNextRand(rngState);
    if (u * r.WeightSum < weight)
    {
        r.SelectedLightIndex = lightIndex;
        r.TargetPdf = targetPdf;
        r.SampleSeed = sampleSeed;
        r.Flags |= RESTIR_FLAG_VALID;
        return true;
    }
    return false;
}

bool UpdateGIReservoir(
    inout ReSTIRGIReservoir r,
    float3 samplePos,
    float3 sampleNormal,
    float3 sampleRadiance,
    float targetPdf,
    float weight,
    uint sampleSeed,
    uint candidateM,
    inout uint rngState)
{
    r.M += candidateM;
    if (!ReSTIRIsFiniteFloat(weight) || weight <= 0.0f || !ReSTIRIsFiniteFloat(targetPdf) || targetPdf <= 0.0f ||
        !ReSTIRIsFiniteFloat3(samplePos) || !ReSTIRIsFiniteFloat3(sampleRadiance))
    {
        return false;
    }

    r.WeightSum += weight;
    const float u = ReSTIRNextRand(rngState);
    if (u * r.WeightSum < weight)
    {
        r.SamplePosition = samplePos;
        r.SampleNormal = ReSTIRSafeNormalize(sampleNormal, float3(0.0f, 1.0f, 0.0f));
        r.SampleRadiance = max(sampleRadiance, float3(0.0f, 0.0f, 0.0f));
        r.TargetPdf = targetPdf;
        r.SampleSeed = sampleSeed;
        r.Flags |= RESTIR_FLAG_VALID;
        return true;
    }
    return false;
}

void FinalizeDIReservoir(inout ReSTIRDIReservoir r, bool misWeighted, uint temporalHistoryLimit, float maxWeightClamp)
{
    if (r.SelectedLightIndex == RESTIR_INVALID_LIGHT_INDEX || r.TargetPdf <= 0.0f || r.WeightSum <= 0.0f || r.M == 0u)
    {
        r.SelectedLightIndex = RESTIR_INVALID_LIGHT_INDEX;
        r.WeightSum = 0.0f;
        r.TargetPdf = 0.0f;
        r.FinalWeight = 0.0f;
        r.Flags &= ~RESTIR_FLAG_VALID;
        SanitizeDIReservoir(r, temporalHistoryLimit, maxWeightClamp);
        return;
    }

    const float denom = misWeighted ? r.TargetPdf : (float(r.M) * r.TargetPdf);
    r.FinalWeight = (denom > 0.0f) ? (r.WeightSum / denom) : 0.0f;
    SanitizeDIReservoir(r, temporalHistoryLimit, maxWeightClamp);
}

void FinalizeGIReservoir(inout ReSTIRGIReservoir r, bool misWeighted, uint temporalHistoryLimit, float maxWeightClamp)
{
    if (r.TargetPdf <= 0.0f || r.WeightSum <= 0.0f || r.M == 0u)
    {
        r.WeightSum = 0.0f;
        r.TargetPdf = 0.0f;
        r.FinalWeight = 0.0f;
        r.Flags &= ~RESTIR_FLAG_VALID;
        SanitizeGIReservoir(r, temporalHistoryLimit, maxWeightClamp);
        return;
    }

    const float denom = misWeighted ? r.TargetPdf : (float(r.M) * r.TargetPdf);
    r.FinalWeight = (denom > 0.0f) ? (r.WeightSum / denom) : 0.0f;
    SanitizeGIReservoir(r, temporalHistoryLimit, maxWeightClamp);
}

// -----------------------------------------------------------------------------
// Unbiased MIS Weight Helpers & GI Jacobian
// -----------------------------------------------------------------------------
float ComputePairwiseNeighborMIS(float ck, float pHatK, float c0Norm, float pHatQ, float invK)
{
    const float denom = ck * pHatK + c0Norm * pHatQ;
    return (denom > 0.0f) ? (invK * (ck * pHatK) / denom) : 0.0f;
}

float ComputePairwiseCanonicalMIS(float ck, float pHatK, float c0Norm, float pHatQ, float invK)
{
    const float denom = ck * pHatK + c0Norm * pHatQ;
    return (denom > 0.0f) ? (invK * (c0Norm * pHatQ) / denom) : invK;
}

float ComputeReSTIRGIJacobian(float3 receiverPos, float3 neighborPos, float3 samplePos, float3 sampleNormal)
{
    const float3 dRecv = receiverPos - samplePos;
    const float3 dNbr = neighborPos - samplePos;
    const float distRecvSq = dot(dRecv, dRecv);
    const float distNbrSq = dot(dNbr, dNbr);
    if (distRecvSq <= 1.0e-6f || distNbrSq <= 1.0e-6f)
        return 0.0f;

    const float3 nS = ReSTIRSafeNormalize(sampleNormal, float3(0.0f, 1.0f, 0.0f));
    const float cosRecv = abs(dot(nS, dRecv * rsqrt(distRecvSq)));
    const float cosNbr = abs(dot(nS, dNbr * rsqrt(distNbrSq)));
    if (cosRecv <= 1.0e-4f || cosNbr <= 1.0e-4f)
        return 0.0f;

    const float jac = (cosRecv * distNbrSq) / (cosNbr * distRecvSq);
    if (!ReSTIRIsFiniteFloat(jac) || jac <= 0.0f)
        return 0.0f;
    return clamp(jac, 0.1f, 10.0f);
}

float EvaluateGITargetPdf(float3 samplePos, float3 sampleRadiance, float3 surfacePos, float3 surfaceNormal, float3 albedo)
{
    const float3 toSample = samplePos - surfacePos;
    const float distSq = dot(toSample, toSample);
    if (distSq <= 1.0e-6f)
        return 0.0f;

    const float3 wi = toSample * rsqrt(distSq);
    const float ndotwi = max(dot(surfaceNormal, wi), 0.0f);
    if (ndotwi <= 0.0f)
        return 0.0f;

    const float3 contrib = (max(albedo, float3(0.0f, 0.0f, 0.0f)) / RESTIR_PI) * max(sampleRadiance, float3(0.0f, 0.0f, 0.0f)) * ndotwi;
    return ReSTIRLuminance(contrib);
}

// Octahedral encoding matching ProbeGrid.h / probeGI.hlsli for Probe GI fallback
float2 ReSTIREncodeOctahedral(float3 direction)
{
    float2 res = direction.xz / max(abs(direction.x) + abs(direction.y) + abs(direction.z), 1.0e-8f);
    if (direction.y < 0.0f)
    {
        const float2 signs = float2(res.x >= 0.0f ? 1.0f : -1.0f, res.y >= 0.0f ? 1.0f : -1.0f);
        res = (1.0f - abs(res.yx)) * signs;
    }
    return res;
}

#endif
