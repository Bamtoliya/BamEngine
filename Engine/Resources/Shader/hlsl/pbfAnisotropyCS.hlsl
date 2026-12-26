// U4-1 Opt-In Hero Fluid: Neighbor Weighted Mean + 3x3 Symmetric Covariance + Analytic Jacobi Eigendecomposition
// Yu & Turk (2013) Anisotropic Kernels for Screen-Space Fluid Reconstruction.
// Zero-Cost OFF: Only dispatched when bEnableAnisotropicSsfr or r.Fluid.HeroAnisotropicSsfr is enabled.
#include "pbfFluid.hlsli"
#define PBF_SSFR_SKIP_B0_CBUFFER
#include "pbfSsfr.hlsli"

cbuffer PbfAnisotropyParams : register(b1, space3)
{
    uint AnisoHashGridBindlessIndex;
    float AnisoSmoothingLambda;
    float AnisoMaxStretchRatio;
    float AnisoMinScale;

    float AnisoMaxScale;
    uint AnisoMinNeighbors;
    uint AnisoPad0;
    uint AnisoPad1;
};

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWStructuredBuffer<GpuParticleAnisotropy> gAnisotropyOut : register(u1, space3);
ByteAddressBuffer gBindlessBuffers[] : register(t0, space5);

// Single Givens rotation zeroing off-diagonal symmetric entry apq between indices (p, q),
// updating symmetric 3x3 entries and eigenvector columns (colP, colQ) without dynamic matrix indexing.
void JacobiRotatePair(
    inout float app, inout float aqq, inout float apq,
    inout float arp, inout float arq,
    inout float3 colP, inout float3 colQ)
{
    if (abs(apq) <= 1e-8f)
        return;

    float tau = (aqq - app) / (2.0f * apq);
    float t = (tau >= 0.0f) ? (1.0f / (tau + sqrt(1.0f + tau * tau)))
                            : (-1.0f / (-tau + sqrt(1.0f + tau * tau)));
    float c = rsqrt(1.0f + t * t);
    float s = t * c;

    app -= t * apq;
    aqq += t * apq;
    apq = 0.0f;

    float newArp = c * arp - s * arq;
    float newArq = s * arp + c * arq;
    arp = newArp;
    arq = newArq;

    float3 newColP = c * colP - s * colQ;
    float3 newColQ = s * colP + c * colQ;
    colP = newColP;
    colQ = newColQ;
}

