#include "RGGpuTransientPool.h"

#include "RHI.h"
#include "RHITexture.h"

namespace Engine
{
    namespace
    {
        RHITextureDesc ToRHITextureDesc(const RGTextureDesc& desc) noexcept
        {
            RHITextureDesc out{};
            out.width = desc.Width;
            out.height = desc.Height;
            out.arraySize = desc.ArraySize > 0 ? desc.ArraySize : 1;
            out.mipLevels = desc.MipLevels > 0 ? desc.MipLevels : 1;
            out.dimension = (out.arraySize == 6) ? ETextureDimension::TextureCube : ETextureDimension::Texture2D;

            if (desc.Format == 1u)
            {
                out.format = ETextureFormat::D32_FLOAT;
                out.usage = ETextureUsage::Sampler | ETextureUsage::DepthStencilTarget;
            }
            else if (desc.Format == 3u)
            {
                out.format = ETextureFormat::R16G16B16A16_FLOAT;
                out.usage = ETextureUsage::Sampler | ETextureUsage::RenderTarget;
            }
            else
            {
                out.format = ETextureFormat::R8G8B8A8_UNORM;
                out.usage = ETextureUsage::Sampler | ETextureUsage::RenderTarget;
            }
            return out;
        }
    }

    RGGpuTransientPool::~RGGpuTransientPool()
    {
        ReleaseAll();
    }

    void RGGpuTransientPool::BeginFrame(std::uint64_t frameIndex) noexcept
    {
        m_CurrentFrame = frameIndex;
        m_SlotTextures.clear();
        m_LogicalToSlot.clear();
        for (auto& entry : m_Pool)
            entry.Use = SlotUse::Available;
    }

    bool RGGpuTransientPool::AcquireForPlan(RHI& rhi, const RGTransientAllocationPlan& plan)
    {
        return AcquireForPlan(plan, [&rhi](const RHITextureDesc& desc) { return rhi.CreateTexture(desc); });
    }

    bool RGGpuTransientPool::AcquireForPlan(const RGTransientAllocationPlan& plan,
        const std::function<RHITexture*(const ::RHITextureDesc&)>& createTexture)
    {
        m_LogicalToSlot.clear();
        m_SlotTextures.assign(plan.TextureSlots.size(), nullptr);

        for (std::size_t s = 0; s < plan.TextureSlots.size(); ++s)
        {
            const auto& reqDesc = plan.TextureSlots[s].Desc;
            RHITexture* acquired = nullptr;

            for (auto& entry : m_Pool)
            {
                if (entry.Use == SlotUse::Available && entry.Texture && entry.Desc == reqDesc)
                {
                    entry.Use = SlotUse::Reserved;
                    acquired = entry.Texture;
                    break;
                }
            }

            if (!acquired)
            {
                acquired = createTexture ? createTexture(ToRHITextureDesc(reqDesc)) : nullptr;
                if (!acquired)
                {
                    // 이번 시도의 예약만 취소한다. 같은 프레임에 이미 사용한 텍스처는 유지한다.
                    for (auto& entry : m_Pool)
                        if (entry.Use == SlotUse::Reserved)
                            entry.Use = SlotUse::Available;
                    m_SlotTextures.clear();
                    return false;
                }

                m_Pool.push_back(PooledTexture{ reqDesc, acquired, m_CurrentFrame, SlotUse::Reserved });
            }

            m_SlotTextures[s] = acquired;
        }

        for (auto& entry : m_Pool)
        {
            if (entry.Use != SlotUse::Reserved)
                continue;
            entry.Use = SlotUse::Acquired;
            entry.LastUsedFrame = m_CurrentFrame;
        }
        m_LogicalToSlot = plan.TextureToSlot;
        return true;
    }

    RHITexture* RGGpuTransientPool::GetTextureForLogicalResource(std::uint16_t logicalIndex) const noexcept
    {
        if (logicalIndex >= m_LogicalToSlot.size())
            return nullptr;
        const std::int32_t slot = m_LogicalToSlot[logicalIndex];
        if (slot < 0 || static_cast<std::size_t>(slot) >= m_SlotTextures.size())
            return nullptr;
        return m_SlotTextures[static_cast<std::size_t>(slot)];
    }

    void RGGpuTransientPool::TrimUnused(std::uint64_t maxIdleFrames)
    {
        for (auto it = m_Pool.begin(); it != m_Pool.end();)
        {
            const bool expired = it->Use == SlotUse::Available &&
                (m_CurrentFrame >= it->LastUsedFrame) &&
                ((m_CurrentFrame - it->LastUsedFrame) > maxIdleFrames);
            if (expired)
            {
                Safe_Release(it->Texture);
                it = m_Pool.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void RGGpuTransientPool::ReleaseAll()
    {
        for (auto& entry : m_Pool)
            Safe_Release(entry.Texture);
        m_Pool.clear();
        m_SlotTextures.clear();
        m_LogicalToSlot.clear();
    }
}
