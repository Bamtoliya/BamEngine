// Unified Water U3: 2D Shallow Water Equations (SWE) Compute Shader.
// Propagates dynamic ripples/wakes on bounded water bodies with CFL-safe integration,
// Neumann zero-flux reflection on solid obstacle boundaries, absorbing domain edges,
// and dynamic wake/splash impulse injection.
// Compatible with Slang DXIL, SPIR-V (vulkan1.3), and WebGPU WGSL.

#define SWE2D_MAX_IMPULSES 16

struct ShallowWater2DParams
{
    uint GridWidth;
    uint GridHeight;
    float DeltaTime;
    float WaveSpeed;

    float CellSizeX;
    float CellSizeZ;
    float Damping;
    float ObstacleReflectivity;

    float2 WorldOriginXZ;
    float2 WorldExtentXZ;

    uint ImpulseCount;
    float EdgeSpongeWidth;
    float MaxHeightClamp;
    float Pad0;

    // Each impulse: xy = world XZ, z = radius (m), w = height/velocity strength
    float4 Impulses[SWE2D_MAX_IMPULSES];
};

ConstantBuffer<ShallowWater2DParams> gSweParams : register(b0, space3);

// Previous state: r = eta(t), g = eta(t - dt), b = velX, a = velZ
Texture2D<float4> gPrevState : register(t0, space3);
// Static/dynamic mask: r = obstacle (>0.5 solid), g = bedDepth (m)
Texture2D<float4> gObstacleMask : register(t1, space3);

// Next state: r = eta(t + dt), g = eta(t), b = velX, a = velZ
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gNextState : register(u2, space3);
// Visual surface map: r = eta(t + dt), g = velX, b = velZ, a = normalSlopeMag / obstacle
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gSurfaceOut : register(u3, space3);

float SampleHeightReflective(int2 coord, int2 dims, float centerEta, float reflectivity)
{
    const int2 clamped = clamp(coord, int2(0, 0), dims - int2(1, 1));
    const float obs = gObstacleMask.Load(int3(clamped, 0)).r;
    if (obs > 0.5f)
        return centerEta * reflectivity;
    return gPrevState.Load(int3(clamped, 0)).r;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint width = max(gSweParams.GridWidth, 1u);
    const uint height = max(gSweParams.GridHeight, 1u);
    if (dispatchId.x >= width || dispatchId.y >= height)
        return;

    const int2 dims = int2(int(width), int(height));
    const int2 p = int2(dispatchId.xy);

    const float4 mask = gObstacleMask.Load(int3(p, 0));
    if (mask.r > 0.5f)
    {
        gNextState[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gSurfaceOut[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }

    const float4 prev = gPrevState.Load(int3(p, 0));
    const float etaCurr = prev.r;
    const float etaPrev = prev.g;

    const float refl = clamp(gSweParams.ObstacleReflectivity, 0.0f, 1.0f);
    const float hL = SampleHeightReflective(p + int2(-1, 0), dims, etaCurr, refl);
    const float hR = SampleHeightReflective(p + int2(1, 0), dims, etaCurr, refl);
    const float hD = SampleHeightReflective(p + int2(0, -1), dims, etaCurr, refl);
    const float hU = SampleHeightReflective(p + int2(0, 1), dims, etaCurr, refl);

    const float dx = max(gSweParams.CellSizeX, 0.05f);
    const float dz = max(gSweParams.CellSizeZ, 0.05f);
    const float minCell = min(dx, dz);
    const float dt = clamp(gSweParams.DeltaTime, 0.0f, 1.0f / 30.0f);

    // Strict CFL stability guard: c^2 * dt^2 / minCell^2 <= 0.22
    const float c = max(gSweParams.WaveSpeed, 0.1f);
    const float cflRaw = (c * dt / minCell) * (c * dt / minCell);
    const float cfl = min(cflRaw, 0.22f);

    const float laplacian = (hL + hR + hD + hU - 4.0f * etaCurr);
    const float damping = clamp(gSweParams.Damping, 0.85f, 0.9995f);
    float etaNext = (2.0f * etaCurr - etaPrev + cfl * laplacian) * damping;

    // Inject dynamic wake / splash impulses in world XZ space.
    const float2 uv = (float2(dispatchId.xy) + 0.5f) / float2(float(width), float(height));
    const float2 worldXZ = gSweParams.WorldOriginXZ + uv * gSweParams.WorldExtentXZ;
    const uint count = min(gSweParams.ImpulseCount, (uint)SWE2D_MAX_IMPULSES);
    [loop]
    for (uint i = 0u; i < count; ++i)
    {
        const float4 imp = gSweParams.Impulses[i];
        const float radius = max(imp.z, 0.05f);
        const float2 diff = worldXZ - imp.xy;
        const float distSq = dot(diff, diff);
        const float radSq = radius * radius;
        if (distSq < radSq)
        {
            const float falloff = 1.0f - sqrt(distSq) / radius;
            etaNext += imp.w * (falloff * falloff);
        }
    }

    // Absorbing sponge border so waves dissipate cleanly at bounded domain edges.
    const float edgeDistCells = min(
        min(float(dispatchId.x), float(width - 1u - dispatchId.x)),
        min(float(dispatchId.y), float(height - 1u - dispatchId.y)));
    const float spongeWidth = max(gSweParams.EdgeSpongeWidth, 1.0f);
    const float edgeAtten = lerp(0.86f, 1.0f, saturate(edgeDistCells / spongeWidth));
    etaNext *= edgeAtten;

    const float clampH = max(gSweParams.MaxHeightClamp, 0.25f);
    etaNext = clamp(etaNext, -clampH, clampH);

    // Horizontal velocity from surface gradient acceleration.
    const float dhdx = (hR - hL) / (2.0f * dx);
    const float dhdz = (hU - hD) / (2.0f * dz);
    const float velX = clamp((prev.b - 9.81f * dhdx * dt) * damping, -20.0f, 20.0f);
    const float velZ = clamp((prev.a - 9.81f * dhdz * dt) * damping, -20.0f, 20.0f);

    gNextState[dispatchId.xy] = float4(etaNext, etaCurr, velX, velZ);
    gSurfaceOut[dispatchId.xy] = float4(etaNext, velX, velZ, 0.0f);
}
