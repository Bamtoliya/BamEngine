#ifndef BAM_VIRTUAL_SHADOW_MAP_HLSLI
#define BAM_VIRTUAL_SHADOW_MAP_HLSLI

// Stage 4 Step 2 (Q6-B): Virtual Shadow Maps (VSM) shared GPU contracts & helpers.
// All struct byte layouts and offsets match VirtualShadowMapManager.h 1:1.

static const uint VSM_PAGE_SIZE              = 128u;
static const uint VSM_PAGE_TABLE_DIM         = 128u;
static const uint VSM_VIRTUAL_RES            = 16384u; // 128 * 128 virtual texels
static const uint VSM_PAGES_PER_MAP          = 16384u; // 128 * 128 virtual pages per map
static const uint VSM_MAX_CLIPMAP_LEVELS     = 8u;
static const uint VSM_MAX_LOCAL_LIGHTS       = 32u;
static const uint VSM_MAX_VIRTUAL_MAPS       = 128u;
static const uint VSM_MAX_PHYSICAL_PAGES     = 4096u;
static const uint VSM_INVALID_PHYSICAL_PAGE  = 0xFFFFu;

// Light types (matches light.hlsli)
static const uint VSM_LIGHT_TYPE_POINT       = 0u;
static const uint VSM_LIGHT_TYPE_DIRECTIONAL = 1u;
static const uint VSM_LIGHT_TYPE_SPOT        = 2u;

// Virtual page table entry bit layout in PackedState:
//   [15:0]  PhysicalPageIndex (0..65534, 0xFFFF = unmapped)
//   [16]    VSM_PAGE_FLAG_VALID         - backed by a resident physical page
//   [17]    VSM_PAGE_FLAG_REQUESTED     - requested by current frame visibility
//   [18]    VSM_PAGE_FLAG_DIRTY         - needs shadow rasterization this frame
//   [19]    VSM_PAGE_FLAG_STATIC_CACHED - static geometry cached and valid
//   [20]    VSM_PAGE_FLAG_DYNAMIC_DIRTY - invalidated by moving dynamic object bounds
//   [21]    VSM_PAGE_FLAG_UNCACHED      - newly allocated or full invalidation
static const uint VSM_PAGE_PHYSICAL_MASK     = 0x0000FFFFu;
static const uint VSM_PAGE_FLAG_VALID        = (1u << 16u);
static const uint VSM_PAGE_FLAG_REQUESTED    = (1u << 17u);
static const uint VSM_PAGE_FLAG_DIRTY        = (1u << 18u);
static const uint VSM_PAGE_FLAG_STATIC_CACHED = (1u << 19u);
static const uint VSM_PAGE_FLAG_DYNAMIC_DIRTY = (1u << 20u);
static const uint VSM_PAGE_FLAG_UNCACHED     = (1u << 21u);

static const uint VSM_LIGHT_FLAG_ACTIVE      = (1u << 0u);
static const uint VSM_LIGHT_FLAG_DYNAMIC     = (1u << 1u);

// Packed read-only VSM metadata ByteAddressBuffer layout (t6, space3; matches VirtualShadowMapManager.cpp):
//   [0    .. 895]   VSMClipmapLevelData[8]   (8 * 112B = 896B)
//   [896  .. 2943]  VSMLightData[32]         (32 * 64B = 2048B)
//   [2944 .. 13183] VSMVirtualMapData[128]   (128 * 80B = 10240B)
static const uint VSM_CLIPMAP_STRIDE_BYTES     = 112u;
static const uint VSM_LIGHT_STRIDE_BYTES       = 64u;
static const uint VSM_VIRTUAL_MAP_STRIDE_BYTES = 80u;
static const uint VSM_META_CLIPMAPS_OFFSET     = 0u;
static const uint VSM_META_LOCAL_LIGHTS_OFFSET = VSM_MAX_CLIPMAP_LEVELS * VSM_CLIPMAP_STRIDE_BYTES;
static const uint VSM_META_VIRTUAL_MAPS_OFFSET = VSM_META_LOCAL_LIGHTS_OFFSET + VSM_MAX_LOCAL_LIGHTS * VSM_LIGHT_STRIDE_BYTES;
static const uint VSM_META_TOTAL_BYTES         = VSM_META_VIRTUAL_MAPS_OFFSET + VSM_MAX_VIRTUAL_MAPS * VSM_VIRTUAL_MAP_STRIDE_BYTES;

