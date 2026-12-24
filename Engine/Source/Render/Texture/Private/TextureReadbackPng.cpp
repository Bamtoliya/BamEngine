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
#include <limits>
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

        float UnpackUFloat(uint32 bits, uint32 mantBits, uint32 expBits) noexcept
        {
            const uint32 mantMask = (1u << mantBits) - 1u;
            const uint32 expMask = (1u << expBits) - 1u;
            const uint32 mant = bits & mantMask;
            const uint32 exp = (bits >> mantBits) & expMask;
            const int32 bias = static_cast<int32>((1u << (expBits - 1u)) - 1u);

            if (exp == 0)
            {
                if (mant == 0) return 0.0f;
                return std::ldexp(static_cast<float>(mant) / static_cast<float>(1u << mantBits), 1 - bias);
            }
            if (exp == expMask)
            {
                return mant == 0 ? std::numeric_limits<float>::infinity() : std::numeric_limits<float>::quiet_NaN();
            }
            const float normMant = 1.0f + static_cast<float>(mant) / static_cast<float>(1u << mantBits);
            return std::ldexp(normMant, static_cast<int32>(exp) - bias);
        }

        void UnpackR11G11B10Float(uint32 packed, float& outR, float& outG, float& outB) noexcept
        {
            outR = UnpackUFloat(packed & 0x7FFu, 6u, 5u);
            outG = UnpackUFloat((packed >> 11u) & 0x7FFu, 6u, 5u);
            outB = UnpackUFloat((packed >> 22u) & 0x3FFu, 5u, 5u);
        }

        uint8 FloatToUnorm8(float value) noexcept
        {
            if (!std::isfinite(value) || value <= 0.0f) return 0;
            if (value >= 1.0f) return 255;
            return static_cast<uint8>(std::lround(value * 255.0f));
        }

        std::string EncodeBase64(const uint8* data, size_t len)
        {
            static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string out;
            out.reserve(((len + 2u) / 3u) * 4u);
            size_t i = 0;
            while (i + 3u <= len)
            {
                const uint32 triple = (static_cast<uint32>(data[i]) << 16u) |
                    (static_cast<uint32>(data[i + 1u]) << 8u) |
                    static_cast<uint32>(data[i + 2u]);
                out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
                out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
                out.push_back(kTable[(triple >> 6u) & 0x3Fu]);
                out.push_back(kTable[triple & 0x3Fu]);
                i += 3u;
            }
            const size_t rem = len - i;
            if (rem == 1u)
            {
                const uint32 triple = static_cast<uint32>(data[i]) << 16u;
                out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
                out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
                out.push_back('=');
                out.push_back('=');
            }
            else if (rem == 2u)
            {
                const uint32 triple = (static_cast<uint32>(data[i]) << 16u) | (static_cast<uint32>(data[i + 1u]) << 8u);
                out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
                out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
                out.push_back(kTable[(triple >> 6u) & 0x3Fu]);
                out.push_back('=');
            }
            return out;
        }

        void DownsampleRgbaBox(const uint8* src, uint32 srcW, uint32 srcH, uint32 dstW, uint32 dstH, std::vector<uint8>& outDst)
        {
            outDst.resize(static_cast<size_t>(dstW) * dstH * 4u);
            for (uint32 dy = 0; dy < dstH; ++dy)
            {
                const uint32 y0 = static_cast<uint32>((static_cast<uint64>(dy) * srcH) / dstH);
                const uint32 y1 = std::max(y0 + 1u, static_cast<uint32>(((static_cast<uint64>(dy) + 1u) * srcH) / dstH));
                for (uint32 dx = 0; dx < dstW; ++dx)
                {
                    const uint32 x0 = static_cast<uint32>((static_cast<uint64>(dx) * srcW) / dstW);
                    const uint32 x1 = std::max(x0 + 1u, static_cast<uint32>(((static_cast<uint64>(dx) + 1u) * srcW) / dstW));
                    uint64 sumR = 0, sumG = 0, sumB = 0, sumA = 0, count = 0;
                    for (uint32 sy = y0; sy < y1 && sy < srcH; ++sy)
                    {
                        for (uint32 sx = x0; sx < x1 && sx < srcW; ++sx)
                        {
                            const size_t idx = (static_cast<size_t>(sy) * srcW + sx) * 4u;
                            sumR += src[idx + 0u];
                            sumG += src[idx + 1u];
                            sumB += src[idx + 2u];
                            sumA += src[idx + 3u];
                            ++count;
                        }
                    }
                    const size_t dstIdx = (static_cast<size_t>(dy) * dstW + dx) * 4u;
                    if (count > 0)
                    {
                        outDst[dstIdx + 0u] = static_cast<uint8>((sumR + count / 2u) / count);
                        outDst[dstIdx + 1u] = static_cast<uint8>((sumG + count / 2u) / count);
                        outDst[dstIdx + 2u] = static_cast<uint8>((sumB + count / 2u) / count);
                        outDst[dstIdx + 3u] = static_cast<uint8>((sumA + count / 2u) / count);
                    }
                }
            }
        }

        bool EncodePngToMemory(const uint8* rgba, uint32 width, uint32 height, std::vector<uint8>& outBytes)
        {
            outBytes.clear();
            const auto writeToVec = [](void* context, void* data, int size)
            {
                if (size <= 0) return;
                auto* vec = static_cast<std::vector<uint8>*>(context);
                const auto* bytes = static_cast<const uint8*>(data);
                vec->insert(vec->end(), bytes, bytes + size);
            };
            return stbi_write_png_to_func(writeToVec, &outBytes, static_cast<int>(width),
                static_cast<int>(height), 4, rgba, static_cast<int>(width * 4u)) != 0;
        }

        ETexturePngCaptureStatus ReadbackAsRgba8(RHI* rhi, RHITexture* texture, bool forceOpaqueAlpha,
            bool allowFloatConversion, std::vector<uint8>& outRgbaPixels, std::string& outError)
        {
            const uint32 width = texture->GetWidth();
            const uint32 height = texture->GetHeight();
            const size_t pixelCount = static_cast<size_t>(width) * height;
            outRgbaPixels.resize(pixelCount * 4u);
            const auto format = texture->GetFormat();

            if (format == ETextureFormat::R8G8B8A8_UNORM || format == ETextureFormat::R8G8B8A8_UNORM_SRGB)
            {
                if (rhi->ReadTexturePixels(texture, outRgbaPixels.data(), static_cast<uint32>(outRgbaPixels.size())) != EResult::Success)
                {
                    outError = "RHI::ReadTexturePixels failed.";
                    return ETexturePngCaptureStatus::ReadbackFailed;
                }
            }
            else if (format == ETextureFormat::B8G8R8A8_UNORM || format == ETextureFormat::B8G8R8A8_UNORM_SRGB)
            {
                if (rhi->ReadTexturePixels(texture, outRgbaPixels.data(), static_cast<uint32>(outRgbaPixels.size())) != EResult::Success)
                {
                    outError = "RHI::ReadTexturePixels failed.";
                    return ETexturePngCaptureStatus::ReadbackFailed;
                }
                for (size_t i = 0; i < outRgbaPixels.size(); i += 4u)
                    std::swap(outRgbaPixels[i], outRgbaPixels[i + 2u]);
            }
            else if (allowFloatConversion && format == ETextureFormat::R16G16B16A16_FLOAT)
            {
                std::vector<uint16> halfPixels(pixelCount * 4u);
                if (rhi->ReadTexturePixels(texture, halfPixels.data(), static_cast<uint32>(halfPixels.size() * sizeof(uint16))) != EResult::Success)
                {
                    outError = "RHI::ReadTexturePixels failed for R16G16B16A16_FLOAT.";
                    return ETexturePngCaptureStatus::ReadbackFailed;
                }
                for (size_t i = 0; i < halfPixels.size(); ++i)
                    outRgbaPixels[i] = FloatToUnorm8(HalfToFloat(halfPixels[i]));
            }
            else if (allowFloatConversion && format == ETextureFormat::R32G32B32A32_FLOAT)
            {
                std::vector<float> floatPixels(pixelCount * 4u);
                if (rhi->ReadTexturePixels(texture, floatPixels.data(), static_cast<uint32>(floatPixels.size() * sizeof(float))) != EResult::Success)
                {
                    outError = "RHI::ReadTexturePixels failed for R32G32B32A32_FLOAT.";
                    return ETexturePngCaptureStatus::ReadbackFailed;
                }
                for (size_t i = 0; i < floatPixels.size(); ++i)
                    outRgbaPixels[i] = FloatToUnorm8(floatPixels[i]);
            }
            else if (allowFloatConversion && format == ETextureFormat::R11G11B10_UFLOAT)
            {
                std::vector<uint32> packedPixels(pixelCount);
                if (rhi->ReadTexturePixels(texture, packedPixels.data(), static_cast<uint32>(packedPixels.size() * sizeof(uint32))) != EResult::Success)
                {
                    outError = "RHI::ReadTexturePixels failed for R11G11B10_UFLOAT.";
                    return ETexturePngCaptureStatus::ReadbackFailed;
                }
                for (size_t i = 0; i < pixelCount; ++i)
                {
                    float r = 0.0f, g = 0.0f, b = 0.0f;
                    UnpackR11G11B10Float(packedPixels[i], r, g, b);
                    outRgbaPixels[i * 4u + 0u] = FloatToUnorm8(r);
                    outRgbaPixels[i * 4u + 1u] = FloatToUnorm8(g);
                    outRgbaPixels[i * 4u + 2u] = FloatToUnorm8(b);
                    outRgbaPixels[i * 4u + 3u] = 255u;
                }
            }
            else if (allowFloatConversion && (format == ETextureFormat::R32_FLOAT || format == ETextureFormat::D32_FLOAT))
            {
                std::vector<float> scalarPixels(pixelCount);
                if (rhi->ReadTexturePixels(texture, scalarPixels.data(), static_cast<uint32>(scalarPixels.size() * sizeof(float))) != EResult::Success)
                {
                    outError = "RHI::ReadTexturePixels failed for R32_FLOAT/D32_FLOAT.";
                    return ETexturePngCaptureStatus::ReadbackFailed;
                }
                for (size_t i = 0; i < pixelCount; ++i)
                {
                    const uint8 gray = FloatToUnorm8(scalarPixels[i]);
                    outRgbaPixels[i * 4u + 0u] = gray;
                    outRgbaPixels[i * 4u + 1u] = gray;
                    outRgbaPixels[i * 4u + 2u] = gray;
                    outRgbaPixels[i * 4u + 3u] = 255u;
                }
            }
            else
            {
                outError = "Texture format is not supported for PNG capture.";
                return ETexturePngCaptureStatus::UnsupportedFormat;
            }

            if (forceOpaqueAlpha)
            {
                for (size_t i = 3u; i < outRgbaPixels.size(); i += 4u)
                    outRgbaPixels[i] = 255u;
            }
            return ETexturePngCaptureStatus::Success;
        }
    }

    const char* GetTextureFormatName(ETextureFormat format) noexcept
    {
        switch (format)
        {
        case ETextureFormat::R8G8B8A8_UNORM:      return "R8G8B8A8_UNORM";
        case ETextureFormat::R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
        case ETextureFormat::B8G8R8A8_UNORM:      return "B8G8R8A8_UNORM";
        case ETextureFormat::B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
        case ETextureFormat::R16G16B16A16_FLOAT:  return "R16G16B16A16_FLOAT";
        case ETextureFormat::R32G32B32A32_FLOAT:  return "R32G32B32A32_FLOAT";
        case ETextureFormat::R11G11B10_UFLOAT:    return "R11G11B10_UFLOAT";
        case ETextureFormat::R32_FLOAT:           return "R32_FLOAT";
        case ETextureFormat::D32_FLOAT:           return "D32_FLOAT";
        case ETextureFormat::R10G10B10A2_UNORM:   return "R10G10B10A2_UNORM";
        default:                                  return "OTHER";
        }
    }

    TexturePngCaptureResult SaveTextureToPng(RHI* rhi, RHITexture* texture,
        const std::filesystem::path& outputPath, bool forceOpaqueAlpha, bool allowFloatConversion)
    {
        return CaptureTextureToPngAndThumbnail(rhi, texture, outputPath, false, 0, 0, forceOpaqueAlpha, allowFloatConversion);
    }

    TexturePngCaptureResult CaptureTextureToPngAndThumbnail(RHI* rhi, RHITexture* texture,
        const std::filesystem::path& outputPath, bool includeInlineThumbnail, uint32 maxThumbnailWidth,
        size_t maxBase64Bytes, bool forceOpaqueAlpha, bool allowFloatConversion)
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

        std::vector<uint8> rgbaPixels;
        const auto readStatus = ReadbackAsRgba8(rhi, texture, forceOpaqueAlpha, allowFloatConversion, rgbaPixels, result.Error);
        if (readStatus != ETexturePngCaptureStatus::Success)
        {
            result.Status = readStatus;
            return result;
        }

        const std::filesystem::path parentDir = outputPath.parent_path();
        if (!parentDir.empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(parentDir, ec);
        }

        std::ofstream out(outputPath, std::ios::binary);
        const auto write = [](void* context, void* data, int size)
        {
            static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size);
        };
        const bool encoded = out && stbi_write_png_to_func(
            write, &out, static_cast<int>(width), static_cast<int>(height), 4,
            rgbaPixels.data(), static_cast<int>(width * 4u)) != 0;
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

        if (includeInlineThumbnail)
        {
            uint32 targetW = std::clamp<uint32>(maxThumbnailWidth == 0 ? 640u : maxThumbnailWidth, 64u, 960u);
            targetW = std::min(targetW, width);
            uint32 targetH = std::max(1u, static_cast<uint32>(std::lround(static_cast<double>(height) * targetW / width)));

            for (int attempt = 0; attempt < 3; ++attempt)
            {
                std::vector<uint8> thumbRgba;
                const uint8* srcPtr = rgbaPixels.data();
                if (targetW != width || targetH != height)
                {
                    DownsampleRgbaBox(rgbaPixels.data(), width, height, targetW, targetH, thumbRgba);
                    srcPtr = thumbRgba.data();
                }

                std::vector<uint8> pngBytes;
                if (!EncodePngToMemory(srcPtr, targetW, targetH, pngBytes))
                {
                    result.ThumbnailTruncated = true;
                    break;
                }

                std::string b64 = EncodeBase64(pngBytes.data(), pngBytes.size());
                if (maxBase64Bytes == 0 || b64.size() <= maxBase64Bytes)
                {
                    result.ThumbnailWidth = targetW;
                    result.ThumbnailHeight = targetH;
                    result.InlineBase64Png = std::move(b64);
                    break;
                }

                result.ThumbnailTruncated = true;
                if (targetW <= 128u)
                    break;
                targetW = std::max(64u, targetW / 2u);
                targetH = std::max(1u, static_cast<uint32>(std::lround(static_cast<double>(height) * targetW / width)));
            }
        }

        return result;
    }

    bool SampleTextureRoiStats(RHI* rhi, RHITexture* texture, uint32 roiX, uint32 roiY,
        uint32 roiW, uint32 roiH, TextureRoiSampleStats& outStats, std::string& outError)
    {
        outStats = {};
        if (!rhi || !texture)
        {
            outError = "RHI or texture is null.";
            return false;
        }

        const uint32 width = texture->GetWidth();
        const uint32 height = texture->GetHeight();
        if (width == 0 || height == 0)
        {
            outError = "Texture dimensions are zero.";
            return false;
        }
        if (roiW == 0 || roiH == 0 || roiX >= width || roiY >= height || roiW > width - roiX || roiH > height - roiY)
        {
            outError = "ROI rectangle exceeds texture bounds.";
            return false;
        }

        const auto format = texture->GetFormat();
        outStats.TextureWidth = width;
        outStats.TextureHeight = height;
        outStats.Format = format;

        const size_t pixelCount = static_cast<size_t>(width) * height;
        std::vector<uint8> rawBytes;
        size_t bytesPerPixel = 0;

        switch (format)
        {
        case ETextureFormat::R8G8B8A8_UNORM:
        case ETextureFormat::R8G8B8A8_UNORM_SRGB:
        case ETextureFormat::B8G8R8A8_UNORM:
        case ETextureFormat::B8G8R8A8_UNORM_SRGB:
        case ETextureFormat::R11G11B10_UFLOAT:
        case ETextureFormat::R32_FLOAT:
        case ETextureFormat::D32_FLOAT:
            bytesPerPixel = 4u;
            break;
        case ETextureFormat::R16G16B16A16_FLOAT:
            bytesPerPixel = 8u;
            break;
        case ETextureFormat::R32G32B32A32_FLOAT:
            bytesPerPixel = 16u;
            break;
        default:
            outError = std::string("Unsupported texture format for ROI readback: ") + GetTextureFormatName(format);
            return false;
        }

        rawBytes.resize(pixelCount * bytesPerPixel);
        if (rhi->ReadTexturePixels(texture, rawBytes.data(), static_cast<uint32>(rawBytes.size())) != EResult::Success)
        {
            outError = "RHI::ReadTexturePixels failed during ROI readback.";
            return false;
        }

        double minR = std::numeric_limits<double>::infinity();
        double minG = std::numeric_limits<double>::infinity();
        double minB = std::numeric_limits<double>::infinity();
        double maxR = -std::numeric_limits<double>::infinity();
        double maxG = -std::numeric_limits<double>::infinity();
        double maxB = -std::numeric_limits<double>::infinity();
        double minLuma = std::numeric_limits<double>::infinity();
        double maxLuma = -std::numeric_limits<double>::infinity();
        double sumR = 0.0, sumG = 0.0, sumB = 0.0, sumLuma = 0.0;
        uint64 finitePixels = 0;

        for (uint32 y = roiY; y < roiY + roiH; ++y)
        {
            for (uint32 x = roiX; x < roiX + roiW; ++x)
            {
                const size_t idx = static_cast<size_t>(y) * width + x;
                const uint8* px = rawBytes.data() + idx * bytesPerPixel;
                float r = 0.0f, g = 0.0f, b = 0.0f;

                if (format == ETextureFormat::R8G8B8A8_UNORM || format == ETextureFormat::R8G8B8A8_UNORM_SRGB)
                {
                    r = static_cast<float>(px[0]) / 255.0f;
                    g = static_cast<float>(px[1]) / 255.0f;
                    b = static_cast<float>(px[2]) / 255.0f;
                }
                else if (format == ETextureFormat::B8G8R8A8_UNORM || format == ETextureFormat::B8G8R8A8_UNORM_SRGB)
                {
                    r = static_cast<float>(px[2]) / 255.0f;
                    g = static_cast<float>(px[1]) / 255.0f;
                    b = static_cast<float>(px[0]) / 255.0f;
                }
                else if (format == ETextureFormat::R16G16B16A16_FLOAT)
                {
                    uint16 h[4]{};
                    std::memcpy(h, px, sizeof(h));
                    r = HalfToFloat(h[0]);
                    g = HalfToFloat(h[1]);
                    b = HalfToFloat(h[2]);
                }
                else if (format == ETextureFormat::R32G32B32A32_FLOAT)
                {
                    float f[4]{};
                    std::memcpy(f, px, sizeof(f));
                    r = f[0];
                    g = f[1];
                    b = f[2];
                }
                else if (format == ETextureFormat::R11G11B10_UFLOAT)
                {
                    uint32 packed = 0;
                    std::memcpy(&packed, px, sizeof(packed));
                    UnpackR11G11B10Float(packed, r, g, b);
                }
                else
                {
                    float v = 0.0f;
                    std::memcpy(&v, px, sizeof(v));
                    r = v;
                    g = v;
                    b = v;
                }

                if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b))
                {
                    ++outStats.NanInfCount;
                    continue;
                }

                const double dr = static_cast<double>(r);
                const double dg = static_cast<double>(g);
                const double db = static_cast<double>(b);
                const double luma = 0.2126 * dr + 0.7152 * dg + 0.0722 * db;

                minR = std::min(minR, dr);
                minG = std::min(minG, dg);
                minB = std::min(minB, db);
                maxR = std::max(maxR, dr);
                maxG = std::max(maxG, dg);
                maxB = std::max(maxB, db);
                minLuma = std::min(minLuma, luma);
                maxLuma = std::max(maxLuma, luma);
                sumR += dr;
                sumG += dg;
                sumB += db;
                sumLuma += luma;
                ++finitePixels;
            }
        }

        if (finitePixels > 0)
        {
            const double inv = 1.0 / static_cast<double>(finitePixels);
            outStats.MinRgb = { minR, minG, minB };
            outStats.MaxRgb = { maxR, maxG, maxB };
            outStats.MeanRgb = { sumR * inv, sumG * inv, sumB * inv };
            outStats.MinLuma = minLuma;
            outStats.MaxLuma = maxLuma;
            outStats.MeanLuma = sumLuma * inv;
            const double rgbSum = std::max(0.0, outStats.MeanRgb[0]) + std::max(0.0, outStats.MeanRgb[1]) + std::max(0.0, outStats.MeanRgb[2]);
            outStats.BlueRatio = rgbSum > 1.0e-9 ? (std::max(0.0, outStats.MeanRgb[2]) / rgbSum) : 0.0;
        }
        return true;
    }
}
