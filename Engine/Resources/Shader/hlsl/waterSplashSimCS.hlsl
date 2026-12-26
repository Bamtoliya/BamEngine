// Unified GPU Water Splash 2nd-Layer Particle Simulation (U2-1..U2-3)
// Single GPU pool fed by 4 sources:
//   0 = WaterfallImpact, 1 = BuoyancyEntry, 2 = CharacterDynamic, 3 = ShorelineSurf
// Produces 3 distinct particle types:
//   0 = Droplet/Streak, 1 = SplashCrown/Sheet (8x8 Optical Flow), 2 = FineMist

struct GpuSplashParticle
{
    float4 PosAndAge;                // xyz: worldPos, w: remainingAge (<= 0 dead)
    float4 VelAndMaxAge;             // xyz: worldVel, w: maxAge
    float4 SizeRotTypeSeed;          // x: radius(m), y: rotAngle(rad), z: particleType (0/1/2), w: seed(0..1)
    float4 WaterYStretchAlphaSource; // x: waterY(m), y: stretchFactor, z: alphaScale, w: sourceKind (0..3)
};

struct GpuSplashEmitterData
{
    float4 PosAndRadius;             // xyz: worldPos, w: spawnRadius(m)
    float4 VelAndWaterY;             // xyz: baseVelocity(m/s), w: waterY(m)
    float4 SpeedIntensitySourceEnd;  // x: impactSpeed, y: intensity, z: sourceKind(0..3), w: cumulativeSpawnEnd
};

static const uint WATER_SPLASH_MAX_EMITTERS = 32u;

cbuffer WaterSplashSimParams : register(b0, space3)
{
    float4 WindAndDeltaTime;         // xyz: worldWindVel, w: dt
    float4 TimeGravityDragReset;     // x: elapsedTime, y: gravity(-9.81), z: airDrag(0.75), w: resetFlag(>0.5)
    uint MaxParticles;
    uint SpawnStart;
    uint TotalSpawnCount;
    uint EmitterCount;
    uint FrameSeed;
    uint Flags;
    uint Pad0;
    uint Pad1;
    GpuSplashEmitterData Emitters[WATER_SPLASH_MAX_EMITTERS];
};

RWStructuredBuffer<GpuSplashParticle> gSplashParticles : register(u0, space3);

