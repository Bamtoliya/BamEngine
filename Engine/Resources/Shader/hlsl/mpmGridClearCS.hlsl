#include "mpmFluid.hlsli"

RWByteAddressBuffer gGrid : register(u1, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx < 16u)
    {
        gGrid.Store(idx * 4u, 0u);
    }
    if (idx >= MPM_GRID_CELLS)
        return;

    uint addr = MPM_STATS_HEADER_BYTES + idx * 16u;
    gGrid.Store4(addr, uint4(0u, 0u, 0u, 0u));
}
