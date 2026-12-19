// Stage 4 Step 1 (Q6-A): Conservative Max-Depth Hi-Z Pyramid Mip Downsample (Standard-Z: 0=Near, 1=Far).
// Handles odd source dimensions by sampling the extra border row/column on the trailing texel so
// every mip texel is strictly >= max of all underlying mip-0 depth pixels (zero false negatives).
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "visibilityBuffer.hlsli"

ConstantBuffer<HiZDownsampleParams> gHiZParams : register(b0, space3);
Texture2D<float> gSrcDepth : register(t0, space3);

[[vk::image_format("r32f")]]
RWTexture2D<float> gDstHiZ : register(u2, space3);

float LoadSrcDepth(uint2 coord, uint2 maxCoord, uint srcMip)
{
    const uint2 clamped = min(coord, maxCoord);
    return gSrcDepth.Load(int3(int2(clamped), int(srcMip)));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint dstW = max(gHiZParams.DstWidth, 1u);
    const uint dstH = max(gHiZParams.DstHeight, 1u);
    if (dispatchId.x >= dstW || dispatchId.y >= dstH)
        return;

    const uint srcW = max(gHiZParams.SrcWidth, 1u);
    const uint srcH = max(gHiZParams.SrcHeight, 1u);
    const uint2 maxCoord = uint2(srcW - 1u, srcH - 1u);
    const uint srcMip = gHiZParams.SrcMip;

    // 1:1 copy mode (e.g. SceneDepth -> HiZ Mip 0)
    if (srcW == dstW && srcH == dstH)
    {
        gDstHiZ[dispatchId.xy] = LoadSrcDepth(dispatchId.xy, maxCoord, srcMip);
        return;
    }

    const uint2 base = dispatchId.xy * 2u;
    float d00 = LoadSrcDepth(base + uint2(0u, 0u), maxCoord, srcMip);
    float d10 = LoadSrcDepth(base + uint2(1u, 0u), maxCoord, srcMip);
    float d01 = LoadSrcDepth(base + uint2(0u, 1u), maxCoord, srcMip);
    float d11 = LoadSrcDepth(base + uint2(1u, 1u), maxCoord, srcMip);
    float maxDepth = max(max(d00, d10), max(d01, d11));

    // Conservative coverage for odd source dimensions on trailing edge texels.
    const bool extraX = ((srcW & 1u) != 0u) && (dispatchId.x + 1u == dstW) && (base.x + 2u < srcW);
    const bool extraY = ((srcH & 1u) != 0u) && (dispatchId.y + 1u == dstH) && (base.y + 2u < srcH);

    if (extraX)
    {
        const float d20 = LoadSrcDepth(base + uint2(2u, 0u), maxCoord, srcMip);
        const float d21 = LoadSrcDepth(base + uint2(2u, 1u), maxCoord, srcMip);
        maxDepth = max(maxDepth, max(d20, d21));
    }
    if (extraY)
    {
        const float d02 = LoadSrcDepth(base + uint2(0u, 2u), maxCoord, srcMip);
        const float d12 = LoadSrcDepth(base + uint2(1u, 2u), maxCoord, srcMip);
        maxDepth = max(maxDepth, max(d02, d12));
    }
    if (extraX && extraY)
    {
        const float d22 = LoadSrcDepth(base + uint2(2u, 2u), maxCoord, srcMip);
        maxDepth = max(maxDepth, d22);
    }

    gDstHiZ[dispatchId.xy] = maxDepth;
}
