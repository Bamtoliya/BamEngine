#pragma once

#include "Engine_API.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Engine
{
    struct RenderPipelinePassProfile
    {
        std::string Id;
        std::string Type;
        std::map<std::string, std::string, std::less<>> Inputs;
        std::optional<std::uint32_t> Resolution;

        bool operator==(const RenderPipelinePassProfile&) const = default;
    };

    struct RenderPipelineProfile
    {
        static constexpr std::uint32_t CurrentVersion = 1;

        std::uint32_t Version = CurrentVersion;
        std::uint32_t InternalWidth = 0;
        std::uint32_t InternalHeight = 0;
        bool IntegerUpscale = false;
        bool PointUpscale = false;
        std::vector<RenderPipelinePassProfile> Passes;
        std::string Output;

        [[nodiscard]] bool HasInternalResolution() const noexcept { return InternalWidth > 0 && InternalHeight > 0; }

        [[nodiscard]] auto ResolveSceneSize(std::uint32_t width, std::uint32_t height) const noexcept
        {
            if (HasInternalResolution())
                return std::pair{ InternalWidth, InternalHeight };
            return std::pair{ width, height };
        }

        bool operator==(const RenderPipelineProfile&) const = default;
    };

    struct RenderPipelineProfileResult
    {
        std::filesystem::path Path;
        std::string Field;
        std::string Message;

        explicit operator bool() const noexcept { return Message.empty(); }
    };

    [[nodiscard]] ENGINE_API RenderPipelineProfileResult ValidateRenderPipelineProfile(const RenderPipelineProfile& profile);
    [[nodiscard]] ENGINE_API RenderPipelineProfileResult LoadRenderPipelineProfile(
        const std::filesystem::path& path, RenderPipelineProfile& profile);
    [[nodiscard]] ENGINE_API RenderPipelineProfileResult SaveRenderPipelineProfile(
        const std::filesystem::path& path, const RenderPipelineProfile& profile);
}
