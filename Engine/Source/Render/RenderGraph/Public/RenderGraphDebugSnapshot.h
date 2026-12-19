#pragma once

#include "RenderGraphTypes.h"
#include <cstdint>
#include <string>
#include <vector>

namespace Engine
{
    struct RGTransientHeapStats
    {
        std::uint32_t TransientTextureCount = 0;
        std::uint32_t TransientBufferCount = 0;
        std::uint32_t AliasedResourceCount = 0;
        std::uint32_t HeapCount = 0;
        std::uint64_t UnaliasedBytes = 0;
        std::uint64_t PeakAliasedBytes = 0;
        std::uint64_t SavedBytes = 0;
        double ReductionPercent = 0.0;
        std::uint64_t UnaliasedTextureBytes = 0;
        std::uint64_t PeakAliasedTextureBytes = 0;
        std::uint64_t UnaliasedBufferBytes = 0;
        std::uint64_t PeakAliasedBufferBytes = 0;
    };

    struct RGDebugResourceInfo
    {
        bool IsTexture = true;
        std::uint16_t Index = RGTextureHandle::InvalidIndex;
        std::string Name;
        bool Imported = false;
        bool IsOutput = false;
        std::int32_t FirstUseExecutionIndex = -1;
        std::int32_t LastUseExecutionIndex = -1;
        ERGResourceState InitialState = ERGResourceState::Common;
        ERGResourceState FinalState = ERGResourceState::Common;
        RGTextureDesc TextureDesc{};
        RGBufferDesc BufferDesc{};
        std::int32_t AliasFirstExecutionIndex = -1;
        std::int32_t AliasLastExecutionIndex = -1;
        bool UsedAsRenderTargetOrDepth = false;
        bool UsedAsUAV = false;
    };

    struct RGDebugPassInfo
    {
        std::uint32_t PassIndex = 0;
        std::int32_t ExecutionIndex = -1;
        std::string Name;
        ERGPassFlags Flags = ERGPassFlags::None;
        bool Culled = false;
        std::string CulledReason;
        std::vector<RGResourceBarrier> PreBarriers;
        ERGQueueType Queue = ERGQueueType::Direct;
        bool OverlapsWithDirect = false;
        std::vector<RGFenceSync> PreFenceWaits;
        std::vector<RGFenceSync> PostFenceSignals;
    };

    struct RGDebugSnapshot
    {
        std::vector<RGDebugPassInfo> Passes;
        std::vector<std::uint32_t> ExecutionOrder;
        std::vector<RGDebugResourceInfo> Textures;
        std::vector<RGDebugResourceInfo> Buffers;
        std::vector<RGResourceBarrier> EpilogueBarriers;
        RGTransientHeapStats TransientHeapStats{};
        std::vector<RGFenceSync> CrossQueueSyncs;
        std::uint32_t AsyncComputePassCount = 0;
        std::uint32_t OverlappingAsyncPassCount = 0;
    };
}
