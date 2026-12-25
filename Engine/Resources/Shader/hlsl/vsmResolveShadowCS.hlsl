// Stage 4 Step 2 (Q6-B): Virtual Shadow Map Resolve Compute Shader.
// Samples the physical shadow page pool via virtual page table indirection + 9-tap PCF
// with cross-page boundary lookup and hierarchical clipmap fallback.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "virtualShadowMap.hlsli"

ConstantBuffer<VSMParams> gVSMParams : register(b0, space3);

Texture2D<float> gSceneDepth : register(t0, space3);
Texture2D<float4> gSceneNormal : register(t1, space3);
Texture2D<float> gPhysicalPagePool : register(t2, space3);
ByteAddressBuffer gVSMMetadata : register(t6, space3);
StructuredBuffer<VSMPageTableEntry> gPageTable : register(t8, space3);

[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gShadowMask : register(u2, space3);

// Samples a single texel comparison against the physical page pool at a given virtual UV.
// Performs page-table indirection per tap so PCF smoothly crosses virtual page boundaries.
float SampleVSMDepthTap(
    uint virtualMapIndex,
    int2 pageOffset,
    float2 virtualUV,
    float receiverDepth,
    float depthBias,
    VSMPageTableEntry fallbackEntry,
    int2 atlasSizeTexels)
{
    const float2 clampedUV = clamp(virtualUV, float2(0.0f, 0.0f), float2(0.999999f, 0.999999f));
    const uint2 vPage = VirtualUVToPageCoord(clampedUV);
    const uint2 wrapped = ComputeWrappedVSMPageCoord(vPage, pageOffset);
    const uint flatIdx = ComputeVSMFlatPageIndex(virtualMapIndex, wrapped);

    VSMPageTableEntry entry = gPageTable[flatIdx];
    float2 sampleUV = clampedUV;
    if (!IsVSMPageValid(entry.PackedState) || (entry.PackedState & VSM_PAGE_FLAG_UNCACHED) != 0u)
    {
        entry = fallbackEntry;
        sampleUV = clampedUV;
    }

    const float2 atlasTexelF = VirtualUVToPhysicalAtlasTexel(entry, sampleUV);
    const int2 atlasTexel = clamp(int2(floor(atlasTexelF)), int2(0, 0), atlasSizeTexels - int2(1, 1));
    const float storedDepth = gPhysicalPagePool.Load(int3(atlasTexel, 0));
    return (receiverDepth - depthBias <= storedDepth) ? 1.0f : 0.0f;
}

// 9-tap tent-weighted PCF filter across the 16K virtual shadow map address space.
float SampleVSMPcf(
    uint virtualMapIndex,
    int2 pageOffset,
    float2 virtualUV,
    float receiverDepth,
    float depthBias,
    float pcfRadiusTexels,
    VSMPageTableEntry centerEntry,
    int2 atlasSizeTexels)
{
    const float texelStep = max(pcfRadiusTexels, 0.5f) / float(VSM_VIRTUAL_RES);

    float visibilitySum = 0.0f;
    float weightSum = 0.0f;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            const float w = (dx == 0 && dy == 0) ? 4.0f : ((dx == 0 || dy == 0) ? 2.0f : 1.0f);
            const float2 tapUV = virtualUV + float2(float(dx), float(dy)) * texelStep;
            visibilitySum += w * SampleVSMDepthTap(
                virtualMapIndex,
                pageOffset,
                tapUV,
                receiverDepth,
                depthBias,
                centerEntry,
                atlasSizeTexels);
            weightSum += w;
        }
    }

    return visibilitySum * rcp(max(weightSum, 1.0f));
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
    {
        gShadowMask[dispatchId.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }

    const float2 screenUV = (float2(dispatchId.xy) + 0.5f) * gVSMParams.ScreenSizeAndInv.zw;
    const float3 worldPos = ReconstructVSMWorldPosition(screenUV, depth, gVSMParams.InvViewProj);
    const float3 camPos = gVSMParams.CameraPosAndNear.xyz;

    // Optional world normal for normal-offset bias (G-Buffer Normal stored in [0..1] -> [-1..1])
    const float4 encodedN = gSceneNormal.Load(int3(int2(dispatchId.xy), 0));
    float3 worldNormal = encodedN.xyz * 2.0f - 1.0f;
    const float nLenSq = dot(worldNormal, worldNormal);
    const bool hasNormal = (nLenSq > 1.0e-4f);
    worldNormal = hasNormal ? (worldNormal * rsqrt(nLenSq)) : float3(0.0f, 1.0f, 0.0f);

    const int2 atlasSizeTexels = max(int2(gVSMParams.PhysicalAtlasParams.xy), int2(int(VSM_PAGE_SIZE), int(VSM_PAGE_SIZE)));
    const float pcfRadius = gVSMParams.ClipmapBaseAndPcf.z;
    const float3 dirLightTravel = gVSMParams.DirectionalLightDir.xyz;
    const float dirLenSq = dot(dirLightTravel, dirLightTravel);
    const float3 toSunDir = (dirLenSq > 1.0e-6f) ? (-dirLightTravel * rsqrt(dirLenSq)) : float3(0.0f, 1.0f, 0.0f);
    const float sunNdotL = hasNormal ? saturate(dot(worldNormal, toSunDir)) : 1.0f;

    // 1. Directional Clipmap resolve (with hierarchical fallback to coarser resident clipmap levels)
    float dirVisibility = 1.0f;
    float resolvedLevelNorm = 1.0f;
    const uint clipmapCount = min(gVSMParams.Counts.x, VSM_MAX_CLIPMAP_LEVELS);
    if (clipmapCount > 0u)
    {
        const uint startLevel = ComputeVSMBaseClipmapLevel(
            worldPos,
            camPos,
            gVSMParams.ClipmapBaseAndPcf.x,
            gVSMParams.ClipmapBaseAndPcf.y,
            clipmapCount);

        for (uint level = startLevel; level < clipmapCount; ++level)
        {
            const VSMClipmapLevelData clip = LoadVSMClipmapLevel(gVSMMetadata, level);
            const float normalBiasScale = hasNormal ? max(clip.ResolutionParams.y * 2.5f, 0.025f) : 0.0f;
            const float3 biasedPos = worldPos + worldNormal * normalBiasScale;
            const float margin = (level + 1u < clipmapCount) ? (1.0f / float(VSM_PAGE_TABLE_DIM)) : 0.0f;

            float2 vsmUV;
            float vsmDepth;
            if (!ProjectWorldToVSM(biasedPos, clip.ViewProj, margin, vsmUV, vsmDepth))
                continue;

            const uint2 vPage = VirtualUVToPageCoord(vsmUV);
            const uint2 wrapped = ComputeWrappedVSMPageCoord(vPage, int2(clip.PageOffsetX, clip.PageOffsetY));
            const uint flatIdx = ComputeVSMFlatPageIndex(clip.VirtualMapIndex, wrapped);
            const VSMPageTableEntry entry = gPageTable[flatIdx];
            if (!IsVSMPageValid(entry.PackedState) || (entry.PackedState & VSM_PAGE_FLAG_UNCACHED) != 0u)
                continue; // Hierarchically fall back to coarser clipmap level

            const float baseDepthBias = (clip.ResolutionParams.w > 0.0f) ? clip.ResolutionParams.w : gVSMParams.ClipmapBaseAndPcf.w;
            const float slopeDepthBias = (1.0f - sunNdotL) * (max(clip.ResolutionParams.y * 4.0f, 0.03f) / max(clip.ResolutionParams.z, 1.0f));
            const float rawVis = SampleVSMPcf(
                clip.VirtualMapIndex,
                int2(clip.PageOffsetX, clip.PageOffsetY),
                vsmUV,
                vsmDepth,
                baseDepthBias + slopeDepthBias,
                pcfRadius,
                entry,
                atlasSizeTexels);

            const float strength = saturate(gVSMParams.DirectionalLightDir.w);
            dirVisibility = lerp(1.0f, rawVis, strength);
            resolvedLevelNorm = float(level) / float(max(clipmapCount, 1u));
            break;
        }
    }

    // 2. Local Lights (Spot / 6-face Point) shadow resolve
    float localVisAccum = 0.0f;
    float localWeightAccum = 0.0f;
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

        const float invDist = rsqrt(distSq);
        const float dist = distSq * invDist;
        const uint lightType = light.VirtualMapInfo.z;
        uint virtualMapIdx = light.VirtualMapInfo.x;
        float weight = saturate(1.0f - dist / range);

        if (lightType == VSM_LIGHT_TYPE_SPOT)
        {
            const float cosAngle = dot(toPixel * invDist, light.DirectionAndStrength.xyz);
            if (cosAngle < light.SpotCosAndBias.y)
                continue;
            const float spotFade = saturate((cosAngle - light.SpotCosAndBias.y) / max(light.SpotCosAndBias.x - light.SpotCosAndBias.y, 1.0e-4f));
            weight *= spotFade;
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
        const float3 biasedPos = worldPos + (hasNormal ? worldNormal * light.SpotCosAndBias.w : float3(0.0f, 0.0f, 0.0f));
        float2 vsmUV;
        float vsmDepth;
        if (!ProjectWorldToVSM(biasedPos, vm.ViewProj, 0.0f, vsmUV, vsmDepth))
            continue;

        const uint2 vPage = VirtualUVToPageCoord(vsmUV);
        const uint2 wrapped = ComputeWrappedVSMPageCoord(vPage, int2(vm.PageOffsetX, vm.PageOffsetY));
        const uint flatIdx = ComputeVSMFlatPageIndex(virtualMapIdx, wrapped);
        const VSMPageTableEntry entry = gPageTable[flatIdx];
        if (!IsVSMPageValid(entry.PackedState) || (entry.PackedState & VSM_PAGE_FLAG_UNCACHED) != 0u)
            continue;

        const float rawVis = SampleVSMPcf(
            virtualMapIdx,
            int2(vm.PageOffsetX, vm.PageOffsetY),
            vsmUV,
            vsmDepth,
            light.SpotCosAndBias.z,
            pcfRadius,
            entry,
            atlasSizeTexels);

        const float lightVis = lerp(1.0f, rawVis, saturate(light.DirectionAndStrength.w));
        localVisAccum += lightVis * weight;
        localWeightAccum += weight;
    }

    const float localVisibility = (localWeightAccum > 1.0e-5f) ? (localVisAccum / localWeightAccum) : 1.0f;
    gShadowMask[dispatchId.xy] = float4(dirVisibility, localVisibility, dirVisibility * localVisibility, resolvedLevelNorm);
}
