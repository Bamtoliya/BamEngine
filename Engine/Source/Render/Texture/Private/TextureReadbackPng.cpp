#include "TextureReadbackPng.h"

#include "RHI.h"
#include "RHITexture.h"

#ifdef STB_IMAGE_WRITE_IMPLEMENTATION
#undef STB_IMAGE_WRITE_IMPLEMENTATION
#endif
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <system_error>
#include <vector>

namespace Engine
{
    namespace
    {
        float HalfToFloat(uint16 bits) noexcept
        {
            const uint32 sign = static_cast<uint32>(bits & 0x8000u) << 16;
            const uint32 exp = (bits >> 10) & 0x1Fu;
            const uint32 mant = bits & 0x03FFu;

            uint32 f32Bits = 0;
            if (exp == 0)
            {
                if (mant == 0)
                {
                    f32Bits = sign;
                }
                else
                {
                    // Subnormal half-precision value
                    uint32 m = mant;
                    int32 e = -14;
                    while ((m & 0x0400u) == 0)
                    {
                        m <<= 1;
                        --e;
                    }
                    m &= 0x03FFu;
                    f32Bits = sign | (static_cast<uint32>(e + 127) << 23) | (m << 13);
                }
            }
            else if (exp == 31)
            {
                f32Bits = sign | 0x7F800000u | (mant << 13);
            }
            else
            {
                f32Bits = sign | ((exp + 112u) << 23) | (mant << 13);
            }

            float value = 0.0f;
            std::memcpy(&value, &f32Bits, sizeof(value));
            return value;
        }

        uint8 FloatToUnorm8(float value) noexcept
        {
            if (!std::isfinite(value) || value <= 0.0f) return 0;
            if (value >= 1.0f) return 255;
            return static_cast<uint8>(std::lround(value * 255.0f));
        }
    }

    TexturePngCaptureResult SaveTextureToPng(RHI* rhi, RHITexture* texture,
        const std::filesystem::path& outputPath, bool forceOpaqueAlpha, bool allowFloatConversion)
    {
        TexturePngCaptureResult result;

        if (!rhi || !texture)
        {
            result.Status = ETexturePngCaptureStatus::NoImage;
            result.Error = "RHI or texture is null.";
            return result;
        }

        const uint32 width = texture->GetWidth();
        const uint32 height = texture->GetHeight();
        if (width == 0 || height == 0)
        {
            result.Status = ETexturePngCaptureStatus::NoImage;
            result.Error = "Texture dimensions are zero.";
            return result;
        }

        const size_t pixelCount = static_cast<size_t>(width) * height;
        std::vector<uint8> rgbaPixels(pixelCount * 4);
        const auto format = texture->GetFormat();

        if (format == ETextureFormat::R8G8B8A8_UNORM || format == ETextureFormat::R8G8B8A8_UNORM_SRGB)
        {
            if (rhi->ReadTexturePixels(texture, rgbaPixels.data(), static_cast<uint32>(rgbaPixels.size())) != EResult::Success)
            {
                result.Status = ETexturePngCaptureStatus::ReadbackFailed;
                result.Error = "RHI::ReadTexturePixels failed.";
                return result;
            }
        }
        else if (format == ETextureFormat::B8G8R8A8_UNORM || format == ETextureFormat::B8G8R8A8_UNORM_SRGB)
        {
            if (rhi->ReadTexturePixels(texture, rgbaPixels.data(), static_cast<uint32>(rgbaPixels.size())) != EResult::Success)
            {
                result.Status = ETexturePngCaptureStatus::ReadbackFailed;
                result.Error = "RHI::ReadTexturePixels failed.";
                return result;
            }
            for (size_t i = 0; i < rgbaPixels.size(); i += 4)
            {
                std::swap(rgbaPixels[i], rgbaPixels[i + 2]);
            }
        }
        else if (allowFloatConversion && format == ETextureFormat::R16G16B16A16_FLOAT)
        {
            std::vector<uint16> halfPixels(pixelCount * 4);
            if (rhi->ReadTexturePixels(texture, halfPixels.data(), static_cast<uint32>(halfPixels.size() * sizeof(uint16))) != EResult::Success)
            {
                result.Status = ETexturePngCaptureStatus::ReadbackFailed;
                result.Error = "RHI::ReadTexturePixels failed for R16G16B16A16_FLOAT.";
                return result;
            }
            for (size_t i = 0; i < halfPixels.size(); ++i)
            {
                rgbaPixels[i] = FloatToUnorm8(HalfToFloat(halfPixels[i]));
            }
        }
        else if (allowFloatConversion && format == ETextureFormat::R32G32B32A32_FLOAT)
        {
            std::vector<float> floatPixels(pixelCount * 4);
            if (rhi->ReadTexturePixels(texture, floatPixels.data(), static_cast<uint32>(floatPixels.size() * sizeof(float))) != EResult::Success)
            {
                result.Status = ETexturePngCaptureStatus::ReadbackFailed;
                result.Error = "RHI::ReadTexturePixels failed for R32G32B32A32_FLOAT.";
                return result;
            }
            for (size_t i = 0; i < floatPixels.size(); ++i)
            {
                rgbaPixels[i] = FloatToUnorm8(floatPixels[i]);
            }
        }
        else
        {
            result.Status = ETexturePngCaptureStatus::UnsupportedFormat;
            result.Error = "Texture format is not supported for PNG capture.";
            return result;
        }

        if (forceOpaqueAlpha)
        {
            for (size_t i = 3; i < rgbaPixels.size(); i += 4)
            {
                rgbaPixels[i] = 255;
            }
        }

        const std::filesystem::path parentDir = outputPath.parent_path();
        if (!parentDir.empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(parentDir, ec);
        }

        // stbi_write_png는 좁은 문자 경로만 받으므로 한글/유니코드 경로를 위해 wide 경로 스트림으로 씁니다.
        std::ofstream out(outputPath, std::ios::binary);
        const auto write = [](void* context, void* data, int size)
        {
            static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size);
        };
        const bool encoded = out && stbi_write_png_to_func(
            write, &out, static_cast<int>(width), static_cast<int>(height), 4,
            rgbaPixels.data(), static_cast<int>(width * 4)) != 0;
        out.close();

        if (!encoded || out.fail())
        {
            result.Status = ETexturePngCaptureStatus::SaveFailed;
            result.Error = "Failed to encode or write PNG output file.";
            return result;
        }

        result.Status = ETexturePngCaptureStatus::Success;
        result.Width = width;
        result.Height = height;
        return result;
    }
}
