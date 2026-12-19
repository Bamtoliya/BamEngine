#define BAM_SKY_IBL_CAPTURE
#define BAM_ATMOSPHERE_COMPUTE
#include "atmosphereSkyRadiance.hlsli"
#include "skyIblCube.hlsli"

cbuffer CaptureParams : register(b0, space3)
{
    uint Face;
    float CaptureTime;
    uint2 Padding;
};
[[vk::image_format("rgba16f")]]
RWTexture2DArray<float4> CaptureCube : register(u2, space3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint width, height, faces;
    CaptureCube.GetDimensions(width, height, faces);
    if (id.x >= width || id.y >= height || Face >= faces)
        return;

    const float3 rayDir = SkyIblCubeDirection(Face, id.xy, uint2(width, height));
    bool tracedAtmosphere;
    const float3 hdr = EvaluateAtmosphereSky(rayDir, float3(0.0f, 2.0f, 0.0f), CaptureTime, float2(0.0f, 0.0f), tracedAtmosphere);
    CaptureCube[uint3(id.xy, Face)] = float4(clamp(hdr, 0.0f, 65000.0f), 1.0f);
}
