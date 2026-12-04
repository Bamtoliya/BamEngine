#include "FSRUpscaler.h"

#include "RHI.h"
#include "RHITexture.h"

#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
#include <d3d12.h>
#include <ffx_fsr2.h>
#include <dx12/ffx_fsr2_dx12.h>
#include <vector>
#endif

namespace Engine
{
    struct FSRUpscaler::Impl
    {
#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        FfxFsr2Context Context{};
        std::vector<std::uint8_t> ScratchBuffer;
#else
        std::uint8_t Placeholder = 0;
#endif
    };

    FSRUpscaler::FSRUpscaler()
        : m_Impl(std::make_unique<Impl>())
    {
    }

    FSRUpscaler::~FSRUpscaler()
    {
        Shutdown();
    }

    bool FSRUpscaler::IsSdkCompiledIn() noexcept
    {
#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        return true;
#else
        return false;
#endif
    }

    bool FSRUpscaler::Initialize(RHI& rhi, std::uint32_t maxDisplayWidth, std::uint32_t maxDisplayHeight)
    {
        Shutdown();
        if (maxDisplayWidth == 0 || maxDisplayHeight == 0 || !rhi.GetCapabilities().SupportsCompute)
            return false;

#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        auto* device = static_cast<ID3D12Device*>(rhi.GetNativeDevice());
        if (!device)
            return false;

        const std::size_t scratchSize = ffxFsr2GetScratchMemorySizeDX12();
        m_Impl->ScratchBuffer.resize(scratchSize);

        FfxFsr2ContextDescription desc{};
        desc.flags = FFX_FSR2_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR2_ENABLE_AUTO_EXPOSURE;
        desc.maxRenderSize = { maxDisplayWidth, maxDisplayHeight };
        desc.displaySize = { maxDisplayWidth, maxDisplayHeight };
        desc.device = ffxGetDeviceDX12(device);
        if (ffxFsr2GetInterfaceDX12(&desc.callbacks, device, m_Impl->ScratchBuffer.data(), scratchSize) != FFX_OK)
        {
            m_Impl->ScratchBuffer.clear();
            return false;
        }
        if (ffxFsr2ContextCreate(&m_Impl->Context, &desc) != FFX_OK)
        {
            m_Impl->ScratchBuffer.clear();
            return false;
        }
        m_Initialized = true;
        m_PendingReset = true;
        return true;
#else
        (void)rhi;
        return false;
#endif
    }

    bool FSRUpscaler::Dispatch(RHI& rhi, const UpscalerDispatchDesc& desc)
    {
        if (!m_Initialized || !desc.ColorInput || !desc.DepthInput || !desc.MotionVectors || !desc.OutputColor)
            return false;

#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        auto* cmdList = static_cast<ID3D12GraphicsCommandList*>(rhi.GetNativeCommandList());
        if (!cmdList)
            return false;

        FfxFsr2DispatchDescription dispatch{};
        dispatch.commandList = ffxGetCommandListDX12(cmdList);
        dispatch.color = ffxGetResourceDX12(&m_Impl->Context,
            static_cast<ID3D12Resource*>(desc.ColorInput->GetNativeHandle()), L"FSR_Color");
        dispatch.depth = ffxGetResourceDX12(&m_Impl->Context,
            static_cast<ID3D12Resource*>(desc.DepthInput->GetNativeHandle()), L"FSR_Depth");
        dispatch.motionVectors = ffxGetResourceDX12(&m_Impl->Context,
            static_cast<ID3D12Resource*>(desc.MotionVectors->GetNativeHandle()), L"FSR_Motion");
        if (desc.ReactiveMask)
        {
            dispatch.reactive = ffxGetResourceDX12(&m_Impl->Context,
                static_cast<ID3D12Resource*>(desc.ReactiveMask->GetNativeHandle()), L"FSR_Reactive");
        }
        dispatch.output = ffxGetResourceDX12(&m_Impl->Context,
            static_cast<ID3D12Resource*>(desc.OutputColor->GetNativeHandle()), L"FSR_Output",
            FFX_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.jitterOffset = { desc.JitterOffsetPixels.x, desc.JitterOffsetPixels.y };
        dispatch.motionVectorScale = {
            static_cast<float>(desc.RenderWidth),
            static_cast<float>(desc.RenderHeight)
        };
        dispatch.renderSize = { desc.RenderWidth, desc.RenderHeight };
        dispatch.enableSharpening = desc.Sharpness > 0.001f;
        dispatch.sharpness = desc.Sharpness;
        dispatch.frameTimeDelta = desc.DeltaTimeSeconds * 1000.0f;
        dispatch.preExposure = 1.0f;
        dispatch.reset = desc.ResetHistory || m_PendingReset;
        dispatch.cameraNear = 0.1f;
        dispatch.cameraFar = 1000.0f;
        dispatch.cameraFovAngleVertical = 1.0472f;

        m_PendingReset = false;
        return ffxFsr2ContextDispatch(&m_Impl->Context, &dispatch) == FFX_OK;
#else
        (void)rhi;
        return false;
#endif
    }

    void FSRUpscaler::Reset()
    {
        m_PendingReset = true;
    }

    void FSRUpscaler::Shutdown()
    {
        if (!m_Initialized)
            return;
#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        ffxFsr2ContextDestroy(&m_Impl->Context);
        m_Impl->ScratchBuffer.clear();
#endif
        m_Initialized = false;
        m_PendingReset = true;
    }
}
