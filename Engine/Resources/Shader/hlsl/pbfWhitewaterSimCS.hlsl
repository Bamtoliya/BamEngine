// GPU 입자 유체(PBF) 착수부 Whitewater 2차 레이어(Splash 물보라 + Mist 물안개) 시뮬레이션 (Phase Q3, D3D12)
// CPU 추정 중심이 아니라, 실제 PBF 입자(gParticles, u1) 중 호수 수면 접촉 마커(PredictedPosAndLambda.w < -100)가 찍힌
// 정확한 실시간 접촉 좌표에서 직접 Splash와 Mist를 스폰해 폭포 물줄기와 100% 일치시킨다.
struct GpuFluidParticleState
{
    float4 PositionAndAge;
    float4 PredictedPosAndLambda; // w < -100.0f: 호수 수면 접촉 마커
    float4 VelocityAndFoam;
    float4 ColorAndRadius;
};

struct GpuWhitewaterParticle
{
    float4 PosAndAge;       // xyz: worldPos, w: remainingAge (<0 dead)
    float4 VelAndMaxAge;    // xyz: worldVel, w: maxAge
    float4 SizeRotTypeSeed; // x: radius(m), y: rotAngle(rad), z: type(0=Splash, 1=Mist), w: seed(0..1)
};

cbuffer WhitewaterSimParams : register(b0, space3)
{
    float4x4 LocalToWorld;
    float4 WindAndDeltaTime;      // xyz: worldWindVel, w: dt
    float4 SpeedTimeWaterReset;   // x: impactSpeed, y: elapsedTime, z: waterY, w: resetFlag
    uint MaxParticles;
    uint SpawnStart;
    uint SpawnCount;
    uint FrameSeed;
    uint FluidMaxParticles;
    uint3 Pad;
};

RWStructuredBuffer<GpuWhitewaterParticle> gWhitewater : register(u0, space3);
RWStructuredBuffer<GpuFluidParticleState> gParticles  : register(u1, space3);

