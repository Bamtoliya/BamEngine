// 거품 지속성 버퍼(R5c-1, WaterRenderingRebuildPlan 3.18절, DirectX12 Compute).
// 카메라 주변 정지 좌표(변위 전 월드 XZ) 공간에 마루 접힘(1 − 야코비안)의 이력을 쌓는다. 거스트너 파도에서 정지 좌표는 물 입자의 이름표라
// 같은 텍셀이 같은 물 입자를 가리키므로 파도의 궤도 운동은 옮기지 않아도 따라간다. 바람 표류는 CPU가 버퍼 원점에 누적해 옮긴다.
// 텍셀 = max(이번 접힘, 이전 값 × 감쇠). 이전 값은 원점 이동(정수 텍셀)만큼 밀어 그대로 읽으므로 반복 재표본으로 번지지 않는다.
// 출력 r: 접힘 이력(진폭 배율 1 기준). waterSurfacePS가 수심 감쇠 배율을 곱해 마루 거품 덮임으로 바꾼다.
// 출력 g: 항적 거품 덮임(R5c-3 → B2). 물에 잠겨 움직이는 부력 강체가 뱃머리 쪽 선체 접촉 띠와 고물 바로 뒤 난류 띠에 거품을 넣고,
// 감쇠가 느려 지나간 자리에 고물 난류 꼬리가 남는다. V자 팔 마루 거품은 항적 높이장 기울기로 물 PS가 넣는다(지속 없음). ba: 예약.
#include "common.hlsli" // waterLighting.hlsli가 commonData를 참조한다(이 셰이더는 읽지 않는다)
#include "oceanWaves.hlsli"
#include "unifiedWater.hlsli"

struct WaterFoamHistoryParams
{
    float2 Origin;     // 이번 버퍼 최소 정지 XZ(m)
    int2 Shift;        // 이번 원점 − 이전 원점(텍셀)
    float TexelSize;   // m
    float Time;        // 파도 시각(물 VS의 commonData.Time과 같은 값)
    float Decay;       // 이번 프레임 감쇠 배율 exp(−dt / 수명)
    uint HistoryValid; // 0이면 이전 값을 읽지 않는다(첫 프레임, 시간 되돌림)
    uint WakeSourceCount;
    float WakeDecay;   // 항적 감쇠 배율 exp(−dt / 항적 수명)
    float FadeStep;    // 이번 프레임 선형 감소량(두 채널 공통). 지수 감쇠만으로는 0에 닿지 않는다
    float Padding;
    float4 WakeSources[48]; // 원천마다 세 개: (xy 위치 XZ, z 반지름 m, w 잠긴 비율), (xy 수평 속도 m/s, z 흘수 m: 항적 높이장용, w 물에 대한 수평 상대 속력 m/s),
                            // (xy 선체 첫 축 XZ 방향, z 첫 축 반길이 m, w 직교 축 반길이 m). DeferredSceneInputs::MaxWaterWakeSources = 16
    float4 ImpactBounds;    // GPU PBF 실제 수면 접촉 맵(t12): xy 최소 월드 XZ(m), z 1/한변길이(m⁻¹, <=0이면 비활성), w 예약
};
ConstantBuffer<WaterFoamHistoryParams> gFoamParams : register(b0, space3);
Texture2D<float4> gPreviousFoam : register(t15, space3);
Texture2D<uint> gWaterImpact : register(t12, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gFoamOutput : register(u2, space3);

// Feature (4): 베이크된 2D RG16F 강 유속장(space4 Bindless) 샘플링 → 곡선 강을 따라 거품·항적 이류.
float2 SampleWaterRiverFlow(float2 worldXZ)
{
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    const float4 domain = waterLighting.RiverFlowDomain;
    const uint texIdx = waterLighting.RiverFlowTex;
    const float strength = waterLighting.RiverFlowStrength;
    if (domain.z <= 0.0f || texIdx == 0xFFFFFFFFu || strength <= 0.001f)
        return 0.0f.xx;
    const float2 local = (worldXZ - domain.xy) / domain.z;
    if (any(local <= 0.0f) || any(local >= 1.0f))
        return 0.0f.xx;
    uint w = 0u, h = 0u;
    g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].GetDimensions(w, h);
    if (w < 2u || h < 2u)
        return 0.0f.xx;
    const float2 p = local * float2(w, h) - 0.5f;
    const float2 f = frac(p);
    const int2 base = int2(floor(p));
    const int2 last = int2(int(w) - 1, int(h) - 1);
    const float2 v00 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base, 0, last), 0)).rg;
    const float2 v10 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 0), 0, last), 0)).rg;
    const float2 v01 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(0, 1), 0, last), 0)).rg;
    const float2 v11 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 1), 0, last), 0)).rg;
    const float edgeDist = min(min(local.x, 1.0f - local.x), min(local.y, 1.0f - local.y)) * domain.z;
    const float edgeFade = smoothstep(0.0f, 4.0f, edgeDist);
    return lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y) * (strength * edgeFade);
