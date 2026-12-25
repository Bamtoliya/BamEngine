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

    float3 posI = p.PredictedPosAndLambda.xyz;
    float lambdaI = p.PredictedPosAndLambda.w;
    int3 baseCell = PbfPosToCell(posI);

    float h = KernelRadius;
    float hSq = h * h;
    float invRestDensity = 1.0f / max(RestDensity, 1.0f);
    float dq = 0.2f * h;
    float wDq = max(PbfPoly6(dq * dq, hSq), 1e-6f);

    float3 deltaP = float3(0.0f, 0.0f, 0.0f);
    float3 cohesionDelta = float3(0.0f, 0.0f, 0.0f);
    const bool cohesiveBlob = (Flags & PBF_FLAG_COHESIVE_BLOB) != 0u;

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
                        float4 predJ = gParticles[neighbor].PredictedPosAndLambda;
                        float3 diff = posI - predJ.xyz;
                        float rSq = dot(diff, diff);
                        if (rSq > 1e-10f && rSq < hSq)
                        {
                            float r = sqrt(rSq);
                            float wRatio = PbfPoly6(rSq, hSq) / wDq;
                            float wRatio2 = wRatio * wRatio;
                            float sCorr = -SurfaceTension * (wRatio2 * wRatio2);
                            deltaP += (lambdaI + predJ.w + sCorr) * PbfSpikyGrad(diff, r, h);

                            // 응집 슬라임 블롭 모드: 중거리 이웃을 서로 끌어당겨 덩어리가 비산·분리되지 않도록 유지
                            if (cohesiveBlob && r > h * 0.42f)
                            {
                                float tCoh = 1.0f - (r - h * 0.42f) / max(h * 0.58f, 1e-4f);
                                cohesionDelta -= (diff / r) * (tCoh * h * 0.028f);
                            }
                        }
                    }

                    neighbor = gHashGrid.Load((HashTableSize + neighbor) * 4u);
                    ++visited;
                }
            }
        }
    }

    deltaP *= (ParticleMass * invRestDensity);
    if (cohesiveBlob)
    {
        float cohLen = length(cohesionDelta);
        float maxCoh = h * 0.18f;
        if (cohLen > maxCoh)
            cohesionDelta *= (maxCoh / cohLen);
        deltaP += cohesionDelta;
    }
    float maxCorrection = h * 0.45f;
    float corrLen = length(deltaP);
    if (corrLen > maxCorrection)
        deltaP *= (maxCorrection / corrLen);

    float3 newPos = posI + deltaP;

    // 1. 인터랙터 구 표면 충돌 해결 (물줄기 가르기)
    const uint interactors = min(InteractorCount, PBF_MAX_INTERACTORS);
    [loop]
    for (uint i = 0u; i < interactors; ++i)
    {
        float3 iPos = Interactors[i].LocalPositionAndRadius.xyz;
        float iRad = max(Interactors[i].LocalPositionAndRadius.w, 0.05f) + ParticleRadius;
        float3 offset = newPos - iPos;
        float dist = length(offset);
        if (dist < iRad)
        {
            float3 pushDir = (dist > 1e-4f) ? (offset / dist) : float3(0.0f, 1.0f, 0.0f);
            newPos = iPos + pushDir * iRad;
        }
    }

    // 1b. 씬 ColliderComponent 장애물(Box OBB / Sphere / Capsule) 해석적 SDF 표면 충돌 및 미끄러짐
    if ((Flags & PBF_FLAG_COLLIDER_COLLISION) != 0u)
    {
        const uint obstacles = min(ObstacleCount, PBF_MAX_OBSTACLES);
        [loop]
        for (uint o = 0u; o < obstacles; ++o)
        {
            float3 obsNormal;
            float sdf = EvaluatePbfObstacleSdf(Obstacles[o], newPos, obsNormal);
            if (sdf < ParticleRadius)
            {
                newPos += obsNormal * (ParticleRadius - sdf + 0.002f);
            }
        }
    }

    // 2. 지형 vs 호수 수면 분리 충돌 (Phase Q1):
    //    - 지형/바위: 단단한 바닥 충돌로 사방 비산 유지
    //    - 호수 수면(WaterY > TerrainY + 0.02): 수면 위에 얇게 깔리지 않도록 수면 아래로 자연스럽게 잠기게 허용(이후 Finalize에서 흡수·소멸)
    if ((Flags & PBF_FLAG_TERRAIN_COLLISION) != 0u)
    {
        float floorY = TerrainFloorPlane.w;
        if ((Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u)
        {
            float2 hUV = saturate(newPos.xz / max(BoundsHalfExtents.xz * 2.0f, float2(0.1f, 0.1f)) + 0.5f);
            float2 sampled = gTerrainHeight.SampleLevel(gLinearClamp, hUV, 0.0f);
            float terrainY = sampled.x;
            float waterY = sampled.y;
            // 상류 강(에미터 직하 2.5m 이내)은 지형 경사로 타고 흐르게 유지하고, 그 아래 호수 수면은 착수 풀로 판정
            bool hasWater = (waterY > terrainY + 0.02f) && (waterY < EmitterOffset.y - 2.5f);
            if (hasWater)
            {
                float sinkFloor = max(terrainY, waterY - max(ParticleRadius * 4.0f, 0.28f));
                floorY = max(floorY, sinkFloor);
            }
            else
            {
                // Predict에서 적용된 중력의 접선 성분을 남기고 법선 방향 침투만 보정한다.
                float penetration = terrainY + ParticleRadius - newPos.y;
                if (penetration > 0.0f && terrainY > floorY)
                {
                    float3 n = PbfTerrainNormal(gTerrainHeight, gLinearClamp, hUV);
                    newPos += n * (penetration * n.y);
                    // 급격한 곡률 변화에서는 이동한 XZ의 높이로 관통을 방지한다.
                    hUV = saturate(newPos.xz / max(BoundsHalfExtents.xz * 2.0f, float2(0.1f, 0.1f)) + 0.5f);
                    terrainY = gTerrainHeight.SampleLevel(gLinearClamp, hUV, 0.0f).x;
                }
                floorY = max(floorY, terrainY);
            }
        }
        float minY = floorY + ParticleRadius;
        if (newPos.y < minY)
            newPos.y = minY;
    }

    // 3. 볼륨 경계: ContainInBox일 때만 6면 가두기, 기본(Open)은 바닥만 유지하고 측면 유출 허용
    float3 minBound = -BoundsHalfExtents + ParticleRadius;
    float3 maxBound =  BoundsHalfExtents - ParticleRadius;
    if ((Flags & PBF_FLAG_CONTAIN_IN_BOX) != 0u)
    {
        newPos = clamp(newPos, minBound, maxBound);
    }
    else
    {
        if (newPos.y < minBound.y)
            newPos.y = minBound.y;
    }

    gParticles[idx].PredictedPosAndLambda.xyz = newPos;
}
