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
    float invDt = (DeltaTime > 1e-5f) ? (1.0f / DeltaTime) : 0.0f;
    float3 vel = (newPos - oldPos) * invDt;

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

    // Whitewater 에너지(0..1): 고속 낙하 + 이웃 속도 차가 큰 충돌/비산 영역에서 급증
    float foam = p.VelocityAndFoam.w * max(0.0f, 1.0f - DeltaTime * 1.4f);
    if ((Flags & PBF_FLAG_WHITEWATER) != 0u)
    {
        float avgDiff = (neighborCount > 0u) ? (speedDiffSum / float(neighborCount)) : 0.0f;
        float energy = saturate((avgDiff - 1.8f) * 0.25f) * saturate((speed - 1.2f) * 0.25f);
        foam = saturate(foam + energy * DeltaTime * 4.0f);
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
