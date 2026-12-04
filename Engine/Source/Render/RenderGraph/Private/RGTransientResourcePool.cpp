#include "RGTransientResourcePool.h"

#include <algorithm>

namespace Engine
{
    RGTransientAllocationPlan BuildTransientAllocationPlan(const RGDebugSnapshot& snapshot)
    {
        RGTransientAllocationPlan plan;
        plan.TextureToSlot.assign(snapshot.Textures.size(), -1);
        plan.BufferToSlot.assign(snapshot.Buffers.size(), -1);

        // 1. Textures: sort active transient textures by FirstUseExecutionIndex
        std::vector<std::size_t> activeTextures;
        activeTextures.reserve(snapshot.Textures.size());
        for (std::size_t i = 0; i < snapshot.Textures.size(); ++i)
        {
            const auto& tex = snapshot.Textures[i];
            if (!tex.Imported && tex.FirstUseExecutionIndex >= 0 && tex.LastUseExecutionIndex >= tex.FirstUseExecutionIndex)
                activeTextures.push_back(i);
        }

        std::stable_sort(activeTextures.begin(), activeTextures.end(),
            [&](std::size_t a, std::size_t b)
            {
                return snapshot.Textures[a].FirstUseExecutionIndex < snapshot.Textures[b].FirstUseExecutionIndex;
            });

        plan.Stats.LogicalTextureCount = static_cast<std::uint32_t>(activeTextures.size());
        for (std::size_t idx : activeTextures)
        {
            const auto& tex = snapshot.Textures[idx];
            std::int32_t assignedSlot = -1;
            for (std::size_t s = 0; s < plan.TextureSlots.size(); ++s)
            {
                auto& slot = plan.TextureSlots[s];
                if (slot.Desc == tex.TextureDesc && slot.LastUseExecutionIndex < tex.FirstUseExecutionIndex)
                {
                    assignedSlot = static_cast<std::int32_t>(s);
                    slot.LastUseExecutionIndex = tex.LastUseExecutionIndex;
                    ++plan.Stats.ReusedTextureCount;
                    break;
                }
            }

            if (assignedSlot < 0)
            {
                assignedSlot = static_cast<std::int32_t>(plan.TextureSlots.size());
                plan.TextureSlots.push_back(RGTransientTextureSlot{ tex.TextureDesc, tex.LastUseExecutionIndex });
            }
            plan.TextureToSlot[idx] = assignedSlot;
        }
        plan.Stats.PhysicalTextureSlotCount = static_cast<std::uint32_t>(plan.TextureSlots.size());

        // 2. Buffers: sort active transient buffers by FirstUseExecutionIndex
        std::vector<std::size_t> activeBuffers;
        activeBuffers.reserve(snapshot.Buffers.size());
        for (std::size_t i = 0; i < snapshot.Buffers.size(); ++i)
        {
            const auto& buf = snapshot.Buffers[i];
            if (!buf.Imported && buf.FirstUseExecutionIndex >= 0 && buf.LastUseExecutionIndex >= buf.FirstUseExecutionIndex)
                activeBuffers.push_back(i);
        }

        std::stable_sort(activeBuffers.begin(), activeBuffers.end(),
            [&](std::size_t a, std::size_t b)
            {
                return snapshot.Buffers[a].FirstUseExecutionIndex < snapshot.Buffers[b].FirstUseExecutionIndex;
            });

        plan.Stats.LogicalBufferCount = static_cast<std::uint32_t>(activeBuffers.size());
        for (std::size_t idx : activeBuffers)
        {
            const auto& buf = snapshot.Buffers[idx];
            std::int32_t assignedSlot = -1;
            for (std::size_t s = 0; s < plan.BufferSlots.size(); ++s)
            {
                auto& slot = plan.BufferSlots[s];
                if (slot.Desc == buf.BufferDesc && slot.LastUseExecutionIndex < buf.FirstUseExecutionIndex)
                {
                    assignedSlot = static_cast<std::int32_t>(s);
                    slot.LastUseExecutionIndex = buf.LastUseExecutionIndex;
                    ++plan.Stats.ReusedBufferCount;
                    break;
                }
            }

            if (assignedSlot < 0)
            {
                assignedSlot = static_cast<std::int32_t>(plan.BufferSlots.size());
                plan.BufferSlots.push_back(RGTransientBufferSlot{ buf.BufferDesc, buf.LastUseExecutionIndex });
            }
            plan.BufferToSlot[idx] = assignedSlot;
        }
        plan.Stats.PhysicalBufferSlotCount = static_cast<std::uint32_t>(plan.BufferSlots.size());

        return plan;
    }
}
