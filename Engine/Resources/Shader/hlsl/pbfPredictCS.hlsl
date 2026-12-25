#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);

bool IsInSpawnRing(uint idx)
{
    if (SpawnCount == 0u || MaxParticles == 0u)
        return false;
    uint offset = (idx + MaxParticles - (SpawnStartIndex % MaxParticles)) % MaxParticles;
    return offset < SpawnCount;
}

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    if ((Flags & PBF_FLAG_RESET) != 0u)
    {
        GpuFluidParticleState emptyState;
        emptyState.PositionAndAge = float4(0.0f, 0.0f, 0.0f, -1.0f);
        emptyState.PredictedPosAndLambda = float4(0.0f, 0.0f, 0.0f, 0.0f);
        emptyState.VelocityAndFoam = float4(0.0f, 0.0f, 0.0f, 0.0f);
        emptyState.ColorAndRadius = float4(LiquidColor, ParticleRadius);
        gParticles[idx] = emptyState;
        return;
    }

    GpuFluidParticleState p = gParticles[idx];

    // 1. 순환 방출원 스폰
    if (IsInSpawnRing(idx))
    {
        uint seed = idx ^ (FrameSeed * 2654435761u);
        float rx = PbfRand01(seed, 0u) * 2.0f - 1.0f;
        float ry = PbfRand01(seed, 1u) * 2.0f - 1.0f;
        float rz = PbfRand01(seed, 2u) * 2.0f - 1.0f;
        float3 localOffset = float3(rx, ry, rz) * EmitterHalfExtents;

        if (EmitterShape == PBF_EMITTER_NOZZLE)
        {
            float angle = PbfRand01(seed, 3u) * 6.2831853f;
            float rad = sqrt(PbfRand01(seed, 4u)) * max(EmitterHalfExtents.x, 0.05f);
            localOffset = float3(cos(angle) * rad, ry * EmitterHalfExtents.y * 0.25f, sin(angle) * rad);
        }
        else if (EmitterShape == PBF_EMITTER_SPHERE)
        {
            float3 dir = normalize(float3(rx, ry, rz) + float3(0.0f, 1e-4f, 0.0f));
            float rad = pow(PbfRand01(seed, 5u), 1.0f / 3.0f);
            localOffset = dir * rad * EmitterHalfExtents;
        }

        const bool cohesiveBlob = (Flags & PBF_FLAG_COHESIVE_BLOB) != 0u;
        float3 jitterVel = cohesiveBlob ? float3(0.0f, 0.0f, 0.0f) : float3(
            PbfRand01(seed, 6u) - 0.5f,
            PbfRand01(seed, 7u) - 0.5f,
            PbfRand01(seed, 8u) - 0.5f) * 0.65f;
        const float3 spawnVel = cohesiveBlob ? float3(0.0f, 0.0f, 0.0f) : (InitialVelocity + jitterVel);
        const float3 predVel = cohesiveBlob ? float3(0.0f, 0.0f, 0.0f) : (spawnVel + (GravityLocal + LocalWindAccel) * DeltaTime);
        // 프레임 내 연속 방출(sub-frame offset) + 스폰 첫 프레임 예측 전진:
        // PredictedPos == Position으로 두면 같은 프레임 FinalizeVelocity의 (newPos - oldPos)/dt가 InitialVelocity를 0으로 지워버린다.
        const float subFrame = cohesiveBlob ? 0.0f : PbfRand01(seed, 10u);
        const float3 spawnPos = EmitterOffset + localOffset + spawnVel * (subFrame * DeltaTime);

        p.PositionAndAge = float4(spawnPos, cohesiveBlob ? 99999.0f : (6.0f + PbfRand01(seed, 9u) * 2.5f));
        p.PredictedPosAndLambda = float4(spawnPos + predVel * DeltaTime, 0.0f);
        p.VelocityAndFoam = float4(spawnVel, 0.0f);
        p.ColorAndRadius = float4(LiquidColor, ParticleRadius);
        gParticles[idx] = p;
        return;
    }

    const bool cohesiveBlob = (Flags & PBF_FLAG_COHESIVE_BLOB) != 0u;
    float age = p.PositionAndAge.w;
    if (age < 0.0f)
        return;

    if (!cohesiveBlob)
    {
        age -= DeltaTime;
        if (age < 0.0f)
        {
            p.PositionAndAge.w = -1.0f;
            gParticles[idx] = p;
            return;
        }
    }

    float3 pos = p.PositionAndAge.xyz;
    float3 vel = p.VelocityAndFoam.xyz;

    // 2. 중력 + 씬 바람 외력 (+ 응집 슬라임 블롭 모드: 중심 탄성 앵커 + 점성 감쇠)
    vel += (GravityLocal + LocalWindAccel) * DeltaTime;
    if (cohesiveBlob)
    {
        if (BlobAnchorStiffness > 0.0f)
        {
            vel += ((EmitterOffset - pos) * BlobAnchorStiffness + (InitialVelocity - vel) * 2.2f) * DeltaTime;
        }
        vel *= exp(-1.6f * DeltaTime);
    }

    // 3. 인터랙터 이동 충격량
    const uint interactors = min(InteractorCount, PBF_MAX_INTERACTORS);
    [loop]
    for (uint i = 0u; i < interactors; ++i)
    {
        float3 iPos = Interactors[i].LocalPositionAndRadius.xyz;
        float iRadius = max(Interactors[i].LocalPositionAndRadius.w, 0.05f);
        float3 iVel = Interactors[i].LocalVelocityAndStrength.xyz;
        float iStr = saturate(Interactors[i].LocalVelocityAndStrength.w);

        float3 offset = pos - iPos;
        float dist = length(offset);
        if (dist < iRadius * 1.5f && iStr > 1e-4f)
        {
            float falloff = 1.0f - smoothstep(iRadius * 0.3f, iRadius * 1.5f, dist);
            float3 pushDir = (dist > 1e-4f) ? (offset / dist) : float3(0.0f, 1.0f, 0.0f);
            vel += (iVel * 1.2f + pushDir * 3.5f) * (falloff * iStr * DeltaTime * 5.0f);
        }
    }

    float3 predPos = pos + vel * DeltaTime;
    p.PositionAndAge.w = age;
    p.PredictedPosAndLambda = float4(predPos, 0.0f);
    p.VelocityAndFoam.xyz = vel;
    p.ColorAndRadius = float4(LiquidColor, ParticleRadius);
    gParticles[idx] = p;
}
