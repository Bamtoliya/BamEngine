#ifndef BAM_COASTAL_DIORAMA_VOLUME_HLSLI
#define BAM_COASTAL_DIORAMA_VOLUME_HLSLI

struct CoastalWaterVaryings
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal : NORMAL;
    float2 Surface : TEXCOORD0;
};

#endif
