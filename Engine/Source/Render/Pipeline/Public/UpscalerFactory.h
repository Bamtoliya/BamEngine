#pragma once

#include "FSRUpscaler.h"
#include "RHI.h"
#include "TemporalUpscaling.h"
#include <memory>

namespace Engine
{
    struct UpscalerSupportInfo
    {
        bool NativeTSRSupported = true;
        bool FSRSupported = false;
        bool DLSSSupported = false;
    };

    [[nodiscard]] inline UpscalerSupportInfo QueryUpscalerSupport(const RHI* rhi) noexcept
    {
        UpscalerSupportInfo info{};
        info.NativeTSRSupported = true;
        const bool hasCompute = rhi && rhi->GetCapabilities().SupportsCompute;
        const bool hasExternalSdk = hasCompute && rhi->GetCapabilities().SupportsExternalUpscaler;
        info.FSRSupported = FSRUpscaler::IsSdkCompiledIn() && hasExternalSdk;
#if defined(BAMENGINE_WITH_DLSS) && BAMENGINE_WITH_DLSS
        info.DLSSSupported = hasExternalSdk;
#else
        info.DLSSSupported = false;
#endif
        return info;
    }

    // Returns an external SDK upscaler instance when supported; nullptr indicates caller should use NativeTSR/Off.
    [[nodiscard]] inline std::unique_ptr<IUpscaler> CreateExternalUpscaler(
        EUpscalerBackend requested, const RHI* rhi)
    {
        const auto support = QueryUpscalerSupport(rhi);
        const auto resolved = ResolveUpscalerBackend(requested, support.FSRSupported, support.DLSSSupported);
        if (resolved == EUpscalerBackend::FSR)
            return std::make_unique<FSRUpscaler>();
        return nullptr;
    }
}
