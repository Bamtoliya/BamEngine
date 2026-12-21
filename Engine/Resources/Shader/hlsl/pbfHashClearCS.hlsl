#include "pbfFluid.hlsli"

RWByteAddressBuffer gHashGrid : register(u1, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint cellIdx = dispatchId.x;
    if (cellIdx >= HashTableSize)
        return;

    gHashGrid.Store(cellIdx * 4u, PBF_INVALID_INDEX);
    if (cellIdx < ContactCapacity)
    {
        if (cellIdx == 0u)
            gHashGrid.Store4(PbfContactHeader(), uint4(0, 0, ContactCapacity, FrameSeed));
        uint addr = PbfContactSlot(cellIdx);
        // 키와 누적 필드만 지운다. 나머지는 최초 등록 스레드가 덮어쓴다.
        gHashGrid.Store4(addr, uint4(0, 0, 0, 0));
        gHashGrid.Store3(addr + 48u, uint3(0, 0, 0));
    }
}
