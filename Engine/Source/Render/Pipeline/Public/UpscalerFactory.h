#pragma once

#include "RHI.h"
#include "TemporalUpscaling.h"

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
#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        info.FSRSupported = hasCompute;
#else
        (void)hasCompute;
        info.FSRSupported = false;
#endif
#if defined(BAMENGINE_WITH_DLSS) && BAMENGINE_WITH_DLSS
        info.DLSSSupported = rhi && rhi->GetCapabilities().SupportsCompute;
#else
        info.DLSSSupported = false;
#endif
        return info;
    }
}
