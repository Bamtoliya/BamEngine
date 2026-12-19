#include "fluidSimulation.hlsli"

Texture3D<float> gPressureIn   : register(t0, space3);
Texture3D<float> gDivergenceIn : register(t1, space3);
[[vk::image_format("r16f")]]
RWTexture3D<float> gPressureOut : register(u2, space3);

float SamplePressureOpen(int3 coord)
{
    // 측면/상단 5면 Open 경계는 외부 압력 0 (Dirichlet)
    if (coord.x < 0 || coord.x >= int(GridSize.x) ||
        coord.z < 0 || coord.z >= int(GridSize.z) ||
        coord.y >= int(GridSize.y))
    {
        return 0.0f;
    }
    // 바닥(y < 0)은 Neumann 경계 (인접 내부 압력 복사)
    coord.y = max(coord.y, 0);
    return gPressureIn.Load(int4(coord, 0)).x;
}

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!IsInsideFluidGrid(id))
        return;

    if (ResetFlag != 0u)
    {
        gPressureOut[id] = 0.0f;
        return;
    }

    int3 c = int3(id);
    float pL = SamplePressureOpen(c + int3(-1, 0, 0));
    float pR = SamplePressureOpen(c + int3( 1, 0, 0));
    float pD = SamplePressureOpen(c + int3( 0,-1, 0));
    float pU = SamplePressureOpen(c + int3( 0, 1, 0));
    float pB = SamplePressureOpen(c + int3( 0, 0,-1));
    float pF = SamplePressureOpen(c + int3( 0, 0, 1));
    float div = gDivergenceIn.Load(int4(c, 0)).x;

    gPressureOut[id] = (pL + pR + pD + pU + pB + pF - div) * (1.0f / 6.0f);
}