#else
    return 0.0f.xx;
#endif
}

float SampleGpuWaterImpact(float2 worldXZ)
{
    if (gFoamParams.ImpactBounds.z <= 0.0f)
        return 0.0f;
    const float2 uv = (worldXZ - gFoamParams.ImpactBounds.xy) * gFoamParams.ImpactBounds.z;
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
    return saturate(raw / 56.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint width, height;
    gFoamOutput.GetDimensions(width, height);
    if (dispatchId.x >= width || dispatchId.y >= height)
        return;

    const float2 restXZ = gFoamParams.Origin + (float2(dispatchId.xy) + 0.5f) * gFoamParams.TexelSize;
    // 텍셀보다 짧은 파도는 물 PS와 같은 해석적 페이드로 끈다(발자국 = 텍셀).
    const OceanSurface ocean = EvaluateOcean(restXZ, gFoamParams.Time, float2(gFoamParams.TexelSize, 0.0f),
        float2(0.0f, gFoamParams.TexelSize), 1.0f);
    const float fold = max(1.0f - ocean.Jacobian, 0.0f);

    // 항적(B2, 실제 배 항적의 두 부분 중 선체 쪽): 물에 대한 상대 속력 0.3 m/s부터 2.3 m/s까지 세지고 잠긴 비율을 곱한다.
    // - 선체 접촉 띠: 선체 타원 바깥 약 0.3배 폭. 물이 갈라지는 뱃머리에서 가장 세고 옆구리·고물로 갈수록 약하다.
    // - 고물 난류 띠: 고물 바로 뒤에 선체 폭만큼의 가우시안 폭으로 넣는다. 감쇠하며 남아 배 뒤로 곧은 난류 꼬리가 된다(cuRF 고물 거품과 같은 모델).
    // shortcut: 물체 위치를 정지 좌표로 본다(파도 수평 변위 무시), 꼬리 폭이 나이에 따라 넓어지지 않는다, 흐르는 물에서 꼬리가 떠내려가지 않는다.
    float wake = 0.0f;
    float2 radialOutflow = float2(0.0f, 0.0f);
    [loop]
    for (uint i = 0u; i < min(gFoamParams.WakeSourceCount, 16u); ++i)
    {
        const float4 shape = gFoamParams.WakeSources[i * 3u];
        const float4 motion = gFoamParams.WakeSources[i * 3u + 1u];
        const float4 hull = gFoamParams.WakeSources[i * 3u + 2u];
        // 세기는 물에 대한 상대 속력, 방향은 절대 속도로 정한다(파도에 실려 출렁이는 물체가 사방에 거품을 찍지 않게).
        const float strength = shape.w * saturate((motion.w - 0.3f) * 0.5f);
        const float speed = length(motion.xy);
        if (strength <= 0.0f)
            continue;
        const float2 offset = restXZ - shape.xy;
        const float2 hullSide = float2(-hull.y, hull.x);
        const float2 local = float2(dot(offset, hull.xy), dot(offset, hullSide)) / max(hull.zw, 0.1f);
        const float q = dot(local, local);
        // Phase Q1/Q4: 정지 원천(폭포 착수 지점)은 코어 거품 누적 + 360° 방사형 바깥 확산 유속(Radial Outflow) 생성
        if (speed < 1.0e-3f)
        {
            if (q < 2.6f)
            {
                const float n0 = WaterValueNoise2D(restXZ * 0.65f + float2(0.22f, -0.17f) * gFoamParams.Time);
                const float n1 = WaterValueNoise2D(restXZ * 1.65f - float2(0.31f, 0.24f) * gFoamParams.Time + 9.3f);
                const float organic = lerp(0.75f, 1.35f, n0 * 0.6f + n1 * 0.4f);
                const float plunge = 1.0f - smoothstep(0.10f, 1.85f, q * organic);
                // Preserve a soft, sparse outer film instead of a binary ellipse.
                const float breakup = lerp(0.40f, 1.0f, smoothstep(0.20f, 0.80f, n1));
                wake = max(wake, strength * plunge * lerp(breakup, 1.0f, plunge));
            }
            if (q > 0.04f && q < 7.5f)
            {
                const float dist = max(length(offset), 1.0e-3f);
                const float falloff = (1.0f - smoothstep(0.6f, 7.5f, q)) * smoothstep(0.04f, 0.35f, q);
                radialOutflow += (offset / dist) * (falloff * min(strength * 1.35f, 1.85f));
            }
            continue;
        }
        const float2 direction = motion.xy / speed;
        const float2 side = float2(-direction.y, direction.x);
        // 진행 방향·옆 방향으로 잰 선체 타원의 반지름(지지 거리)
        const float sternDistance = length(hull.zw * float2(dot(direction, hull.xy), dot(direction, hullSide)));
        const float halfWidth = length(hull.zw * float2(dot(side, hull.xy), dot(side, hullSide)));
        const float bow = saturate(0.2f + 0.8f * dot(offset, direction) / max(length(offset), 1.0e-3f));
        const float contact = smoothstep(1.7f, 1.0f, q) * bow;
        const float along = dot(offset, direction) + sternDistance; // 고물에서 앞쪽 +
        const float lateral = dot(offset, side);
        const float stern = smoothstep(-1.5f * halfWidth, -0.5f * halfWidth, along) * smoothstep(0.3f * halfWidth, 0.0f, along) *
            exp(-lateral * lateral / max(0.36f * halfWidth * halfWidth, 1.0e-3f));
        wake = max(wake, strength * max(contact, 0.8f * stern));
    }

    // Stage 2: GPU 실제 PBF 수면 접촉점 밀도장(t12) → 모든 분기 물줄기의 정확한 착수 거품·옥색 플룸 + 로컬 밀도 구배 기반 방사형 확산
    if (gFoamParams.ImpactBounds.z > 0.0f)
    {
        const float impactC = SampleGpuWaterImpact(restXZ);
        const float stepM = 0.85f;
        const float impactL = SampleGpuWaterImpact(restXZ + float2(-stepM, 0.0f));
        const float impactR = SampleGpuWaterImpact(restXZ + float2(stepM, 0.0f));
        const float impactD = SampleGpuWaterImpact(restXZ + float2(0.0f, -stepM));
        const float impactU = SampleGpuWaterImpact(restXZ + float2(0.0f, stepM));
        const float impactBlur = impactC * 0.40f + (impactL + impactR + impactD + impactU) * 0.15f;
        if (impactBlur > 0.008f)
        {
            const float n0 = WaterValueNoise2D(restXZ * 0.72f + float2(0.22f, -0.17f) * gFoamParams.Time);
            const float n1 = WaterValueNoise2D(restXZ * 1.85f - float2(0.31f, 0.24f) * gFoamParams.Time + 9.3f);
            const float organic = lerp(0.72f, 1.18f, n0 * 0.6f + n1 * 0.4f);
            const float gpuPlunge = saturate(impactBlur * 1.15f * organic);
            wake = max(wake, gpuPlunge);
        }
        // 밀도가 높은 착수 중심에서 바깥(낮은 밀도)으로 향하는 음의 구배 방향을 방사형 확산 유속으로 사용
        const float2 negGrad = float2(impactL - impactR, impactD - impactU);
        const float gradLen = length(negGrad);
        if (gradLen > 0.012f)
        {
            const float outMag = clamp(gradLen * 2.8f, 0.0f, 1.95f);
            radialOutflow += (negGrad / gradLen) * outMag;
        }
    }

    float4 previous = 0.0f;
    const int2 source = int2(dispatchId.xy) + gFoamParams.Shift;
    if (gFoamParams.HistoryValid != 0u)
    {
        // U1 + Phase Q4 + Feature (4): Combine plunge radial outflow, curl-noise swirl, and baked river flow velocity.
        const float2 curlVel = EvaluateUnifiedCurlNoise(restXZ, gFoamParams.Time) * 0.35f;
        const float2 riverVel = SampleWaterRiverFlow(restXZ);
        float2 advectVel = radialOutflow + curlVel + riverVel;
        // 2D 해안선 SDF: 거품 흐름이 절벽·바위를 뚫지 않고 벽면에서 반사 및 접선 방향으로 우회하도록 보정
        const float4 shore = SampleWaterShoreSdf(restXZ);
        if (shore.w > 0.01f && shore.x < 3.5f)
        {
            const float wallProx = smoothstep(3.5f, 0.0f, max(shore.x, 0.0f)) * shore.w;
            const float inward = dot(advectVel, shore.yz);
            if (inward < 0.0f)
                advectVel -= shore.yz * (inward * (1.0f + 0.45f * wallProx));
            // 벽 바로 앞에서는 미세한 바깥쪽 반사 밀어냄으로 거품 띠가 절벽 안쪽에 고이지 않게 함
            if (shore.x < 0.8f)
                advectVel += shore.yz * (0.35f * wallProx);
        }
        const float advectLen = length(advectVel);
        if (advectLen > 1.0e-3f)
        {
            // FadeStep = fadeRate(0.05) * dt → dt 복원(상수 버퍼 ABI 불변)
            const float approxDt = clamp(gFoamParams.FadeStep * 20.0f, 0.0f, 0.05f);
            const float2 advectTexels = (advectVel * approxDt) / max(gFoamParams.TexelSize, 0.05f);
            const float2 p = float2(source) - advectTexels;
            const int2 base = int2(floor(p));
            const float2 f = frac(p);
            const int2 last = int2(int(width) - 1, int(height) - 1);
            if (all(base >= 0) && base.x < last.x && base.y < last.y)
            {
                const float4 a = gPreviousFoam.Load(int3(base, 0));
                const float4 b = gPreviousFoam.Load(int3(base + int2(1, 0), 0));
                const float4 c = gPreviousFoam.Load(int3(base + int2(0, 1), 0));
                const float4 d = gPreviousFoam.Load(int3(base + int2(1, 1), 0));
                previous = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
            }
        }
        else if (all(source >= 0) && source.x < (int)width && source.y < (int)height)
        {
            previous = gPreviousFoam.Load(int3(source, 0));
        }
    }
    // 선형 감소를 함께 빼야 값이 실제로 0이 된다. 지수 감쇠만 쓰면 남은 작은 값도 PS의 거품 덮임(× 20)에서 점으로 오래 보이고,
    // 프레임 시간이 짧으면 한 프레임 감소량이 RGBA16F 반올림 오차보다 작아 값이 줄지 않는다.
    const float2 decayed = previous.rg * float2(gFoamParams.Decay, gFoamParams.WakeDecay) - gFoamParams.FadeStep;
    const float nextCrest = max(fold, decayed.x);
    const float nextWake = max(wake, decayed.y);
    // b: multi-channel splash/turbulence persistence, a: normalized foam age/density indicator
    const float nextSplash = max(wake * 0.75f, previous.b * gFoamParams.WakeDecay - gFoamParams.FadeStep);
    const float foamAge = saturate(max(nextCrest, max(nextWake, nextSplash)));
    gFoamOutput[dispatchId.xy] = float4(nextCrest, nextWake, nextSplash, foamAge);
}
