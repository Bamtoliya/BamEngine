// Stage 4 Step 1 (Q6-A): Initializes Visibility Buffer meshlet indirect draw arguments & cull counters.
#include "visibilityBuffer.hlsli"

RWStructuredBuffer<uint> gIndirectArgs : register(u1, space3);

[numthreads(1, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    if (dispatchId.x != 0u)
        return;

    // DrawIndexedInstancedIndirect args: IndexCountPerInstance = 124 triangles * 3 = 372, InstanceCount = 0 (filled by meshletCullCS).
    gIndirectArgs[0u] = 372u;
    [unroll]
    for (uint i = 1u; i < 16u; ++i)
        gIndirectArgs[i] = 0u;
}
