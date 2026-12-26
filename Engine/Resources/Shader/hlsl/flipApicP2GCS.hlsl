// U4-2 Opt-In Hero Fluid: Local 3D MAC APIC/FLIP P2G Momentum Transfer Compute Shader
// PassMode 0: Clear fixed-point grid accumulators
// PassMode 1: Quadratic B-spline APIC particle-to-grid momentum scatter
// PassMode 2: Grid velocity normalization + solid boundary classification (optional U4-3 128^3 SDF & terrain)
static const uint FLIP_FLAG_RESET = 1u << 0u;
static const uint FLIP_FLAG_HAS_SDF128 = 1u << 1u;
static const uint FLIP_FLAG_CONTAIN_IN_BOX = 1u << 2u;
static const uint FLIP_FLAG_HAS_TERRAIN_HEIGHT = 1u << 3u;
static const uint FLIP_FLAG_HAS_AFFINE_HISTORY = 1u << 4u;
static const uint FLIP_INVALID_BINDLESS_INDEX = 0xFFFFFFFFu;
static const float FLIP_FIXED_SCALE = 4096.0f;

struct GpuFluidParticleState
{
    float4 PositionAndAge;
    float4 PredictedPosAndLambda;
    float4 VelocityAndFoam;
    float4 ColorAndRadius;
};

cbuffer FlipApicParams : register(b0, space3)
{
    float3 BoundsHalfExtents;
    float DeltaTime;

    float3 GravityLocal;
    float FlipRatio;

    uint GridDimX;
    uint GridDimY;
    uint GridDimZ;
    uint MaxParticles;

    float InvCellSizeX;
    float InvCellSizeY;
    float InvCellSizeZ;
    float ParticleRadius;

    uint PassMode;
    uint Flags;
    uint PressureIterIndex;
    uint AffineBufferBindless;

    float3 LocalWindAccel;
    float SorOmega;

    float3 CellSize;
    float MaxVelocity;

    float4 TerrainFloorPlane;
};

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWByteAddressBuffer gGridAccum : register(u1, space3);
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> gVelOut : register(u2, space3);
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> gVelPrevOut : register(u3, space3);
Texture3D<float> gCollisionSdf128 : register(t0, space3);
Texture2D<float2> gTerrainHeight : register(t1, space3);
SamplerState gLinearClamp : register(s0, space1);
ByteAddressBuffer gBindlessBuffers[] : register(t0, space5);

uint CellLinearIndex(uint3 c)
{
    return (c.z * GridDimY + c.y) * GridDimX + c.x;
}

