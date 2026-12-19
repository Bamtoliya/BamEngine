// Stage 4 Step 3 (Q6-C): ReSTIR DI + GI Lighting Composite Compute Shader.
// Combines ReSTIR Direct Lighting and ReSTIR Indirect Lighting into the final HDR buffer.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "restirCommon.hlsli"

ConstantBuffer<ReSTIRParams> gReSTIRParams : register(b0, space3);

Texture2D<float4> gSceneAlbedo      : register(t0, space3);
Texture2D<float4> gDirectLighting   : register(t1, space3);
Texture2D<float4> gIndirectLighting : register(t2, space3);

[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutCompositedLighting : register(u2, space3);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint width = max(gReSTIRParams.Resolution.x, 1u);
    const uint height = max(gReSTIRParams.Resolution.y, 1u);
    if (dispatchId.x >= width || dispatchId.y >= height)
        return;

    const int2 pixel = int2(dispatchId.xy);
    const float4 albedoSample = gSceneAlbedo.Load(int3(pixel, 0));
    const float3 di = (gReSTIRParams.EnableDI != 0u) ? max(gDirectLighting.Load(int3(pixel, 0)).rgb, float3(0.0f, 0.0f, 0.0f)) : float3(0.0f, 0.0f, 0.0f);
    const float3 gi = (gReSTIRParams.EnableGI != 0u) ? max(gIndirectLighting.Load(int3(pixel, 0)).rgb, float3(0.0f, 0.0f, 0.0f)) : float3(0.0f, 0.0f, 0.0f);

    float3 total = di + gi;
    if (!ReSTIRIsFiniteFloat3(total))
        total = float3(0.0f, 0.0f, 0.0f);

    gOutCompositedLighting[dispatchId.xy] = float4(total, albedoSample.a);
}
