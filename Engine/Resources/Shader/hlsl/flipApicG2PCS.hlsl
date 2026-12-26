// U4-2 Opt-In Hero Fluid: Local 3D MAC APIC/FLIP G2P Velocity Blend + Affine Matrix Update
// Combines divergence-free FLIP/PIC velocity transfer with APIC affine momentum (C_p) and optional U4-3 128^3 SDF collision push-out.
static const uint FLIP_FLAG_HAS_SDF128 = 1u << 1u;
static const uint FLIP_FLAG_CONTAIN_IN_BOX = 1u << 2u;

struct GpuFluidParticleState
{
    float4 PositionAndAge;
    float4 PredictedPosAndLambda;
    float4 VelocityAndFoam;
    float4 ColorAndRadius;
};

struct GpuFlipParticleAffine
{
    float4 Row0;
    float4 Row1;
    float4 Row2;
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

Texture3D<float4> gVelNew : register(t0, space3);
Texture3D<float4> gVelOld : register(t1, space3);
Texture3D<float> gCollisionSdf128 : register(t2, space3);
SamplerState gLinearClamp : register(s0, space1);

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWStructuredBuffer<GpuFlipParticleAffine> gAffineOut : register(u1, space3);

void ComputeQuadraticBSplineWeights(float fx, out float w0, out float w1, out float w2)
{
    float a = 1.5f - fx;
    float b = fx - 1.0f;
    float c = fx - 0.5f;
    w0 = 0.5f * a * a;
    w1 = 0.75f - b * b;
    w2 = 0.5f * c * c;
}

float3 ComputeSdf128Normal(float3 uvw)
{
    float eps = 1.0f / 128.0f;
    float gx = gCollisionSdf128.SampleLevel(gLinearClamp, saturate(uvw + float3(eps, 0.0f, 0.0f)), 0.0f)
             - gCollisionSdf128.SampleLevel(gLinearClamp, saturate(uvw - float3(eps, 0.0f, 0.0f)), 0.0f);
    float gy = gCollisionSdf128.SampleLevel(gLinearClamp, saturate(uvw + float3(0.0f, eps, 0.0f)), 0.0f)
             - gCollisionSdf128.SampleLevel(gLinearClamp, saturate(uvw - float3(0.0f, eps, 0.0f)), 0.0f);
    float gz = gCollisionSdf128.SampleLevel(gLinearClamp, saturate(uvw + float3(0.0f, 0.0f, eps)), 0.0f)
             - gCollisionSdf128.SampleLevel(gLinearClamp, saturate(uvw - float3(0.0f, 0.0f, eps)), 0.0f);
    float3 g = float3(gx, gy, gz) / max(BoundsHalfExtents * 2.0f, float3(0.1f, 0.1f, 0.1f));
    float len = length(g);
    return (len > 1e-6f) ? (g / len) : float3(0.0f, 1.0f, 0.0f);
}

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    GpuFlipParticleAffine affine;
    affine.Row0 = float4(0.0f, 0.0f, 0.0f, 0.0f);
    affine.Row1 = float4(0.0f, 0.0f, 0.0f, 0.0f);
    affine.Row2 = float4(0.0f, 0.0f, 0.0f, 0.0f);

    if (p.PositionAndAge.w < 0.0f)
    {
        gAffineOut[idx] = affine;
        return;
    }

    float3 pos = p.PositionAndAge.xyz;
    float3 prevParticleVel = p.VelocityAndFoam.xyz;

    float3 invCell = float3(InvCellSizeX, InvCellSizeY, InvCellSizeZ);
    float3 gridPos = (pos + BoundsHalfExtents) * invCell;
    if (any(gridPos < 0.0f) || gridPos.x >= float(GridDimX) || gridPos.y >= float(GridDimY) || gridPos.z >= float(GridDimZ))
    {
        gAffineOut[idx] = affine;
        return;
    }

    float3 nodePos = gridPos - 0.5f;
    int3 baseCell = int3(floor(nodePos - 0.5f));
    float3 fx = nodePos - float3(baseCell);

