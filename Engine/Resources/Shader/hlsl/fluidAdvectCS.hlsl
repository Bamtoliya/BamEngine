#include "fluidSimulation.hlsli"

Texture3D<float4> gVelocityIn    : register(t0, space3);
Texture3D<float2> gDensityTempIn : register(t1, space3);
SamplerState      gLinearClamp   : register(s0, space1);

[[vk::image_format("rgba16f")]]
RWTexture3D<float4> gVelocityOut    : register(u2, space3);
[[vk::image_format("rg16f")]]
RWTexture3D<float2> gDensityTempOut : register(u3, space3);

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!IsInsideFluidGrid(id))
        return;

    int3 c = int3(id);
    float3 uvw = (float3(id) + 0.5f) * InvGridSize;
    float3 vel = gVelocityIn.Load(int4(c, 0)).xyz;

    // 로컬 박스 전체 크기(2 * BoundsHalfExtents) 대비 UVW 역추적
    float3 domainSize = max(BoundsHalfExtents * 2.0f, float3(0.1f, 0.1f, 0.1f));
    float3 stepUVW = (vel * DeltaTime) / domainSize;
    float3 prevUVW = uvw - stepUVW;

    // 바닥(y=0)은 클램프, 나머지 5면은 Open 경계로 유출 허용
    bool outOfOpenBounds =
        prevUVW.x < 0.0f || prevUVW.x > 1.0f ||
        prevUVW.z < 0.0f || prevUVW.z > 1.0f ||
        prevUVW.y > 1.0f;

    float3 advectedVel = float3(0.0f, 0.0f, 0.0f);
    float2 advectedDT = float2(0.0f, 0.0f);
    if (!outOfOpenBounds)
    {
        float3 clampedPrev = saturate(prevUVW);
        advectedVel = gVelocityIn.SampleLevel(gLinearClamp, clampedPrev, 0.0f).xyz;
        advectedDT = gDensityTempIn.SampleLevel(gLinearClamp, clampedPrev, 0.0f).xy;

        // MacCormack / BFECC 2차 보정 + 8-이웃 Min/Max 클램핑으로 수치 소산 억제
        if (UseBFECC != 0u && ResetFlag == 0u)
        {
            float3 backUVW = saturate(clampedPrev + stepUVW);
            float3 curVel = vel;
            float2 curDT = gDensityTempIn.Load(int4(c, 0)).xy;

            float3 backVel = gVelocityIn.SampleLevel(gLinearClamp, backUVW, 0.0f).xyz;
            float2 backDT = gDensityTempIn.SampleLevel(gLinearClamp, backUVW, 0.0f).xy;

            float3 corrVel = advectedVel + 0.5f * (curVel - backVel);
            float2 corrDT = advectedDT + 0.5f * (curDT - backDT);

            // prevUVW 주변 8-이웃 범위로 클램프해 오버슈트/음수 진동 원천 차단
            float3 srcGrid = clampedPrev * float3(GridSize) - 0.5f;
            int3 baseCell = int3(floor(srcGrid));
            float3 minV = float3( 1e9f,  1e9f,  1e9f);
            float3 maxV = float3(-1e9f, -1e9f, -1e9f);
            float2 minD = float2( 1e9f,  1e9f);
            float2 maxD = float2(-1e9f, -1e9f);
            [unroll]
            for (int dz = 0; dz <= 1; ++dz)
            {
                [unroll]
                for (int dy = 0; dy <= 1; ++dy)
                {
                    [unroll]
                    for (int dx = 0; dx <= 1; ++dx)
                    {
                        int3 nc = ClampFluidCoord(baseCell + int3(dx, dy, dz));
                        float3 nv = gVelocityIn.Load(int4(nc, 0)).xyz;
                        float2 nd = gDensityTempIn.Load(int4(nc, 0)).xy;
                        minV = min(minV, nv);
                        maxV = max(maxV, nv);
                        minD = min(minD, nd);
                        maxD = max(maxD, nd);
                    }
                }
            }
            advectedVel = clamp(corrVel, minV, maxV);
            advectedDT = clamp(corrDT, minD, maxD);
        }
    }

    // 60fps 기준 프레임당 Dissipation을 dt 독립 감쇠로 변환
    float decay = pow(clamp(Dissipation, 0.5f, 1.0f), DeltaTime * 60.0f);
    float velDecay = pow(clamp(lerp(Dissipation, 1.0f, 0.45f), 0.5f, 1.0f), DeltaTime * 60.0f);
    float tempDecay = pow(clamp(Dissipation * 0.992f, 0.5f, 1.0f), DeltaTime * 60.0f);

    advectedVel *= velDecay;
    advectedDT.x = max(advectedDT.x * decay, 0.0f);
    advectedDT.y = max(advectedDT.y * tempDecay, 0.0f);

    // 5면 Open 경계 1복셀 외곽 소프트 유출
    if (id.x == 0u || id.x + 1u == GridSize.x ||
        id.z == 0u || id.z + 1u == GridSize.z ||
        id.y + 1u == GridSize.y)
    {
        advectedDT *= 0.85f;
    }

    if (id.y == 0u)
        advectedVel.y = max(advectedVel.y, 0.0f);

    gVelocityOut[id] = float4(advectedVel, 0.0f);
    gDensityTempOut[id] = advectedDT;
}
