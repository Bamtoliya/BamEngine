#include "mpmFluid.hlsli"

RWTexture2D<uint> gDepthU32 : register(u2, space3);
RWTexture2D<uint> gThicknessU32 : register(u3, space3);
RWTexture2D<uint> gStrainU32 : register(u4, space3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= ScreenWidth || id.y >= ScreenHeight)
        return;

    gDepthU32[id.xy] = MPM_SSFR_MAX_DEPTH_U32;
    gThicknessU32[id.xy] = 0u;
    gStrainU32[id.xy] = 0u;
}
