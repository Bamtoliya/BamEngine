#include "fluidSimulation.hlsli"

Texture3D<float4> gVelocityIn : register(t0, space3);
Texture3D<float>  gPressureIn : register(t1, space3);
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> gVelocityOut : register(u2, space3);

float SamplePressureOpen(int3 coord)
{
    if (coord.x < 0 || coord.x >= int(GridSize.x) ||
        coord.z < 0 || coord.z >= int(GridSize.z) ||
        coord.y >= int(GridSize.y))
    {
        return 0.0f;
    }
    coord.y = max(coord.y, 0);
    return gPressureIn.Load(int4(coord, 0)).x;
}

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!IsInsideFluidGrid(id))
        return;

    int3 c = int3(id);
    float3 vel = gVelocityIn.Load(int4(c, 0)).xyz;

    float pL = SamplePressureOpen(c + int3(-1, 0, 0));
    float pR = SamplePressureOpen(c + int3( 1, 0, 0));
    float pD = SamplePressureOpen(c + int3( 0,-1, 0));
    float pU = SamplePressureOpen(c + int3( 0, 1, 0));
    float pB = SamplePressureOpen(c + int3( 0, 0,-1));
    float pF = SamplePressureOpen(c + int3( 0, 0, 1));

    vel -= 0.5f * float3(pR - pL, pU - pD, pF - pB);

    if (id.y == 0u)
        vel.y = max(vel.y, 0.0f);

    gVelocityOut[id] = float4(vel, 0.0f);
}