// 16 bytes; matches Engine::VSMPageTableEntry.
struct VSMPageTableEntry
{
    uint PackedState;     // [15:0]=PhysicalPageIndex, [21:16]=VSM_PAGE_FLAG_*
    uint PhysicalAtlasXY; // [15:0]=AtlasPageX, [31:16]=AtlasPageY
    uint LastUsedFrame;
    uint VirtualMapId;
};

// 112 bytes; matches Engine::VSMClipmapLevelData.
struct VSMClipmapLevelData
{
    float4x4 ViewProj;            // offset 0  (64B): World-space page-snapped orthographic ViewProj
    float4 WorldCenterAndExtent;  // offset 64 (16B): xyz = snapped center, w = full world extent (m)
    float4 ResolutionParams;      // offset 80 (16B): x = pageWorldSize, y = texelWorldSize, z = depthRange, w = bias
    int PageOffsetX;              // offset 96 (4B):  integer light-space page origin X (toroidal wrap)
    int PageOffsetY;              // offset 100 (4B): integer light-space page origin Y (toroidal wrap)
    uint VirtualMapIndex;         // offset 104 (4B): virtual map table index
    uint LevelIndex;              // offset 108 (4B): clipmap level [0..ClipmapCount-1]
};

// 64 bytes; matches Engine::VSMLightData.
struct VSMLightData
{
    float4 PositionAndRange;      // offset 0  (16B): xyz = world position, w = range (m)
    float4 DirectionAndStrength;  // offset 16 (16B): xyz = normalized light dir, w = shadow strength
    float4 SpotCosAndBias;        // offset 32 (16B): x = innerCos, y = outerCos, z = depthBias, w = normalBias
    uint4 VirtualMapInfo;         // offset 48 (16B): x = firstVirtualMapIdx, y = virtualMapCount, z = lightType, w = flags
};

// 80 bytes; matches Engine::VSMVirtualMapData.
struct VSMVirtualMapData
{
    float4x4 ViewProj;            // offset 0  (64B): Virtual map ViewProj (Standard-Z 0..1)
    int PageOffsetX;              // offset 64 (4B):  toroidal wrap offset X (0 for local lights)
    int PageOffsetY;              // offset 68 (4B):  toroidal wrap offset Y (0 for local lights)
    uint LightIndex;              // offset 72 (4B):  owning light index
    uint FaceOrLevel;             // offset 76 (4B):  clipmap level or point cube face [0..5]
};

// 176 bytes; matches Engine::VSMParams.
struct VSMParams
{
    float4x4 InvViewProj;         // offset 0   (64B): Camera inverse ViewProj (Standard-Z 0..1)
    float4 CameraPosAndNear;      // offset 64  (16B): xyz = camera world pos, w = nearZ
    float4 ScreenSizeAndInv;      // offset 80  (16B): xy = screen width/height, zw = invWidth/invHeight
    float4 PhysicalAtlasParams;   // offset 96  (16B): xy = atlas texel W/H, zw = invAtlasW/invAtlasH
    float4 ClipmapBaseAndPcf;     // offset 112 (16B): x = baseWorldExtent, y = footprintScale, z = pcfRadiusTexels, w = depthBias
    float4 DirectionalLightDir;   // offset 128 (16B): xyz = directional travel dir, w = shadowStrength
    uint4 Counts;                 // offset 144 (16B): x = clipmapCount, y = localLightCount, z = activeVirtualMaps, w = maxPhysicalPages
    uint4 AtlasGridAndFrame;      // offset 160 (16B): x = atlasPagesX, y = atlasPagesY, z = frameIndex, w = flags
};

// -----------------------------------------------------------------------------
// Page Table Encoding / Decoding Helpers
// -----------------------------------------------------------------------------
uint PackVSMPageState(uint physicalPageIndex, uint flags)
{
    return (physicalPageIndex & VSM_PAGE_PHYSICAL_MASK) | (flags & ~VSM_PAGE_PHYSICAL_MASK);
}

uint UnpackVSMPagePhysicalIndex(uint packedState)
{
    return packedState & VSM_PAGE_PHYSICAL_MASK;
}

bool IsVSMPageValid(uint packedState)
{
    return ((packedState & VSM_PAGE_FLAG_VALID) != 0u) &&
        (UnpackVSMPagePhysicalIndex(packedState) != VSM_INVALID_PHYSICAL_PAGE);
}

