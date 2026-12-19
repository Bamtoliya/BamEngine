#include "fluidSimulation.hlsli"

Texture3D<float4> gVelocityIn    : register(t0, space3);
Texture3D<float2> gDensityTempIn : register(t1, space3);

[[vk::image_format("rgba16f")]]
RWTexture3D<float4> gVelocityOut    : register(u2, space3);
[[vk::image_format("rg16f")]]
RWTexture3D<float2> gDensityTempOut : register(u3, space3);

float3 SampleVelocity(int3 coord)
{
    return gVelocityIn.Load(int4(ClampFluidCoord(coord), 0)).xyz;
}

float3 ComputeCurl(int3 c)
{
    float3 vL = SampleVelocity(c + int3(-1, 0, 0));
    float3 vR = SampleVelocity(c + int3( 1, 0, 0));
    float3 vD = SampleVelocity(c + int3( 0,-1, 0));
    float3 vU = SampleVelocity(c + int3( 0, 1, 0));
    float3 vB = SampleVelocity(c + int3( 0, 0,-1));
    float3 vF = SampleVelocity(c + int3( 0, 0, 1));

    float dwz_dy = 0.5f * (vU.z - vD.z);
    float dwy_dz = 0.5f * (vF.y - vB.y);
    float dwx_dz = 0.5f * (vF.x - vB.x);
    float dwz_dx = 0.5f * (vR.z - vL.z);
    float dwy_dx = 0.5f * (vR.y - vL.y);
    float dwx_dy = 0.5f * (vU.x - vD.x);

    return float3(dwz_dy - dwy_dz, dwx_dz - dwz_dx, dwy_dx - dwx_dy);
}

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!IsInsideFluidGrid(id))
        return;

    int3 c = int3(id);
    float3 vel = (ResetFlag != 0u) ? float3(0.0f, 0.0f, 0.0f) : gVelocityIn.Load(int4(c, 0)).xyz;
    float2 dtState = (ResetFlag != 0u) ? float2(0.0f, 0.0f) : gDensityTempIn.Load(int4(c, 0)).xy;

    // 1. 분출원(Source) 시간 변화 3D 난류 변조 밀도/온도 주입 + 초기 와류 시드
    float3 localPos = VoxelToLocalPos(id);
    float3 fromSource = localPos - SourceOffset;
    float dist = length(fromSource);
    float radius = max(SourceRadius, 0.05f);
    if (InjectionRate > 0.0f && dist < radius * 2.1f)
    {
        float normDist = dist / radius;
        float weight = exp(-normDist * normDist * 2.2f);
        float3 noiseCoord = localPos * (1.45f / max(radius, 0.5f)) + float3(ElapsedTime * 0.45f, -ElapsedTime * 1.65f, ElapsedTime * 0.35f);
        float n0 = FluidValueNoise3D(noiseCoord);
        float n1 = FluidValueNoise3D(noiseCoord * 2.17f + float3(7.3f, 3.1f, 11.7f));
        float clump = lerp(0.35f, 1.65f, saturate(n0 * 0.65f + n1 * 0.35f));

        float inject = InjectionRate * DeltaTime * weight * clump;
        dtState.x = min(dtState.x + inject, 4.0f);
        dtState.y = min(dtState.y + inject * 1.25f, 4.0f);

        // 층류 기둥 방지를 위한 초기 횡방향 난류·와류 시드
        float3 swirl = float3(
            FluidValueNoise3D(noiseCoord + float3(13.1f, 2.7f, 5.3f)) - 0.5f,
            0.35f * (n0 - 0.35f),
            FluidValueNoise3D(noiseCoord + float3(4.9f, 17.3f, 9.1f)) - 0.5f);
        vel += swirl * (weight * (1.6f + 0.6f * Vorticity) * DeltaTime);
    }

    // 2. 온도 기반 수직 부력
    vel.y += Buoyancy * dtState.y * DeltaTime;

    // 3. 씬 바람 외력 (+windDir 볼륨 로컬 변환 가속도)
    float smokeMask = saturate(dtState.x * 2.0f + 0.12f);
    vel += LocalWindAccel * (smokeMask * DeltaTime);

    // 4. Vorticity Confinement (수치 소산으로 사라지는 소용돌이 말림 복원)
    if (ResetFlag == 0u && Vorticity > 1e-4f && id.x > 0u && id.y > 0u && id.z > 0u &&
        id.x + 1u < GridSize.x && id.y + 1u < GridSize.y && id.z + 1u < GridSize.z)
    {
        float3 omegaC = ComputeCurl(c);
        float wL = length(ComputeCurl(c + int3(-1, 0, 0)));
        float wR = length(ComputeCurl(c + int3( 1, 0, 0)));
        float wD = length(ComputeCurl(c + int3( 0,-1, 0)));
        float wU = length(ComputeCurl(c + int3( 0, 1, 0)));
        float wB = length(ComputeCurl(c + int3( 0, 0,-1)));
        float wF = length(ComputeCurl(c + int3( 0, 0, 1)));

        float3 grad = 0.5f * float3(wR - wL, wU - wD, wF - wB);
        float gradLen = length(grad);
        if (gradLen > 1e-5f)
        {
            float3 n = grad / gradLen;
            vel += cross(n, omegaC) * (Vorticity * 2.2f * DeltaTime);
        }
    }

    // 5. 인터랙터/이동 물체 속도 교란 (연기 가르기 + 와류 생성)
    const uint interactors = min(InteractorCount, MAX_FLUID_INTERACTORS);
    [loop]
    for (uint i = 0u; i < interactors; ++i)
    {
        float3 iPos = Interactors[i].LocalPositionAndRadius.xyz;
        float iRadius = max(Interactors[i].LocalPositionAndRadius.w, 0.05f);
        float3 iVel = Interactors[i].LocalVelocityAndStrength.xyz;
        float iStrength = saturate(Interactors[i].LocalVelocityAndStrength.w);

        float3 offset = localPos - iPos;
        float iDist = length(offset);
        if (iDist < iRadius * 1.65f && iStrength > 1e-4f)
        {
            float falloff = 1.0f - smoothstep(iRadius * 0.25f, iRadius * 1.65f, iDist);
            float3 pushDir = (iDist > 1e-4f) ? (offset / iDist) : float3(0.0f, 1.0f, 0.0f);
            float iSpeed = length(iVel);
            float3 impulse = iVel * 1.45f + pushDir * (2.6f + iSpeed * 0.85f);
            vel += impulse * (falloff * iStrength * DeltaTime * 6.0f);

            // 물체 중심부 연기를 밀어내어 통과 궤적이 갈라지게 처리
            float coreMask = 1.0f - smoothstep(0.0f, iRadius * 0.95f, iDist);
            dtState.x *= lerp(1.0f, 0.65f, coreMask * iStrength);
        }
    }

    // 속도 폭주 방지 및 바닥 Solid 경계
    float maxSpeed = 28.0f;
    float speed = length(vel);
    if (speed > maxSpeed)
        vel *= (maxSpeed / speed);
    if (id.y == 0u)
        vel.y = max(vel.y, 0.0f);

    dtState = max(dtState, float2(0.0f, 0.0f));

    gVelocityOut[id] = float4(vel, 0.0f);
    gDensityTempOut[id] = dtState;
}
