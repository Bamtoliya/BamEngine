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
    float mass = p.PosMass.w;
    if (mass <= 1e-6f)
        return;

    float3 pos = p.PosMass.xyz;
    float3 vel = p.VelVol.xyz;
    float restVol = p.VelVol.w;

    float3x3 C = float3x3(p.C0.xyz, p.C1.xyz, p.C2.xyz);
    float3x3 F = float3x3(p.F0.xyz, p.F1.xyz, p.F2.xyz);

    // 1. 비뉴턴 전단 농화(Shear-Thickening): 급격한 변형률 속도(||sym(C)||_F)에 비례해 강성 증가, 이완 감소
    float3x3 symC = 0.5f * (C + transpose(C));
    float shearRate = sqrt(
        dot(symC[0], symC[0]) +
        dot(symC[1], symC[1]) +
        dot(symC[2], symC[2]));
    float thickenFactor = 1.0f + ShearThickening * min(shearRate * 0.12f, 4.5f);

    // 2. Maxwell 점탄성 이완: 편차 변형(모양 기억)을 PlasticityRelaxation 속도로 부피 보존 등방 상태(J^(1/3) * I)로 이완
    float J = MpmDeterminant3x3(F);
    if (!isfinite(J) || J < 0.35f || J > 3.0f)
    {
        float safeJ = isfinite(J) ? clamp(J, 0.45f, 2.2f) : 1.0f;
        float iso = pow(safeJ, 1.0f / 3.0f);
        F = float3x3(iso, 0.0f, 0.0f,  0.0f, iso, 0.0f,  0.0f, 0.0f, iso);
        J = safeJ;
    }

    float effRelax = PlasticityRelaxation / max(thickenFactor, 1.0f);
    if (effRelax > 1e-4f)
    {
        float relaxAlpha = saturate(1.0f - exp(-effRelax * SubDt));
        float iso = pow(J, 1.0f / 3.0f);
        float3x3 isoMat = float3x3(iso, 0.0f, 0.0f,  0.0f, iso, 0.0f,  0.0f, 0.0f, iso);
        F = F + (isoMat - F) * relaxAlpha;
        J = clamp(MpmDeterminant3x3(F), 0.35f, 3.0f);
    }

    // 3. SVD-Free Neo-Hookean Kirchhoff 응력: tau = mu*(F*F^T - I) + lambda*ln(J)*I + eta*(C + C^T)
    float muEff = MuLame * thickenFactor;
    float lambdaEff = LambdaLame * lerp(1.0f, thickenFactor, 0.5f);
    float3x3 FFT = mul(F, transpose(F));
    float3x3 eye = float3x3(1.0f, 0.0f, 0.0f,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 1.0f);
    float3x3 tau = muEff * (FFT - eye) + (lambdaEff * log(J)) * eye + (Viscosity * 200.0f) * (2.0f * symC);

    // 4. MLS-MPM Stress + APIC Affine Momentum: Q = (-4 * dt * V0 / dx^2) * tau + m * C
    float stressScale = -4.0f * SubDt * restVol * InvGridCellSize * InvGridCellSize;
    float3x3 Q = stressScale * tau + mass * C;

    // 셰이더 내부 응력/기포 시각화용 편차 변형량 기록
    float3x3 dev = FFT - eye;
    float strainVis = saturate(sqrt(dot(dev[0], dev[0]) + dot(dev[1], dev[1]) + dot(dev[2], dev[2])) * 0.45f);
    p.C0.w = strainVis;
    p.F0.xyz = F[0];
    p.F1.xyz = F[1];
    p.F2.xyz = F[2];
    gParticles[idx] = p;

    // 5. Quadratic B-Spline 3x3x3 스텐실로 그리드에 질량·운동량 분산
    float3 rel = clamp((pos - GridOriginWorld) * InvGridCellSize, 2.0f, float(MPM_GRID_DIM - 4u));
    int3 base = int3(floor(rel - 0.5f));
    float3 fx = rel - float3(base);

    float3 w[3];
    w[0] = 0.5f * (1.5f - fx) * (1.5f - fx);
    w[1] = 0.75f - (fx - 1.0f) * (fx - 1.0f);
    w[2] = 0.5f * (fx - 0.5f) * (fx - 0.5f);

    uint dummy;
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

                float3 dpos = (float3(gx, gy, gz) - fx) * GridCellSize;
                float3 mom = weight * (mass * vel + mul(Q, dpos));
                float wm = weight * mass;

                uint3 cell = uint3(base + int3(gx, gy, gz));
                uint addr = MpmGridCellAddr(cell);

                int mInt = int(round(wm * MPM_FIXED_SCALE));
                int pxInt = int(round(clamp(mom.x, -4000.0f, 4000.0f) * MPM_FIXED_SCALE));
                int pyInt = int(round(clamp(mom.y, -4000.0f, 4000.0f) * MPM_FIXED_SCALE));
                int pzInt = int(round(clamp(mom.z, -4000.0f, 4000.0f) * MPM_FIXED_SCALE));

                gGrid.InterlockedAdd(addr + 0u, asuint(mInt), dummy);
                gGrid.InterlockedAdd(addr + 4u, asuint(pxInt), dummy);
                gGrid.InterlockedAdd(addr + 8u, asuint(pyInt), dummy);
                gGrid.InterlockedAdd(addr + 12u, asuint(pzInt), dummy);
            }
        }
    }
}
