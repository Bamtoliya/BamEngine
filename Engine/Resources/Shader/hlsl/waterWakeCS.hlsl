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
    float ImpactPulseNow;   // GPU PBF 착수 임팩트 현재 단계 맥동 배율
    float4 Kernel[13];      // √(−∇²) 커널 (|i|, |j|) → [|i| × 7 + |j|], 텍셀⁻¹ 단위
    float4 Sources[16];     // 이번 단계 원천: xy 위치 XZ, z (쓰지 않음), w 흘수 m
    float4 NextSources[16]; // 다음 단계 원천(같은 순서)
    float4 Hulls[16];       // 선체 발자국 타원: xy 첫 축 XZ 방향(단위), z 첫 축 반길이 m, w 직교 축 반길이 m
    float4 ImpactBounds;    // GPU PBF 실제 수면 접촉 맵(t12): xy 최소 월드 XZ(m), z 1/한변길이(m⁻¹, <=0이면 비활성), w 다음 단계 맥동 배율
    float4 ShoreSdfBounds;  // 2D 해안선 SDF(t17): xy 최소 월드 XZ(m), z 1/한변길이(m⁻¹, <=0이면 비활성), w 장애물 반사율(0..1)
    float4 RiverFlowBounds; // Feature (4) 베이크 2D RG16F 강 유속장(t20): xy 최소 월드 XZ(m), z 1/한변길이(m⁻¹, <=0이면 비활성), w RiverFlowStrength * dt
};
ConstantBuffer<WaterWakeParams> gWake : register(b0, space3);
Texture2D<uint> gWaterImpact : register(t12, space3);
Texture2D<float4> gShoreSdf : register(t17, space3);
Texture2D<float4> gPreviousWake : register(t18, space3);
Texture2D<float2> gRiverFlow : register(t20, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gWakeOutput : register(u2, space3);

groupshared float gTile[WAKE_TILE * WAKE_TILE];
groupshared uint gObsTile[WAKE_TILE * WAKE_TILE];

uint IsShoreObstacleAt(float2 worldXZ)
{
    if (gWake.ShoreSdfBounds.z <= 0.0f)
        return 0u;
    const float2 uv = (worldXZ - gWake.ShoreSdfBounds.xy) * gWake.ShoreSdfBounds.z;
    if (any(uv <= 0.0f) || any(uv >= 1.0f))
        return 0u;
    uint w = 0u, h = 0u;
    gShoreSdf.GetDimensions(w, h);
    if (w == 0u || h == 0u)
        return 0u;
    const int2 tc = clamp(int2(floor(uv * float2(w, h))), int2(0, 0), int2(int(w) - 1, int(h) - 1));
    const float signedDist = gShoreSdf.Load(int3(tc, 0)).r;
    return (signedDist <= 0.0f) ? 1u : 0u;
}

float SampleGpuImpactDraftRaw(float2 position)
{
    if (gWake.ImpactBounds.z <= 0.0f)
        return 0.0f;
    const float2 uv = (position - gWake.ImpactBounds.xy) * gWake.ImpactBounds.z;
    if (any(uv <= 0.0f) || any(uv >= 1.0f))
        return 0.0f;
    uint w = 0u, h = 0u;
    gWaterImpact.GetDimensions(w, h);
    if (w == 0u || h == 0u)
        return 0.0f;
    const float2 p = uv * float2(w, h) - 0.5f;
    const int2 base = int2(floor(p));
    const float2 f = frac(p);
    const int2 last = int2(int(w) - 1, int(h) - 1);
    const float a = float(gWaterImpact.Load(int3(clamp(base, 0, last), 0)));
    const float b = float(gWaterImpact.Load(int3(clamp(base + int2(1, 0), 0, last), 0)));
    const float c = float(gWaterImpact.Load(int3(clamp(base + int2(0, 1), 0, last), 0)));
    const float d = float(gWaterImpact.Load(int3(clamp(base + int2(1, 1), 0, last), 0)));
    const float raw = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
    return sqrt(saturate(raw / 72.0f));
}

float2 LoadWakeState(int2 texel, int2 size)
{
    if (gWake.HistoryValid == 0u || any(texel < 0) || any(texel >= size))
        return 0.0f.xx;
    return gPreviousWake.Load(int3(texel, 0)).rg;
}

float2 SampleWakeStateBilinear(float2 texelCoord, int2 size)
{
    if (gWake.HistoryValid == 0u)
        return 0.0f.xx;
    const int2 base = int2(floor(texelCoord));
    const float2 f = frac(texelCoord);
    const int2 last = size - 1;
    if (any(base < 0) || base.x >= last.x || base.y >= last.y)
        return LoadWakeState(int2(round(texelCoord)), size);
    const float2 a = gPreviousWake.Load(int3(base, 0)).rg;
    const float2 b = gPreviousWake.Load(int3(base + int2(1, 0), 0)).rg;
    const float2 c = gPreviousWake.Load(int3(base + int2(0, 1), 0)).rg;
    const float2 d = gPreviousWake.Load(int3(base + int2(1, 1), 0)).rg;
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float2 SampleRiverFlowVel(float2 worldXZ)
{
    if (gWake.RiverFlowBounds.z <= 0.0f || gWake.RiverFlowBounds.w <= 0.0f)
        return 0.0f.xx;
    const float2 uv = (worldXZ - gWake.RiverFlowBounds.xy) * gWake.RiverFlowBounds.z;
    if (any(uv <= 0.0f) || any(uv >= 1.0f))
        return 0.0f.xx;
    uint w = 0u, h = 0u;
    gRiverFlow.GetDimensions(w, h);
    if (w < 2u || h < 2u)
        return 0.0f.xx;
    const float2 p = uv * float2(w, h) - 0.5f;
    const int2 base = int2(floor(p));
    const float2 f = frac(p);
    const int2 last = int2(int(w) - 1, int(h) - 1);
    const float2 v00 = gRiverFlow.Load(int3(clamp(base, 0, last), 0)).rg;
    const float2 v10 = gRiverFlow.Load(int3(clamp(base + int2(1, 0), 0, last), 0)).rg;
    const float2 v01 = gRiverFlow.Load(int3(clamp(base + int2(0, 1), 0, last), 0)).rg;
    const float2 v11 = gRiverFlow.Load(int3(clamp(base + int2(1, 1), 0, last), 0)).rg;
    const float edge = min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
    return lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y) * smoothstep(0.0f, 0.04f, edge);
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

    // Stage 2: GPU 실제 PBF 수면 접촉점 밀도장(t12) → 선명한 파장을 살리면서 완만한 수두로 자연스러운 동심원 파동 방출
    if (gWake.ImpactBounds.z > 0.0f)
    {
        const float pulse = next ? gWake.ImpactBounds.w : gWake.ImpactPulseNow;
        const float stepM = max(gWake.TexelSize * 1.8f, 0.45f);
        const float dC = SampleGpuImpactDraftRaw(position);
        const float dL = SampleGpuImpactDraftRaw(position + float2(-stepM, 0.0f));
        const float dR = SampleGpuImpactDraftRaw(position + float2(stepM, 0.0f));
        const float dD = SampleGpuImpactDraftRaw(position + float2(0.0f, -stepM));
        const float dU = SampleGpuImpactDraftRaw(position + float2(0.0f, stepM));
        const float dLD = SampleGpuImpactDraftRaw(position + float2(-stepM, -stepM));
        const float dRD = SampleGpuImpactDraftRaw(position + float2(stepM, -stepM));
        const float dLU = SampleGpuImpactDraftRaw(position + float2(-stepM, stepM));
        const float dRU = SampleGpuImpactDraftRaw(position + float2(stepM, stepM));
        const float avg = dC * 0.28f + (dL + dR + dD + dU) * 0.12f + (dLD + dRD + dLU + dRU) * 0.06f;
        const float draftScale = 0.115f * pulse;
        const float smoothDraft = avg * draftScale;
        if (smoothDraft > 1.0e-5f)
        {
            const float2 grad = float2(dR - dL, dU - dD) * (draftScale / (2.0f * stepM));
            result.x += smoothDraft;
            result.yz += grad;
        }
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

    // 13×13 합성곱의 이웃(r = h + D)과 해안선 장애물 마스크를 그룹 공유 메모리에 한 번만 읽는다.
    const int2 tileOriginPrev = int2(groupId.xy) * WAKE_GROUP - WAKE_RADIUS + gWake.Shift;
    const int2 tileOriginCurr = int2(groupId.xy) * WAKE_GROUP - WAKE_RADIUS;
    for (uint i = groupIndex; i < WAKE_TILE * WAKE_TILE; i += WAKE_GROUP * WAKE_GROUP)
    {
        const int2 localOff = int2(int(i % WAKE_TILE), int(i / WAKE_TILE));
        gTile[i] = LoadWakeState(tileOriginPrev + localOff, size).x;
        const float2 cellWorldXZ = gWake.Origin + (float2(tileOriginCurr + localOff) + 0.5f) * gWake.TexelSize;
        gObsTile[i] = IsShoreObstacleAt(cellWorldXZ);
    }
    GroupMemoryBarrierWithGroupSync();
    if (dispatchId.x >= width || dispatchId.y >= height)
        return;

    const int2 local = int2(groupThreadId.xy) + WAKE_RADIUS;
    const uint centerIdx = uint(local.y * WAKE_TILE + local.x);
    if (gObsTile[centerIdx] != 0u)
    {
        gWakeOutput[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float centerTileVal = gTile[centerIdx];
    const float obsReflectivity = clamp(gWake.ShoreSdfBounds.w, 0.0f, 1.0f);
    float convolved = 0.0f;
    [unroll]
    for (int y = -WAKE_RADIUS; y <= WAKE_RADIUS; ++y)
    {
        [unroll]
        for (int x = -WAKE_RADIUS; x <= WAKE_RADIUS; ++x)
        {
            const uint nIdx = uint((local.y + y) * WAKE_TILE + local.x + x);
            const float sampleVal = (gObsTile[nIdx] != 0u) ? (centerTileVal * obsReflectivity) : gTile[nIdx];
            convolved += WakeKernel(x, y) * sampleVal;
        }
    }

    const float2 position = gWake.Origin + (float2(dispatchId.xy) + 0.5f) * gWake.TexelSize;
    const float3 hull = WakeHullDisplacement(position, false);
    float h = centerTileVal - hull.x;
    // 이력이 없으면 정지 상태(이전 높이 = 지금 높이)로 시작한다. 이전 높이를 0으로 두면 첫 단계에 물체 아래가 튀어 오른다.
    float previous = gWake.HistoryValid != 0u ? LoadWakeState(int2(dispatchId.xy) + gWake.Shift, size).y : h;
    // Feature (4): 강 유속장이 활성이면 세미-라그랑지안 역추적으로 항적 파동을 강 하류로 이류한다(CFL 1.5텍셀 클램프).
    if (gWake.HistoryValid != 0u && gWake.RiverFlowBounds.z > 0.0f && gWake.RiverFlowBounds.w > 0.0f)
    {
        const float2 riverVel = SampleRiverFlowVel(position);
        float2 advectTexels = (riverVel * gWake.RiverFlowBounds.w) / max(gWake.TexelSize, 0.05f);
        const float advLen = length(advectTexels);
        if (advLen > 1.0e-4f)
        {
            if (advLen > 1.5f)
                advectTexels *= (1.5f / advLen);
            const float2 advState = SampleWakeStateBilinear(float2(int2(dispatchId.xy) + gWake.Shift) - advectTexels, size);
            h = advState.x - hull.x;
            previous = advState.y;
        }
    }
    float next = gWake.CurrentWeight * h - gWake.PreviousWeight * previous - gWake.GravityWeight * convolved;

    // 버퍼 가장자리 띠에서 매 단계 조금씩 줄여 파를 흡수한다(반사 방지). 밖에서 들어오는 텍셀은 0이다.
    const float2 extent = float2(size) * gWake.TexelSize;
    const float2 inside = min(position - gWake.Origin, gWake.Origin + extent - position);
    next *= lerp(0.9f, 1.0f, saturate(min(inside.x, inside.y) / max(gWake.EdgeWidth, 1.0e-3f)));
    // iWave 공진으로 인한 과도한 뾰족 파고만 완만히 억제하고 파동·파장은 유지
    next = clamp(next, -0.24f, 0.24f);

    const uint idxL = uint(local.y * WAKE_TILE + local.x - 1);
    const uint idxR = uint(local.y * WAKE_TILE + local.x + 1);
    const uint idxD = uint((local.y - 1) * WAKE_TILE + local.x);
    const uint idxU = uint((local.y + 1) * WAKE_TILE + local.x);
    const float valL = (gObsTile[idxL] != 0u) ? (centerTileVal * obsReflectivity) : gTile[idxL];
    const float valR = (gObsTile[idxR] != 0u) ? (centerTileVal * obsReflectivity) : gTile[idxR];
    const float valD = (gObsTile[idxD] != 0u) ? (centerTileVal * obsReflectivity) : gTile[idxD];
    const float valU = (gObsTile[idxU] != 0u) ? (centerTileVal * obsReflectivity) : gTile[idxU];
    const float2 etaSlope = clamp(float2(valR - valL, valU - valD) / (2.0f * gWake.TexelSize), -0.85f, 0.85f);
    gWakeOutput[dispatchId.xy] = float4(next + WakeHullDisplacement(position, true).x, clamp(h, -0.24f, 0.24f), etaSlope - hull.yz);
}
