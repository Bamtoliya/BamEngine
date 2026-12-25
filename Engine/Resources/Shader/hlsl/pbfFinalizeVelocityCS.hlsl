#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWByteAddressBuffer gHashGrid : register(u1, space3);
// R = 로컬 지형 높이(TerrainY), G = 로컬 호수/바다 수면 높이(WaterY, 물 없음 = -1e5f)
Texture2D<float2> gTerrainHeight : register(t0, space3);
SamplerState gLinearClamp : register(s0, space1);

// 한 입자당 가장 가까운 고체 접점 하나만 전달한다. 수면 흡수는 기존 Whitewater 경로가 소유한다.
void RecordPbfContact(uint receiver, float3 localPoint, float3 localNormal, float3 relativeVelocity)
{
    // 표면 슬롯 5비트 + 축별 9비트. 프레임 안에서 해시 충돌과 실제 동일 셀을 구별한다.
    float3 cellSize = max(2.0f * ParticleRadius, BoundsHalfExtents / 248.0f);
    int3 cell = int3(floor(localPoint / cellSize)) + 256;
    uint unused;
    if (any(cell < 0) || any(cell > 511))
    {
        gHashGrid.InterlockedAdd(PbfContactHeader() + 4u, 1u, unused);
        return;
    }
    uint3 c = uint3(cell);
    uint key = ((receiver + 1u) << 27u) | (c.z << 18u) | (c.y << 9u) | c.x;
    uint hash = PbfPcgHash(key);
    [loop]
    for (uint probe = 0u; probe < 8u; ++probe)
    {
        uint addr = PbfContactSlot((hash + probe) & (ContactCapacity - 1u));
        uint oldKey;
        gHashGrid.InterlockedCompareExchange(addr, 0u, key, oldKey);
        if (oldKey != 0u && oldKey != key)
            continue;

        float3 n = normalize(mul((float3x3)ContactNormalToWorld, localNormal));
        float3 v = mul((float3x3)ContactLocalToWorld, relativeVelocity);
        float vn = dot(v, n);
        if (oldKey == 0u)
        {
            // 첫 스레드만 대표 접점 저장. 합산 스레드는 이 필드를 읽지 않는다.
            uint owner = PBF_INVALID_INDEX; // 지형은 월드 접점으로 타일을 찾는다.
            if (receiver != 0u)
            {
                uint obstacle = receiver - 1u;
                owner = ObstacleOwners[obstacle / 4u][obstacle % 4u];
            }
            float3 worldPoint = mul(ContactLocalToWorld, float4(localPoint, 1.0f)).xyz;
            float volumeScale = abs(determinant((float3x3)ContactLocalToWorld));
            float mass = ParticleMass * volumeScale;
            float radius = ParticleRadius * length(mul((float3x3)ContactLocalToWorld, localNormal));
            gHashGrid.Store(addr + 4u, owner);
            gHashGrid.Store4(addr + 16u, asuint(float4(worldPoint, radius)));
            gHashGrid.Store4(addr + 32u, asuint(float4(n, mass * DeltaTime / RestDensity)));
            gHashGrid.Store(addr + 60u, asuint(mass / 256.0f));
            gHashGrid.InterlockedAdd(PbfContactHeader(), 1u, unused);
        }

        // 최대 65,536개 입자가 한 셀에 몰려도 각 32비트 누적값이 넘치지 않도록 제한한다.
        uint approach = (uint)min(round(max(-vn, 0.0f) * 256.0f), 65535.0f);
        int3 tangentQ = int3(clamp(round((v - vn * n) * 128.0f), -32767.0f, 32767.0f));
        gHashGrid.InterlockedAdd(addr + 8u, 1u, unused);
        gHashGrid.InterlockedAdd(addr + 12u, approach, unused);
        gHashGrid.InterlockedAdd(addr + 48u, asuint(tangentQ.x), unused);
        gHashGrid.InterlockedAdd(addr + 52u, asuint(tangentQ.y), unused);
        gHashGrid.InterlockedAdd(addr + 56u, asuint(tangentQ.z), unused);
        return;
    }
    gHashGrid.InterlockedAdd(PbfContactHeader() + 4u, 1u, unused);
}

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
    float contactHeight = -BoundsHalfExtents.y + ParticleRadius * 1.1f;
    bool terrainContact = newPos.y <= contactHeight;
    float3 terrainNormal = float3(0, 1, 0);
    float waterSurfaceY = -1.0e5f;
    uint receiver = PBF_INVALID_INDEX;
    float nearest = ParticleRadius * 1.1f;
    float3 contactPoint = 0.0f;
    float3 contactNormal = terrainNormal;
    float3 contactVelocity = prevVel;
    if ((Flags & PBF_FLAG_TERRAIN_COLLISION) != 0u && (Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u)
    {
        float2 hUV = saturate(newPos.xz / max(BoundsHalfExtents.xz * 2.0f, float2(0.1f, 0.1f)) + 0.5f);
        float2 sampled = gTerrainHeight.SampleLevel(gLinearClamp, hUV, 0.0f);
        // 상류 강(에미터 직하 2.5m 이내)은 지형 흐름으로 두고, 그 아래 모든 호수/바다 수면(수심 2cm 이상)은 착수 풀로 판정
        const bool isPlungePool = (sampled.y > sampled.x + 0.02f) && (sampled.y < EmitterOffset.y - 2.5f);
        if (isPlungePool)
        {
            hasWaterSurface = true;
            waterSurfaceY = sampled.y;
        }
        else if (sampled.x > TerrainFloorPlane.w && newPos.y <= sampled.x + ParticleRadius * 1.1f)
        {
            terrainContact = true;
            terrainNormal = PbfTerrainNormal(gTerrainHeight, gLinearClamp, hUV);
            receiver = 0u;
            nearest = newPos.y - sampled.x;
            contactPoint = float3(newPos.x, sampled.x, newPos.z);
            contactNormal = terrainNormal;
        }
    }

    const bool cohesiveBlob = (Flags & PBF_FLAG_COHESIVE_BLOB) != 0u;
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
                // 비산 판정 여유 폭(1.45r) 안에 있어도 실제 접촉 근처에서만 공급한다.
                if (sdf <= nearest)
                {
                    nearest = sdf;
                    receiver = o + 1u;
                    contactPoint = newPos - obsNormal * sdf;
                    contactNormal = obsNormal;
                    contactVelocity = relPrev;
                }

                float3 relVel = vel - obsVel;
                float vn = dot(relVel, obsNormal);
                float3 vTan = relVel - obsNormal * vn;
                // 표면 마찰에 따라 접선 흐름 유지 (응집 슬라임은 끈적한 점착 마찰 강화 + 랜덤 비산 폭발 차단)
                vTan *= cohesiveBlob ? max(0.12f, 1.0f - friction * 0.85f) : max(0.25f, 1.0f - friction * 0.45f);
                float bounceVn = max(vn, 0.0f);

                if (!cohesiveBlob && approachSpeed > 2.0f)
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
                    if (waterHitMarker >= -100.0f && approachSpeed > 2.4f)
                        waterHitMarker = -500.0f;
                }

                vel = obsVel + vTan + obsNormal * bounceVn;
            }
        }
    }

    if (hasWaterSurface)
    {
        // 폭포↔호수 유체 일체화: 수면에 닿는 순간 수직 정지·소멸 대신 하강 운동량을 수평 방사 유속(Outflow)으로 전환해
        // 수면 위에서 메니스커스(90도 꺾임 유입 덩어리)를 만들며 바깥으로 퍼져 호수 표면에 녹아든다.
        bool enteringWater = (oldPos.y >= waterSurfaceY - 0.25f) && (newPos.y <= waterSurfaceY + ParticleRadius * 2.2f) && (prevVel.y < -0.8f);
        if (enteringWater)
        {
            uint wSeed = idx ^ (FrameSeed * 19349663u);
            float ang = PbfRand01(wSeed, 0u) * 6.2831853f;
            float downSpeed = max(-prevVel.y, 1.5f);
            float2 curHoriz = float2(vel.x, vel.z);
            float curHorizLen = length(curHoriz);
            float2 radialOut = float2(cos(ang), sin(ang));
            float2 spreadDir = normalize(radialOut * 0.65f + ((curHorizLen > 0.2f) ? (curHoriz / curHorizLen) * 0.35f : float2(0.0f, -0.35f)));
            float outSpeed = clamp(downSpeed * (0.28f + 0.24f * PbfRand01(wSeed, 1u)), 1.2f, 5.2f);
            vel.x = spreadDir.x * outSpeed;
            vel.z = spreadDir.y * outSpeed;
            vel.y = 0.15f + 0.35f * PbfRand01(wSeed, 2u);
            newPos.y = max(newPos.y, waterSurfaceY + ParticleRadius * 0.45f);
            age = min(age, 0.36f + 0.14f * PbfRand01(wSeed, 3u));
            splashBoost = max(splashBoost, saturate(downSpeed * 0.12f));
            waterHitMarker = -999.0f;
        }
        else if (newPos.y <= waterSurfaceY + ParticleRadius * 1.6f)
        {
            // 수면 위를 방사형으로 미끄러지며 부드럽게 납작해져 호수 거품으로 합류 (Splash는 최초 충격 enteringWater 지점에서만 스폰)
            vel.x *= max(0.0f, 1.0f - DeltaTime * 2.4f);
            vel.z *= max(0.0f, 1.0f - DeltaTime * 2.4f);
            vel.y *= max(0.0f, 1.0f - DeltaTime * 8.5f);
            newPos.y = lerp(newPos.y, waterSurfaceY + ParticleRadius * 0.22f, saturate(DeltaTime * 11.0f));
            age -= DeltaTime * 2.35f;
            splashBoost = max(splashBoost, 0.55f);
            // 양수 마커(+500): Whitewater(< -100)는 무시하고, GPU 수면 임팩트 맵(pbfWaterImpactCS)만 부드러운 유입 거품으로 기록
            waterHitMarker = 500.0f;
        }
    }
    else if (terrainContact)
    {
        float vn = dot(vel, terrainNormal);
        float3 tangent = vel - terrainNormal * vn;
        // 초당 접선 감쇠율. 분리 중인 입자의 법선 속도는 보존한다.
        vel = tangent * saturate(1.0f - 1.5f * DeltaTime) + terrainNormal * max(vn, 0.0f);

        float approach = -dot(prevVel, terrainNormal);
        float impactDrop = max(0.0f, approach + min(vn, 0.0f));
        if (!cohesiveBlob && splashBoost == 0.0f && impactDrop > 2.2f && approach > 2.5f)
        {
            uint splashSeed = idx ^ (FrameSeed * 1597334677u);
            float angle = PbfRand01(splashSeed, 0u) * 6.2831853f;
            float radialMag = (0.35f + 0.65f * PbfRand01(splashSeed, 1u)) * min(impactDrop * 0.42f, 4.5f);
            float upMag = (0.18f + 0.42f * PbfRand01(splashSeed, 2u)) * min(impactDrop * 0.35f, 3.2f);
            float3 axis = abs(terrainNormal.y) < 0.9f ? float3(0, 1, 0) : float3(0, 0, 1);
            float3 t1 = normalize(cross(terrainNormal, axis));
            float3 t2 = cross(t1, terrainNormal);
            vel += (t1 * cos(angle) + t2 * sin(angle)) * radialMag;
            vel += terrainNormal * max(0.0f, upMag - max(vn, 0.0f));
            splashBoost = saturate(impactDrop * 0.18f);
            if (waterHitMarker >= -100.0f)
                waterHitMarker = -500.0f;
        }
    }

    bool submerged = hasWaterSurface && newPos.y <= waterSurfaceY + ParticleRadius * 1.1f;
    if (ContactCapacity > 0u && receiver != PBF_INVALID_INDEX && !submerged && age > 0.0f)
        RecordPbfContact(receiver, contactPoint, contactNormal, contactVelocity);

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
