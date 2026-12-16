// 물체 항적 높이장(B1, WaterRenderingRebuildPlan 3.19절, DirectX12 Compute). Tessendorf iWave(2004):
//   ∂²h/∂t² + α ∂h/∂t = −g √(−∇²) (h + D)
// √(−∇²)를 13×13 합성곱 커널로 근사해 깊은 물 분산 ω² = g|k|를 따른다. 분산이 있어야 속력과 관계없이 약 19.5°의 켈빈 V자가 생긴다
// (분산 없는 파동 방정식은 물체가 파속보다 느리면 V자가 없다). D는 물에 떠 있는 물체가 누르는 수두(흘수 × 둥근 혹)다.
// 멈춘 물체 아래는 h = −D로 패이고, 움직이면 뱃머리가 솟고 옆구리가 꺼지며 V자 파가 퍼진다.
// 상태 텍스처: r = h + D(다음 단계 원천 위치 기준), g = h(이번 단계), ba = h의 XZ 기울기. 물 VS·PS는 g·ba를 읽는다(oceanWaves.hlsli).
// 버퍼는 카메라 주변 월드 XZ에 고정되고 원점은 정수 텍셀로만 옮겨 재표본 흐림이 없다. 가장자리 띠는 파를 흡수한다.

#define WAKE_GROUP 16
#define WAKE_RADIUS 6
#define WAKE_TILE (WAKE_GROUP + 2 * WAKE_RADIUS)

