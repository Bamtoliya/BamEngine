#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWByteAddressBuffer gHashGrid : register(u1, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    if (p.PositionAndAge.w < 0.0f)
        return;

    float3 oldPos = p.PositionAndAge.xyz;
    float3 newPos = p.PredictedPosAndLambda.xyz;
    float3 prevVel = p.VelocityAndFoam.xyz;
    float invDt = (DeltaTime > 1e-5f) ? (1.0f / DeltaTime) : 0.0f;
    float3 vel = (newPos - oldPos) * invDt;

    // 바닥/호수 수면 고속 충돌 감지: 하강 속도가 급격히 꺾이면 상향 + 방사형 물보라(Splash) 반발 및 거품 폭발
    float impactDrop = max(0.0f, -prevVel.y - max(-vel.y, 0.0f));
    float splashBoost = 0.0f;
    if (impactDrop > 2.2f && prevVel.y < -2.5f)
    {
        uint splashSeed = idx ^ (FrameSeed * 1597334677u);
        float angle = PbfRand01(splashSeed, 0u) * 6.2831853f;
        float radialMag = (0.35f + 0.65f * PbfRand01(splashSeed, 1u)) * min(impactDrop * 0.42f, 4.5f);
        float upMag = (0.18f + 0.42f * PbfRand01(splashSeed, 2u)) * min(impactDrop * 0.35f, 3.2f);
        vel.x += cos(angle) * radialMag;
        vel.z += sin(angle) * radialMag;
        vel.y = max(vel.y, upMag);
        splashBoost = saturate(impactDrop * 0.18f);
    }

    // XSPH 점성 및 Whitewater(물보라/거품) 난류 에너지 계산
    int3 baseCell = PbfPosToCell(newPos);
    float h = KernelRadius;
    float hSq = h * h;
    float3 xsphSum = float3(0.0f, 0.0f, 0.0f);
    float speedDiffSum = 0.0f;
    uint neighborCount = 0u;

    [loop]
    for (int dz = -1; dz <= 1; ++dz)
    {
        [loop]
        for (int dy = -1; dy <= 1; ++dy)
        {
            [loop]
            for (int dx = -1; dx <= 1; ++dx)
            {
                uint bucket = PbfHashCell(baseCell + int3(dx, dy, dz));
                uint neighbor = gHashGrid.Load(bucket * 4u);
                uint visited = 0u;

                [loop]
                while (neighbor != PBF_INVALID_INDEX && visited < PBF_MAX_NEIGHBORS_PER_CELL)
                {
                    if (neighbor != idx)
                    {
                        float3 posJ = gParticles[neighbor].PredictedPosAndLambda.xyz;
                        float3 diff = newPos - posJ;
                        float rSq = dot(diff, diff);
                        if (rSq < hSq)
                        {
                            float3 velJ = gParticles[neighbor].VelocityAndFoam.xyz;
                            float w = PbfPoly6(rSq, hSq);
                            xsphSum += (velJ - vel) * w;
                            speedDiffSum += length(velJ - vel);
                            ++neighborCount;
                        }
                    }

                    neighbor = gHashGrid.Load((HashTableSize + neighbor) * 4u);
                    ++visited;
                }
            }
        }
    }

    vel += xsphSum * (Viscosity * ParticleMass / max(RestDensity, 1.0f));

    // 최대 속력 제한
    float speed = length(vel);
    const float maxSpeed = 35.0f;
    if (speed > maxSpeed)
        vel *= (maxSpeed / speed);

    // Whitewater 에너지(0..1): 수면 충돌 Splash + 고속 낙하 난류 영역에서 거품 생성 (수면 퍼짐 후 빠르게 투명 물로 복귀)
    float foam = p.VelocityAndFoam.w * max(0.0f, 1.0f - DeltaTime * 1.45f);
    if ((Flags & PBF_FLAG_WHITEWATER) != 0u)
    {
        float avgDiff = (neighborCount > 0u) ? (speedDiffSum / float(neighborCount)) : 0.0f;
        float energy = saturate((avgDiff - 1.5f) * 0.25f) * saturate((speed - 1.2f) * 0.22f);
        foam = saturate(max(foam + energy * DeltaTime * 4.5f, splashBoost));
    }
    else
    {
        foam = 0.0f;
    }

    p.PositionAndAge.xyz = newPos;
    p.VelocityAndFoam = float4(vel, foam);

    // Open 경계 모드에서 측면/상단 볼륨 밖으로 자연 유출된 입자는 소멸시켜 투명 벽 쌓임 방지
    if ((Flags & PBF_FLAG_CONTAIN_IN_BOX) == 0u)
    {
        float3 outerLimit = BoundsHalfExtents * 1.04f;
        if (abs(newPos.x) > outerLimit.x || abs(newPos.z) > outerLimit.z || newPos.y > outerLimit.y)
            p.PositionAndAge.w = -1.0f;
    }
    gParticles[idx] = p;
}
