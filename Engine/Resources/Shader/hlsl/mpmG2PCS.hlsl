#include "mpmFluid.hlsli"

RWStructuredBuffer<MpmParticle> gParticles : register(u0, space3);
RWByteAddressBuffer gGrid : register(u1, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= ParticleCount)
        return;

    MpmParticle p = gParticles[idx];
    if (p.PosMass.w <= 1e-6f)
        return;

    float3 pos = p.PosMass.xyz;
    float3 rel = clamp((pos - GridOriginWorld) * InvGridCellSize, 2.0f, float(MPM_GRID_DIM - 4u));
    int3 base = int3(floor(rel - 0.5f));
    float3 fx = rel - float3(base);

    float3 w[3];
    w[0] = 0.5f * (1.5f - fx) * (1.5f - fx);
    w[1] = 0.75f - (fx - 1.0f) * (fx - 1.0f);
    w[2] = 0.5f * (fx - 0.5f) * (fx - 0.5f);

    float3 newVel = float3(0.0f, 0.0f, 0.0f);
    float3x3 newC = float3x3(0.0f, 0.0f, 0.0f,  0.0f, 0.0f, 0.0f,  0.0f, 0.0f, 0.0f);
    float invDx2 = 4.0f * InvGridCellSize * InvGridCellSize;

    [unroll]
    for (int gz = 0; gz < 3; ++gz)
    {
        [unroll]
        for (int gy = 0; gy < 3; ++gy)
        {
            [unroll]
            for (int gx = 0; gx < 3; ++gx)
            {
                float weight = w[gx].x * w[gy].y * w[gz].z;
                if (weight <= 1e-6f)
                    continue;

                uint3 cell = uint3(base + int3(gx, gy, gz));
                uint addr = MpmGridCellAddr(cell);
                uint4 raw = gGrid.Load4(addr);
                if (int(raw.x) <= 0)
                    continue;

                float3 gVel = float3(int(raw.y), int(raw.z), int(raw.w)) / MPM_FIXED_SCALE;
                float3 dpos = (float3(gx, gy, gz) - fx) * GridCellSize;

                newVel += weight * gVel;
                float3 scaledV = (weight * invDx2) * gVel;
                newC[0] += scaledV.x * dpos;
                newC[1] += scaledV.y * dpos;
                newC[2] += scaledV.z * dpos;
            }
        }
    }

    // 1. 수치 안정 클램프 + 변형 구배 F 갱신
    float vLen = length(newVel);
    if (!isfinite(vLen))
        newVel = float3(0.0f, 0.0f, 0.0f);
    else if (vLen > 36.0f)
        newVel *= (36.0f / vLen);

    newC[0] = clamp(newC[0], -70.0f, 70.0f);
    newC[1] = clamp(newC[1], -70.0f, 70.0f);
    newC[2] = clamp(newC[2], -70.0f, 70.0f);

    float3x3 F = float3x3(p.F0.xyz, p.F1.xyz, p.F2.xyz);
    float3x3 IplusDtC = float3x3(
        1.0f + SubDt * newC[0].x, SubDt * newC[0].y, SubDt * newC[0].z,
        SubDt * newC[1].x, 1.0f + SubDt * newC[1].y, SubDt * newC[1].z,
        SubDt * newC[2].x, SubDt * newC[2].y, 1.0f + SubDt * newC[2].z);
    F = mul(IplusDtC, F);

    float J = MpmDeterminant3x3(F);
    if (!isfinite(J) || J < 0.35f || J > 3.0f)
    {
        float safeJ = isfinite(J) ? clamp(J, 0.45f, 2.2f) : 1.0f;
        float iso = pow(safeJ, 1.0f / 3.0f);
        F = float3x3(iso, 0.0f, 0.0f,  0.0f, iso, 0.0f,  0.0f, 0.0f, iso);
    }

    // 2. 입자 이류 + 장애물 침투 0% 하드 클램프(벽·천장·바닥 관통 완전 방지)
    float3 newPos = pos + newVel * SubDt;
    const uint obstacles = min(ObstacleCount, MPM_MAX_OBSTACLES);
    const float particleMargin = GridCellSize * 0.28f;
    [loop]
    for (uint o = 0u; o < obstacles; ++o)
    {
        float3 obsNormal;
        float sdf = EvaluateMpmObstacleSdf(Obstacles[o], newPos, obsNormal);
        if (sdf < particleMargin)
        {
            newPos += obsNormal * (particleMargin - sdf);
            float vn = dot(newVel, obsNormal);
            if (vn < 0.0f)
                newVel -= obsNormal * vn;
        }
    }
    if ((Flags & MPM_FLAG_HAS_FLOOR_PLANE) != 0u && newPos.y < FloorPlaneY + particleMargin)
    {
        newPos.y = FloorPlaneY + particleMargin;
        newVel.y = max(newVel.y, 0.0f);
    }

    // 그리드 내부 안전 유지
    float3 minW = GridOriginWorld + GridCellSize * 2.5f;
    float3 maxW = GridOriginWorld + GridCellSize * float(MPM_GRID_DIM - 4u);
    newPos = clamp(newPos, minW, maxW);

    p.PosMass.xyz = newPos;
    p.VelVol.xyz = newVel;
    p.C0.xyz = newC[0];
    p.C1.xyz = newC[1];
    p.C2.xyz = newC[2];
    p.F0.xyz = F[0];
    p.F1.xyz = F[1];
    p.F2.xyz = F[2];
    gParticles[idx] = p;

    // 3. 최종 서브스텝에서 CPU 리드백용 실시간 COM·속도 통계 누적 (bytes 0..27)
    if ((Flags & MPM_FLAG_FINAL_SUBSTEP) != 0u)
    {
        float3 localFromOrigin = newPos - GridOriginWorld;
        uint dummy;
        gGrid.InterlockedAdd(0u, 1u, dummy);
        gGrid.InterlockedAdd(4u, asuint(int(round(localFromOrigin.x * MPM_STATS_SCALE))), dummy);
        gGrid.InterlockedAdd(8u, asuint(int(round(localFromOrigin.y * MPM_STATS_SCALE))), dummy);
        gGrid.InterlockedAdd(12u, asuint(int(round(localFromOrigin.z * MPM_STATS_SCALE))), dummy);
        gGrid.InterlockedAdd(16u, asuint(int(round(newVel.x * MPM_STATS_SCALE))), dummy);
        gGrid.InterlockedAdd(20u, asuint(int(round(newVel.y * MPM_STATS_SCALE))), dummy);
        gGrid.InterlockedAdd(24u, asuint(int(round(newVel.z * MPM_STATS_SCALE))), dummy);
    }
}
