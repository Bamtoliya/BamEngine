#include "pbfFluid.hlsli"

RWByteAddressBuffer gHashGrid : register(u1, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint cellIdx = dispatchId.x;
    if (cellIdx >= HashTableSize)
        return;

    gHashGrid.Store(cellIdx * 4u, PBF_INVALID_INDEX);
}
