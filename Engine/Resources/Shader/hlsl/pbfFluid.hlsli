#ifndef PBF_FLUID_HLSLI
#define PBF_FLUID_HLSLI

#include "pbfContacts.hlsli"

static const uint PBF_MAX_INTERACTORS = 8u;
static const uint PBF_MAX_OBSTACLES = 16u;
static const uint PBF_FLAG_RESET = 1u << 0u;
static const uint PBF_FLAG_TERRAIN_COLLISION = 1u << 1u;
static const uint PBF_FLAG_WHITEWATER = 1u << 2u;
static const uint PBF_FLAG_CONTAIN_IN_BOX = 1u << 3u;
static const uint PBF_FLAG_HAS_TERRAIN_HEIGHTMAP = 1u << 4u;
static const uint PBF_FLAG_COLLIDER_COLLISION = 1u << 5u;
static const uint PBF_FLAG_COHESIVE_BLOB = 1u << 6u;

static const uint PBF_OBSTACLE_BOX = 0u;
static const uint PBF_OBSTACLE_SPHERE = 1u;
static const uint PBF_OBSTACLE_CAPSULE = 2u;

static const uint PBF_EMITTER_BOX = 0u;
static const uint PBF_EMITTER_NOZZLE = 1u;
static const uint PBF_EMITTER_SPHERE = 2u;

static const uint PBF_INVALID_INDEX = 0xFFFFFFFFu;
static const uint PBF_MAX_NEIGHBORS_PER_CELL = 24u;

struct GpuFluidParticleState
{
    float4 PositionAndAge;        // xyz: 로컬 위치, w: 남은 수명 (< 0 비활성)
    float4 PredictedPosAndLambda; // xyz: 예측 위치 p*, w: 라그랑주 승수 lambda
    float4 VelocityAndFoam;       // xyz: 속도 v, w: Whitewater(거품/물보라) 에너지
    float4 ColorAndRadius;        // rgb: 액체 틴트, w: 입자 반경
};

struct PbfInteractorData
{
    float4 LocalPositionAndRadius;   // xyz: 볼륨 로컬 위치, w: 로컬 반경
    float4 LocalVelocityAndStrength; // xyz: 볼륨 로컬 속도(m/s), w: 교란 강도
};

struct PbfObstacleData
{
    float4 LocalToObsRow0;      // xyz: 장애물 X단위축(볼륨 로컬), w: -dot(X, center)
    float4 LocalToObsRow1;      // xyz: 장애물 Y단위축(볼륨 로컬), w: -dot(Y, center)
    float4 LocalToObsRow2;      // xyz: 장애물 Z단위축(볼륨 로컬), w: -dot(Z, center)
    float4 ExtentsAndType;      // Box: halfExtents, Sphere: (r,r,r), Capsule: (r, halfCyl, r), w: type(0/1/2)
    float4 VelocityAndFriction; // xyz: 볼륨 로컬 장애물 선속도(m/s), w: 마찰 계수
};

cbuffer PbfSimParams : register(b0, space3)
{
    uint MaxParticles;
    uint SpawnStartIndex;
    uint SpawnCount;
    float DeltaTime;

    float3 BoundsHalfExtents;
    float ParticleRadius;

    float3 EmitterOffset;
    float KernelRadius;

    float3 EmitterHalfExtents;
    float RestDensity;

    float3 InitialVelocity;
    float Viscosity;

    float3 LocalWindAccel;
    float SurfaceTension;

    float3 GravityLocal;
    float ElapsedTime;

    float3 LiquidColor;
    uint EmitterShape;

    uint HashTableSize;
    uint Flags;
    uint FrameSeed;
    uint InteractorCount;

    float Poly6Coeff;
    float SpikyGradCoeff;
    float InvKernelRadius;
    float ParticleMass;

    float4 TerrainFloorPlane; // xyz: 로컬 바닥 법선, w: 로컬 바닥 Y
    float DebugSdfMode;
    uint ObstacleCount;
    uint ContactCapacity;
    float BlobAnchorStiffness;

    PbfInteractorData Interactors[PBF_MAX_INTERACTORS];
    PbfObstacleData Obstacles[PBF_MAX_OBSTACLES];
    float4x4 ContactLocalToWorld;
    float4x4 ContactNormalToWorld;
    uint4 ObstacleOwners[4];
};

// u1: 해시 헤드 → 입자별 next → 접촉 헤더(사용 슬롯, 누락, 예약 2개) → 64B 슬롯.
uint PbfContactHeader()
{
    return (HashTableSize + MaxParticles) * 4u;
}

uint PbfContactSlot(uint slot)
{
    return PbfContactAddress(PbfContactHeader(), slot);
}

