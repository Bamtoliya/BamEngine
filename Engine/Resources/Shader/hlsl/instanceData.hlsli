#ifndef BAM_INSTANCE_DATA_HLSL
#define BAM_INSTANCE_DATA_HLSL

// C++ Engine/Source/Render/Public/InstanceData.h와 크기·순서가 같아야 한다 (BindInstanceBuffer stride = sizeof(InstanceData)).
// t0, space2는 스키닝 본 행렬·모션 벡터도 다른 구조체로 쓰므로 common.hlsli가 아닌 별도 파일로 둔다.
struct InstanceData
{
    float4x4 WorldMatrix;
    float4 PickingData; // x: pickingId, y: 데칼 제외, z: 거리 페이드, w: 식생 구분·잔디 뿌리 색
    float4 CustomData;  // 나무면 xy에 최저 Y·역높이, 그 외에는 머티리얼 데이터.
};

StructuredBuffer<InstanceData> g_Instances : register(t0, space2);

uint GetFoliageMode(InstanceData instance)
{
    return (uint)max(-instance.PickingData.w, 0.0f);
}

float4 GetInstanceMaterialCustomData(InstanceData instance)
{
    // 식생(잔디·나무)은 CustomData를 높이 정규화 등 엔진 데이터로 쓰므로 머티리얼에 넘기지 않는다.
    return instance.PickingData.w != 0.0f ? 0.0f : instance.CustomData;
}

#endif
