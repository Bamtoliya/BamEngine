// U4-2 Opt-In Hero Fluid: Local 3D MAC Divergence-Free Pressure Projection (Red-Black SOR)
// PassMode 0: Compute divergence from P2G velocity field & initialize pressure = 0
// PassMode 1: Red-Black SOR pressure Poisson iteration (Solid Neumann BC, Air Dirichlet p = 0 BC)
// PassMode 2: Subtract pressure gradient to enforce divergence-free velocity + solid no-penetration BC
static const uint FLIP_FLAG_CONTAIN_IN_BOX = 1u << 2u;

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

Texture3D<float4> gVelIn : register(t0, space3);
Texture3D<float2> gPressureIn : register(t1, space3);
[[vk::image_format("rg16f")]]
RWTexture3D<float2> gPressureOut : register(u2, space3);
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> gVelOut : register(u3, space3);

bool IsOutOfGrid(int3 c)
{
    return c.x < 0 || c.x >= int(GridDimX) ||
           c.y < 0 || c.y >= int(GridDimY) ||
           c.z < 0 || c.z >= int(GridDimZ);
}

bool IsOutOfBoundsSolid(int3 c)
{
    if (c.y < 0)
        return true;
    if ((Flags & FLIP_FLAG_CONTAIN_IN_BOX) != 0u)
        return IsOutOfGrid(c);
    return false;
}

float4 LoadVelCell(int3 c)
{
    if (IsOutOfGrid(c))
        return float4(0.0f, 0.0f, 0.0f, IsOutOfBoundsSolid(c) ? -1.0f : 0.0f);
    return gVelIn.Load(int4(c, 0));
}

