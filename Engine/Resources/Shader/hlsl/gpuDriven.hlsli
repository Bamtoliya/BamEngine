// GPU 드리븐 Geometry 패스(Engine/Source/Render/GpuDriven)의 컬링 Compute 공용 선언.
// 바이트 배치는 GpuDrivenGeometry.h의 GpuDrivenHeader / GpuDrivenCandidate와 같아야 한다 (BINDING_LAYOUT.md "GPU 드리븐 지오메트리").

#define GPU_DRIVEN_HEADER_BYTES 128
#define GPU_DRIVEN_CANDIDATE_BYTES 128
#define GPU_DRIVEN_COUNTS_OFFSET 96 // uint4: x 후보 수, y 배치 수
#define GPU_DRIVEN_ARGUMENT_UINTS 5 // D3D12_DRAW_INDEXED_ARGUMENTS

// 후보 버퍼: 앞 128바이트는 프러스텀 평면 6개(float4, xyz 법선·w 거리)와 개수, 뒤는 후보 배열.
ByteAddressBuffer g_Candidates : register(t6, space3);
// 배치마다 인덱스 수
StructuredBuffer<uint> g_BatchIndexCount : register(t9, space3);

// InstanceData(96바이트)를 바이트 그대로 옮긴다. 정점 셰이더가 같은 바이트를 StructuredBuffer<InstanceData>로 읽는다.
struct InstanceRaw
{
    uint4 v[6];
};

RWStructuredBuffer<InstanceRaw> g_Visible : register(u0, space3); // 배치마다 firstCandidate부터 보이는 인스턴스를 앞에서부터 채운다
RWStructuredBuffer<uint> g_Args : register(u1, space3);           // 배치마다 D3D12_DRAW_INDEXED_ARGUMENTS 5개
