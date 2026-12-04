#include "DynamicResolution.h"
#include "FSRUpscaler.h"
#include "TemporalAA.h"
#include "TemporalUpscaling.h"
#include "UpscalerFactory.h"

#include <cmath>
#include <iostream>
#include <string_view>

namespace
{
    bool Expect(bool condition, std::string_view description)
    {
        if (!condition)
            std::cerr << "[FAIL] " << description << '\n';
        return condition;
    }

    bool TestResolutions()
    {
        using namespace Engine;

        const auto native = ComputeRenderResolution(1920, 1080, EUpscalingQuality::Native);
        if (!Expect(native.RenderWidth == 1920 && native.RenderHeight == 1080, "Native should keep 1920x1080"))
            return false;

        const auto quality = ComputeRenderResolution(1920, 1080, EUpscalingQuality::Quality);
        if (!Expect(quality.RenderWidth == 1280 && quality.RenderHeight == 720, "Quality 1080p should be 1280x720"))
            return false;

        const auto perf = ComputeRenderResolution(1920, 1080, EUpscalingQuality::Performance);
        if (!Expect(perf.RenderWidth == 960 && perf.RenderHeight == 540, "Performance 1080p should be 960x540"))
            return false;

        const auto evenCheck = ComputeRenderResolution(1920, 1080, EUpscalingQuality::Balanced);
        if (!Expect((evenCheck.RenderWidth % 2) == 0 && (evenCheck.RenderHeight % 2) == 0,
            "Balanced render resolution should be even-aligned"))
            return false;

        return true;
    }

    bool TestJitterPhasesAndMipBias()
    {
        using namespace Engine;

        if (!Expect(ComputeTemporalJitterPhaseCount(1920, 1920) == 8u, "Native jitter phase count should be 8"))
            return false;
        if (!Expect(ComputeTemporalJitterPhaseCount(1280, 1920) == 18u, "Quality (1.5x) jitter phase count should be 18"))
            return false;
        if (!Expect(ComputeTemporalJitterPhaseCount(960, 1920) == 32u, "Performance (2.0x) jitter phase count should be 32"))
            return false;
        if (!Expect(ComputeTemporalJitterPhaseCount(640, 1920) == 64u, "UltraPerformance (3.0x) jitter phase count should clamp to 64"))
            return false;

        if (!Expect(ComputeTemporalMipBias(1920, 1920) == 0.0f, "Native mip bias should be 0.0"))
            return false;
        const float perfBias = ComputeTemporalMipBias(960, 1920);
        if (!Expect(std::abs(perfBias - (-2.0f)) < 1e-4f, "Performance (0.5x) mip bias should be -2.0"))
            return false;

        const vec2 j0 = TemporalJitterPixels(0, 32);
        const vec2 j32 = TemporalJitterPixels(32, 32);
        if (!Expect(std::abs(j0.x - j32.x) < 1e-6f && std::abs(j0.y - j32.y) < 1e-6f,
            "Dynamic jitter sequence should wrap cleanly at phaseCount"))
            return false;

        return true;
    }

    bool TestFallbackPolicy()
    {
        using namespace Engine;

        if (!Expect(ResolveUpscalerBackend(EUpscalerBackend::Off, true, true) == EUpscalerBackend::Off,
            "Off should remain Off"))
            return false;
        if (!Expect(ResolveUpscalerBackend(EUpscalerBackend::DLSS, true, false) == EUpscalerBackend::FSR,
            "DLSS unavailable should fall back to FSR when supported"))
            return false;
        if (!Expect(ResolveUpscalerBackend(EUpscalerBackend::DLSS, false, false) == EUpscalerBackend::NativeTSR,
            "DLSS/FSR both unavailable should fall back to NativeTSR"))
            return false;
        if (!Expect(ResolveUpscalerBackend(EUpscalerBackend::FSR, false, true) == EUpscalerBackend::NativeTSR,
            "FSR unavailable should fall back to NativeTSR"))
            return false;

        return true;
    }
    bool TestDynamicResolutionController()
    {
        using namespace Engine;
        DynamicResolutionConfig cfg{};
        cfg.TargetFrameTimeMs = 16.67f;
        cfg.CooldownFrames = 3u;
        cfg.EmaAlpha = 1.0f; // deterministic immediate step for unit test
        DynamicResolutionController ctrl(cfg);

        // Over budget -> should step down after cooldown
        bool changed = false;
        for (int i = 0; i < 3; ++i)
            changed = ctrl.Update(20.0f);
        if (!Expect(changed && ctrl.GetCurrentScale() < 1.0f, "Dynamic resolution should scale down when over GPU budget"))
            return false;

        // Well under budget -> should step back up after cooldown
        const float lowered = ctrl.GetCurrentScale();
        changed = false;
        for (int i = 0; i < 3; ++i)
            changed = ctrl.Update(8.0f);
        if (!Expect(changed && ctrl.GetCurrentScale() > lowered, "Dynamic resolution should scale up when under GPU budget"))
            return false;

        return true;
    }

    bool TestFSRUpscalerAdapter()
    {
        using namespace Engine;
        FSRUpscaler fsr;
        if (!Expect(fsr.GetBackend() == EUpscalerBackend::FSR, "FSRUpscaler backend should be FSR"))
            return false;

        const auto support = QueryUpscalerSupport(nullptr);
        if (!Expect(support.NativeTSRSupported && !support.FSRSupported,
            "Without RHI device, NativeTSR should be supported and FSR should be false"))
            return false;

        const auto created = CreateExternalUpscaler(EUpscalerBackend::FSR, nullptr);
        return Expect(created == nullptr, "CreateExternalUpscaler without RHI should safely return nullptr for NativeTSR fallback");
    }
}

int main()
{
    if (!TestResolutions()) return 1;
    if (!TestJitterPhasesAndMipBias()) return 1;
    if (!TestFallbackPolicy()) return 1;
    if (!TestDynamicResolutionController()) return 1;
    if (!TestFSRUpscalerAdapter()) return 1;
    std::cout << "TemporalUpscalingCheck passed.\n";
    return 0;
}