    float wx[3];
    float wy[3];
    float wz[3];
    ComputeQuadraticBSplineWeights(fx.x, wx[0], wx[1], wx[2]);
    ComputeQuadraticBSplineWeights(fx.y, wy[0], wy[1], wy[2]);
    ComputeQuadraticBSplineWeights(fx.z, wz[0], wz[1], wz[2]);

    float3 vPic = float3(0.0f, 0.0f, 0.0f);
    float3 vOldGrid = float3(0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;

    float3 bRow0 = float3(0.0f, 0.0f, 0.0f);
    float3 bRow1 = float3(0.0f, 0.0f, 0.0f);
    float3 bRow2 = float3(0.0f, 0.0f, 0.0f);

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

                float4 nNew = gVelNew.Load(int4(cx, cy, cz, 0));
                if (nNew.w < 0.5f)
                    continue;

                float w = wx[i] * wy[j] * wz[k];
                if (w <= 1e-5f)
                    continue;

                float4 nOld = gVelOld.Load(int4(cx, cy, cz, 0));
                float3 dPos = (float3(cx, cy, cz) + 0.5f - gridPos) * CellSize;

                vPic += nNew.xyz * w;
                vOldGrid += nOld.xyz * w;
                weightSum += w;

                // APIC B_p = sum w_i * v_i * d_i^T
                bRow0 += (w * nNew.x) * dPos;
                bRow1 += (w * nNew.y) * dPos;
                bRow2 += (w * nNew.z) * dPos;
            }
        }
    }

    float3 finalVel = prevParticleVel;
    if (weightSum > 1e-5f)
    {
        float invW = 1.0f / weightSum;
        vPic *= invW;
        vOldGrid *= invW;

        float3 deltaV = vPic - vOldGrid;
        float3 vFlip = prevParticleVel + deltaV;
        float ratio = saturate(FlipRatio);
        finalVel = lerp(vPic, vFlip, ratio);

        // Quadratic B-spline APIC inverse inertia tensor D_p^{-1} = diag(4/dx^2, 4/dy^2, 4/dz^2)
        float3 invInertia = 4.0f * (invCell * invCell) * invW;
        float3 maxC = float3(40.0f, 40.0f, 40.0f);
        float3 cRow0 = clamp(bRow0 * invInertia, -maxC, maxC);
        float3 cRow1 = clamp(bRow1 * invInertia, -maxC, maxC);
        float3 cRow2 = clamp(bRow2 * invInertia, -maxC, maxC);
        affine.Row0 = float4(cRow0, 0.0f);
        affine.Row1 = float4(cRow1, 0.0f);
        affine.Row2 = float4(cRow2, 0.0f);
    }

    // Optional U4-3 128^3 High-Res Local Collision SDF push-out & normal velocity projection
    if ((Flags & FLIP_FLAG_HAS_SDF128) != 0u)
    {
        float3 uvw = saturate((pos + BoundsHalfExtents) / max(BoundsHalfExtents * 2.0f, float3(0.1f, 0.1f, 0.1f)));
        float sdf = gCollisionSdf128.SampleLevel(gLinearClamp, uvw, 0.0f);
        if (sdf < ParticleRadius)
        {
            float3 n = ComputeSdf128Normal(uvw);
            pos += n * (ParticleRadius - sdf);
            float vn = dot(finalVel, n);
            if (vn < 0.0f)
                finalVel -= n * vn;
        }
    }

    if ((Flags & FLIP_FLAG_CONTAIN_IN_BOX) != 0u)
    {
        float3 minB = -BoundsHalfExtents + ParticleRadius;
        float3 maxB =  BoundsHalfExtents - ParticleRadius;
        pos = clamp(pos, minB, maxB);
    }

    float speed = length(finalVel);
    if (speed > MaxVelocity)
        finalVel *= (MaxVelocity / speed);

    p.PositionAndAge.xyz = pos;
    p.VelocityAndFoam.xyz = finalVel;
    gParticles[idx] = p;
    gAffineOut[idx] = affine;
}