void ComputeQuadraticBSplineWeights(float fx, out float w0, out float w1, out float w2)
{
    float a = 1.5f - fx;
    float b = fx - 1.0f;
    float c = fx - 0.5f;
    w0 = 0.5f * a * a;
    w1 = 0.75f - b * b;
    w2 = 0.5f * c * c;
}

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    uint totalCells = GridDimX * GridDimY * GridDimZ;

    // PassMode 0: Clear fixed-point grid accumulators (4 uints = 16 bytes per cell)
    if (PassMode == 0u)
    {
        if (idx >= totalCells)
            return;
        gGridAccum.Store4(idx * 16u, uint4(0u, 0u, 0u, 0u));
        return;
    }

    // PassMode 1: APIC Quadratic B-Spline P2G Scatter
    if (PassMode == 1u)
    {
        if (idx >= MaxParticles)
            return;

        GpuFluidParticleState p = gParticles[idx];
        if (p.PositionAndAge.w < 0.0f)
            return;

        float3 pos = p.PositionAndAge.xyz;
        float3 maxV = float3(MaxVelocity, MaxVelocity, MaxVelocity);
        float3 vel = clamp(p.VelocityAndFoam.xyz, -maxV, maxV);

        float3 invCell = float3(InvCellSizeX, InvCellSizeY, InvCellSizeZ);
        float3 gridPos = (pos + BoundsHalfExtents) * invCell;
        if (any(gridPos < 0.0f) || gridPos.x >= float(GridDimX) || gridPos.y >= float(GridDimY) || gridPos.z >= float(GridDimZ))
            return;

        float3 nodePos = gridPos - 0.5f;
        int3 baseCell = int3(floor(nodePos - 0.5f));
        float3 fx = nodePos - float3(baseCell);

        float wx[3];
        float wy[3];
        float wz[3];
        ComputeQuadraticBSplineWeights(fx.x, wx[0], wx[1], wx[2]);
        ComputeQuadraticBSplineWeights(fx.y, wy[0], wy[1], wy[2]);
        ComputeQuadraticBSplineWeights(fx.z, wz[0], wz[1], wz[2]);

        float3 cRow0 = float3(0.0f, 0.0f, 0.0f);
        float3 cRow1 = float3(0.0f, 0.0f, 0.0f);
        float3 cRow2 = float3(0.0f, 0.0f, 0.0f);
        if ((Flags & FLIP_FLAG_HAS_AFFINE_HISTORY) != 0u &&
            (Flags & FLIP_FLAG_RESET) == 0u &&
            AffineBufferBindless != FLIP_INVALID_BINDLESS_INDEX)
        {
            ByteAddressBuffer affineBuf = gBindlessBuffers[NonUniformResourceIndex(AffineBufferBindless)];
            uint addr = idx * 48u;
            cRow0 = asfloat(affineBuf.Load3(addr));
            cRow1 = asfloat(affineBuf.Load3(addr + 16u));
            cRow2 = asfloat(affineBuf.Load3(addr + 32u));
        }

        [unroll]
        for (int k = 0; k < 3; ++k)
        {
            int cz = baseCell.z + k;
            if (cz < 0 || cz >= int(GridDimZ))
                continue;
            [unroll]
            for (int j = 0; j < 3; ++j)
            {
                int cy = baseCell.y + j;
                if (cy < 0 || cy >= int(GridDimY))
                    continue;
                [unroll]
                for (int i = 0; i < 3; ++i)
                {
                    int cx = baseCell.x + i;
                    if (cx < 0 || cx >= int(GridDimX))
                        continue;

                    float w = wx[i] * wy[j] * wz[k];
                    if (w <= 1e-5f)
                        continue;

                    float3 dPos = (float3(cx, cy, cz) + 0.5f - gridPos) * CellSize;
                    float3 affineDelta = float3(dot(cRow0, dPos), dot(cRow1, dPos), dot(cRow2, dPos));
                    float3 vNode = clamp(vel + affineDelta, -maxV, maxV);

                    int qx = int(clamp(round(w * vNode.x * FLIP_FIXED_SCALE), -2000000.0f, 2000000.0f));
                    int qy = int(clamp(round(w * vNode.y * FLIP_FIXED_SCALE), -2000000.0f, 2000000.0f));
                    int qz = int(clamp(round(w * vNode.z * FLIP_FIXED_SCALE), -2000000.0f, 2000000.0f));
                    uint qw = uint(max(round(w * FLIP_FIXED_SCALE), 1.0f));

                    uint cellAddr = CellLinearIndex(uint3(cx, cy, cz)) * 16u;
                    uint dummy;
                    gGridAccum.InterlockedAdd(cellAddr + 0u, asuint(qx), dummy);
                    gGridAccum.InterlockedAdd(cellAddr + 4u, asuint(qy), dummy);
                    gGridAccum.InterlockedAdd(cellAddr + 8u, asuint(qz), dummy);
                    gGridAccum.InterlockedAdd(cellAddr + 12u, qw, dummy);
                }
            }
        }
        return;
    }

    // PassMode 2: Normalize Grid Momentum + Classify Solid/Fluid/Air Cells
    if (idx >= totalCells)
        return;

    uint cx = idx % GridDimX;
    uint cy = (idx / GridDimX) % GridDimY;
    uint cz = idx / (GridDimX * GridDimY);
    uint3 cell = uint3(cx, cy, cz);

    float3 uvw = (float3(cell) + 0.5f) / float3(GridDimX, GridDimY, GridDimZ);
    float3 localPos = (uvw * 2.0f - 1.0f) * BoundsHalfExtents;

    bool isSolid = (cy == 0u) || (localPos.y <= TerrainFloorPlane.w);
    if ((Flags & FLIP_FLAG_CONTAIN_IN_BOX) != 0u)
    {
        if (cx == 0u || cx + 1u == GridDimX || cz == 0u || cz + 1u == GridDimZ || cy + 1u == GridDimY)
            isSolid = true;
    }
    if (!isSolid && (Flags & FLIP_FLAG_HAS_SDF128) != 0u)
    {
        float sdf = gCollisionSdf128.SampleLevel(gLinearClamp, uvw, 0.0f);
        if (sdf <= 0.0f)
            isSolid = true;
    }
    if (!isSolid && (Flags & FLIP_FLAG_HAS_TERRAIN_HEIGHT) != 0u)
    {
        float2 hSample = gTerrainHeight.SampleLevel(gLinearClamp, uvw.xz, 0.0f);
        // Only classify dry terrain (not submerged plunge pool floor above water) as solid
        bool isWater = (hSample.y > hSample.x + 0.02f);
        if (!isWater && localPos.y <= hSample.x)
            isSolid = true;
    }

    if (isSolid)
    {
        float4 solidVal = float4(0.0f, 0.0f, 0.0f, -1.0f);
        gVelOut[cell] = solidVal;
        gVelPrevOut[cell] = solidVal;
        return;
    }

    uint4 accum = gGridAccum.Load4(idx * 16u);
    if (accum.w == 0u)
    {
        float4 airVal = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gVelOut[cell] = airVal;
        gVelPrevOut[cell] = airVal;
        return;
    }

    float invWeight = 1.0f / float(accum.w);
    float3 vel = float3(asint(accum.x), asint(accum.y), asint(accum.z)) * invWeight;
    float3 maxV = float3(MaxVelocity, MaxVelocity, MaxVelocity);
    vel = clamp(vel, -maxV, maxV);

    float4 fluidVal = float4(vel, 1.0f);
    gVelOut[cell] = fluidVal;
    gVelPrevOut[cell] = fluidVal;
}
