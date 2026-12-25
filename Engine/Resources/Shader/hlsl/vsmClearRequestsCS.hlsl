// Clears VSM per-frame page request flags (u0, space3) and atomic stats (u1, space3).
#include "virtualShadowMap.hlsli"

ConstantBuffer<VSMParams> gVSMParams : register(b0, space3);

RWStructuredBuffer<uint> gPageRequestFlags : register(u0, space3);
RWStructuredBuffer<uint> gMarkStats : register(u1, space3);

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint totalPages = min(gVSMParams.Counts.z, VSM_MAX_VIRTUAL_MAPS) * VSM_PAGES_PER_MAP;
    if (dispatchId.x < totalPages)
        gPageRequestFlags[dispatchId.x] = 0u;
    if (dispatchId.x < 4u)
        gMarkStats[dispatchId.x] = 0u;
}
