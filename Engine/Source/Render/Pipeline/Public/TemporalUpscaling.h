#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Engine
{
    class RHI;
    class RHITexture;

    enum class EUpscalerBackend : std::int32_t
    {
        Off = 0,
        NativeTSR = 1,
        FSR = 2,
        DLSS = 3
    };

    enum class EUpscalingQuality : std::int32_t
    {
        Native = 0,           // 100% (1.0x)
        Quality = 1,          // 67%  (1.5x)
        Balanced = 2,         // 59%  (1.7x)
        Performance = 3,      // 50%  (2.0x)
        UltraPerformance = 4, // 33%  (3.0x)
        Custom = 5
    };

    struct UpscalingResolution
    {
        std::uint32_t RenderWidth = 0;
        std::uint32_t RenderHeight = 0;
        std::uint32_t DisplayWidth = 0;
        std::uint32_t DisplayHeight = 0;
        float ScaleFactor = 1.0f;
    };

    [[nodiscard]] inline float GetUpscalingScaleFactor(EUpscalingQuality quality, float customScale = 1.0f) noexcept
    {
        switch (quality)
        {
        case EUpscalingQuality::Native:           return 1.0f;
        case EUpscalingQuality::Quality:          return 1.0f / 1.5f;
        case EUpscalingQuality::Balanced:         return 1.0f / 1.7f;
        case EUpscalingQuality::Performance:      return 0.5f;
        case EUpscalingQuality::UltraPerformance: return 1.0f / 3.0f;
        case EUpscalingQuality::Custom:           return std::clamp(customScale, 0.33f, 1.0f);
        default:                                  return 1.0f;
        }
    }

    [[nodiscard]] inline UpscalingResolution ComputeRenderResolution(
        std::uint32_t displayWidth,
        std::uint32_t displayHeight,
        EUpscalingQuality quality,
        float customScale = 1.0f) noexcept
    {
        UpscalingResolution out{};
        out.DisplayWidth = displayWidth;
        out.DisplayHeight = displayHeight;
        out.ScaleFactor = GetUpscalingScaleFactor(quality, customScale);

        if (displayWidth == 0 || displayHeight == 0)
            return out;

        if (quality == EUpscalingQuality::Native || out.ScaleFactor >= 0.999f)
        {
            out.RenderWidth = displayWidth;
            out.RenderHeight = displayHeight;
            out.ScaleFactor = 1.0f;
            return out;
        }

        const auto alignEven = [](std::uint32_t v, std::uint32_t maxVal) noexcept -> std::uint32_t
        {
            std::uint32_t clamped = std::clamp(v, 64u, std::max(64u, maxVal));
            if (clamped > 64u && (clamped & 1u) != 0u)
                --clamped;
            return std::min(clamped, maxVal);
        };

        const auto rawW = static_cast<std::uint32_t>(std::lround(static_cast<double>(displayWidth) * out.ScaleFactor));
        const auto rawH = static_cast<std::uint32_t>(std::lround(static_cast<double>(displayHeight) * out.ScaleFactor));
        out.RenderWidth = alignEven(rawW, displayWidth);
        out.RenderHeight = alignEven(rawH, displayHeight);
        return out;
    }

    // Dynamic Halton jitter phase count recommended for temporal upscaling: ceil(8 * (displayW / renderW)^2), clamped [8, 64].
    [[nodiscard]] inline std::uint32_t ComputeTemporalJitterPhaseCount(
        std::uint32_t renderWidth, std::uint32_t displayWidth) noexcept
    {
        if (renderWidth == 0 || displayWidth == 0 || renderWidth >= displayWidth)
            return 8u;
        const double ratio = static_cast<double>(displayWidth) / static_cast<double>(renderWidth);
        const auto phases = static_cast<std::uint32_t>(std::ceil(8.0 * ratio * ratio));
        return std::clamp(phases, 8u, 64u);
    }

    // Texture mipmap LOD bias compensation: log2(renderW / displayW) - 1.0 when upscaling, 0.0 at native.
    [[nodiscard]] inline float ComputeTemporalMipBias(
        std::uint32_t renderWidth, std::uint32_t displayWidth) noexcept
    {
        if (renderWidth == 0 || displayWidth == 0 || renderWidth >= displayWidth)
            return 0.0f;
        return static_cast<float>(std::log2(static_cast<double>(renderWidth) / static_cast<double>(displayWidth)) - 1.0);
    }

    [[nodiscard]] inline EUpscalerBackend ResolveUpscalerBackend(
        EUpscalerBackend requested, bool fsrSupported, bool dlssSupported) noexcept
    {
        switch (requested)
        {
        case EUpscalerBackend::Off:
            return EUpscalerBackend::Off;
        case EUpscalerBackend::DLSS:
            if (dlssSupported) return EUpscalerBackend::DLSS;
            if (fsrSupported)  return EUpscalerBackend::FSR;
            return EUpscalerBackend::NativeTSR;
        case EUpscalerBackend::FSR:
            return fsrSupported ? EUpscalerBackend::FSR : EUpscalerBackend::NativeTSR;
        case EUpscalerBackend::NativeTSR:
        default:
            return EUpscalerBackend::NativeTSR;
        }
    }

    struct UpscalerDispatchDesc
    {
        RHITexture* ColorInput = nullptr;
        RHITexture* DepthInput = nullptr;
        RHITexture* MotionVectors = nullptr;
        RHITexture* ReactiveMask = nullptr;
        RHITexture* OutputColor = nullptr;
        std::uint32_t RenderWidth = 0;
        std::uint32_t RenderHeight = 0;
        std::uint32_t DisplayWidth = 0;
        std::uint32_t DisplayHeight = 0;
        vec2 JitterOffsetPixels{ 0.0f, 0.0f };
        float DeltaTimeSeconds = 0.016f;
        float Sharpness = 0.5f;
        float CameraNear = 0.1f;
        float CameraFar = 1000.0f;
        float CameraFovY = 1.0472f;
        bool ResetHistory = false;
    };

    class ENGINE_API IUpscaler
    {
    public:
        virtual ~IUpscaler() = default;
        [[nodiscard]] virtual EUpscalerBackend GetBackend() const noexcept = 0;
        virtual bool Initialize(RHI& rhi, std::uint32_t maxDisplayWidth, std::uint32_t maxDisplayHeight) = 0;
        virtual bool Dispatch(RHI& rhi, const UpscalerDispatchDesc& desc) = 0;
        virtual void Reset() = 0;
        virtual void Shutdown() = 0;
    };
}
