#ifndef PBF_FLUID_HLSLI
#define PBF_FLUID_HLSLI

static const uint PBF_MAX_INTERACTORS = 8u;
static const uint PBF_FLAG_RESET = 1u << 0u;
static const uint PBF_FLAG_TERRAIN_COLLISION = 1u << 1u;
static const uint PBF_FLAG_WHITEWATER = 1u << 2u;
static const uint PBF_FLAG_CONTAIN_IN_BOX = 1u << 3u;
static const uint PBF_FLAG_HAS_TERRAIN_HEIGHTMAP = 1u << 4u;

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
    float4 PadParams;

    PbfInteractorData Interactors[PBF_MAX_INTERACTORS];
};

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

#endif // PBF_FLUID_HLSLI
