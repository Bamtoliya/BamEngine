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
    class RHI;
    class RHIFence;

    struct RGPassContext
    {
        std::uint32_t PassIndex = 0;
        std::uint32_t ExecutionIndex = 0;
        ERGQueueType Queue = ERGQueueType::Direct;
    };

    class ENGINE_API RenderGraph
    {
    public:
        using SetupCallback = std::function<void(RGPassBuilder&)>;
        using ExecuteCallback = std::function<void(const RGPassContext&)>;
        using BarrierCallback = std::function<void(std::span<const RGResourceBarrier>)>;
        using FenceWaitCallback = std::function<void(const RGFenceSync&)>;
        using FenceSignalCallback = std::function<void(const RGFenceSync&)>;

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
        [[nodiscard]] RGCompileResult Compile(const RGCompileOptions& options);
        void Execute(const BarrierCallback& onBarriers = {}) const;
        void Execute(const BarrierCallback& onBarriers, const FenceWaitCallback& onFenceWait,
            const FenceSignalCallback& onFenceSignal) const;
        void ExecuteOnRHI(RHI& rhi, RHIFence* directFence, RHIFence* computeFence,
            const BarrierCallback& onBarriers = {}) const;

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
            ERGQueueType Queue = ERGQueueType::Direct;
            bool OverlapsWithDirect = false;
            std::vector<RGFenceSync> PreFenceWaits;
            std::vector<RGFenceSync> PostFenceSignals;
            bool Culled = false;
            std::string CulledReason;
            std::int32_t ExecutionIndex = -1;
        };

        enum class AccessMode { Read, Write, ReadWrite };

        template<typename THandle>
        THandle RegisterAccess(std::uint32_t passIndex, THandle handle, AccessMode mode, ERGResourceState state);

        std::vector<ResourceNode> m_Textures;
        std::vector<ResourceNode> m_Buffers;
        std::vector<PassNode> m_Passes;
        std::vector<std::uint32_t> m_ExecutionOrder;
        std::vector<RGResourceBarrier> m_EpilogueBarriers;
        std::vector<RGFenceSync> m_CrossQueueSyncs;
        RGDebugSnapshot m_Snapshot;
        std::string m_SetupError;
        bool m_Compiled = false;
    };
}
