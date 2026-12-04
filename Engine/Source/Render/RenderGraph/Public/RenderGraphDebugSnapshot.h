#pragma once

#include "RenderGraphTypes.h"
#include <cstdint>
#include <string>
#include <vector>

namespace Engine
{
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
    };

    struct RGDebugSnapshot
    {
        std::vector<RGDebugPassInfo> Passes;
        std::vector<std::uint32_t> ExecutionOrder;
        std::vector<RGDebugResourceInfo> Textures;
        std::vector<RGDebugResourceInfo> Buffers;
        std::vector<RGResourceBarrier> EpilogueBarriers;
    };
}