bool IsVSMPageStaticCached(uint packedState)
{
    return IsVSMPageValid(packedState) && ((packedState & VSM_PAGE_FLAG_STATIC_CACHED) != 0u) &&
        ((packedState & VSM_PAGE_FLAG_DIRTY) == 0u);
}

uint PackVSMPhysicalAtlasXY(uint atlasPageX, uint atlasPageY)
{
    return (atlasPageX & 0xFFFFu) | ((atlasPageY & 0xFFFFu) << 16u);
}

uint2 UnpackVSMPhysicalAtlasXY(uint packedAtlasXY)
{
    return uint2(packedAtlasXY & 0xFFFFu, (packedAtlasXY >> 16u) & 0xFFFFu);
}

// -----------------------------------------------------------------------------
// Virtual Page Addressing & Toroidal Clipmap Wrapping
// -----------------------------------------------------------------------------
uint WrapVSMPageCoord(int coord)
{
    return uint(coord) & (VSM_PAGE_TABLE_DIM - 1u);
}

uint2 ComputeWrappedVSMPageCoord(uint2 virtualPage, int2 pageOffset)
{
    return uint2(
        WrapVSMPageCoord(int(virtualPage.x) + pageOffset.x),
        WrapVSMPageCoord(int(virtualPage.y) - pageOffset.y));
}

uint ComputeVSMFlatPageIndex(uint virtualMapIndex, uint2 wrappedPage)
{
    return virtualMapIndex * VSM_PAGES_PER_MAP + wrappedPage.y * VSM_PAGE_TABLE_DIM + wrappedPage.x;
}

// Projects worldPos into a virtual map (orthographic clipmap or perspective local light).
// Returns true if the projected point lies inside [margin, 1 - margin]^2 and Standard-Z [0..1].
bool ProjectWorldToVSM(
    float3 worldPos,
    float4x4 viewProj,
    float uvMargin,
    out float2 outUV,
    out float outDepth)
{
    const float4 clip = mul(viewProj, float4(worldPos, 1.0f));
    if (clip.w <= 1.0e-5f)
    {
        outUV = float2(-1.0f, -1.0f);
        outDepth = 1.0f;
        return false;
    }

    const float invW = rcp(clip.w);
    const float3 ndc = clip.xyz * invW;
    outUV = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    outDepth = ndc.z;

    return outUV.x >= uvMargin && outUV.x <= (1.0f - uvMargin) &&
        outUV.y >= uvMargin && outUV.y <= (1.0f - uvMargin) &&
        outDepth >= 0.0f && outDepth <= 1.0f;
}

uint2 VirtualUVToPageCoord(float2 virtualUV)
{
    const int2 page = clamp(
        int2(floor(virtualUV * float(VSM_PAGE_TABLE_DIM))),
        int2(0, 0),
        int2(int(VSM_PAGE_TABLE_DIM) - 1, int(VSM_PAGE_TABLE_DIM) - 1));
    return uint2(page);
}

// Computes desired minimum clipmap level from camera distance (zero cascade seam/popping).
uint ComputeVSMBaseClipmapLevel(
    float3 worldPos,
    float3 cameraPos,
    float baseWorldExtent,
    float footprintScale,
    uint clipmapCount)
{
    if (clipmapCount <= 1u)
        return 0u;

    const float dist = length(worldPos - cameraPos);
    const float safeHalfBase = max(baseWorldExtent * 0.5f * max(footprintScale, 0.1f), 1.0e-3f);
    const float ratio = max(dist / safeHalfBase, 1.0f);
    const uint level = uint(floor(log2(ratio)));
    return min(level, clipmapCount - 1u);
}

// Selects cubemap face index [0..5] (+X, -X, +Y, -Y, +Z, -Z) matching LightSystem.cpp LH convention.
uint SelectVSMPointLightFace(float3 deltaFromLight)
{
    const float3 a = abs(deltaFromLight);
    if (a.x >= a.y && a.x >= a.z)
        return (deltaFromLight.x >= 0.0f) ? 0u : 1u;
    if (a.y >= a.x && a.y >= a.z)
        return (deltaFromLight.y >= 0.0f) ? 2u : 3u;
    return (deltaFromLight.z >= 0.0f) ? 4u : 5u;
}

