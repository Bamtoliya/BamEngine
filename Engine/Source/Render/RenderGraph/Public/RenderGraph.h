#pragma once

#include "RenderGraphBuilder.h"
#include "RenderGraphDebugSnapshot.h"
#include "RenderGraphTypes.h"
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace Engine
{
    struct RGPassContext
    {
        std::uint32_t PassIndex = 0;
        std::uint32_t ExecutionIndex = 0;
    };

    class ENGINE_API RenderGraph
    {
    public:
        using SetupCallback = std::function<void(RGPassBuilder&)>;
        using ExecuteCallback = std::function<void(const RGPassContext&)>;
        using BarrierCallback = std::function<void(std::span<const RGResourceBarrier>)>;

        RenderGraph() = default;

        void Reset();

        [[nodiscard]] RGTextureHandle CreateTexture(std::string name, const RGTextureDesc& desc);
        [[nodiscard]] RGBufferHandle CreateBuffer(std::string name, const RGBufferDesc& desc);

        [[nodiscard]] RGTextureHandle ImportTexture(std::string name, const RGTextureDesc& desc,
            ERGResourceState initialState, ERGResourceState finalState);
        [[nodiscard]] RGBufferHandle ImportBuffer(std::string name, const RGBufferDesc& desc,
            ERGResourceState initialState, ERGResourceState finalState);

        void MarkOutput(RGTextureHandle handle);
        void MarkOutput(RGBufferHandle handle);

        std::uint32_t AddPass(std::string name, ERGPassFlags flags, SetupCallback setup, ExecuteCallback execute = {});

        [[nodiscard]] RGCompileResult Compile();
        void Execute(const BarrierCallback& onBarriers = {}) const;

        [[nodiscard]] const RGDebugSnapshot& GetDebugSnapshot() const noexcept { return m_Snapshot; }
        [[nodiscard]] bool IsCompiled() const noexcept { return m_Compiled; }

    private:
        friend class RGPassBuilder;

        struct ResourceNode
        {
            std::string Name;
            bool Imported = false;
            bool IsOutput = false;
            std::uint16_t CurrentVersion = 0;
            ERGResourceState InitialState = ERGResourceState::Common;
            ERGResourceState FinalState = ERGResourceState::Common;
            RGTextureDesc TextureDesc{};
            RGBufferDesc BufferDesc{};
            std::vector<std::int32_t> VersionProducerPass;
        };

        struct ResourceAccess
        {
            bool IsTexture = true;
            std::uint16_t ResourceIndex = RGTextureHandle::InvalidIndex;
            std::uint16_t ReadVersion = 0;
            std::uint16_t WriteVersion = 0;
            bool IsRead = false;
            bool IsWrite = false;
            ERGResourceState RequiredState = ERGResourceState::Common;
        };

        struct PassNode
        {
            std::string Name;
            ERGPassFlags Flags = ERGPassFlags::None;
            ExecuteCallback Execute;
            std::vector<ResourceAccess> Accesses;
            std::vector<RGResourceBarrier> PreBarriers;
            bool Culled = false;
            std::string CulledReason;
            std::int32_t ExecutionIndex = -1;
        };

        RGTextureHandle RegisterTextureAccess(std::uint32_t passIndex, RGTextureHandle handle,
            bool isRead, bool isWrite, ERGResourceState state);
        RGBufferHandle RegisterBufferAccess(std::uint32_t passIndex, RGBufferHandle handle,
            bool isRead, bool isWrite, ERGResourceState state);

        std::vector<ResourceNode> m_Textures;
        std::vector<ResourceNode> m_Buffers;
        std::vector<PassNode> m_Passes;
        std::vector<std::uint32_t> m_ExecutionOrder;
        std::vector<RGResourceBarrier> m_EpilogueBarriers;
        RGDebugSnapshot m_Snapshot;
        std::string m_SetupError;
        bool m_Compiled = false;
    };
}
