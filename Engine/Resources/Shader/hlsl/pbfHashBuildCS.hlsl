#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWStructuredBuffer<uint> gHashGrid : register(u1, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    uint nextIndex = PBF_INVALID_INDEX;
    if (p.PositionAndAge.w >= 0.0f)
    {
        int3 cell = PbfPosToCell(p.PredictedPosAndLambda.xyz);
        uint h = PbfHashCell(cell);
        InterlockedExchange(gHashGrid[h], idx, nextIndex);
    }
    gHashGrid[HashTableSize + idx] = nextIndex;
}
