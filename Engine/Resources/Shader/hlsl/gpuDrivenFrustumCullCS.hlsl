#include "gpuDriven.hlsli"

// 후보마다 월드 경계 상자를 프러스텀 6평면과 비교한다. FrustumCuller::TestBoundingBox와 같은 판정이다
// (법선 방향으로 가장 먼 모서리의 dot(n, p) + d < 0이면 밖).
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint candidateCount = g_Candidates.Load(GPU_DRIVEN_COUNTS_OFFSET);
    if (id.x >= candidateCount)
        return;

    const uint base = GPU_DRIVEN_HEADER_BYTES + id.x * GPU_DRIVEN_CANDIDATE_BYTES;
    const uint4 minRaw = g_Candidates.Load4(base + 96); // xyz 경계 최솟값, w 배치 번호
    const uint4 maxRaw = g_Candidates.Load4(base + 112); // xyz 경계 최댓값, w 출력 시작 위치
    const float3 boundsMin = asfloat(minRaw.xyz);
    const float3 boundsMax = asfloat(maxRaw.xyz);

    [unroll]
    for (uint i = 0; i < 6; ++i)
    {
        const float4 plane = asfloat(g_Candidates.Load4(i * 16));
        const float3 positive = float3(plane.x >= 0.0f ? boundsMax.x : boundsMin.x,
                                       plane.y >= 0.0f ? boundsMax.y : boundsMin.y,
                                       plane.z >= 0.0f ? boundsMax.z : boundsMin.z);
        if (dot(plane.xyz, positive) + plane.w < 0.0f)
            return;
    }

    uint slot;
    InterlockedAdd(g_Args[minRaw.w * GPU_DRIVEN_ARGUMENT_UINTS + 1], 1, slot);

    InstanceRaw instance;
    [unroll]
    for (uint k = 0; k < 6; ++k)
        instance.v[k] = g_Candidates.Load4(base + k * 16);
    g_Visible[maxRaw.w + slot] = instance;
}
