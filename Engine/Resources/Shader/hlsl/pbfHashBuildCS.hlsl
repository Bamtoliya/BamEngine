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
    {
        gHashGrid.Store((HashTableSize + idx) * 4u, PBF_INVALID_INDEX);
        return;
    }

    int3 cell = PbfPosToCell(p.PredictedPosAndLambda.xyz);
    uint h = PbfHashCell(cell);

    uint prevHead = PBF_INVALID_INDEX;
    gHashGrid.InterlockedExchange(h * 4u, idx, prevHead);
    gHashGrid.Store((HashTableSize + idx) * 4u, prevHead);
}
