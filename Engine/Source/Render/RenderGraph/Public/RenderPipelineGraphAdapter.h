#pragma once

#include "Engine_API.h"
#include "RenderGraph.h"
#include "RenderPipelineProfile.h"
#include <cstdint>
#include <string>
#include <unordered_map>

namespace Engine
{
    struct RGProfileBuildResult
    {
        bool Success = true;
        std::string ErrorMessage;
        RGTextureHandle OutputHandle{};
        std::unordered_map<std::string, RGTextureHandle> SlotHandles;

        explicit operator bool() const noexcept { return Success; }
    };

    [[nodiscard]] ENGINE_API RGProfileBuildResult BuildRenderGraphFromProfile(
        const RenderPipelineProfile& profile,
        std::uint32_t viewportWidth,
        std::uint32_t viewportHeight,
        RenderGraph& outGraph,
        const std::unordered_map<std::string, RenderGraph::ExecuteCallback>& passCallbacks = {});
}