uint WwHash(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float WwRand01(uint seed, uint salt)
{
    return float(WwHash(seed ^ (salt * 2654435761u)) & 0x00FFFFFFu) / 16777216.0f;
}

bool IsInWwSpawnRing(uint idx)
{
    if (SpawnCount == 0u || MaxParticles == 0u)
        return false;
    uint offset = (idx + MaxParticles - (SpawnStart % MaxParticles)) % MaxParticles;
    return offset < SpawnCount;
}

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    if (SpeedTimeWaterReset.w > 0.5f)
    {
        GpuWhitewaterParticle emptyP;
        emptyP.PosAndAge = float4(0.0f, 0.0f, 0.0f, -1.0f);
        emptyP.VelAndMaxAge = float4(0.0f, 0.0f, 0.0f, 1.0f);
        emptyP.SizeRotTypeSeed = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gWhitewater[idx] = emptyP;
        return;
    }

    float dt = clamp(WindAndDeltaTime.w, 0.0f, 0.05f);
    float waterY = SpeedTimeWaterReset.z;
    float3 windVel = WindAndDeltaTime.xyz;

    // 1. 순환 링 스폰: 실제 호수 수면에 방금 닿은 PBF 입자(waterHitMarker < -100)를 프로브해 정확한 접촉점에서 직접 방출
    if (IsInWwSpawnRing(idx) && FluidMaxParticles > 0u)
    {
        uint seed = idx ^ (FrameSeed * 1597334677u);
        bool foundContact = false;
        float3 contactWorld = float3(0.0f, 0.0f, 0.0f);
        float impactSpeed = clamp(SpeedTimeWaterReset.x, 3.0f, 16.0f);

        uint probeStart = WwHash(seed) % FluidMaxParticles;
        uint stride = max(FluidMaxParticles / 48u, 1u) | 1u;
        [loop]
        for (uint k = 0u; k < 48u; ++k)
        {
            uint pIdx = (probeStart + k * stride) % FluidMaxParticles;
            GpuFluidParticleState fp = gParticles[pIdx];
            if (fp.PositionAndAge.w > 0.0f && fp.PredictedPosAndLambda.w < -100.0f)
            {
                contactWorld = mul(LocalToWorld, float4(fp.PositionAndAge.xyz, 1.0f)).xyz;
                float3 fpWorldVel = mul((float3x3)LocalToWorld, fp.VelocityAndFoam.xyz);
                impactSpeed = max(length(fpWorldVel), 4.0f);
                foundContact = true;
                break;
            }
        }

        if (foundContact)
        {
            float typeRand = WwRand01(seed, 0u);
            // 87% 선명한 입체 Splash 물보라 + 13% 은은한 시스루 Mist 물안개 (과도한 하단 백색 돔 누적 방지)
            bool isMist = (typeRand >= 0.87f);

            float angle = WwRand01(seed, 1u) * 6.2831853f;
            float jitterR = WwRand01(seed, 2u) * 0.28f;
            float2 radialDir = float2(cos(angle), sin(angle));

            GpuWhitewaterParticle p;
            if (!isMist)
            {
                float3 pos = contactWorld + float3(radialDir.x * jitterR, 0.03f + WwRand01(seed, 3u) * 0.12f, radialDir.y * jitterR);
                // 착수 코어 주변에 밀집된 물보라 크라운 형성 (바깥 수면 위로 낱개 도장이 멀리 흩어지는 현상 방지)
                float radialSpeed = (0.35f + 0.80f * WwRand01(seed, 4u)) * clamp(impactSpeed * 0.13f, 0.45f, 1.45f);
                float upSpeed = (0.75f + 1.05f * WwRand01(seed, 5u)) * clamp(impactSpeed * 0.26f, 1.3f, 3.6f);
                float3 vel = float3(radialDir.x * radialSpeed, upSpeed, radialDir.y * radialSpeed) + windVel * 0.12f;
                float maxAge = 0.26f + WwRand01(seed, 6u) * 0.28f;
                float size = 0.025f + WwRand01(seed, 7u) * 0.055f;
                float rot = WwRand01(seed, 8u) * 6.2831853f;
                p.PosAndAge = float4(pos, maxAge);
                p.VelAndMaxAge = float4(vel, maxAge);
                p.SizeRotTypeSeed = float4(size, rot, 0.0f, WwRand01(seed, 9u));
            }
            else
            {
                float3 pos = contactWorld + float3(radialDir.x * (jitterR * 1.8f), 0.12f + WwRand01(seed, 3u) * 0.36f, radialDir.y * (jitterR * 1.8f));
                float radialSpeed = (0.30f + 0.75f * WwRand01(seed, 4u)) * clamp(impactSpeed * 0.10f, 0.35f, 1.2f);
                float upSpeed = 0.40f + WwRand01(seed, 5u) * 0.85f;
                float3 vel = float3(radialDir.x * radialSpeed, upSpeed, radialDir.y * radialSpeed) + windVel * 0.45f;
                float maxAge = 0.55f + WwRand01(seed, 6u) * 0.60f;
                float size = 0.28f + WwRand01(seed, 7u) * 0.24f;
                float rot = WwRand01(seed, 8u) * 6.2831853f;
                p.PosAndAge = float4(pos, maxAge);
                p.VelAndMaxAge = float4(vel, maxAge);
                p.SizeRotTypeSeed = float4(size, rot, 1.0f, WwRand01(seed, 9u));
            }
            gWhitewater[idx] = p;
            return;
        }
    }

    GpuWhitewaterParticle p = gWhitewater[idx];
    float age = p.PosAndAge.w;
    if (age <= 0.0f)
        return;

    age -= dt;
    if (age <= 0.0f)
    {
        p.PosAndAge.w = -1.0f;
        gWhitewater[idx] = p;
        return;
    }

    float3 pos = p.PosAndAge.xyz;
    float3 vel = p.VelAndMaxAge.xyz;
    float size = p.SizeRotTypeSeed.x;
    float rot = p.SizeRotTypeSeed.y;
    bool isMist = (p.SizeRotTypeSeed.z >= 0.5f);

    if (!isMist)
    {
        vel.y -= 9.81f * dt;
        vel += (windVel * 0.35f - vel) * saturate(0.75f * dt);
        pos += vel * dt;
        size += 0.035f * dt;
        rot += (p.SizeRotTypeSeed.w - 0.5f) * 2.2f * dt;
        if (pos.y < waterY - 0.15f)
            age = -1.0f;
    }
    else
    {
        vel.y += 0.30f * dt;
        vel += (windVel * 0.75f + float3(0.0f, 0.32f, 0.0f) - vel) * saturate(1.9f * dt);
        pos += vel * dt;
        size += 0.24f * dt;
        rot += (p.SizeRotTypeSeed.w - 0.5f) * 0.65f * dt;
    }

    p.PosAndAge = float4(pos, age);
    p.VelAndMaxAge.xyz = vel;
    p.SizeRotTypeSeed.x = size;
    p.SizeRotTypeSeed.y = rot;
    gWhitewater[idx] = p;
}
