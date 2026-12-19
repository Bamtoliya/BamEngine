#include "fluidSimulation.hlsli"

Texture3D<float4> gVelocityIn : register(t0, space3);
[[vk::image_format("r16f")]]
RWTexture3D<float> gDivergenceOut : register(u2, space3);

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!IsInsideFluidGrid(id))
        return;

    int3 c = int3(id);
    float3 vC = gVelocityIn.Load(int4(c, 0)).xyz;

    // 5면 Open 경계는 외삽(Clamp), 바닥(y == 0)은 Solid 반사 경계
    float3 vL = gVelocityIn.Load(int4(ClampFluidCoord(c + int3(-1, 0, 0)), 0)).xyz;
    float3 vR = gVelocityIn.Load(int4(ClampFluidCoord(c + int3( 1, 0, 0)), 0)).xyz;
    float3 vU = gVelocityIn.Load(int4(ClampFluidCoord(c + int3( 0, 1, 0)), 0)).xyz;
    float3 vB = gVelocityIn.Load(int4(ClampFluidCoord(c + int3( 0, 0,-1)), 0)).xyz;
    float3 vF = gVelocityIn.Load(int4(ClampFluidCoord(c + int3( 0, 0, 1)), 0)).xyz;

    float3 vD = (id.y == 0u)
        ? float3(vC.x, -vC.y, vC.z)
        : gVelocityIn.Load(int4(c + int3(0, -1, 0), 0)).xyz;

    float div = 0.5f * ((vR.x - vL.x) + (vU.y - vD.y) + (vF.z - vB.z));
    gDivergenceOut[id] = div;
}
