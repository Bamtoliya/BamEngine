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
            entry.InUseThisFrame = false;
    }

    bool RGGpuTransientPool::AcquireForPlan(RHI& rhi, const RGTransientAllocationPlan& plan)
    {
        m_LogicalToSlot = plan.TextureToSlot;
        m_SlotTextures.assign(plan.TextureSlots.size(), nullptr);

        for (std::size_t s = 0; s < plan.TextureSlots.size(); ++s)
        {
            const auto& reqDesc = plan.TextureSlots[s].Desc;
            RHITexture* acquired = nullptr;

            for (auto& entry : m_Pool)
            {
                if (!entry.InUseThisFrame && entry.Texture && entry.Desc == reqDesc)
                {
                    entry.InUseThisFrame = true;
                    entry.LastUsedFrame = m_CurrentFrame;
                    acquired = entry.Texture;
                    break;
                }
            }

            if (!acquired)
            {
                const RHITextureDesc rhiDesc = ToRHITextureDesc(reqDesc);
                acquired = rhi.CreateTexture(rhiDesc);
                if (!acquired)
                    return false;

                m_Pool.push_back(PooledTexture{ reqDesc, acquired, m_CurrentFrame, true });
            }

            m_SlotTextures[s] = acquired;
        }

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
            const bool expired = !it->InUseThisFrame &&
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
