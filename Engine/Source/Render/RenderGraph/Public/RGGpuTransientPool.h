#pragma once

#include "Engine_API.h"
#include "RGTransientResourcePool.h"
#include <cstdint>
#include <functional>
#include <vector>

struct RHITextureDesc;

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
        [[nodiscard]] bool AcquireForPlan(RHI& rhi, const RGTransientAllocationPlan& plan);
        // 생성기는 소유 참조 하나 또는 nullptr을 반환한다. 실패한 계획의 부분 매핑은 공개하지 않는다.
        [[nodiscard]] bool AcquireForPlan(const RGTransientAllocationPlan& plan,
            const std::function<RHITexture*(const ::RHITextureDesc&)>& createTexture);
        [[nodiscard]] RHITexture* GetTextureForLogicalResource(std::uint16_t logicalIndex) const noexcept;
        void TrimUnused(std::uint64_t maxIdleFrames = 3);
        void ReleaseAll();

        [[nodiscard]] std::size_t GetCachedTextureCount() const noexcept { return m_Pool.size(); }

    private:
        enum class SlotUse { Available, Reserved, Acquired };

        struct PooledTexture
        {
            RGTextureDesc Desc{};
            RHITexture* Texture = nullptr;
            std::uint64_t LastUsedFrame = 0;
            SlotUse Use = SlotUse::Available;
        };

        std::uint64_t m_CurrentFrame = 0;
        std::vector<PooledTexture> m_Pool;
        std::vector<RHITexture*> m_SlotTextures;
        std::vector<std::int32_t> m_LogicalToSlot;
    };
}
