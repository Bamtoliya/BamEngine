#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWByteAddressBuffer gHashGrid : register(u1, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    if (p.PositionAndAge.w < 0.0f)
        return;

    float3 posI = p.PredictedPosAndLambda.xyz;
    int3 baseCell = PbfPosToCell(posI);
    float h = KernelRadius;
    float hSq = h * h;
    float invRestDensity = 1.0f / max(RestDensity, 1.0f);

    float density = 0.0f;
    float3 gradI = float3(0.0f, 0.0f, 0.0f);
    float sumGradSq = 0.0f;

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
                uint neighbor = gHashGrid.Load(bucket * 4u);
                uint visited = 0u;

                [loop]
                while (neighbor != PBF_INVALID_INDEX && visited < PBF_MAX_NEIGHBORS_PER_CELL)
                {
                    float3 posJ = gParticles[neighbor].PredictedPosAndLambda.xyz;
                    float3 diff = posI - posJ;
                    float rSq = dot(diff, diff);
                    if (rSq < hSq)
                    {
                        density += ParticleMass * PbfPoly6(rSq, hSq);
                        if (neighbor != idx && rSq > 1e-10f)
                        {
                            float r = sqrt(rSq);
                            float3 gradJ = ParticleMass * invRestDensity * PbfSpikyGrad(diff, r, h);
                            gradI += gradJ;
                            sumGradSq += dot(gradJ, gradJ);
                        }
                    }

                    neighbor = gHashGrid.Load((HashTableSize + neighbor) * 4u);
                    ++visited;
                }
            }
        }
    }

    sumGradSq += dot(gradI, gradI);
    float constraint = max(density * invRestDensity - 1.0f, 0.0f);
    const float relaxationEps = 600.0f;
    float lambda = -constraint / (sumGradSq + relaxationEps);

    gParticles[idx].PredictedPosAndLambda.w = lambda;
}
