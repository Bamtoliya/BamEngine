// Stage 4 Step 2 (Q6-B): Virtual Shadow Map Page Request Marking Compute Shader.
// Reads scene depth -> reconstructs world position -> marks requested directional clipmap
// and local (spot/point) virtual shadow map pages atomically in gPageRequestFlags.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "virtualShadowMap.hlsli"

ConstantBuffer<VSMParams> gVSMParams : register(b0, space3);

Texture2D<float> gSceneDepth : register(t0, space3);
ByteAddressBuffer gVSMMetadata : register(t6, space3);

// u0: flat array of virtual page request flags [activeVirtualMaps * VSM_PAGES_PER_MAP].
RWStructuredBuffer<uint> gPageRequestFlags : register(u0, space3);
// u1: [0] = unique pages marked, [1] = directional page marks, [2] = local light page marks.
RWStructuredBuffer<uint> gMarkStats : register(u1, space3);

void MarkVirtualPageAtomic(uint virtualMapIndex, uint2 wrappedPage, uint statSlot)
{
    const uint activeMaps = gVSMParams.Counts.z;
    if (virtualMapIndex >= activeMaps)
        return;

    const uint flatIdx = ComputeVSMFlatPageIndex(virtualMapIndex, wrappedPage);
    uint prevFlags = 0u;
    InterlockedOr(gPageRequestFlags[flatIdx], VSM_PAGE_FLAG_REQUESTED, prevFlags);
    if ((prevFlags & VSM_PAGE_FLAG_REQUESTED) == 0u)
    {
        uint dummy = 0u;
        InterlockedAdd(gMarkStats[0], 1u, dummy);
        InterlockedAdd(gMarkStats[statSlot], 1u, dummy);
    }
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint screenW = max(uint(gVSMParams.ScreenSizeAndInv.x), 1u);
    const uint screenH = max(uint(gVSMParams.ScreenSizeAndInv.y), 1u);
    if (dispatchId.x >= screenW || dispatchId.y >= screenH)
        return;

    const float depth = gSceneDepth.Load(int3(int2(dispatchId.xy), 0));
    if (depth <= 0.0f || depth >= 1.0f)
        return;

    const float2 screenUV = (float2(dispatchId.xy) + 0.5f) * gVSMParams.ScreenSizeAndInv.zw;
    const float3 worldPos = ReconstructVSMWorldPosition(screenUV, depth, gVSMParams.InvViewProj);
    const float3 camPos = gVSMParams.CameraPosAndNear.xyz;

    // 1. Directional Clipmap page request (world-space page-snapped toroidal addressing)
    const uint clipmapCount = min(gVSMParams.Counts.x, VSM_MAX_CLIPMAP_LEVELS);
    if (clipmapCount > 0u)
    {
        const uint startLevel = ComputeVSMBaseClipmapLevel(
            worldPos,
            camPos,
            gVSMParams.ClipmapBaseAndPcf.x,
            gVSMParams.ClipmapBaseAndPcf.y,
            clipmapCount);

        uint markedCount = 0u;
        for (uint level = startLevel; level < clipmapCount; ++level)
        {
            const VSMClipmapLevelData clip = LoadVSMClipmapLevel(gVSMMetadata, level);
            const float margin = (level + 1u < clipmapCount) ? (1.0f / float(VSM_PAGE_TABLE_DIM)) : 0.0f;
            float2 vsmUV;
            float vsmDepth;
            if (ProjectWorldToVSM(worldPos, clip.ViewProj, margin, vsmUV, vsmDepth))
            {
                const uint2 vPage = VirtualUVToPageCoord(vsmUV);
                const uint2 wrapped = ComputeWrappedVSMPageCoord(vPage, int2(clip.PageOffsetX, clip.PageOffsetY));
                MarkVirtualPageAtomic(clip.VirtualMapIndex, wrapped, 1u);
                ++markedCount;
                // Always mark one coarser fallback level as well so pixels never fall through to unmapped white.
                if (markedCount >= 2u || level + 1u >= clipmapCount)
                    break;
            }
        }
    }

    // 2. Local Light (Spot / 6-face Point) virtual shadow map page requests
    const uint localLightCount = min(gVSMParams.Counts.y, VSM_MAX_LOCAL_LIGHTS);
    for (uint i = 0u; i < localLightCount; ++i)
    {
        const VSMLightData light = LoadVSMLocalLight(gVSMMetadata, i);
        if ((light.VirtualMapInfo.w & VSM_LIGHT_FLAG_ACTIVE) == 0u)
            continue;

        const float3 toPixel = worldPos - light.PositionAndRange.xyz;
        const float distSq = dot(toPixel, toPixel);
        const float range = max(light.PositionAndRange.w, 1.0e-3f);
        if (distSq > range * range || distSq <= 1.0e-8f)
            continue;

        const uint lightType = light.VirtualMapInfo.z;
        uint virtualMapIdx = light.VirtualMapInfo.x;

        if (lightType == VSM_LIGHT_TYPE_SPOT)
        {
            const float cosAngle = dot(toPixel * rsqrt(distSq), light.DirectionAndStrength.xyz);
            if (cosAngle < light.SpotCosAndBias.y)
                continue;
        }
        else if (lightType == VSM_LIGHT_TYPE_POINT)
        {
            const uint faceIdx = SelectVSMPointLightFace(toPixel);
            if (faceIdx >= light.VirtualMapInfo.y)
                continue;
            virtualMapIdx += faceIdx;
        }
        else
        {
            continue;
        }

        if (virtualMapIdx >= gVSMParams.Counts.z)
            continue;

        const VSMVirtualMapData vm = LoadVSMVirtualMap(gVSMMetadata, virtualMapIdx);
        float2 vsmUV;
        float vsmDepth;
        if (ProjectWorldToVSM(worldPos, vm.ViewProj, 0.0f, vsmUV, vsmDepth))
        {
            const uint2 vPage = VirtualUVToPageCoord(vsmUV);
            const uint2 wrapped = ComputeWrappedVSMPageCoord(vPage, int2(vm.PageOffsetX, vm.PageOffsetY));
            MarkVirtualPageAtomic(virtualMapIdx, wrapped, 2u);
        }
    }
}