// Reconstructs world position from screen pixel UV ([0..1]^2, +Y down) and Standard-Z depth [0..1].
float3 ReconstructVSMWorldPosition(float2 screenUV, float ndcDepth, float4x4 invViewProj)
{
    const float2 ndcXY = float2(screenUV.x * 2.0f - 1.0f, 1.0f - screenUV.y * 2.0f);
    const float4 worldH = mul(invViewProj, float4(ndcXY, ndcDepth, 1.0f));
    const float safeW = max(abs(worldH.w), 1.0e-6f) * (worldH.w < 0.0f ? -1.0f : 1.0f);
    return worldH.xyz / safeW;
}

// Converts a virtual UV [0..1)^2 and resident page table entry to a clamped physical atlas texel coordinate.
// Clamping by 0.5 texels inside the 128x128 physical page prevents cross-page filtering bleed.
float2 VirtualUVToPhysicalAtlasTexel(VSMPageTableEntry entry, float2 virtualUV)
{
    const uint2 atlasPage = UnpackVSMPhysicalAtlasXY(entry.PhysicalAtlasXY);
    const float2 pageLocalUV = frac(virtualUV * float(VSM_PAGE_TABLE_DIM));
    const float2 pageTexel = clamp(
        pageLocalUV * float(VSM_PAGE_SIZE),
        float2(0.5f, 0.5f),
        float2(float(VSM_PAGE_SIZE) - 0.5f, float(VSM_PAGE_SIZE) - 0.5f));
    return float2(float(atlasPage.x * VSM_PAGE_SIZE), float(atlasPage.y * VSM_PAGE_SIZE)) + pageTexel;
}

// Loads a GLM column-major float4x4 from a raw ByteAddressBuffer so mul(M, v) matches ConstantBuffer/StructuredBuffer.
float4x4 LoadVSMMatrix(ByteAddressBuffer buf, uint byteOffset)
{
    const float4 c0 = asfloat(buf.Load4(byteOffset + 0u));
    const float4 c1 = asfloat(buf.Load4(byteOffset + 16u));
    const float4 c2 = asfloat(buf.Load4(byteOffset + 32u));
    const float4 c3 = asfloat(buf.Load4(byteOffset + 48u));
    return transpose(float4x4(c0, c1, c2, c3));
}

VSMClipmapLevelData LoadVSMClipmapLevel(ByteAddressBuffer meta, uint levelIndex)
{
    const uint base = VSM_META_CLIPMAPS_OFFSET + levelIndex * VSM_CLIPMAP_STRIDE_BYTES;
    VSMClipmapLevelData d;
    d.ViewProj = LoadVSMMatrix(meta, base);
    d.WorldCenterAndExtent = asfloat(meta.Load4(base + 64u));
    d.ResolutionParams = asfloat(meta.Load4(base + 80u));
    const uint4 tail = meta.Load4(base + 96u);
    d.PageOffsetX = asint(tail.x);
    d.PageOffsetY = asint(tail.y);
    d.VirtualMapIndex = tail.z;
    d.LevelIndex = tail.w;
    return d;
}

VSMLightData LoadVSMLocalLight(ByteAddressBuffer meta, uint lightIndex)
{
    const uint base = VSM_META_LOCAL_LIGHTS_OFFSET + lightIndex * VSM_LIGHT_STRIDE_BYTES;
    VSMLightData d;
    d.PositionAndRange = asfloat(meta.Load4(base + 0u));
    d.DirectionAndStrength = asfloat(meta.Load4(base + 16u));
    d.SpotCosAndBias = asfloat(meta.Load4(base + 32u));
    d.VirtualMapInfo = meta.Load4(base + 48u);
    return d;
}

VSMVirtualMapData LoadVSMVirtualMap(ByteAddressBuffer meta, uint virtualMapIndex)
{
    const uint base = VSM_META_VIRTUAL_MAPS_OFFSET + virtualMapIndex * VSM_VIRTUAL_MAP_STRIDE_BYTES;
    VSMVirtualMapData d;
    d.ViewProj = LoadVSMMatrix(meta, base);
    const uint4 tail = meta.Load4(base + 64u);
    d.PageOffsetX = asint(tail.x);
    d.PageOffsetY = asint(tail.y);
    d.LightIndex = tail.z;
    d.FaceOrLevel = tail.w;
    return d;
}

#endif
