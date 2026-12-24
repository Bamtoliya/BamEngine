#ifndef MPM_FLUID_HLSLI
#define MPM_FLUID_HLSLI

static const uint MPM_GRID_DIM = 64u;
static const uint MPM_GRID_CELLS = MPM_GRID_DIM * MPM_GRID_DIM * MPM_GRID_DIM; // 262,144
static const uint MPM_STATS_HEADER_BYTES = 64u;
static const uint MPM_MAX_OBSTACLES = 16u;
static const float MPM_FIXED_SCALE = 32768.0f;
static const float MPM_STATS_SCALE = 1024.0f;
static const uint MPM_SSFR_MAX_DEPTH_U32 = 0x7F7FFFFFu;
static const float MPM_SSFR_SKY_DEPTH = 1.0e5f;

static const uint MPM_OBSTACLE_BOX = 0u;
static const uint MPM_OBSTACLE_SPHERE = 1u;
static const uint MPM_OBSTACLE_CAPSULE = 2u;

static const uint MPM_FLAG_APPLY_IMPULSE = 1u << 0u;
static const uint MPM_FLAG_FINAL_SUBSTEP = 1u << 1u;
static const uint MPM_FLAG_HAS_FLOOR_PLANE = 1u << 2u;
static const uint MPM_FLAG_HYBRID_CORE = 1u << 3u;

// 128 bytes per particle (8 x float4)
struct MpmParticle
{
    float4 PosMass;  // xyz: world position, w: particle mass (kg)
    float4 VelVol;   // xyz: world velocity, w: rest volume V0 (m^3)
    float4 C0;       // APIC affine velocity matrix row 0, w: strain visualization (0..1)
    float4 C1;       // row 1
    float4 C2;       // row 2
    float4 F0;       // Deformation gradient F row 0
    float4 F1;       // row 1
    float4 F2;       // row 2
};

// 80 bytes per analytical world-space obstacle (matches PbfObstacleData layout)
struct MpmObstacleData
{
    float4 WorldToObsRow0;      // xyz: obstacle X unit axis (world), w: -dot(X, center)
    float4 WorldToObsRow1;      // xyz: obstacle Y unit axis (world), w: -dot(Y, center)
    float4 WorldToObsRow2;      // xyz: obstacle Z unit axis (world), w: -dot(Z, center)
    float4 ExtentsAndType;      // Box: halfExtents, Sphere: (r,r,r), Capsule: (r, halfCyl, r), w: type(0/1/2)
    float4 VelocityAndFriction; // xyz: world linear velocity (m/s), w: friction
};

// b0, space3 (RHI CBV slot 2) — 1,504 bytes (16-byte aligned)
cbuffer MpmSimParams : register(b0, space3)
{
    float3 GridOriginWorld;
    float GridCellSize;

    float3 SpawnCenterWorld;
    float InvGridCellSize;

    float3 PrevComWorld;
    float SpawnRadius;

    float3 GravityWorld;
    float SubDt;

    float3 ControlAccelWorld;
    float LambdaLame;

    float3 PendingImpulseWorld;
    float MuLame;

    float3 SplitAxisWorld;
    float SplitStrength;

    float PlasticityRelaxation;
    float ShearThickening;
    float Viscosity;
    float SurfaceTension;

    float Friction;
    float Restitution;
    float Adhesion;
    float MergeAttraction;

    uint ParticleCount;
    uint ObstacleCount;
    uint Flags;
    uint FrameSeed;

    float FloorPlaneY;
    float ParticleMass;
    float ParticleRestVol;
    float Pad0;

    MpmObstacleData Obstacles[MPM_MAX_OBSTACLES];
};

// b1, space3 (RHI CBV slot 3) — SSFR splat & bilateral smooth params (224 bytes)
cbuffer MpmSsfrParams : register(b1, space3)
{
    float4x4 View;
    float4x4 ViewProj;

    uint ScreenWidth;
    uint ScreenHeight;
    uint ParticleCountSsfr;
    float ParticleRenderRadius;

    float ProjY;
    float PixelScale;
    float BlurDirX;
    float BlurDirY;

    uint PassIndex;
    float3 SsfrPad;
};

uint MpmGridCellAddr(uint3 cell)
{
    uint idx = (cell.z * MPM_GRID_DIM + cell.y) * MPM_GRID_DIM + cell.x;
    return MPM_STATS_HEADER_BYTES + idx * 16u;
}

uint MpmPcgHash(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float MpmRand01(uint seed, uint stream)
{
    return float(MpmPcgHash(seed * 1664525u + stream * 1013904223u)) * (1.0f / 4294967296.0f);
}

float MpmDeterminant3x3(float3x3 m)
{
    return dot(m[0], cross(m[1], m[2]));
}

float EvaluateMpmObstacleSdf(MpmObstacleData obs, float3 worldPos, out float3 outNormalWorld)
{
    float3 q = float3(
        dot(obs.WorldToObsRow0.xyz, worldPos) + obs.WorldToObsRow0.w,
        dot(obs.WorldToObsRow1.xyz, worldPos) + obs.WorldToObsRow1.w,
        dot(obs.WorldToObsRow2.xyz, worldPos) + obs.WorldToObsRow2.w);

    uint shapeType = uint(obs.ExtentsAndType.w + 0.5f);
    float sdf = 1.0e5f;
    float3 nObs = float3(0.0f, 1.0f, 0.0f);

    if (shapeType == MPM_OBSTACLE_SPHERE)
    {
        float r = max(obs.ExtentsAndType.x, 0.02f);
        float len = length(q);
        sdf = len - r;
        nObs = (len > 1e-5f) ? (q / len) : float3(0.0f, 1.0f, 0.0f);
    }
    else if (shapeType == MPM_OBSTACLE_CAPSULE)
    {
        float r = max(obs.ExtentsAndType.x, 0.02f);
        float halfCyl = max(obs.ExtentsAndType.y, 0.0f);
        float3 closest = float3(0.0f, clamp(q.y, -halfCyl, halfCyl), 0.0f);
        float3 diff = q - closest;
        float len = length(diff);
        sdf = len - r;
        nObs = (len > 1e-5f) ? (diff / len) : float3(0.0f, 1.0f, 0.0f);
    }
    else
    {
        float3 ext = max(obs.ExtentsAndType.xyz, float3(0.02f, 0.02f, 0.02f));
        float3 d = abs(q) - ext;
        float outsideDist = length(max(d, 0.0f));
        float insideDist = min(max(d.x, max(d.y, d.z)), 0.0f);
        sdf = outsideDist + insideDist;
        if (outsideDist > 1e-5f)
        {
            nObs = normalize(sign(q) * max(d, 0.0f));
        }
        else
        {
            if (d.x >= d.y && d.x >= d.z)
                nObs = float3(q.x >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f);
            else if (d.y >= d.z)
                nObs = float3(0.0f, q.y >= 0.0f ? 1.0f : -1.0f, 0.0f);
            else
                nObs = float3(0.0f, 0.0f, q.z >= 0.0f ? 1.0f : -1.0f);
        }
    }

    outNormalWorld = normalize(
        obs.WorldToObsRow0.xyz * nObs.x +
        obs.WorldToObsRow1.xyz * nObs.y +
        obs.WorldToObsRow2.xyz * nObs.z);
    return sdf;
}

#endif
