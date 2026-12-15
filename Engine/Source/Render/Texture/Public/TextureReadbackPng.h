#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <filesystem>
#include <string>

namespace Engine
{
    class RHI;
    class RHITexture;

    enum class ETexturePngCaptureStatus : uint8
    {
        Success = 0,
        NoImage,
        UnsupportedFormat,
        ReadbackFailed,
        SaveFailed
    };

    struct TexturePngCaptureResult
    {
        ETexturePngCaptureStatus Status = ETexturePngCaptureStatus::NoImage;
        uint32 Width = 0;
        uint32 Height = 0;
        std::string Error;

        [[nodiscard]] bool Succeeded() const noexcept
        {
            return Status == ETexturePngCaptureStatus::Success;
        }
    };

    // GPU 텍스처를 리드백하여 PNG 파일로 저장합니다.
    // allowFloatConversion=false(기본값)이면 RGBA8/BGRA8만 허용하고, true이면 FP16/FP32 컬러를 [0,1] 클램프 변환합니다.
    ENGINE_API TexturePngCaptureResult SaveTextureToPng(RHI* rhi, RHITexture* texture,
        const std::filesystem::path& outputPath, bool forceOpaqueAlpha = true, bool allowFloatConversion = false);
}
