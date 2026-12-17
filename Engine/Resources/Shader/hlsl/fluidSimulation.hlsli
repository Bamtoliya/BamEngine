#ifndef FLUID_SIMULATION_HLSLI
#define FLUID_SIMULATION_HLSLI

static const uint MAX_FLUID_INTERACTORS = 8u;

struct FluidInteractorData
{
    float4 LocalPositionAndRadius;   // xyz: 볼륨 로컬 위치, w: 로컬 반경
    float4 LocalVelocityAndStrength; // xyz: 볼륨 로컬 이동 속도(m/s), w: 교란 강도
};

cbuffer FluidSimParams : register(b0, space3)
{
    uint3 GridSize;
    float DeltaTime;

    float3 BoundsHalfExtents;
    float InjectionRate;

    float3 SourceOffset;
    float SourceRadius;

    float3 LocalWindAccel;
    float Buoyancy;

    float Vorticity;
    float Dissipation;
    float ElapsedTime;
    uint ResetFlag;

    float3 InvGridSize;
    float CellSize;

    uint InteractorCount;
    uint UseBFECC;
    uint Pad0;
    uint Pad1;

    FluidInteractorData Interactors[MAX_FLUID_INTERACTORS];
};

bool IsInsideFluidGrid(uint3 id)
{
    return id.x < GridSize.x && id.y < GridSize.y && id.z < GridSize.z;
}

int3 ClampFluidCoord(int3 coord)
{
    return clamp(coord, int3(0, 0, 0), int3(GridSize) - int3(1, 1, 1));
}

// 복셀 중심 [0..N-1] -> 볼륨 로컬 좌표 [-BoundsHalfExtents, +BoundsHalfExtents]
float3 VoxelToLocalPos(uint3 id)
{
    float3 uvw = (float3(id) + 0.5f) * InvGridSize;
    return (uvw * 2.0f - 1.0f) * BoundsHalfExtents;
}

float FluidHash31(float3 p)
{
    p = frac(p * float3(0.1031f, 0.1030f, 0.0973f));
    p += dot(p, p.yxz + 33.33f);
    return frac((p.x + p.y) * p.z);
}

float FluidValueNoise3D(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    float3 u = f * f * (3.0f - 2.0f * f);

    float n000 = FluidHash31(i + float3(0.0f, 0.0f, 0.0f));
    float n100 = FluidHash31(i + float3(1.0f, 0.0f, 0.0f));
    float n010 = FluidHash31(i + float3(0.0f, 1.0f, 0.0f));
    float n110 = FluidHash31(i + float3(1.0f, 1.0f, 0.0f));
    float n001 = FluidHash31(i + float3(0.0f, 0.0f, 1.0f));
    float n101 = FluidHash31(i + float3(1.0f, 0.0f, 1.0f));
    float n011 = FluidHash31(i + float3(0.0f, 1.0f, 1.0f));
    float n111 = FluidHash31(i + float3(1.0f, 1.0f, 1.0f));

    float nx00 = lerp(n000, n100, u.x);
    float nx10 = lerp(n010, n110, u.x);
    float nx01 = lerp(n001, n101, u.x);
    float nx11 = lerp(n011, n111, u.x);
    return lerp(lerp(nx00, nx10, u.y), lerp(nx01, nx11, u.y), u.z);
}

#endif // FLUID_SIMULATION_HLSLI
