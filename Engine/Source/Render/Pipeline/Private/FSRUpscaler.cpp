#include "FSRUpscaler.h"

#include "RHI.h"
#include "RHITexture.h"

#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
#include <d3d12.h>
#include <ffx_api.h>
#include <dx12/ffx_api_dx12.h>
#include <ffx_upscale.h>
#endif

namespace Engine
{
    struct FSRUpscaler::Impl
    {
#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        ffxContext Context = nullptr;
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
        if (maxDisplayWidth == 0 || maxDisplayHeight == 0 ||
            !rhi.GetCapabilities().SupportsCompute || !rhi.GetCapabilities().SupportsExternalUpscaler)
            return false;

#if defined(BAMENGINE_WITH_FSR) && BAMENGINE_WITH_FSR
        auto* device = static_cast<ID3D12Device*>(rhi.GetNativeRHI());
        if (!device)
            return false;

        ffxCreateBackendDX12Desc backendDesc{};
        backendDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
        backendDesc.header.pNext = nullptr;
        backendDesc.device = device;

        ffxCreateContextDescUpscale upscaleDesc{};
        upscaleDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        upscaleDesc.header.pNext = &backendDesc.header;
        upscaleDesc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE |
            FFX_UPSCALE_ENABLE_AUTO_EXPOSURE |
            FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
        upscaleDesc.maxRenderSize = { maxDisplayWidth, maxDisplayHeight };
        upscaleDesc.maxUpscaleSize = { maxDisplayWidth, maxDisplayHeight };
        upscaleDesc.fpMessage = nullptr;

        if (ffxCreateContext(&m_Impl->Context, &upscaleDesc.header, nullptr) != FFX_API_RETURN_OK)
        {
            m_Impl->Context = nullptr;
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
        if (!cmdList || !m_Impl->Context)
            return false;

        ffxDispatchDescUpscale dispatch{};
        dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        dispatch.header.pNext = nullptr;
        dispatch.commandList = cmdList;
        dispatch.color = ffxApiGetResourceDX12(
            static_cast<ID3D12Resource*>(desc.ColorInput->GetNativeHandle()),
            FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        dispatch.depth = ffxApiGetResourceDX12(
            static_cast<ID3D12Resource*>(desc.DepthInput->GetNativeHandle()),
            FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        dispatch.motionVectors = ffxApiGetResourceDX12(
            static_cast<ID3D12Resource*>(desc.MotionVectors->GetNativeHandle()),
            FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        if (desc.ReactiveMask)
        {
            dispatch.reactive = ffxApiGetResourceDX12(
                static_cast<ID3D12Resource*>(desc.ReactiveMask->GetNativeHandle()),
                FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        }
        dispatch.output = ffxApiGetResourceDX12(
            static_cast<ID3D12Resource*>(desc.OutputColor->GetNativeHandle()),
            FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.jitterOffset = { desc.JitterOffsetPixels.x, desc.JitterOffsetPixels.y };
        dispatch.motionVectorScale = {
            static_cast<float>(desc.RenderWidth),
            static_cast<float>(desc.RenderHeight)
        };
        dispatch.renderSize = { desc.RenderWidth, desc.RenderHeight };
        dispatch.upscaleSize = { desc.DisplayWidth, desc.DisplayHeight };
        dispatch.enableSharpening = desc.Sharpness > 0.001f;
        dispatch.sharpness = desc.Sharpness;
        dispatch.frameTimeDelta = desc.DeltaTimeSeconds * 1000.0f;
        dispatch.preExposure = 1.0f;
        dispatch.reset = desc.ResetHistory || m_PendingReset;
        dispatch.cameraNear = desc.CameraNear > 0.0f ? desc.CameraNear : 0.1f;
        dispatch.cameraFar = desc.CameraFar > dispatch.cameraNear ? desc.CameraFar : 1000.0f;
        dispatch.cameraFovAngleVertical = desc.CameraFovY > 0.0f ? desc.CameraFovY : 1.0472f;
        dispatch.viewSpaceToMetersFactor = 1.0f;
        dispatch.flags = 0u;

        m_PendingReset = false;
        const bool ok = ffxDispatch(&m_Impl->Context, &dispatch.header) == FFX_API_RETURN_OK;
        rhi.RestoreDescriptorHeaps();
        return ok;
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
        if (m_Impl->Context)
        {
            ffxDestroyContext(&m_Impl->Context, nullptr);
            m_Impl->Context = nullptr;
        }
#endif
        m_Initialized = false;
        m_PendingReset = true;
    }
}
