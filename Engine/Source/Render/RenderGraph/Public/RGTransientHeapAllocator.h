#pragma once

#include "Engine_API.h"
#include "RGGpuTransientPool.h"
#include "RenderGraphDebugSnapshot.h"
#include "RenderGraphTypes.h"
#include <cstdint>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHITexture;
    class RHITransientHeap;

    enum class ERGAliasingGroup : std::uint8_t
    {
        RenderTargetDepth = 0,
        NonRTDSTexture = 1,
        Buffer = 2,
        Unified = 3
    };

    struct RGAliasedAllocation
    {
        bool IsTexture = true;
        std::uint16_t ResourceIndex = RGTextureHandle::InvalidIndex;
        std::uint32_t HeapIndex = 0;
        ERGAliasingGroup Group = ERGAliasingGroup::RenderTargetDepth;
        std::uint64_t HeapOffset = 0;
        std::uint64_t SizeBytes = 0;
        std::uint64_t Alignment = 65536ull;
        std::int32_t FirstPass = -1;
        std::int32_t LastPass = -1;
        bool ReusesMemory = false;
    };

    struct RGTransientHeapLayout
    {
        ERGAliasingGroup Group = ERGAliasingGroup::RenderTargetDepth;
        std::uint64_t SizeBytes = 0;
        std::uint64_t Alignment = 65536ull;
        std::vector<std::size_t> AllocationIndices;
    };

    struct RGAliasingBarrier
    {
        bool BeforeIsTexture = true;
        std::uint16_t BeforeResourceIndex = RGTextureHandle::InvalidIndex;
        bool AfterIsTexture = true;
        std::uint16_t AfterResourceIndex = RGTextureHandle::InvalidIndex;
        std::int32_t BeforeLastPass = -1;
        std::int32_t AfterFirstPass = -1;

        bool operator==(const RGAliasingBarrier&) const noexcept = default;
    };

    struct RGTransientHeapPlan
    {
        std::vector<RGTransientHeapLayout> Heaps;
        std::vector<RGAliasedAllocation> Allocations;
        std::vector<std::int32_t> TextureToAllocation;
        std::vector<std::int32_t> BufferToAllocation;
        std::vector<RGAliasingBarrier> AliasingBarriers;
        RGTransientHeapStats Stats{};
    };

    class ENGINE_API RGTransientHeapAllocator
    {
    public:
        static constexpr std::uint64_t DEFAULT_PLACEMENT_ALIGNMENT = 65536ull; // 64KB

        RGTransientHeapAllocator() = default;
        ~RGTransientHeapAllocator();
        RGTransientHeapAllocator(const RGTransientHeapAllocator&) = delete;
        RGTransientHeapAllocator& operator=(const RGTransientHeapAllocator&) = delete;

        // Pure deterministic lifetime-interval packing & memory aliasing plan (works headless without a live GPU).
        [[nodiscard]] static RGTransientHeapPlan BuildPlan(const RGDebugSnapshot& snapshot,
            const RHI* rhi = nullptr, bool allowUnifiedHeap = false);

        void BeginFrame(std::uint64_t frameIndex) noexcept;

        // Allocates/reuses physical transient heaps and creates aliased textures/buffers.
        // Falls back transparently to pooled committed resources when aliasing is unavailable or fails.
        [[nodiscard]] bool Realize(RHI& rhi, const RGDebugSnapshot& snapshot, bool allowUnifiedHeap = false);

        // Emits RHI aliasing barriers for resources whose lifetime begins at executionIndex.
        void EmitAliasingBarriersForPass(RHI& rhi, std::int32_t executionIndex) const;

        [[nodiscard]] RHITexture* GetTexture(std::uint16_t logicalIndex) const noexcept;
        [[nodiscard]] RHIBuffer* GetBuffer(std::uint16_t logicalIndex) const noexcept;
        [[nodiscard]] bool IsUsingAliasedHeaps() const noexcept { return m_UsingAliasedHeaps; }
        [[nodiscard]] const RGTransientHeapPlan& GetLastPlan() const noexcept { return m_LastPlan; }
        [[nodiscard]] const RGTransientHeapStats& GetLastStats() const noexcept { return m_LastPlan.Stats; }

        void TrimUnusedHeaps(std::uint64_t maxIdleFrames = 8);
        void ReleaseAll();

    private:
        struct PhysicalHeapEntry
        {
            ERGAliasingGroup Group = ERGAliasingGroup::RenderTargetDepth;
            RHITransientHeap* Heap = nullptr;
            std::uint64_t CapacityBytes = 0;
            std::uint64_t LastUsedFrame = 0;
            bool InUseThisFrame = false;
        };

        struct FallbackBufferEntry
        {
            RGBufferDesc Desc{};
            RHIBuffer* Buffer = nullptr;
            std::uint64_t LastUsedFrame = 0;
            bool InUseThisFrame = false;
        };

        void ReleaseFrameAliasedResources();
        [[nodiscard]] bool RealizeFallbackPool(RHI& rhi, const RGDebugSnapshot& snapshot);

        std::uint64_t m_CurrentFrame = 0;
        bool m_UsingAliasedHeaps = false;
        RGTransientHeapPlan m_LastPlan{};

        std::vector<PhysicalHeapEntry> m_Heaps;
        std::vector<RHITexture*> m_FrameAliasedTextures;
        std::vector<RHIBuffer*> m_FrameAliasedBuffers;
        std::vector<RHITexture*> m_LogicalTextures;
        std::vector<RHIBuffer*> m_LogicalBuffers;

        RGGpuTransientPool m_FallbackTexturePool;
        std::vector<FallbackBufferEntry> m_FallbackBufferPool;
    };
}