// 높이맵은 볼륨 로컬 XZ의 셀 중심에 저장된다. R만 미분해 수면 경계는 제외한다.
float3 PbfTerrainNormal(Texture2D<float2> heights, SamplerState linearClamp, float2 uv)
{
    uint width, height;
    heights.GetDimensions(width, height);
    float2 texel = 1.0f / float2(width, height);
    float2 stepXZ = texel * max(2.0f * BoundsHalfExtents.xz, float2(0.1f, 0.1f));
    float dx = heights.SampleLevel(linearClamp, uv + float2(texel.x, 0), 0).x
             - heights.SampleLevel(linearClamp, uv - float2(texel.x, 0), 0).x;
    float dz = heights.SampleLevel(linearClamp, uv + float2(0, texel.y), 0).x
             - heights.SampleLevel(linearClamp, uv - float2(0, texel.y), 0).x;
    return normalize(float3(-dx / (2.0f * stepXZ.x), 1.0f, -dz / (2.0f * stepXZ.y)));
}

uint PbfPcgHash(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float PbfRand01(uint seed, uint stream)
{
    return float(PbfPcgHash(seed * 1664525u + stream * 1013904223u)) * (1.0f / 4294967296.0f);
}

int3 PbfPosToCell(float3 pos)
{
    return int3(floor(pos * InvKernelRadius));
}

uint PbfHashCell(int3 cell)
{
    uint h = (uint(cell.x) * 73856093u) ^ (uint(cell.y) * 19349663u) ^ (uint(cell.z) * 83492791u);
    return h & (HashTableSize - 1u);
}

float PbfPoly6(float rSq, float hSq)
{
    if (rSq >= hSq)
        return 0.0f;
    float diff = hSq - rSq;
    return Poly6Coeff * diff * diff * diff;
}

float3 PbfSpikyGrad(float3 diff, float r, float h)
{
    if (r <= 1e-6f || r >= h)
        return float3(0.0f, 0.0f, 0.0f);
    float d = h - r;
    return (SpikyGradCoeff * d * d / r) * diff;
}

// 해석적 장애물 SDF(Box OBB / Sphere / Capsule Y)와 볼륨 로컬 외향 단위 법선 계산
float EvaluatePbfObstacleSdf(PbfObstacleData obs, float3 localPos, out float3 outNormalLocal)
{
    float3 q = float3(
        dot(obs.LocalToObsRow0.xyz, localPos) + obs.LocalToObsRow0.w,
        dot(obs.LocalToObsRow1.xyz, localPos) + obs.LocalToObsRow1.w,
        dot(obs.LocalToObsRow2.xyz, localPos) + obs.LocalToObsRow2.w);

    uint shapeType = uint(obs.ExtentsAndType.w + 0.5f);
    float sdf = 1.0e5f;
    float3 nObs = float3(0.0f, 1.0f, 0.0f);

    if (shapeType == PBF_OBSTACLE_SPHERE)
    {
        float r = max(obs.ExtentsAndType.x, 0.02f);
        float len = length(q);
        sdf = len - r;
        nObs = (len > 1e-5f) ? (q / len) : float3(0.0f, 1.0f, 0.0f);
    }
    else if (shapeType == PBF_OBSTACLE_CAPSULE)
    {
        float r = max(obs.ExtentsAndType.x, 0.02f);
        float halfCyl = max(obs.ExtentsAndType.y, 0.0f);
        float3 spine = float3(0.0f, clamp(q.y, -halfCyl, halfCyl), 0.0f);
        float3 diff = q - spine;
        float len = length(diff);
        sdf = len - r;
        nObs = (len > 1e-5f) ? (diff / len) : float3(0.0f, 1.0f, 0.0f);
    }
    else
    {
        float3 b = max(obs.ExtentsAndType.xyz, float3(0.02f, 0.02f, 0.02f));
        float3 d = abs(q) - b;
        float3 outV = max(d, 0.0f);
        float outDist = length(outV);
        float inDist = min(max(d.x, max(d.y, d.z)), 0.0f);
        sdf = outDist + inDist;
        if (outDist > 1e-5f)
        {
            float3 s = float3(q.x >= 0.0f ? 1.0f : -1.0f, q.y >= 0.0f ? 1.0f : -1.0f, q.z >= 0.0f ? 1.0f : -1.0f);
            nObs = normalize(outV * s);
        }
        else if (d.x >= d.y && d.x >= d.z)
        {
            nObs = float3(q.x >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f);
        }
        else if (d.y >= d.z)
        {
            nObs = float3(0.0f, q.y >= 0.0f ? 1.0f : -1.0f, 0.0f);
        }
        else
        {
            nObs = float3(0.0f, 0.0f, q.z >= 0.0f ? 1.0f : -1.0f);
        }
    }

    outNormalLocal = normalize(
        obs.LocalToObsRow0.xyz * nObs.x +
        obs.LocalToObsRow1.xyz * nObs.y +
        obs.LocalToObsRow2.xyz * nObs.z + float3(0.0f, 1e-6f, 0.0f));
    return sdf;
}

#endif // PBF_FLUID_HLSLI
