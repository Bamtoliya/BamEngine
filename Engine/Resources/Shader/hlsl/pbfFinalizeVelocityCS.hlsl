#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWByteAddressBuffer gHashGrid : register(u1, space3);
// R = 로컬 지형 높이(TerrainY), G = 로컬 호수/바다 수면 높이(WaterY, 물 없음 = -1e5f)
Texture2D<float2> gTerrainHeight : register(t0, space3);
SamplerState gLinearClamp : register(s0, space1);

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
    float age = p.PositionAndAge.w;
    float3 prevVel = p.VelocityAndFoam.xyz;
    float invDt = (DeltaTime > 1e-5f) ? (1.0f / DeltaTime) : 0.0f;
    float3 vel = (newPos - oldPos) * invDt;

    // Phase Q1: 지형 충돌 vs 호수 수면 흡수(Absorption) & 선택적 Splash 분기
    bool hasWaterSurface = false;
    float waterSurfaceY = -1.0e5f;
    if ((Flags & PBF_FLAG_TERRAIN_COLLISION) != 0u && (Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u)
    {
        float2 hUV = saturate(newPos.xz / max(BoundsHalfExtents.xz * 2.0f, float2(0.1f, 0.1f)) + 0.5f);
        float2 sampled = gTerrainHeight.SampleLevel(gLinearClamp, hUV, 0.0f);
        if (sampled.y > sampled.x + 0.02f)
        {
            hasWaterSurface = true;
            waterSurfaceY = sampled.y;
        }
    }

    float splashBoost = 0.0f;
    float waterHitMarker = 0.0f;

    // 0. 씬 ColliderComponent 장애물(바위/기둥/벽) 표면 충돌 속도 응답: 접선 미끄러짐 + 고속 충돌 사방 비산(Splash) + 거품
    if ((Flags & PBF_FLAG_COLLIDER_COLLISION) != 0u)
    {
        const uint obstacles = min(ObstacleCount, PBF_MAX_OBSTACLES);
        [loop]
        for (uint o = 0u; o < obstacles; ++o)
        {
            float3 obsNormal;
            float sdf = EvaluatePbfObstacleSdf(Obstacles[o], newPos, obsNormal);
            if (sdf <= ParticleRadius * 1.45f)
            {
                float3 obsVel = Obstacles[o].VelocityAndFriction.xyz;
                float friction = saturate(Obstacles[o].VelocityAndFriction.w);
                float3 relPrev = prevVel - obsVel;
                float approachSpeed = -dot(relPrev, obsNormal);

                float3 relVel = vel - obsVel;
                float vn = dot(relVel, obsNormal);
                float3 vTan = relVel - obsNormal * vn;
                // 표면 마찰에 따라 접선 흐름 유지 (물이 바위 표면을 타고 매끄럽게 갈라짐)
                vTan *= max(0.25f, 1.0f - friction * 0.45f);
                float bounceVn = max(vn, 0.0f);

                if (approachSpeed > 2.0f)
                {
                    uint obsSeed = idx ^ (FrameSeed * 2246822519u) ^ (o * 3266489917u);
                    float ang = PbfRand01(obsSeed, 0u) * 6.2831853f;
                    float3 refAxis = (abs(obsNormal.y) < 0.9f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
                    float3 t1 = normalize(cross(obsNormal, refAxis));
                    float3 t2 = cross(obsNormal, t1);
                    float radialMag = (0.30f + 0.70f * PbfRand01(obsSeed, 1u)) * min(approachSpeed * 0.36f, 4.2f);
                    float bounceMag = (0.14f + 0.34f * PbfRand01(obsSeed, 2u)) * min(approachSpeed * 0.28f, 2.8f);
                    vTan += (t1 * cos(ang) + t2 * sin(ang)) * radialMag;
                    bounceVn = max(bounceVn, bounceMag);
                    splashBoost = max(splashBoost, saturate((approachSpeed - 1.5f) * 0.20f));
                }

                vel = obsVel + vTan + obsNormal * bounceVn;
            }
        }
    }

    if (hasWaterSurface)
    {
        // Phase Q3: 호수 수면에 닿은 SSFR 본체 입자는 점박이 Splash로 튀지 않고 100% 부드럽게 수면 속으로 흡수·소멸
        // 수면 접촉 시 PredictedPosAndLambda.w에 -999.0f 마커를 남겨 pbfWhitewaterSimCS가 1cm 오차 없이
        // 실제 물 접촉 좌표에서 Splash와 Mist를 직접 스폰하도록 연결한다.
        bool enteringWater = (oldPos.y >= waterSurfaceY - 0.06f) && (newPos.y <= waterSurfaceY + ParticleRadius * 1.1f) && (prevVel.y < -1.2f);
        if (enteringWater)
        {
            vel *= 0.35f;
            age = min(age, 0.12f);
            splashBoost = saturate(-prevVel.y * 0.09f);
            waterHitMarker = -999.0f;
        }
        else if (newPos.y <= waterSurfaceY + ParticleRadius * 0.6f)
        {
            vel *= max(0.0f, 1.0f - DeltaTime * 6.5f);
            age -= DeltaTime * 7.5f;
            if (age > 0.0f)
                waterHitMarker = -999.0f;
        }
    }
    else
    {
        // 바위/지형 바닥 고속 충돌: 기존 상향 + 방사형 물보라(Splash) 반발 및 거품 유지
        float impactDrop = max(0.0f, -prevVel.y - max(-vel.y, 0.0f));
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

    p.PositionAndAge = float4(newPos, (age <= 0.0f) ? -1.0f : age);
    p.PredictedPosAndLambda.w = waterHitMarker;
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