void SwapEigenPair(inout float aVal, inout float bVal, inout float3 aVec, inout float3 bVec)
{
    if (bVal > aVal)
    {
        float tmpV = aVal;
        aVal = bVal;
        bVal = tmpV;
        float3 tmpVec = aVec;
        aVec = bVec;
        bVec = tmpVec;
    }
}

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    GpuParticleAnisotropy outAniso;
    outAniso.SmoothedPosAndWeight = float4(p.PositionAndAge.xyz, 0.0f);
    outAniso.Axis0AndScale = float4(1.0f, 0.0f, 0.0f, 1.0f);
    outAniso.Axis1AndScale = float4(0.0f, 1.0f, 0.0f, 1.0f);
    outAniso.Axis2AndScale = float4(0.0f, 0.0f, 1.0f, 1.0f);

    if (p.PositionAndAge.w < 0.0f || AnisoHashGridBindlessIndex == SSFR_INVALID_BINDLESS_INDEX)
    {
        gAnisotropyOut[idx] = outAniso;
        return;
    }

    ByteAddressBuffer hashGrid = gBindlessBuffers[NonUniformResourceIndex(AnisoHashGridBindlessIndex)];

    float3 posI = p.PositionAndAge.xyz;
    int3 baseCell = PbfPosToCell(posI);
    float supportR = max(KernelRadius, 0.04f);
    float supportRSq = supportR * supportR;
    float invSupportR = 1.0f / supportR;

    // Pass 1: Neighbor weighted mean position
    float3 weightedPosSum = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;
    uint neighborCount = 0u;

    [loop]
    for (int dz = -1; dz <= 1; ++dz)
    {
        [loop]
        for (int dy = -1; dy <= 1; ++dy)
        {
            [loop]
            for (int dx = -1; dx <= 1; ++dx)
            {
                uint bucket = PbfHashCell(baseCell + int3(dx, dy, dz));
                uint neighbor = hashGrid.Load(bucket * 4u);
                uint visited = 0u;

                [loop]
                while (neighbor != PBF_INVALID_INDEX && visited < PBF_MAX_NEIGHBORS_PER_CELL)
                {
                    GpuFluidParticleState pj = gParticles[neighbor];
                    if (pj.PositionAndAge.w >= 0.0f)
                    {
                        float3 posJ = pj.PositionAndAge.xyz;
                        float3 diff = posJ - posI;
                        float rSq = dot(diff, diff);
                        if (rSq < supportRSq)
                        {
                            float q = sqrt(rSq) * invSupportR;
                            float w = 1.0f - q * q * q;
                            weightedPosSum += posJ * w;
                            weightSum += w;
                            ++neighborCount;
                        }
                    }
                    neighbor = hashGrid.Load((HashTableSize + neighbor) * 4u);
                    ++visited;
                }
            }
        }
    }

    uint minNeighbors = max(AnisoMinNeighbors, 4u);
    if (neighborCount < minNeighbors || weightSum <= 1e-5f)
    {
        // Isolated/spray droplet: preserve clean spherical silhouette
        gAnisotropyOut[idx] = outAniso;
        return;
    }

    float invW = 1.0f / weightSum;
    float3 meanPos = weightedPosSum * invW;
    float anisoWeight = smoothstep(float(minNeighbors), float(minNeighbors + 8u), float(neighborCount));
    float lambda = clamp(AnisoSmoothingLambda, 0.0f, 0.9f) * anisoWeight;
    float3 smoothedPos = lerp(posI, meanPos, lambda);

    // Pass 2: 3x3 Symmetric Weighted Covariance Matrix C = (1/W) * sum w_j (x_j - mean)(x_j - mean)^T
    float c00 = 0.0f, c01 = 0.0f, c02 = 0.0f;
    float c11 = 0.0f, c12 = 0.0f, c22 = 0.0f;

    [loop]
    for (int dz2 = -1; dz2 <= 1; ++dz2)
    {
        [loop]
        for (int dy2 = -1; dy2 <= 1; ++dy2)
        {
            [loop]
            for (int dx2 = -1; dx2 <= 1; ++dx2)
            {
                uint bucket = PbfHashCell(baseCell + int3(dx2, dy2, dz2));
                uint neighbor = hashGrid.Load(bucket * 4u);
                uint visited = 0u;

                [loop]
                while (neighbor != PBF_INVALID_INDEX && visited < PBF_MAX_NEIGHBORS_PER_CELL)
                {
                    GpuFluidParticleState pj = gParticles[neighbor];
                    if (pj.PositionAndAge.w >= 0.0f)
                    {
                        float3 posJ = pj.PositionAndAge.xyz;
                        float3 diffI = posJ - posI;
                        float rSq = dot(diffI, diffI);
                        if (rSq < supportRSq)
                        {
                            float q = sqrt(rSq) * invSupportR;
                            float w = 1.0f - q * q * q;
                            float3 d = (posJ - meanPos) * invSupportR;
                            c00 += w * d.x * d.x;
                            c01 += w * d.x * d.y;
                            c02 += w * d.x * d.z;
                            c11 += w * d.y * d.y;
                            c12 += w * d.y * d.z;
                            c22 += w * d.z * d.z;
                        }
                    }
                    neighbor = hashGrid.Load((HashTableSize + neighbor) * 4u);
                    ++visited;
                }
            }
        }
    }

    float a00 = c00 * invW;
    float a01 = c01 * invW;
    float a02 = c02 * invW;
    float a11 = c11 * invW;
    float a12 = c12 * invW;
    float a22 = c22 * invW;

    float3 ax0 = float3(1.0f, 0.0f, 0.0f);
    float3 ax1 = float3(0.0f, 1.0f, 0.0f);
    float3 ax2 = float3(0.0f, 0.0f, 1.0f);

    // 5 Jacobi sweeps (15 Givens rotations) for machine-precision 3x3 symmetric eigendecomposition
    [unroll]
    for (int sweep = 0; sweep < 5; ++sweep)
    {
        JacobiRotatePair(a00, a11, a01, a02, a12, ax0, ax1);
        JacobiRotatePair(a00, a22, a02, a01, a12, ax0, ax2);
        JacobiRotatePair(a11, a22, a12, a01, a02, ax1, ax2);
    }

    float ev0 = max(a00, 1e-6f);
    float ev1 = max(a11, 1e-6f);
    float ev2 = max(a22, 1e-6f);

    // Sort eigenvalues descending: ev0 >= ev1 >= ev2
    SwapEigenPair(ev0, ev1, ax0, ax1);
    SwapEigenPair(ev1, ev2, ax1, ax2);
    SwapEigenPair(ev0, ev1, ax0, ax1);

    // Orthonormalize right-handed principal frame
    ax0 = normalize(ax0 + float3(1e-7f, 0.0f, 0.0f));
    ax1 = ax1 - ax0 * dot(ax1, ax0);
    float len1 = length(ax1);
    ax1 = (len1 > 1e-5f) ? (ax1 / len1) : normalize(cross(ax0, (abs(ax0.y) < 0.9f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f)));
    ax2 = normalize(cross(ax0, ax1));

    // Convert covariance eigenvalues to bounded volume-preserving stretch scales
    float s0 = sqrt(ev0);
    float s1 = sqrt(ev1);
    float s2 = sqrt(ev2);
    float maxRatio = clamp(AnisoMaxStretchRatio, 1.5f, 6.0f);
    float minFloor = s0 / maxRatio;
    s1 = max(s1, minFloor);
    s2 = max(s2, minFloor);

    // Normalize geometric mean to 1.0 so ellipsoid volume matches spherical particle volume
    float geomMean = max(pow(max(s0 * s1 * s2, 1e-9f), 1.0f / 3.0f), 1e-4f);
    float minScale = clamp(AnisoMinScale, 0.25f, 0.95f);
    float maxScale = clamp(AnisoMaxScale, 1.05f, 3.0f);
    float sc0 = clamp(s0 / geomMean, minScale, maxScale);
    float sc1 = clamp(s1 / geomMean, minScale, maxScale);
    float sc2 = clamp(s2 / geomMean, minScale, maxScale);

    // Smooth blend from isotropic (1,1,1) for low-neighbor particles
    sc0 = lerp(1.0f, sc0, anisoWeight);
    sc1 = lerp(1.0f, sc1, anisoWeight);
    sc2 = lerp(1.0f, sc2, anisoWeight);

    outAniso.SmoothedPosAndWeight = float4(smoothedPos, anisoWeight);
    outAniso.Axis0AndScale = float4(ax0, sc0);
    outAniso.Axis1AndScale = float4(ax1, sc1);
    outAniso.Axis2AndScale = float4(ax2, sc2);
    gAnisotropyOut[idx] = outAniso;
}
