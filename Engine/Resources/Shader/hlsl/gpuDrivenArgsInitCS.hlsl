#include "gpuDriven.hlsli"

// 간접 인자를 프레임마다 처음 상태로 만든다: 인덱스 수만 채우고 인스턴스 수는 0. 보이는 수는 gpuDrivenFrustumCullCS가 센다.
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint batchCount = g_Candidates.Load(GPU_DRIVEN_COUNTS_OFFSET + 4);
    if (id.x >= batchCount)
        return;

    const uint arg = id.x * GPU_DRIVEN_ARGUMENT_UINTS;
    g_Args[arg + 0] = g_BatchIndexCount[id.x]; // IndexCountPerInstance
    g_Args[arg + 1] = 0;                       // InstanceCount
    g_Args[arg + 2] = 0;                       // StartIndexLocation
    g_Args[arg + 3] = 0;                       // BaseVertexLocation
    g_Args[arg + 4] = 0;                       // StartInstanceLocation (인스턴스 버퍼 위치는 CPU가 루트 SRV 오프셋으로 준다)
}