struct WaterWakeParams
{
    float2 Origin;          // 이번 버퍼 최소 월드 XZ(m)
    int2 Shift;             // 이번 원점 − 이전 원점(텍셀)
    float TexelSize;        // m
    float CurrentWeight;    // (2 − αΔt) / (1 + αΔt)
    float PreviousWeight;   // 1 / (1 + αΔt)
    float GravityWeight;    // gΔt² / (Δx (1 + αΔt))
    uint HistoryValid;      // 0이면 이전 상태를 읽지 않고 물체 아래를 평형(h = −D)으로 시작한다
    uint SourceCount;       // 최대 16
    float EdgeWidth;        // 흡수 띠 폭(m)
    float Padding;
    float4 Kernel[13];      // √(−∇²) 커널 (|i|, |j|) → [|i| × 7 + |j|], 텍셀⁻¹ 단위
    float4 Sources[16];     // 이번 단계 원천: xy 위치 XZ, z (쓰지 않음), w 흘수 m
    float4 NextSources[16]; // 다음 단계 원천(같은 순서)
    float4 Hulls[16];       // 선체 발자국 타원: xy 첫 축 XZ 방향(단위), z 첫 축 반길이 m, w 직교 축 반길이 m
};
ConstantBuffer<WaterWakeParams> gWake : register(b0, space3);
Texture2D<float4> gPreviousWake : register(t18, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gWakeOutput : register(u2, space3);

groupshared float gTile[WAKE_TILE * WAKE_TILE];

float2 LoadWakeState(int2 texel, int2 size)
{
    if (gWake.HistoryValid == 0u || any(texel < 0) || any(texel >= size))
        return 0.0f.xx;
    return gPreviousWake.Load(int3(texel, 0)).rg;
}

// 물체가 누르는 수두(x, m)와 그 XZ 기울기(yz). 원천마다 선체 타원 안에서 (1 − q)², q = (첫 축 거리 / a)² + (직교 축 거리 / b)².
// 둥근 혹(지름 = 상자 대각선)보다 폭이 좁아 짧은 발산파를 덜 거른다(3 m/s 상자에서 바깥 기울기 약 +40%, 오프라인 계산).
float3 WakeHullDisplacement(float2 position, bool next)
{
    float3 result = 0.0f;
    [loop]
    for (uint i = 0u; i < min(gWake.SourceCount, 16u); ++i)
    {
        const float4 source = next ? gWake.NextSources[i] : gWake.Sources[i];
        const float4 hull = gWake.Hulls[i];
        const float2 offset = position - source.xy;
        const float2 lateralAxis = float2(-hull.y, hull.x);
        const float2 inverse2 = 1.0f / max(hull.zw * hull.zw, 1.0e-4f);
        const float2 local = float2(dot(offset, hull.xy), dot(offset, lateralAxis));
        const float q = dot(local * local, inverse2);
        if (q >= 1.0f)
            continue;
        result.x += source.w * (1.0f - q) * (1.0f - q);
        // ∂q/∂offset = 2(첫 축 거리/a²)·첫 축 + 2(직교 거리/b²)·직교 축
        result.yz += source.w * -4.0f * (1.0f - q) * (local.x * inverse2.x * hull.xy + local.y * inverse2.y * lateralAxis);
    }
    return result;
}

float WakeKernel(int i, int j)
{
    const int index = abs(i) * 7 + abs(j);
    return gWake.Kernel[index >> 2][index & 3];
}

[numthreads(WAKE_GROUP, WAKE_GROUP, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID, uint3 groupId : SV_GroupID, uint3 groupThreadId : SV_GroupThreadID,
    uint groupIndex : SV_GroupIndex)
{
    uint width, height;
    gWakeOutput.GetDimensions(width, height);
    const int2 size = int2(width, height);

    // 13×13 합성곱의 이웃(r = h + D)을 그룹 공유 메모리에 한 번만 읽는다.
    const int2 tileOrigin = int2(groupId.xy) * WAKE_GROUP - WAKE_RADIUS + gWake.Shift;
    for (uint i = groupIndex; i < WAKE_TILE * WAKE_TILE; i += WAKE_GROUP * WAKE_GROUP)
        gTile[i] = LoadWakeState(tileOrigin + int2(i % WAKE_TILE, i / WAKE_TILE), size).x;
    GroupMemoryBarrierWithGroupSync();
    if (dispatchId.x >= width || dispatchId.y >= height)
        return;

    const int2 local = int2(groupThreadId.xy) + WAKE_RADIUS;
    float convolved = 0.0f;
    [unroll]
    for (int y = -WAKE_RADIUS; y <= WAKE_RADIUS; ++y)
    {
        [unroll]
        for (int x = -WAKE_RADIUS; x <= WAKE_RADIUS; ++x)
            convolved += WakeKernel(x, y) * gTile[(local.y + y) * WAKE_TILE + local.x + x];
    }

    const float2 position = gWake.Origin + (float2(dispatchId.xy) + 0.5f) * gWake.TexelSize;
    const float3 hull = WakeHullDisplacement(position, false);
    const float h = gTile[local.y * WAKE_TILE + local.x] - hull.x;
    // 이력이 없으면 정지 상태(이전 높이 = 지금 높이)로 시작한다. 이전 높이를 0으로 두면 첫 단계에 물체 아래가 튀어 오른다.
    const float previous = gWake.HistoryValid != 0u ? LoadWakeState(int2(dispatchId.xy) + gWake.Shift, size).y : h;
    float next = gWake.CurrentWeight * h - gWake.PreviousWeight * previous - gWake.GravityWeight * convolved;

    // 버퍼 가장자리 띠에서 매 단계 조금씩 줄여 파를 흡수한다(반사 방지). 밖에서 들어오는 텍셀은 0이다.
    const float2 extent = float2(size) * gWake.TexelSize;
    const float2 inside = min(position - gWake.Origin, gWake.Origin + extent - position);
    next *= lerp(0.9f, 1.0f, saturate(min(inside.x, inside.y) / max(gWake.EdgeWidth, 1.0e-3f)));

    const float2 etaSlope = float2(gTile[local.y * WAKE_TILE + local.x + 1] - gTile[local.y * WAKE_TILE + local.x - 1],
        gTile[(local.y + 1) * WAKE_TILE + local.x] - gTile[(local.y - 1) * WAKE_TILE + local.x]) / (2.0f * gWake.TexelSize);
    gWakeOutput[dispatchId.xy] = float4(next + WakeHullDisplacement(position, true).x, h, etaSlope - hull.yz);
}