uint SplashHash(uint x)
{
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

float SplashRand01(uint seed, uint salt)
{
    return float(SplashHash(seed ^ (salt * 2654435761u)) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    if (TimeGravityDragReset.w > 0.5f)
    {
        GpuSplashParticle emptyP;
        emptyP.PosAndAge = float4(0.0f, 0.0f, 0.0f, -1.0f);
        emptyP.VelAndMaxAge = float4(0.0f, 0.0f, 0.0f, 1.0f);
        emptyP.SizeRotTypeSeed = float4(0.0f, 0.0f, 0.0f, 0.0f);
        emptyP.WaterYStretchAlphaSource = float4(0.0f, 1.0f, 0.0f, 0.0f);
        gSplashParticles[idx] = emptyP;
        return;
    }

    const float dt = clamp(WindAndDeltaTime.w, 0.0f, 0.05f);
    const float3 windVel = WindAndDeltaTime.xyz;
    const float gravity = TimeGravityDragReset.y;
    const float airDrag = max(TimeGravityDragReset.z, 0.0f);

    // 1. Ring-buffer spawn from active unified emitters
    if (TotalSpawnCount > 0u && EmitterCount > 0u && MaxParticles > 0u)
    {
        const uint ringOffset = (idx + MaxParticles - (SpawnStart % MaxParticles)) % MaxParticles;
        if (ringOffset < TotalSpawnCount)
        {
            const uint activeEmitters = min(EmitterCount, WATER_SPLASH_MAX_EMITTERS);
            uint emitterIdx = activeEmitters - 1u;
            [loop]
            for (uint e = 0u; e < activeEmitters; ++e)
            {
                const uint rangeEnd = uint(Emitters[e].SpeedIntensitySourceEnd.w + 0.5f);
                if (ringOffset < rangeEnd)
                {
                    emitterIdx = e;
                    break;
                }
            }

            const GpuSplashEmitterData em = Emitters[emitterIdx];
            const uint seed = idx ^ (FrameSeed * 1597334677u) ^ (emitterIdx * 2246822519u);
            const float radius = max(em.PosAndRadius.w, 0.08f);
            const float impactSpeed = clamp(em.SpeedIntensitySourceEnd.x, 0.8f, 24.0f);
            const float intensity = clamp(em.SpeedIntensitySourceEnd.y, 0.1f, 2.5f);
            const uint sourceKind = min(uint(em.SpeedIntensitySourceEnd.z + 0.5f), 3u);
            const float waterY = em.VelAndWaterY.w;

            // Source-specific particle type distribution:
            //   Type 0 = Droplet/Streak, Type 1 = SplashCrown/Sheet (8x8), Type 2 = FineMist
            const float typeRoll = SplashRand01(seed, 0u);
            float dropletThresh = 0.58f;
            float crownThresh = 0.88f;
            if (sourceKind == 1u) // BuoyancyEntry
            {
                dropletThresh = 0.48f;
                crownThresh = 0.92f;
            }
            else if (sourceKind == 2u) // CharacterDynamic
            {
                dropletThresh = 0.62f;
                crownThresh = 0.96f;
            }
            else if (sourceKind == 3u) // ShorelineSurf
            {
                dropletThresh = 0.40f;
                crownThresh = 0.86f;
            }

            float particleType = (typeRoll < dropletThresh) ? 0.0f : ((typeRoll < crownThresh) ? 1.0f : 2.0f);

            const float angle = SplashRand01(seed, 1u) * 6.2831853f;
            const float radialDist = sqrt(SplashRand01(seed, 2u)) * radius;
            const float2 radialDir = float2(cos(angle), sin(angle));
            const float3 baseVel = em.VelAndWaterY.xyz;

            GpuSplashParticle p;
            const float pSeed = SplashRand01(seed, 9u);
            const float rot = SplashRand01(seed, 8u) * 6.2831853f;

            if (particleType < 0.5f)
            {
                // Type 0: Droplet / Streak (ballistic high-contrast water drops & jets)
                const float rScale = (sourceKind == 2u) ? 0.75f : 1.0f;
                const float3 pos = em.PosAndRadius.xyz + float3(
                    radialDir.x * radialDist * rScale,
                    0.03f + SplashRand01(seed, 3u) * 0.14f,
                    radialDir.y * radialDist * rScale);
                const float radialSpeed = (0.55f + 1.25f * SplashRand01(seed, 4u)) * clamp(impactSpeed * 0.28f, 0.7f, 4.8f);
                const float upSpeed = (0.85f + 1.45f * SplashRand01(seed, 5u)) * clamp(impactSpeed * 0.36f, 1.4f, 6.2f);
                const float3 vel = baseVel * 0.45f + float3(radialDir.x * radialSpeed, upSpeed, radialDir.y * radialSpeed) + windVel * 0.14f;
                const float maxAge = (0.34f + 0.38f * SplashRand01(seed, 6u)) * clamp(0.75f + impactSpeed * 0.05f, 0.75f, 1.45f);
                const float size = (0.045f + 0.065f * SplashRand01(seed, 7u)) * clamp(0.75f + intensity * 0.35f, 0.6f, 1.65f);
                const float stretch = 1.25f + 0.85f * SplashRand01(seed, 10u);

                p.PosAndAge = float4(pos, maxAge);
                p.VelAndMaxAge = float4(vel, maxAge);
                p.SizeRotTypeSeed = float4(size, rot, 0.0f, pSeed);
                p.WaterYStretchAlphaSource = float4(waterY, stretch, intensity, float(sourceKind));
            }
            else if (particleType < 1.5f)
            {
                // Type 1: Splash Crown / Sheet (8x8 Optical Flow animated splash cards)
                const float3 pos = em.PosAndRadius.xyz + float3(
                    radialDir.x * radialDist * 0.65f,
                    0.05f + SplashRand01(seed, 3u) * 0.16f,
                    radialDir.y * radialDist * 0.65f);
                const float radialSpeed = (0.32f + 0.78f * SplashRand01(seed, 4u)) * clamp(impactSpeed * 0.18f, 0.45f, 2.8f);
                const float upSpeed = (0.65f + 0.95f * SplashRand01(seed, 5u)) * clamp(impactSpeed * 0.24f, 1.1f, 4.0f);
                const float3 vel = baseVel * 0.30f + float3(radialDir.x * radialSpeed, upSpeed, radialDir.y * radialSpeed) + windVel * 0.18f;
                const float maxAge = (0.45f + 0.40f * SplashRand01(seed, 6u)) * clamp(0.85f + intensity * 0.2f, 0.8f, 1.5f);
                const float size = (0.16f + 0.22f * SplashRand01(seed, 7u)) * clamp(0.75f + radius * 0.38f, 0.65f, 2.2f);

                p.PosAndAge = float4(pos, maxAge);
                p.VelAndMaxAge = float4(vel, maxAge);
                p.SizeRotTypeSeed = float4(size, rot * 0.15f, 1.0f, pSeed);
                p.WaterYStretchAlphaSource = float4(waterY, 1.0f, intensity, float(sourceKind));
            }
            else
            {
                // Type 2: Fine Mist (thin wind-carried spray haze)
                const float3 pos = em.PosAndRadius.xyz + float3(
                    radialDir.x * radialDist * 1.15f,
                    0.12f + SplashRand01(seed, 3u) * 0.30f,
                    radialDir.y * radialDist * 1.15f);
                const float radialSpeed = (0.25f + 0.55f * SplashRand01(seed, 4u)) * clamp(impactSpeed * 0.10f, 0.25f, 1.3f);
                const float upSpeed = 0.35f + 0.65f * SplashRand01(seed, 5u);
                const float3 vel = baseVel * 0.15f + float3(radialDir.x * radialSpeed, upSpeed, radialDir.y * radialSpeed) + windVel * 0.45f;
                const float maxAge = 0.65f + 0.65f * SplashRand01(seed, 6u);
                const float size = (0.26f + 0.28f * SplashRand01(seed, 7u)) * clamp(0.8f + radius * 0.35f, 0.7f, 2.0f);

                p.PosAndAge = float4(pos, maxAge);
                p.VelAndMaxAge = float4(vel, maxAge);
                p.SizeRotTypeSeed = float4(size, rot, 2.0f, pSeed);
                p.WaterYStretchAlphaSource = float4(waterY, 1.0f, intensity, float(sourceKind));
            }

            gSplashParticles[idx] = p;
            return;
        }
    }

    // 2. Integrate alive particles
    GpuSplashParticle p = gSplashParticles[idx];
    float age = p.PosAndAge.w;
    if (age <= 0.0f)
        return;

    age -= dt;
    if (age <= 0.0f)
    {
        p.PosAndAge.w = -1.0f;
        gSplashParticles[idx] = p;
        return;
    }

    float3 pos = p.PosAndAge.xyz;
    float3 vel = p.VelAndMaxAge.xyz;
    float size = p.SizeRotTypeSeed.x;
    float rot = p.SizeRotTypeSeed.y;
    const float pType = p.SizeRotTypeSeed.z;
    const float pSeed = p.SizeRotTypeSeed.w;
    const float waterY = p.WaterYStretchAlphaSource.x;

    if (pType < 0.5f)
    {
        // Droplet / Streak: ballistic arc with light aerodynamic drag
        vel.y += gravity * dt;
        vel += (windVel * 0.30f - vel) * saturate(airDrag * 0.65f * dt);
        pos += vel * dt;
        size += 0.022f * dt;
        rot += (pSeed - 0.5f) * 2.4f * dt;
        if (vel.y < 0.0f && pos.y < waterY - 0.12f)
            age = -1.0f;
    }
    else if (pType < 1.5f)
    {
        // Splash Crown / Sheet: expands while arcing gently under reduced gravity
        vel.y += (gravity * 0.62f) * dt;
        vel += (windVel * 0.40f - vel) * saturate(airDrag * 1.15f * dt);
        pos += vel * dt;
        size += 0.24f * dt;
        rot += (pSeed - 0.5f) * 0.55f * dt;
        if (vel.y < 0.0f && pos.y < waterY - 0.20f)
            age = -1.0f;
    }
    else
    {
        // Fine Mist: buoyant wind-drifted spray plume
        vel.y += 0.28f * dt;
        vel += (windVel * 0.80f + float3(0.0f, 0.24f, 0.0f) - vel) * saturate(airDrag * 2.2f * dt);
        pos += vel * dt;
        size += 0.34f * dt;
        rot += (pSeed - 0.5f) * 0.70f * dt;
    }

    p.PosAndAge = float4(pos, age);
    p.VelAndMaxAge.xyz = vel;
    p.SizeRotTypeSeed.x = size;
    p.SizeRotTypeSeed.y = rot;
    gSplashParticles[idx] = p;
}
