#pragma once

#include "Engine_API.h"
#include "RGTransientResourcePool.h"
#include <cstdint>
#include <vector>

namespace Engine
{
    class RHI;
    class RHITexture;

    class ENGINE_API RGGpuTransientPool
    {
    public:
        RGGpuTransientPool() = default;
        ~RGGpuTransientPool();
        RGGpuTransientPool(const RGGpuTransientPool&) = delete;
        RGGpuTransientPool& operator=(const RGGpuTransientPool&) = delete;

        void BeginFrame(std::uint64_t frameIndex) noexcept;
        bool AcquireForPlan(RHI& rhi, const RGTransientAllocationPlan& plan);
        [[nodiscard]] RHITexture* GetTextureForLogicalResource(std::uint16_t logicalIndex) const noexcept;
        void TrimUnused(std::uint64_t maxIdleFrames = 3);
        void ReleaseAll();

        [[nodiscard]] std::size_t GetCachedTextureCount() const noexcept { return m_Pool.size(); }

    private:
        struct PooledTexture
        {
            RGTextureDesc Desc{};
            RHITexture* Texture = nullptr;
            std::uint64_t LastUsedFrame = 0;
            bool InUseThisFrame = false;
        };

        std::uint64_t m_CurrentFrame = 0;
        std::vector<PooledTexture> m_Pool;
        std::vector<RHITexture*> m_SlotTextures;
        std::vector<std::int32_t> m_LogicalToSlot;
    };
}
