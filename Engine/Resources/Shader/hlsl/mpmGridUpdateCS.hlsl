#include "mpmFluid.hlsli"

RWByteAddressBuffer gGrid : register(u1, space3);

float LoadCellMass(uint3 cell)
{
    uint addr = MpmGridCellAddr(cell);
    return float(int(gGrid.Load(addr))) / MPM_FIXED_SCALE;
}

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MPM_GRID_CELLS)
        return;

    uint addr = MPM_STATS_HEADER_BYTES + idx * 16u;
    uint4 raw = gGrid.Load4(addr);
    int mInt = int(raw.x);
    if (mInt <= 0)
        return;

    float mass = float(mInt) / MPM_FIXED_SCALE;
    float3 vel = float3(int(raw.y), int(raw.z), int(raw.w)) / (MPM_FIXED_SCALE * mass);

    uint cx = idx % MPM_GRID_DIM;
    uint cy = (idx / MPM_GRID_DIM) % MPM_GRID_DIM;
    uint cz = idx / (MPM_GRID_DIM * MPM_GRID_DIM);
    uint3 cell = uint3(cx, cy, cz);
    float3 cellWorld = GridOriginWorld + float3(cell) * GridCellSize;

    const bool hybridCore = (Flags & MPM_FLAG_HYBRID_CORE) != 0u;

    // 1. 중력 + 플레이어 직접 가속(순수 MPM) 또는 하이브리드 코어 임펄스
    if (hybridCore)
    {
        vel += GravityWorld * SubDt;
    }
    else
    {
        vel += (GravityWorld + ControlAccelWorld) * SubDt;
    }
    if ((Flags & MPM_FLAG_APPLY_IMPULSE) != 0u)
    {
        vel += PendingImpulseWorld;
        if (SplitStrength > 1e-3f && length(SplitAxisWorld) > 0.5f)
        {
            float side = dot(cellWorld - PrevComWorld, SplitAxisWorld);
            float dirSign = (side >= 0.0f) ? 1.0f : -1.0f;
            vel += SplitAxisWorld * (dirSign * SplitStrength);
        }
    }

    // 2. 빠른 자연 회복력 & 응집 결합 (순수 MPM: 0.45R 외곽을 빠르게 중심으로 회수)
    if (!hybridCore && MergeAttraction > 1e-3f)
    {
        float3 toCom = PrevComWorld - cellWorld;
        float dist = length(toCom);
        float coreRadius = SpawnRadius * 0.44f;
        if (dist > coreRadius)
        {
            float excess = dist - coreRadius;
            float pull = min(excess * MergeAttraction + excess * excess * MergeAttraction * 0.85f, 44.0f);
            vel += (toCom / dist) * (pull * SubDt);
        }
    }

    // 3. O(1) 격자 밀도 구배 기반 표면 장력 (경계 입자가 미세하게 흩어지지 않고 탱글한 막을 유지)
    if (SurfaceTension > 1e-3f && cx > 1u && cx < MPM_GRID_DIM - 2u && cy > 1u && cy < MPM_GRID_DIM - 2u && cz > 1u && cz < MPM_GRID_DIM - 2u)
    {
        float3 gradM = float3(
            LoadCellMass(cell + uint3(1u, 0u, 0u)) - LoadCellMass(cell - uint3(1u, 0u, 0u)),
            LoadCellMass(cell + uint3(0u, 1u, 0u)) - LoadCellMass(cell - uint3(0u, 1u, 0u)),
            LoadCellMass(cell + uint3(0u, 0u, 1u)) - LoadCellMass(cell - uint3(0u, 0u, 1u)));
        float gLen = length(gradM);
        if (gLen > 1e-4f)
        {
            // 경계(질량이 작고 구배가 큰 셀)일수록 내부 방향으로 강하게 당겨 젤리 표면 장력 유지
            float boundaryWeight = saturate(gLen / max(mass * 1.15f, 0.03f));
            vel += (gradM / gLen) * (SurfaceTension * boundaryWeight * SubDt);
        }
    }

    // 4. 씬 해석적 장애물(Box OBB / Sphere / Capsule) 충돌 + 마찰 + 점착(벽/천장/90° 모서리 밀착)
    bool hitAnyObstacle = false;
    bool nearAnyObstacle = false;
    float3 bestContactNormal = float3(0.0f, 1.0f, 0.0f);
    float bestSdf = 1.0e5f;

    const uint obstacles = min(ObstacleCount, MPM_MAX_OBSTACLES);
    [loop]
    for (uint o = 0u; o < obstacles; ++o)
    {
        float3 obsNormal;
        float sdf = EvaluateMpmObstacleSdf(Obstacles[o], cellWorld, obsNormal);
        float contactRange = GridCellSize * 0.72f;
        float adhesionRange = GridCellSize * 2.15f;

        if (sdf < adhesionRange)
        {
            nearAnyObstacle = true;
            float3 obsVel = Obstacles[o].VelocityAndFriction.xyz;
            float obsFric = saturate(Obstacles[o].VelocityAndFriction.w);
            float3 relVel = vel - obsVel;
            float vn = dot(relVel, obsNormal);
            float3 vTan = relVel - obsNormal * vn;

            if (sdf < contactRange)
            {
                hitAnyObstacle = true;
                if (sdf < bestSdf)
                {
                    bestSdf = sdf;
                    bestContactNormal = obsNormal;
                }

                // 법선 반발(Bouncy) 또는 정지 + 침투 밀어내기
                if (vn < 0.0f)
                {
                    float bounce = (Restitution > 0.25f && -vn > 1.2f) ? (-vn * Restitution) : 0.0f;
                    vn = bounce;
                }
                if (sdf < 0.0f)
                {
                    vn = max(vn, (-sdf) / max(SubDt, 1e-4f) * 0.35f);
                }

                // 접선 마찰 + 점착 감쇠
                float effFric = saturate(max(Friction, obsFric) + Adhesion * 0.025f);
                vTan *= exp(-effFric * 24.0f * SubDt);
                vel = obsVel + vTan + obsNormal * vn;
            }

            // 점착력(Sticky 프리셋 또는 LCtrl): 벽·천장·모서리에 매달리고 천장에서 중력 처짐과 균형을 이룸
            if (Adhesion > 0.1f && sdf > -contactRange)
            {
                float prox = 1.0f - saturate((sdf - contactRange) / max(adhesionRange - contactRange, 1e-4f));
                vel -= obsNormal * (Adhesion * prox * SubDt);
                // 벽/천장 근접 셀은 중력 미끄러짐을 점착력으로 저항
                if (obsNormal.y < 0.5f)
                {
                    float3 gTan = GravityWorld - obsNormal * dot(GravityWorld, obsNormal);
                    vel -= gTan * (saturate(Adhesion * 0.055f) * prox * SubDt);
                }
            }
        }
    }

    // 4b. 하이브리드 코어 추종 (레거시 조작 코어 위치=PrevComWorld, 속도=ControlAccelWorld)
    // - 자유 셀: 빠르게 오밀조밀한 젤리 형태로 회복 및 코어 추종
    // - 바닥/벽 접촉 셀: 추종 강도를 0.30배로 낮춰 이동 시 뒤로 끈적하게 끌리는 꼬리(Tail Drag) + 모서리 밀착 자연 발현!
    if (hybridCore)
    {
        float3 toCore = PrevComWorld - cellWorld;
        float dist = length(toCore);
        float coreRadius = SpawnRadius * 0.42f;
        float contactScale = hitAnyObstacle ? 0.26f : (nearAnyObstacle ? 0.55f : 1.0f);

        // 코어 속도 추종 + 외곽 빠른 자연 회복 스프링
        float velFollow = 11.5f * contactScale;
        vel += (ControlAccelWorld - vel) * min(velFollow * SubDt, 0.45f);

        if (dist > coreRadius)
        {
            float excess = dist - coreRadius;
            float kRec = max(MergeAttraction, 45.0f) * contactScale;
            float pull = min(excess * kRec + excess * excess * kRec * 0.75f, 52.0f);
            vel += (toCore / dist) * (pull * SubDt);
        }
        else if (dist > 1e-4f && !hitAnyObstacle)
        {
            // 중심 근처도 미세하게 정렬해 오밀조밀한 젤리 덩어리 중심 유지
            vel += toCore * (8.0f * SubDt);
        }
    }

    // 5. 보조 바닥 평면 (씬에 바닥 콜라이더가 없는 경우 안전장치)
    if ((Flags & MPM_FLAG_HAS_FLOOR_PLANE) != 0u && cellWorld.y < FloorPlaneY + GridCellSize * 0.72f)
    {
        if (vel.y < 0.0f)
            vel.y = (Restitution > 0.25f && -vel.y > 1.2f) ? (-vel.y * Restitution) : 0.0f;
        vel.xz *= exp(-Friction * 20.0f * SubDt);
        hitAnyObstacle = true;
        if (cellWorld.y - FloorPlaneY < bestSdf)
            bestContactNormal = float3(0.0f, 1.0f, 0.0f);
    }

    // 6. 그리드 외곽 경계 안전 반사 (배열 이탈 방지)
    const uint border = 3u;
    if (cx < border && vel.x < 0.0f) vel.x = 0.0f;
    if (cx > MPM_GRID_DIM - 1u - border && vel.x > 0.0f) vel.x = 0.0f;
    if (cy < border && vel.y < 0.0f) vel.y = 0.0f;
    if (cy > MPM_GRID_DIM - 1u - border && vel.y > 0.0f) vel.y = 0.0f;
    if (cz < border && vel.z < 0.0f) vel.z = 0.0f;
    if (cz > MPM_GRID_DIM - 1u - border && vel.z > 0.0f) vel.z = 0.0f;

    // 7. 미약한 전역 점성 감쇠 및 최대 속력 제한
    vel *= exp(-0.18f * SubDt);
    float spd = length(vel);
    if (spd > 36.0f)
        vel *= (36.0f / spd);

    // 최종 서브스텝에서 접촉 법선 통계를 헤더(bytes 28..40)에 기록
    if ((Flags & MPM_FLAG_FINAL_SUBSTEP) != 0u && hitAnyObstacle)
    {
        uint dummy;
        gGrid.InterlockedAdd(28u, 1u, dummy);
        gGrid.InterlockedAdd(32u, asuint(int(round(bestContactNormal.x * MPM_STATS_SCALE))), dummy);
        gGrid.InterlockedAdd(36u, asuint(int(round(bestContactNormal.y * MPM_STATS_SCALE))), dummy);
        gGrid.InterlockedAdd(40u, asuint(int(round(bestContactNormal.z * MPM_STATS_SCALE))), dummy);
    }

    // 갱신된 속도만(+4..+15) 저장해 mass(+0)를 읽기 전용으로 유지 (이웃 LoadCellMass와 데이터 레이스 0%)
    int vxInt = int(round(vel.x * MPM_FIXED_SCALE));
    int vyInt = int(round(vel.y * MPM_FIXED_SCALE));
    int vzInt = int(round(vel.z * MPM_FIXED_SCALE));
    gGrid.Store3(addr + 4u, uint3(asuint(vxInt), asuint(vyInt), asuint(vzInt)));
}
