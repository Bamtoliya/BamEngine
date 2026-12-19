#pragma once

#include "RenderGraphTypes.h"
#include <string>

namespace Engine
{
    class RenderGraph;

    class ENGINE_API RGPassBuilder
    {
    public:
        RGPassBuilder(RenderGraph& graph, std::uint32_t passIndex) noexcept;

        [[nodiscard]] RGTextureHandle CreateTexture(std::string name, const RGTextureDesc& desc);
        [[nodiscard]] RGBufferHandle CreateBuffer(std::string name, const RGBufferDesc& desc);

        RGTextureHandle Read(RGTextureHandle handle, ERGResourceState state = ERGResourceState::ShaderResource);
        RGBufferHandle Read(RGBufferHandle handle, ERGResourceState state = ERGResourceState::ShaderResource);

        [[nodiscard]] RGTextureHandle Write(RGTextureHandle handle, ERGResourceState state = ERGResourceState::RenderTarget);
        [[nodiscard]] RGBufferHandle Write(RGBufferHandle handle, ERGResourceState state = ERGResourceState::UnorderedAccess);

        [[nodiscard]] RGTextureHandle ReadWrite(RGTextureHandle handle, ERGResourceState state = ERGResourceState::UnorderedAccess);
        [[nodiscard]] RGBufferHandle ReadWrite(RGBufferHandle handle, ERGResourceState state = ERGResourceState::UnorderedAccess);

        void SetAsyncCompute(bool preferOnly = false);

    private:
        RenderGraph& m_Graph;
        std::uint32_t m_PassIndex = 0;
    };
}
