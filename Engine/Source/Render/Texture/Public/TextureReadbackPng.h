#pragma once

#include "Engine_API.h"
#include "RHITextureTypes.h"
#include "Types.h"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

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
        uint32 ThumbnailWidth = 0;
        uint32 ThumbnailHeight = 0;
        bool ThumbnailTruncated = false;
        std::string InlineBase64Png;
        std::string Error;

        [[nodiscard]] bool Succeeded() const noexcept
        {
            return Status == ETexturePngCaptureStatus::Success;
        }
    };

    struct TextureRoiSampleStats
    {
        uint32 TextureWidth = 0;
        uint32 TextureHeight = 0;
        ETextureFormat Format = ETextureFormat::UNKNOWN;
        std::array<double, 3> MinRgb{ 0.0, 0.0, 0.0 };
        std::array<double, 3> MaxRgb{ 0.0, 0.0, 0.0 };
        std::array<double, 3> MeanRgb{ 0.0, 0.0, 0.0 };
        double MinLuma = 0.0;
        double MaxLuma = 0.0;
        double MeanLuma = 0.0;
        double BlueRatio = 0.0;
        uint32 NanInfCount = 0;
    };

    ENGINE_API const char* GetTextureFormatName(ETextureFormat format) noexcept;

    // GPU 텍스처를 리드백하여 PNG 파일로 저장합니다.
    // allowFloatConversion=false(기본값)이면 RGBA8/BGRA8만 허용하고, true이면 부동소수점/깊이 포맷을 [0,1] 클램프 변환합니다.
    ENGINE_API TexturePngCaptureResult SaveTextureToPng(RHI* rhi, RHITexture* texture,
        const std::filesystem::path& outputPath, bool forceOpaqueAlpha = true, bool allowFloatConversion = false);

    // 단일 GPU 리드백으로 전체 해상도 PNG 저장과 리사이즈 인라인 base64 PNG 생성을 함께 수행합니다.
    ENGINE_API TexturePngCaptureResult CaptureTextureToPngAndThumbnail(RHI* rhi, RHITexture* texture,
        const std::filesystem::path& outputPath, bool includeInlineThumbnail, uint32 maxThumbnailWidth = 640,
        size_t maxBase64Bytes = 4u * 1024u * 1024u, bool forceOpaqueAlpha = true, bool allowFloatConversion = true);

    // 지정 ROI([roiX, roiX+roiW) x [roiY, roiY+roiH))의 선형 RGB/휘도/청색비 및 NaN/Inf 통계를 계산합니다.
    ENGINE_API bool SampleTextureRoiStats(RHI* rhi, RHITexture* texture, uint32 roiX, uint32 roiY,
        uint32 roiW, uint32 roiH, TextureRoiSampleStats& outStats, std::string& outError);
}
