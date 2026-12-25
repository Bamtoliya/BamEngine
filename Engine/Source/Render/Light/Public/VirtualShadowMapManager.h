#pragma once

#include "BoundingBox.h"
#include "Engine_API.h"
#include "RenderGraph.h"
#include "RenderTypes.h"
#include "Result.h"
#include "Types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHITexture;

    // -------------------------------------------------------------------------
    // Virtual Shadow Map Constants (1:1 with virtualShadowMap.hlsli)
    // -------------------------------------------------------------------------
    inline constexpr uint32 VSM_PAGE_SIZE = 128u;
    inline constexpr uint32 VSM_PAGE_TABLE_DIM = 128u;
    inline constexpr uint32 VSM_VIRTUAL_RES = 16384u; // 128 * 128 virtual texels
    inline constexpr uint32 VSM_PAGES_PER_MAP = 16384u; // 128 * 128 virtual pages per virtual map
    inline constexpr uint32 VSM_MAX_CLIPMAP_LEVELS = 8u;
    inline constexpr uint32 VSM_MAX_LOCAL_LIGHTS = 32u;
    inline constexpr uint32 VSM_MAX_VIRTUAL_MAPS = 128u;
    inline constexpr uint32 VSM_MIN_PHYSICAL_PAGES = 16u;
    inline constexpr uint32 VSM_DEFAULT_PHYSICAL_PAGES = 2048u;
    inline constexpr uint32 VSM_MAX_PHYSICAL_PAGES = 4096u;
    inline constexpr uint16 VSM_INVALID_PHYSICAL_PAGE = 0xFFFFu;

    inline constexpr uint32 VSM_LIGHT_TYPE_POINT = 0u;
    inline constexpr uint32 VSM_LIGHT_TYPE_DIRECTIONAL = 1u;
    inline constexpr uint32 VSM_LIGHT_TYPE_SPOT = 2u;

    inline constexpr uint32 VSM_PAGE_PHYSICAL_MASK = 0x0000FFFFu;
    inline constexpr uint32 VSM_PAGE_FLAG_VALID = (1u << 16u);
    inline constexpr uint32 VSM_PAGE_FLAG_REQUESTED = (1u << 17u);
    inline constexpr uint32 VSM_PAGE_FLAG_DIRTY = (1u << 18u);
    inline constexpr uint32 VSM_PAGE_FLAG_STATIC_CACHED = (1u << 19u);
    inline constexpr uint32 VSM_PAGE_FLAG_DYNAMIC_DIRTY = (1u << 20u);
    inline constexpr uint32 VSM_PAGE_FLAG_UNCACHED = (1u << 21u);

    inline constexpr uint32 VSM_LIGHT_FLAG_ACTIVE = (1u << 0u);
    inline constexpr uint32 VSM_LIGHT_FLAG_DYNAMIC = (1u << 1u);

    inline constexpr uint32 VSM_META_CLIPMAPS_OFFSET = 0u;
    inline constexpr uint32 VSM_META_LOCAL_LIGHTS_OFFSET = VSM_MAX_CLIPMAP_LEVELS * 112u;
    inline constexpr uint32 VSM_META_VIRTUAL_MAPS_OFFSET = VSM_META_LOCAL_LIGHTS_OFFSET + VSM_MAX_LOCAL_LIGHTS * 64u;
    inline constexpr uint32 VSM_META_TOTAL_BYTES = VSM_META_VIRTUAL_MAPS_OFFSET + VSM_MAX_VIRTUAL_MAPS * 80u;
    inline constexpr uint32 VSM_DEFAULT_GPU_VIRTUAL_MAP_CAPACITY = 32u;

    // -------------------------------------------------------------------------
    // Shared GPU Contract Structs (1:1 with virtualShadowMap.hlsli)
    // -------------------------------------------------------------------------
    struct alignas(16) VSMPageTableEntry
    {
        uint32 PackedState = VSM_INVALID_PHYSICAL_PAGE; // [15:0]=PhysicalPageIndex, [21:16]=VSM_PAGE_FLAG_*
        uint32 PhysicalAtlasXY = 0u;                    // [15:0]=AtlasPageX, [31:16]=AtlasPageY
        uint32 LastUsedFrame = 0u;
        uint32 VirtualMapId = 0u;
    };
    static_assert(sizeof(VSMPageTableEntry) == 16, "VSMPageTableEntry must match virtualShadowMap.hlsli (16B)");
    static_assert(offsetof(VSMPageTableEntry, PackedState) == 0);
    static_assert(offsetof(VSMPageTableEntry, PhysicalAtlasXY) == 4);
    static_assert(offsetof(VSMPageTableEntry, LastUsedFrame) == 8);
    static_assert(offsetof(VSMPageTableEntry, VirtualMapId) == 12);

    struct alignas(16) VSMClipmapLevelData
    {
        mat4 ViewProj{ 1.0f };
        vec4 WorldCenterAndExtent{ 0.0f }; // xyz = snapped center, w = full world extent (m)
        vec4 ResolutionParams{ 0.0f };     // x = pageWorldSize, y = texelWorldSize, z = depthRange, w = bias
        int32 PageOffsetX = 0;
        int32 PageOffsetY = 0;
        uint32 VirtualMapIndex = 0u;
        uint32 LevelIndex = 0u;
    };
    static_assert(sizeof(VSMClipmapLevelData) == 112, "VSMClipmapLevelData must match virtualShadowMap.hlsli (112B)");
    static_assert(offsetof(VSMClipmapLevelData, ViewProj) == 0);
    static_assert(offsetof(VSMClipmapLevelData, WorldCenterAndExtent) == 64);
    static_assert(offsetof(VSMClipmapLevelData, ResolutionParams) == 80);
    static_assert(offsetof(VSMClipmapLevelData, PageOffsetX) == 96);
    static_assert(offsetof(VSMClipmapLevelData, PageOffsetY) == 100);
    static_assert(offsetof(VSMClipmapLevelData, VirtualMapIndex) == 104);
    static_assert(offsetof(VSMClipmapLevelData, LevelIndex) == 108);

    struct alignas(16) VSMLightData
    {
        vec4 PositionAndRange{ 0.0f };     // xyz = world position, w = range (m)
        vec4 DirectionAndStrength{ 0.0f }; // xyz = normalized dir, w = shadow strength
        vec4 SpotCosAndBias{ 0.0f };       // x = innerCos, y = outerCos, z = depthBias, w = normalBias
        uint32 VirtualMapInfo[4] = {};     // x = firstVirtualMapIdx, y = mapCount, z = lightType, w = flags
    };
    static_assert(sizeof(VSMLightData) == 64, "VSMLightData must match virtualShadowMap.hlsli (64B)");
    static_assert(offsetof(VSMLightData, PositionAndRange) == 0);
    static_assert(offsetof(VSMLightData, DirectionAndStrength) == 16);
    static_assert(offsetof(VSMLightData, SpotCosAndBias) == 32);
    static_assert(offsetof(VSMLightData, VirtualMapInfo) == 48);

    struct alignas(16) VSMVirtualMapData
    {
        mat4 ViewProj{ 1.0f };
        int32 PageOffsetX = 0;
        int32 PageOffsetY = 0;
        uint32 LightIndex = 0u;
        uint32 FaceOrLevel = 0u;
    };
    static_assert(sizeof(VSMVirtualMapData) == 80, "VSMVirtualMapData must match virtualShadowMap.hlsli (80B)");
    static_assert(offsetof(VSMVirtualMapData, ViewProj) == 0);
    static_assert(offsetof(VSMVirtualMapData, PageOffsetX) == 64);
    static_assert(offsetof(VSMVirtualMapData, PageOffsetY) == 68);
    static_assert(offsetof(VSMVirtualMapData, LightIndex) == 72);
    static_assert(offsetof(VSMVirtualMapData, FaceOrLevel) == 76);

    struct alignas(16) VSMParams
    {
        mat4 InvViewProj{ 1.0f };
        vec4 CameraPosAndNear{ 0.0f };
        vec4 ScreenSizeAndInv{ 0.0f };
        vec4 PhysicalAtlasParams{ 0.0f };
        vec4 ClipmapBaseAndPcf{ 0.0f };
        vec4 DirectionalLightDir{ 0.0f };
        uint32 Counts[4] = {};            // x = clipmapCount, y = localLightCount, z = activeVirtualMaps, w = maxPhysicalPages
        uint32 AtlasGridAndFrame[4] = {}; // x = atlasPagesX, y = atlasPagesY, z = frameIndex, w = flags
    };
    static_assert(sizeof(VSMParams) == 176, "VSMParams must match virtualShadowMap.hlsli (176B)");
    static_assert(offsetof(VSMParams, InvViewProj) == 0);
    static_assert(offsetof(VSMParams, CameraPosAndNear) == 64);
    static_assert(offsetof(VSMParams, ScreenSizeAndInv) == 80);
    static_assert(offsetof(VSMParams, PhysicalAtlasParams) == 96);
    static_assert(offsetof(VSMParams, ClipmapBaseAndPcf) == 112);
    static_assert(offsetof(VSMParams, DirectionalLightDir) == 128);
    static_assert(offsetof(VSMParams, Counts) == 144);
    static_assert(offsetof(VSMParams, AtlasGridAndFrame) == 160);

    // -------------------------------------------------------------------------
    // Page-Table & Addressing Helpers (mirrors virtualShadowMap.hlsli)
    // -------------------------------------------------------------------------
    [[nodiscard]] constexpr uint32 PackVSMPageState(uint16 physicalPageIndex, uint32 flags) noexcept
    {
        return (static_cast<uint32>(physicalPageIndex) & VSM_PAGE_PHYSICAL_MASK) |
            (flags & ~VSM_PAGE_PHYSICAL_MASK);
    }

    [[nodiscard]] constexpr uint16 UnpackVSMPagePhysicalIndex(uint32 packedState) noexcept
    {
        return static_cast<uint16>(packedState & VSM_PAGE_PHYSICAL_MASK);
    }

    [[nodiscard]] constexpr bool IsVSMPageValid(uint32 packedState) noexcept
    {
        return ((packedState & VSM_PAGE_FLAG_VALID) != 0u) &&
            (UnpackVSMPagePhysicalIndex(packedState) != VSM_INVALID_PHYSICAL_PAGE);
    }

    [[nodiscard]] constexpr bool IsVSMPageStaticCached(uint32 packedState) noexcept
    {
        return IsVSMPageValid(packedState) &&
            ((packedState & VSM_PAGE_FLAG_STATIC_CACHED) != 0u) &&
            ((packedState & VSM_PAGE_FLAG_DIRTY) == 0u);
    }

    [[nodiscard]] constexpr uint32 PackVSMPhysicalAtlasXY(uint16 atlasPageX, uint16 atlasPageY) noexcept
    {
        return static_cast<uint32>(atlasPageX) | (static_cast<uint32>(atlasPageY) << 16u);
    }

    constexpr void UnpackVSMPhysicalAtlasXY(uint32 packedAtlasXY, uint16& outX, uint16& outY) noexcept
    {
        outX = static_cast<uint16>(packedAtlasXY & 0xFFFFu);
        outY = static_cast<uint16>((packedAtlasXY >> 16u) & 0xFFFFu);
    }

    [[nodiscard]] constexpr uint32 WrapVSMPageCoord(int32 coord) noexcept
    {
        return static_cast<uint32>(coord) & (VSM_PAGE_TABLE_DIM - 1u);
    }

    constexpr void ComputeWrappedVSMPageCoord(
        uint32 virtualPageX,
        uint32 virtualPageY,
        int32 pageOffsetX,
        int32 pageOffsetY,
        uint32& outWrappedX,
        uint32& outWrappedY) noexcept
    {
        outWrappedX = WrapVSMPageCoord(static_cast<int32>(virtualPageX) + pageOffsetX);
        outWrappedY = WrapVSMPageCoord(static_cast<int32>(virtualPageY) - pageOffsetY);
    }

    [[nodiscard]] constexpr uint32 ComputeVSMFlatPageIndex(uint32 virtualMapIndex, uint32 wrappedX, uint32 wrappedY) noexcept
    {
        return virtualMapIndex * VSM_PAGES_PER_MAP + wrappedY * VSM_PAGE_TABLE_DIM + wrappedX;
    }

    [[nodiscard]] ENGINE_API uint32 SelectVSMPointLightFace(const vec3& deltaFromLight) noexcept;

    // -------------------------------------------------------------------------
    // Configuration, Light Descriptors, Telemetry & Query Structs
    // -------------------------------------------------------------------------
    struct VirtualShadowMapConfig
    {
        uint32 MaxPhysicalPages = VSM_DEFAULT_PHYSICAL_PAGES; // 1024..4096 recommended (clamped [16, 4096])
        uint32 ClipmapLevelCount = 7u;                        // 1..8 levels (7 @ 16m base -> 1024m span, 512m radius)
        f32 ClipmapBaseWorldExtent = 16.0f;                   // Level 0 world width in meters (texel ~0.98mm)
        f32 ClipmapFootprintScale = 0.75f;                    // Distance-to-clipmap scale
        f32 DefaultDepthBias = 0.0005f;
        f32 DefaultNormalBias = 0.01f;
        f32 PcfRadiusTexels = 1.5f;
    };

    struct VSMDirectionalLightDesc
    {
        vec3 Direction{ 0.0f, -1.0f, 0.0f };
        f32 ShadowStrength = 1.0f;
        f32 DepthBias = 0.0005f;
        f32 NormalBias = 0.01f;
        bool Enabled = true;
    };

    struct VSMLocalLightDesc
    {
        uint32 LightId = 0u;
        uint32 LightType = VSM_LIGHT_TYPE_SPOT; // VSM_LIGHT_TYPE_SPOT or VSM_LIGHT_TYPE_POINT
        vec3 Position{ 0.0f };
        vec3 Direction{ 0.0f, -1.0f, 0.0f };
        f32 Range = 20.0f;
        f32 SpotInnerAngleDeg = 20.0f;
        f32 SpotOuterAngleDeg = 40.0f;
        f32 ShadowStrength = 1.0f;
        f32 DepthBias = 0.0005f;
        f32 NormalBias = 0.01f;
        bool IsDynamic = true;
    };

    struct VSMPhysicalPageInfo
    {
        uint16 PhysicalIndex = VSM_INVALID_PHYSICAL_PAGE;
        uint16 AtlasPageX = 0u;
        uint16 AtlasPageY = 0u;
        uint32 OwnerVirtualMapId = UINT32_MAX;
        uint16 OwnerPageX = 0u;
        uint16 OwnerPageY = 0u;
        uint32 LastUsedFrame = 0u;
        uint32 LastRenderedFrame = 0u;
        bool Resident = false;
        bool StaticCached = false;
        bool Dirty = false;
    };

    struct VSMDirtyPageJob
    {
        uint32 VirtualMapId = 0u;
        uint16 WrappedPageX = 0u;
        uint16 WrappedPageY = 0u;
        uint16 PhysicalIndex = VSM_INVALID_PHYSICAL_PAGE;
        uint16 AtlasPageX = 0u;
        uint16 AtlasPageY = 0u;
        bool StaticInvalidated = false;
        bool DynamicInvalidated = false;
    };

    struct VSMInvalidationStats
    {
        uint32 AffectedVirtualMapCount = 0u;
        uint32 InvalidatedPageCount = 0u;
        uint32 PreservedStaticPageCount = 0u;
    };

    struct VSMFrameStats
    {
        uint32 FrameIndex = 0u;
        uint32 MaxPhysicalPages = 0u;
        uint32 AllocatedPhysicalPages = 0u;
        uint32 FreePhysicalPages = 0u;
        uint32 ActiveVirtualMaps = 0u;
        uint32 ActiveClipmapLevels = 0u;
        uint32 ActiveLocalLights = 0u;
        uint32 RequestedPagesThisFrame = 0u;
        uint32 CachedPageHitsThisFrame = 0u;
        uint32 NewlyAllocatedPagesThisFrame = 0u;
        uint32 EvictedPagesThisFrame = 0u;
        uint32 DirtyPagesToRender = 0u;
        uint32 BudgetDeniedPagesThisFrame = 0u;
        uint32 StaticCachedPhysicalPages = 0u;
    };

    struct VSMClipmapSelection
    {
        bool Valid = false;
        uint32 LevelIndex = 0u;
        uint32 VirtualMapId = 0u;
        vec2 VirtualUV{ 0.0f };
        f32 Depth = 1.0f;
        uint32 VirtualPageX = 0u;
        uint32 VirtualPageY = 0u;
        uint32 WrappedPageX = 0u;
        uint32 WrappedPageY = 0u;
        vec2 VirtualTexelCoord{ 0.0f };
    };

    struct VSMGpuFrameInputs
    {
        VSMDirectionalLightDesc DirectionalLight{};
        std::vector<VSMLocalLightDesc> LocalLights;
        mat4 InvViewProj{ 1.0f };
        vec3 CameraWorldPos{ 0.0f };
        f32 CameraNearZ = 0.1f;
        uint32 MaxPhysicalPages = 1024u;
        uint32 MaxDirtyPagesPerFrame = 96u;
        f32 PcfRadiusTexels = 1.5f;
        uint32 ScreenWidth = 0u;
        uint32 ScreenHeight = 0u;
        uint32 DebugView = 0u;
    };

    struct VSMGpuOutputs
    {
        uint32 ShadowMaskBindlessIndex = 0xFFFFFFFFu;
        bool Active = false;
        uint32 DebugView = 0u;
        VSMFrameStats Stats{};
    };

    // -------------------------------------------------------------------------
    // VirtualShadowMapManager
    // Manages 16K virtual shadow map address space, bounded physical page pool
    // with O(1) LRU eviction, world-space page-snapped directional clipmaps,
    // simultaneous dynamic spot/point local lights, and partial AABB invalidation.
    // -------------------------------------------------------------------------
    class ENGINE_API VirtualShadowMapManager final
    {
    public:
        VirtualShadowMapManager() = default;
        ~VirtualShadowMapManager();

        VirtualShadowMapManager(const VirtualShadowMapManager&) = delete;
        VirtualShadowMapManager& operator=(const VirtualShadowMapManager&) = delete;

        EResult Initialize(const VirtualShadowMapConfig& config = {}, RHI* rhi = nullptr);
        void Free();
        void ResetPool();

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] bool CanUseGPU();

        // Global runtime toggle (wired to r.VSM.Enabled CVar, default false for zero cost when OFF)
        static void SetGlobalEnabled(bool enabled) noexcept;
        [[nodiscard]] static bool IsGlobalEnabled() noexcept;

        // Live GPU execution lifecycle (called from DeferredSceneRenderer shadow & lighting passes)
        [[nodiscard]] bool HasGpuResources() const noexcept;
        void ShutdownGPU();
        [[nodiscard]] bool EnsureGpuResources(RHI* rhi, uint32 screenWidth, uint32 screenHeight, uint32 requiredVirtualMaps);
        [[nodiscard]] RHIPipeline* GetClearPagePipeline(RHI* rhi);
        bool PrepareDirtyPagesForFrame(
            RHI* rhi,
            const VSMGpuFrameInputs& inputs,
            std::span<const BoundingBox> dynamicCasterBounds,
            std::vector<VSMDirtyPageJob>& outBatch,
            bool& outNeedsFullPoolClear);
        void CommitRenderedDirtyPages(std::span<const VSMDirtyPageJob> renderedBatch);
        [[nodiscard]] mat4 BuildDirtyPageViewProj(const VSMDirtyPageJob& job, bool& outIsDirectional, uint32& outLevelOrFace) const noexcept;
        bool DispatchMarkAndResolveGPU(
            RHI* rhi,
            RHITexture* depthTex,
            RHITexture* normalTex,
            RHITexture* physicalPoolTex,
            const VSMGpuFrameInputs& inputs,
            VSMGpuOutputs& outOutputs);
        [[nodiscard]] uint32 GetGpuVirtualMapCapacity() const noexcept { return m_GpuVirtualMapCapacity; }
        [[nodiscard]] uint32 GetGpuScreenWidth() const noexcept { return m_GpuScreenWidth; }
        [[nodiscard]] uint32 GetGpuScreenHeight() const noexcept { return m_GpuScreenHeight; }
        static void ComputeAtlasDimensions(uint32 maxPhysicalPages, uint32& outWidth, uint32& outHeight) noexcept;

        // Frame lifecycle
        void BeginFrame(uint32 frameIndex);
        void UpdateDirectionalClipmaps(const VSMDirectionalLightDesc& light, const vec3& cameraWorldPos);
        void UpdateLocalLights(std::span<const VSMLocalLightDesc> lights);

        // CPU page request marking (mirrors vsmMarkPagesCS.hlsl)
        uint32 MarkPage(uint32 virtualMapId, uint32 wrappedPageX, uint32 wrappedPageY);
        uint32 MarkPagesForWorldPoint(const vec3& worldPos, const vec3& cameraWorldPos);
        uint32 MarkRequestedPagesCPU(
            uint32 width,
            uint32 height,
            std::span<const f32> depthBuffer,
            const mat4& invViewProj,
            const vec3& cameraWorldPos);
        uint32 MarkRequestedPagesCPU(
            std::span<const vec3> worldPositions,
            const vec3& cameraWorldPos);

        // Physical page allocation, LRU eviction, and post-raster cache commit
        void AllocateRequestedPages();
        void MarkDirtyPagesRendered();

        // Partial invalidation for moving dynamic objects (preserves non-overlapping static cached pages)
        VSMInvalidationStats InvalidateWorldBounds(const BoundingBox& worldBounds);
        void InvalidateVirtualMap(uint32 virtualMapId);

        // Clipmap & page-table queries
        [[nodiscard]] VSMClipmapSelection SelectDirectionalClipmap(const vec3& worldPos, const vec3& cameraWorldPos) const noexcept;
        [[nodiscard]] VSMClipmapSelection ProjectToClipmapLevel(uint32 levelIndex, const vec3& worldPos) const noexcept;
        [[nodiscard]] const VSMPageTableEntry* GetPageTableEntry(uint32 virtualMapId, uint32 wrappedPageX, uint32 wrappedPageY) const noexcept;
        [[nodiscard]] const VSMPhysicalPageInfo* GetPhysicalPageInfo(uint16 physicalIndex) const noexcept;

        // GPU constant buffer export
        [[nodiscard]] VSMParams BuildGPUParams(
            uint32 screenWidth,
            uint32 screenHeight,
            const mat4& invViewProj,
            const vec3& cameraWorldPos,
            f32 cameraNearZ = 0.1f) const noexcept;

        [[nodiscard]] const VirtualShadowMapConfig& GetConfig() const noexcept { return m_Config; }
        [[nodiscard]] const VSMFrameStats& GetFrameStats() const noexcept { return m_Stats; }
        [[nodiscard]] std::span<const VSMDirtyPageJob> GetDirtyPages() const noexcept { return m_DirtyPages; }
        [[nodiscard]] std::span<const VSMClipmapLevelData> GetClipmapLevels() const noexcept { return m_ClipmapLevels; }
        [[nodiscard]] std::span<const VSMLightData> GetLocalLights() const noexcept { return m_LocalLights; }
        [[nodiscard]] std::span<const VSMVirtualMapData> GetVirtualMaps() const noexcept { return m_VirtualMaps; }
        [[nodiscard]] uint32 GetAtlasPagesX() const noexcept { return m_AtlasPagesX; }
        [[nodiscard]] uint32 GetAtlasPagesY() const noexcept { return m_AtlasPagesY; }
        [[nodiscard]] uint32 GetAtlasWidth() const noexcept { return m_AtlasPagesX * VSM_PAGE_SIZE; }
        [[nodiscard]] uint32 GetAtlasHeight() const noexcept { return m_AtlasPagesY * VSM_PAGE_SIZE; }

    private:
        struct PhysicalSlot
        {
            VSMPhysicalPageInfo Info{};
            uint16 LruPrev = VSM_INVALID_PHYSICAL_PAGE;
            uint16 LruNext = VSM_INVALID_PHYSICAL_PAGE;
        };

        struct PageRequestKey
        {
            uint32 VirtualMapId = 0u;
            uint16 WrappedPageX = 0u;
            uint16 WrappedPageY = 0u;
        };

        struct ClipmapHistory
        {
            bool Valid = false;
            int32 PageOffsetX = 0;
            int32 PageOffsetY = 0;
            int32 ZOrigin = 0;
        };

        struct LocalLightCacheEntry
        {
            uint32 FirstVirtualMapIndex = UINT32_MAX;
            uint32 VirtualMapCount = 0u;
            uint32 LightType = VSM_LIGHT_TYPE_SPOT;
            vec3 Position{ 0.0f };
            vec3 Direction{ 0.0f, -1.0f, 0.0f };
            f32 Range = 0.0f;
            f32 SpotInnerAngleDeg = 0.0f;
            f32 SpotOuterAngleDeg = 0.0f;
            uint32 LastSeenFrame = 0u;
        };

        EResult EnsureGPUPipelines();
        void EnsureVirtualMapTableAllocated(uint32 virtualMapId);
        void ReleaseVirtualMapPages(uint32 virtualMapId);
        void InvalidatePageEntry(uint32 virtualMapId, uint32 wrappedX, uint32 wrappedY, bool dynamicInvalidation);
        void InvalidateClipmapBorderStrip(uint32 levelIndex, int32 oldOffsetX, int32 oldOffsetY, int32 newOffsetX, int32 newOffsetY);

        uint32 AllocateContiguousVirtualMaps(uint32 count);
        void FreeContiguousVirtualMaps(uint32 firstIndex, uint32 count);

        // O(1) intrusive LRU helpers
        void LruPushFront(uint16 physIdx) noexcept;
        void LruRemove(uint16 physIdx) noexcept;
        void LruTouch(uint16 physIdx) noexcept;
        [[nodiscard]] uint16 FindEvictableLruPage() const noexcept;

        VirtualShadowMapConfig m_Config{};
        bool m_Initialized = false;
        uint32 m_FrameIndex = 0u;
        uint32 m_AtlasPagesX = 64u;
        uint32 m_AtlasPagesY = 32u;

        // Physical page pool + intrusive LRU + free list
        std::vector<PhysicalSlot> m_PhysicalPool;
        std::vector<uint16> m_FreeList;
        uint16 m_LruHead = VSM_INVALID_PHYSICAL_PAGE;
        uint16 m_LruTail = VSM_INVALID_PHYSICAL_PAGE;

        // Per-virtual-map 128x128 page tables (lazily allocated per active virtual map)
        std::vector<std::vector<VSMPageTableEntry>> m_PageTables;
        std::vector<bool> m_VirtualMapSlotInUse;
        std::vector<VSMVirtualMapData> m_VirtualMaps;
        uint32 m_ActiveVirtualMapCount = 0u;

        // Directional clipmaps
        VSMDirectionalLightDesc m_DirectionalLight{};
        vec3 m_LastDirectionalDir{ 0.0f, -1.0f, 0.0f };
        bool m_HasDirectionalHistory = false;
        std::vector<VSMClipmapLevelData> m_ClipmapLevels;
        std::vector<ClipmapHistory> m_ClipmapHistories;

        // Local lights (Spot / 6-face Point)
        std::vector<VSMLightData> m_LocalLights;
        std::unordered_map<uint32, LocalLightCacheEntry> m_LocalLightCache;

        // Per-frame request & dirty raster job queues
        std::vector<PageRequestKey> m_RequestedPages;
        std::vector<VSMDirtyPageJob> m_DirtyPages;
        VSMFrameStats m_Stats{};

        // Optional RHI compute & clear pipelines (non-owning pointers cached by PipelineManager)
        RHI* m_RHI = nullptr;
        RHIPipeline* m_ClearRequestsPipeline = nullptr;
        RHIPipeline* m_MarkPagesPipeline = nullptr;
        RHIPipeline* m_ResolveShadowPipeline = nullptr;
        RHIPipeline* m_ClearPagePipeline = nullptr;
        bool m_PipelineFailed = false;

        // Live GPU resource buffers/textures (allocated lazily only when r.VSM.Enabled == true)
        RHITexture* m_ShadowMaskTex = nullptr;
        std::array<RHIBuffer*, MAX_SWAPCHAIN_BUFFERS> m_MetadataBuffers{};
        std::array<RHIBuffer*, MAX_SWAPCHAIN_BUFFERS> m_PageTableBuffers{};
        RHIBuffer* m_PageRequestBuffer = nullptr;
        RHIBuffer* m_MarkStatsBuffer = nullptr;
        std::array<RHIBuffer*, MAX_SWAPCHAIN_BUFFERS> m_PageRequestReadbacks{};
        std::array<uint32, MAX_SWAPCHAIN_BUFFERS> m_ReadbackVirtualMaps{};
        std::array<bool, MAX_SWAPCHAIN_BUFFERS> m_ReadbackPending{};
        uint32 m_GpuScreenWidth = 0u;
        uint32 m_GpuScreenHeight = 0u;
        uint32 m_GpuVirtualMapCapacity = 0u;
        uint32 m_GpuFrameCounter = 0u;
        bool m_PoolClearedOnce = false;
        std::vector<BoundingBox> m_PrevDynamicBounds;
        std::vector<uint8> m_MetadataStaging;
        std::vector<VSMPageTableEntry> m_PageTableStaging;
    };

    // -------------------------------------------------------------------------
    // RenderGraph 2.0 Integration for Virtual Shadow Maps
    // -------------------------------------------------------------------------
    struct VSMGraphDesc
    {
        uint32 ViewportWidth = 1280u;
        uint32 ViewportHeight = 720u;
        uint32 MaxPhysicalPages = VSM_DEFAULT_PHYSICAL_PAGES;
        uint32 ActiveVirtualMaps = 16u;

        // Optional external resources; if invalid, transient resources are created.
        RGTextureHandle SceneDepth{};
        RGTextureHandle SceneNormal{};
        RGBufferHandle LightBuffer{};
        RGTextureHandle ExternalPhysicalPagePool{};

        RenderGraph::ExecuteCallback OnMarkPages{};
        RenderGraph::ExecuteCallback OnAllocatePages{};
        RenderGraph::ExecuteCallback OnRenderDirtyPages{};
        RenderGraph::ExecuteCallback OnResolveShadow{};
    };

    struct VSMGraphHandles
    {
        RGTextureHandle PhysicalPagePool{};
        RGTextureHandle ShadowMask{};

        RGBufferHandle PageRequestBuffer{};
        RGBufferHandle PageTableBuffer{};
        RGBufferHandle PhysicalPageMetaBuffer{};
        RGBufferHandle DirtyPageListBuffer{};
        RGBufferHandle DirtyPageIndirectArgs{};

        uint32 MarkPagesPassIndex = UINT32_MAX;
        uint32 AllocatePagesPassIndex = UINT32_MAX;
        uint32 RenderDirtyPagesPassIndex = UINT32_MAX;
        uint32 ResolveShadowPassIndex = UINT32_MAX;
    };

    struct VSMOrderReport
    {
        bool Valid = false;
        bool MarkBeforeAllocate = false;
        bool AllocateBeforeRenderDirty = false;
        bool RenderDirtyBeforeResolve = false;
        bool MarkPagesOnAsyncCompute = false;
        std::string Diagnostics;
    };

    // Registers VSM_MarkPages (Compute | PreferAsyncCompute) -> VSM_AllocatePages ->
    // VSM_RenderDirtyPages -> VSM_ResolveShadow (Compute) in RenderGraph 2.0.
    [[nodiscard]] ENGINE_API VSMGraphHandles ScheduleVSMPasses(
        RenderGraph& graph,
        const VSMGraphDesc& desc);

    // Validates compiled RenderGraph pass execution ordering and AsyncCompute scheduling.
    [[nodiscard]] ENGINE_API VSMOrderReport ValidateVSMPassOrder(
        const RGDebugSnapshot& snapshot,
        const VSMGraphHandles& handles);
}