float LoadPressureNeighbor(int3 c, float centerP, out float fluidOrAirMask)
{
    if (IsOutOfGrid(c))
    {
        if (IsOutOfBoundsSolid(c))
        {
            fluidOrAirMask = 0.0f;
            return centerP;
        }
        fluidOrAirMask = 1.0f;
        return 0.0f;
    }
    float cellType = gVelIn.Load(int4(c, 0)).w;
    if (cellType < -0.5f)
    {
        // Solid Neumann BC: dp/dn = 0
        fluidOrAirMask = 0.0f;
        return centerP;
    }
    fluidOrAirMask = 1.0f;
    if (cellType < 0.5f)
        return 0.0f; // Free-surface Air Dirichlet BC: p = 0
    return gPressureIn.Load(int4(c, 0)).x;
}

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= GridDimX || id.y >= GridDimY || id.z >= GridDimZ)
        return;

    int3 c = int3(id);
    float4 centerVelType = gVelIn.Load(int4(c, 0));
    float centerType = centerVelType.w;

    // PassMode 0: Divergence computation & pressure reset
    if (PassMode == 0u)
    {
        if (centerType < 0.5f)
        {
            gPressureOut[id] = float2(0.0f, 0.0f);
            return;
        }

        float4 vL = LoadVelCell(c + int3(-1, 0, 0));
        float4 vR = LoadVelCell(c + int3( 1, 0, 0));
        float4 vD = LoadVelCell(c + int3( 0,-1, 0));
        float4 vU = LoadVelCell(c + int3( 0, 1, 0));
        float4 vB = LoadVelCell(c + int3( 0, 0,-1));
        float4 vF = LoadVelCell(c + int3( 0, 0, 1));

        // Face-averaged velocities with zero normal velocity at solid faces
        float uR = (vR.w < -0.5f) ? 0.0f : ((vR.w > 0.5f) ? 0.5f * (centerVelType.x + vR.x) : centerVelType.x);
        float uL = (vL.w < -0.5f) ? 0.0f : ((vL.w > 0.5f) ? 0.5f * (centerVelType.x + vL.x) : centerVelType.x);
        float vUp = (vU.w < -0.5f) ? 0.0f : ((vU.w > 0.5f) ? 0.5f * (centerVelType.y + vU.y) : centerVelType.y);
        float vDn = (vD.w < -0.5f) ? 0.0f : ((vD.w > 0.5f) ? 0.5f * (centerVelType.y + vD.y) : centerVelType.y);
        float wFr = (vF.w < -0.5f) ? 0.0f : ((vF.w > 0.5f) ? 0.5f * (centerVelType.z + vF.z) : centerVelType.z);
        float wBk = (vB.w < -0.5f) ? 0.0f : ((vB.w > 0.5f) ? 0.5f * (centerVelType.z + vB.z) : centerVelType.z);

        // Scale divergence into isotropic grid units
        float avgInvDx = (InvCellSizeX + InvCellSizeY + InvCellSizeZ) * (1.0f / 3.0f);
        float div = ((uR - uL) * InvCellSizeX + (vUp - vDn) * InvCellSizeY + (wFr - wBk) * InvCellSizeZ) / max(avgInvDx, 1e-4f);
        gPressureOut[id] = float2(0.0f, clamp(div, -500.0f, 500.0f));
        return;
    }

    // PassMode 1: Red-Black SOR Pressure Poisson Iteration
    if (PassMode == 1u)
    {
        if (centerType < 0.5f)
        {
            gPressureOut[id] = float2(0.0f, 0.0f);
            return;
        }

        float2 curPD = gPressureIn.Load(int4(c, 0));
        float pOld = curPD.x;
        float div = curPD.y;

        uint parity = (id.x + id.y + id.z + PressureIterIndex) & 1u;
        if (parity != 0u)
        {
            gPressureOut[id] = curPD;
            return;
        }

        float mL, mR, mD, mU, mB, mF;
        float pL = LoadPressureNeighbor(c + int3(-1, 0, 0), pOld, mL);
        float pR = LoadPressureNeighbor(c + int3( 1, 0, 0), pOld, mR);
        float pD = LoadPressureNeighbor(c + int3( 0,-1, 0), pOld, mD);
        float pU = LoadPressureNeighbor(c + int3( 0, 1, 0), pOld, mU);
        float pB = LoadPressureNeighbor(c + int3( 0, 0,-1), pOld, mB);
        float pF = LoadPressureNeighbor(c + int3( 0, 0, 1), pOld, mF);

        float nonSolidCount = mL + mR + mD + mU + mB + mF;
        float pTarget = pOld;
        if (nonSolidCount > 0.5f)
        {
            float sumP = pL * mL + pR * mR + pD * mD + pU * mU + pB * mB + pF * mF;
            pTarget = (sumP - div) / nonSolidCount;
        }

        float omega = clamp(SorOmega, 1.0f, 1.65f);
        float pNew = clamp(lerp(pOld, pTarget, omega), -500.0f, 500.0f);
        gPressureOut[id] = float2(pNew, div);
        return;
    }

    // PassMode 2: Subtract Pressure Gradient -> Divergence-Free Velocity
    if (centerType < 0.5f)
    {
        gVelOut[id] = float4(0.0f, 0.0f, 0.0f, centerType);
        return;
    }

    float pC = gPressureIn.Load(int4(c, 0)).x;
    float mL, mR, mD, mU, mB, mF;
    float pL = LoadPressureNeighbor(c + int3(-1, 0, 0), pC, mL);
    float pR = LoadPressureNeighbor(c + int3( 1, 0, 0), pC, mR);
    float pD = LoadPressureNeighbor(c + int3( 0,-1, 0), pC, mD);
    float pU = LoadPressureNeighbor(c + int3( 0, 1, 0), pC, mU);
    float pB = LoadPressureNeighbor(c + int3( 0, 0,-1), pC, mB);
    float pF = LoadPressureNeighbor(c + int3( 0, 0, 1), pC, mF);

    float avgCell = (CellSize.x + CellSize.y + CellSize.z) * (1.0f / 3.0f);
    float3 gradP = float3(
        0.5f * (pR - pL) * (avgCell * InvCellSizeX),
        0.5f * (pU - pD) * (avgCell * InvCellSizeY),
        0.5f * (pF - pB) * (avgCell * InvCellSizeZ));

    float3 vel = centerVelType.xyz - gradP;

    // Enforce solid no-penetration boundary conditions
    if (mL < 0.5f) vel.x = max(vel.x, 0.0f);
    if (mR < 0.5f) vel.x = min(vel.x, 0.0f);
    if (mD < 0.5f) vel.y = max(vel.y, 0.0f);
    if (mU < 0.5f) vel.y = min(vel.y, 0.0f);
    if (mB < 0.5f) vel.z = max(vel.z, 0.0f);
    if (mF < 0.5f) vel.z = min(vel.z, 0.0f);

    float speed = length(vel);
    if (speed > MaxVelocity)
        vel *= (MaxVelocity / speed);

    gVelOut[id] = float4(vel, 1.0f);
}
