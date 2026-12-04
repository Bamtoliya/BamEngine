#pragma once

#include "Engine_API.h"
#include "RenderGraphDebugSnapshot.h"
#include "RenderGraphTypes.h"
#include <cstdint>
#include <vector>

namespace Engine
{
    struct RGTransientTextureSlot
    {
        RGTextureDesc Desc{};
        std::int32_t LastUseExecutionIndex = -1;
    };

    struct RGTransientBufferSlot
    {
        RGBufferDesc Desc{};
        std::int32_t LastUseExecutionIndex = -1;
    };

    struct RGTransientPoolStats
    {
        std::uint32_t LogicalTextureCount = 0;
        std::uint32_t PhysicalTextureSlotCount = 0;
        std::uint32_t ReusedTextureCount = 0;
        std::uint32_t LogicalBufferCount = 0;
        std::uint32_t PhysicalBufferSlotCount = 0;
        std::uint32_t ReusedBufferCount = 0;
    };

    struct RGTransientAllocationPlan
    {
        std::vector<RGTransientTextureSlot> TextureSlots;
        std::vector<RGTransientBufferSlot> BufferSlots;
        std::vector<std::int32_t> TextureToSlot;
        std::vector<std::int32_t> BufferToSlot;
        RGTransientPoolStats Stats{};
    };

    [[nodiscard]] ENGINE_API RGTransientAllocationPlan BuildTransientAllocationPlan(const RGDebugSnapshot& snapshot);
}
