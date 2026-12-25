#pragma once
#include "DirectX12RHI.h"
#include "DirectX12Buffer.h"
#include "DirectX12Shader.h"
#include "DirectX12Sampler.h"
#include "DirectX12Texture.h"
#include "DirectX12Pipeline.h"
#include "DirectX12AccelerationStructure.h"
#include "DirectX12ExplicitRHI.h"
#include "RenderTargetManager.h"
#include "RenderPass.h"
#if !BAM_SHIPPING
#include "ConsoleRegistry.h"
#endif
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")

namespace
{
    enum class Dx12ValidationMode { Off, DebugLayer, GpuBased };

    struct Dx12DiagnosticOptions
    {
        bool noSm66Heap = false;
        bool noPsoCache = false;
        bool rootSig11 = false;
    };

    Dx12ValidationMode GetDx12ValidationMode()
    {
#if BAM_SHIPPING
        return Dx12ValidationMode::Off;
#else
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        Dx12ValidationMode mode = Dx12ValidationMode::Off;
        if (!argv) return mode;
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view arg(argv[i]);
            if (arg == L"--dx12-gpu-validation")
                mode = Dx12ValidationMode::GpuBased;
            else if (arg == L"--dx12-debug" && mode == Dx12ValidationMode::Off)
                mode = Dx12ValidationMode::DebugLayer;
        }
        LocalFree(argv);
        return mode;
#endif
    }

    Dx12DiagnosticOptions GetDx12DiagnosticOptions()
    {
        Dx12DiagnosticOptions opts{};
#if !BAM_SHIPPING
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (!argv) return opts;
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view arg(argv[i]);
            if (arg == L"--dx12-no-sm66-heap")
                opts.noSm66Heap = true;
            else if (arg == L"--dx12-no-pso-cache")
                opts.noPsoCache = true;
            else if (arg == L"--dx12-root-sig-1-1")
                opts.rootSig11 = true;
        }
        LocalFree(argv);
#endif
        return opts;
    }

    void CALLBACK LogDx12ValidationMessage(D3D12_MESSAGE_CATEGORY category, D3D12_MESSAGE_SEVERITY severity,
        D3D12_MESSAGE_ID id, LPCSTR description, void*) noexcept
    {
        // The runtime may invoke this callback from another thread. Do not call D3D APIs here.
        try
        {
            const auto message = description ? description : "";
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR)
                BAM_LOG(Error, "Engine", "DX12Validation", "ID={} severity={} category={}: {}",
                    static_cast<uint32>(id), static_cast<uint32>(severity), static_cast<uint32>(category), message);
            else if (severity == D3D12_MESSAGE_SEVERITY_WARNING)
                BAM_LOG(Warn, "Engine", "DX12Validation", "ID={} severity={} category={}: {}",
                    static_cast<uint32>(id), static_cast<uint32>(severity), static_cast<uint32>(category), message);
            else if (id == D3D12_MESSAGE_ID_STRING_FROM_APPLICATION)
                BAM_LOG(Info, "Engine", "DX12Validation", "{}", message);
        }
        catch (...)
        {
            OutputDebugStringA("BamEngine: failed to log a DX12 validation message.\n");
        }
    }
}

#pragma region Constructor&Destructor
EResult DirectX12RHI::CreateDeviceOnHighPerformanceAdapter()
{
    // 내장 GPU와 외장 GPU가 함께 있는 환경에서 기본 어댑터(nullptr)가 내장 GPU로 잡히지 않도록
    // 고성능 순서로 어댑터를 열거해 장치 생성에 성공한 첫 하드웨어 어댑터를 사용한다.
    ComPtr<IDXGIFactory6> factory6;
    if (SUCCEEDED(m_DXGIFactory.As(&factory6)))
    {
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND; ++i)
        {
            DXGI_ADAPTER_DESC1 desc = {};
            if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
                continue;

            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Device))))
            {
                m_Adapter = adapter;
                break;
            }
        }
    }

    // IDXGIFactory6을 지원하지 않는 런타임에서는 기존 동작(기본 어댑터)을 유지한다.
    if (!m_Device)
    {
        ENGINE_LOG_WARN("High-performance adapter selection is unavailable. Falling back to the default adapter.");
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Device))))
            return EResult::Fail;
    }

    if (!m_Adapter)
        m_DXGIFactory->EnumAdapterByLuid(m_Device->GetAdapterLuid(), IID_PPV_ARGS(&m_Adapter));

    DXGI_ADAPTER_DESC1 desc = {};
    if (m_Adapter && SUCCEEDED(m_Adapter->GetDesc1(&desc)))
    {
        m_Capabilities.AdapterName = desc.Description;
        ENGINE_LOG_INFO("D3D12 device created on adapter: {} ({} MB dedicated VRAM)", Engine::Unicode::WideToUtf8(desc.Description), static_cast<uint64>(desc.DedicatedVideoMemory / (1024 * 1024)));
    }
    return EResult::Success;
}

EResult DirectX12RHI::Initialize(void* arg)
{
    if (!arg)
        return EResult::InvalidArgument;

    CAST_DESC;
	m_WindowHandle = static_cast<HWND>(desc->windowHandle);
	m_SwapChainWidth = desc->width;
	m_SwapChainHeight = desc->height;
    m_VSyncEnabled = desc->isVSync;
	m_SwapChainBufferCount = 2; // 더블 버퍼링

	uint32 dxgiFactoryFlags = 0;

    const auto validationMode = GetDx12ValidationMode();
    const bool explicitValidation = validationMode != Dx12ValidationMode::Off;
    bool requestDebugLayer = explicitValidation;
#if defined(_DEBUG)
    requestDebugLayer = true;
#endif
    if (requestDebugLayer)
    {
        ComPtr<ID3D12Debug> debugController;
        const HRESULT debugResult = D3D12GetDebugInterface(IID_PPV_ARGS(&debugController));
        if (SUCCEEDED(debugResult))
        {
            debugController->EnableDebugLayer();
            dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
            if (validationMode == Dx12ValidationMode::GpuBased)
            {
                ComPtr<ID3D12Debug1> gpuDebug;
                if (FAILED(debugController.As(&gpuDebug)))
                {
                    ENGINE_LOG_ERROR("DX12Validation: GPU-Based Validation interface unavailable.");
                    return EResult::Fail;
                }
                gpuDebug->SetEnableGPUBasedValidation(TRUE);
            }
            if (explicitValidation)
            {
                ComPtr<ID3D12Debug5> debugNames;
                if (SUCCEEDED(debugController.As(&debugNames)))
                    debugNames->SetEnableAutoName(TRUE);
                ENGINE_LOG_INFO("DX12Validation: requested mode={} (before device creation).",
                    validationMode == Dx12ValidationMode::GpuBased ? "gpu" : "debug");
            }
        }
        else if (explicitValidation)
        {
            ENGINE_LOG_ERROR("DX12Validation: debug layer unavailable (HRESULT=0x{:08X}). Install Windows Graphics Tools.",
                static_cast<uint32>(debugResult));
            return EResult::Fail;
        }
    }

	// DXGI Factory 생성
    if (FAILED(CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&m_DXGIFactory))))
        return EResult::Fail;

    // 디바이스 생성 (D3D_FEATURE_LEVEL_11_0 이상, 고성능 어댑터 우선)
    if (IsFailure(CreateDeviceOnHighPerformanceAdapter()))
        return EResult::Fail;

    if (explicitValidation)
    {
        HRESULT callbackResult = m_Device.As(&m_ValidationInfoQueue);
        if (SUCCEEDED(callbackResult))
            callbackResult = m_ValidationInfoQueue->RegisterMessageCallback(LogDx12ValidationMessage,
                D3D12_MESSAGE_CALLBACK_IGNORE_FILTERS, nullptr, &m_ValidationCallbackCookie);
        if (FAILED(callbackResult))
        {
            m_ValidationInfoQueue.Reset();
            ENGINE_LOG_ERROR("DX12Validation: InfoQueue callback registration failed (HRESULT=0x{:08X}).",
                static_cast<uint32>(callbackResult));
            return EResult::Fail;
        }
        // Exercise the real callback without deliberately submitting invalid GPU work.
        m_ValidationInfoQueue->AddApplicationMessage(D3D12_MESSAGE_SEVERITY_INFO,
            "DX12 validation callback active (self-check).");
    }

#if defined(_DEBUG)
    ComPtr<ID3D12InfoQueue> infoQueue;
    if (!explicitValidation && SUCCEEDED(m_Device.As(&infoQueue)))
    {
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
        infoQueue->SetBreakOnID(D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE, FALSE);
    }
#endif

    m_RtvAllocator = new DirectX12DescriptorAllocator(m_Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1024);
    m_DsvAllocator = new DirectX12DescriptorAllocator(m_Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 512);

    const uint32 srvHeapCapacity = FRAME_SRV_DESCRIPTOR_COUNT * m_SwapChainBufferCount + 4096 + MAX_BINDLESS_BUFFERS;
    m_SrvAllocator = new DirectX12DescriptorAllocator(
        m_Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, srvHeapCapacity);
    m_SamplerAllocator = new DirectX12DescriptorAllocator(m_Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, SAMPLER_HEAP_CAPACITY);
    {
        // 묶지 않은 표 칸의 기본 설정: 선형·반복(재질 기본 샘플러와 같은 의미)
        D3D12_SAMPLER_DESC fallback = {};
        fallback.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        fallback.AddressU = fallback.AddressV = fallback.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        fallback.MaxAnisotropy = 1;
        fallback.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        fallback.MaxLOD = D3D12_FLOAT32_MAX;
        for (auto& group : m_BoundSamplers) group.fill(fallback);
    }

    if (!m_RtvAllocator->GetHeap() || !m_DsvAllocator->GetHeap() ||
        !m_SrvAllocator->GetHeap() || !m_SamplerAllocator->GetHeap())
    {
        ENGINE_LOG_ERROR("Failed to create descriptor heaps.");
        return EResult::Fail;
    }

    for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE regionStart = {};
        if (!m_SrvAllocator->Allocate(regionStart, m_SRVTableStartIndices[i], FRAME_SRV_DESCRIPTOR_COUNT))
        {
            ENGINE_LOG_ERROR("Failed to reserve frame SRV descriptors.");
            return EResult::OutOfMemory;
        }
    }

    // Non-Shader-Visible Null SRV/UAV 템플릿 힙 생성 (Template 0: 일반 2D, Template 1: Lighting용 Cube 슬롯 포함)
    {
        D3D12_DESCRIPTOR_HEAP_DESC tmplDesc = {};
        tmplDesc.NumDescriptors = NULL_TEMPLATE_STRIDE * 2u;
        tmplDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        tmplDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if (SUCCEEDED(m_Device->CreateDescriptorHeap(&tmplDesc, IID_PPV_ARGS(&m_NullDescriptorTemplateHeap))))
        {
            const uint32 inc = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            const D3D12_CPU_DESCRIPTOR_HANDLE baseHandle = m_NullDescriptorTemplateHeap->GetCPUDescriptorHandleForHeapStart();

            D3D12_SHADER_RESOURCE_VIEW_DESC null2d = {};
            null2d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            null2d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            null2d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            null2d.Texture2D.MipLevels = 1;

            D3D12_SHADER_RESOURCE_VIEW_DESC nullCube = {};
            nullCube.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            nullCube.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            nullCube.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            nullCube.TextureCube.MipLevels = 1;
            nullCube.TextureCube.MostDetailedMip = 0;

            D3D12_UNORDERED_ACCESS_VIEW_DESC nullUav = {};
            nullUav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            nullUav.Format = DXGI_FORMAT_R8G8B8A8_UNORM;

            for (uint32 tmpl = 0u; tmpl < 2u; ++tmpl)
            {
                D3D12_CPU_DESCRIPTOR_HANDLE dst = baseHandle;
                dst.ptr += static_cast<SIZE_T>(tmpl * NULL_TEMPLATE_STRIDE) * inc;
                for (uint32 slot = 0u; slot < SRV_TABLE_SIZE; ++slot)
                {
                    const bool isCubeSlot = (tmpl == 1u) &&
                        (slot == MAX_MATERIAL_TEXTURE_SLOTS + 7u || slot == MAX_MATERIAL_TEXTURE_SLOTS + 10u || slot == MAX_MATERIAL_TEXTURE_SLOTS + 11u);
                    m_Device->CreateShaderResourceView(nullptr, isCubeSlot ? &nullCube : &null2d, dst);
                    dst.ptr += inc;
                }
                for (uint32 slot = 0u; slot < UAV_TABLE_SIZE; ++slot)
                {
                    m_Device->CreateUnorderedAccessView(nullptr, nullptr, &nullUav, dst);
                    dst.ptr += inc;
                }
            }
        }
    }

	// 커맨드 큐 생성
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    if (FAILED(m_Device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_CommandQueue))))
        return EResult::Fail;

	// Command Allocator 생성
    for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
    {
        if (FAILED(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&m_CommandAllocators[i]))))
            return EResult::Fail;
    }

	// Command List 생성
    if (FAILED(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
        m_CommandAllocators[0].Get(), nullptr, IID_PPV_ARGS(&m_CommandList))))
        return EResult::Fail;

    if (FAILED(m_CommandList->Close()))
        return EResult::Fail;

    // DXR 및 Enhanced Barriers 인터페이스는 선택 사항이다. 실패해도 기존 래스터 경로는 계속 사용한다.
    m_Device.As(&m_Device5);
    m_CommandList.As(&m_CommandList4);
    m_CommandList.As(&m_CommandList7);

    // 선택적 전용 Async Compute / Copy 커맨드 큐 생성 (실패 시 Direct 큐 폴백)
    {
        D3D12_COMMAND_QUEUE_DESC computeDesc = {};
        computeDesc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
        computeDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        if (SUCCEEDED(m_Device->CreateCommandQueue(&computeDesc, IID_PPV_ARGS(&m_ComputeCommandQueue))))
            m_AsyncComputeSupported = true;

        D3D12_COMMAND_QUEUE_DESC copyDesc = {};
        copyDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
        copyDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        if (SUCCEEDED(m_Device->CreateCommandQueue(&copyDesc, IID_PPV_ARGS(&m_CopyCommandQueue))))
            m_CopyQueueSupported = true;
    }

	// Swap Chain 생성
	DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
	swapChainDesc.BufferCount = m_SwapChainBufferCount;
	swapChainDesc.Width = m_SwapChainWidth;
	swapChainDesc.Height = m_SwapChainHeight;
	swapChainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	swapChainDesc.SampleDesc.Count = 1;
	swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

	ComPtr<IDXGISwapChain1> swapChain1;

    if (FAILED(m_DXGIFactory->CreateSwapChainForHwnd(
        m_CommandQueue.Get(),
        m_WindowHandle, 
        &swapChainDesc,
        nullptr, 
        nullptr,
        &swapChain1
    )))
    {
        return EResult::Fail;
    }

	if (FAILED(swapChain1.As(&m_SwapChain)))
	{
		return EResult::Fail;
	}

	m_CurrentBackBufferIndex = m_SwapChain->GetCurrentBackBufferIndex();

	//// Descriptor Heap 생성 (Render Target View)
	//D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
	//rtvHeapDesc.NumDescriptors = m_SwapChainBufferCount;
	//rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	//rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	//if (FAILED(m_Device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_RTVHeap))))
	//{
	//	return EResult::Fail;
	//}
 //   m_RTVDescriptorSize = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    // 

    for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
    {
        ComPtr<ID3D12Resource> backBuffer;
        if (FAILED(m_SwapChain->GetBuffer(i, IID_PPV_ARGS(&backBuffer))))
            return EResult::Fail;

        DirectX12TextureDesc textureDesc = {};
        textureDesc.width = m_SwapChainWidth;
        textureDesc.height = m_SwapChainHeight;
        textureDesc.nativeHandle = backBuffer.Get();
        textureDesc.initialState = D3D12_RESOURCE_STATE_PRESENT;

        uint32 rtvIndex = 0;
        if (!m_RtvAllocator->Allocate(textureDesc.rtvHandle, rtvIndex))
        {
            ENGINE_LOG_ERROR("Failed to allocate back buffer RTV: {}", i);
            return EResult::OutOfMemory;
        }

        m_Device->CreateRenderTargetView(backBuffer.Get(), nullptr, textureDesc.rtvHandle);

        m_SwapChainBuffers[i] = DirectX12Texture::Create(this, textureDesc, false);
        if (!m_SwapChainBuffers[i])
        {
            ENGINE_LOG_ERROR("Failed to create back buffer wrapper: {}", i);
            return EResult::Fail;
        }
    }

    // 9. 동기화용 Fence 생성
    if (FAILED(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence))))
        return EResult::Fail;
    m_CurrentFenceValue = 0;
    m_FenceEvent = CreateEventEx(nullptr, FALSE, FALSE, EVENT_ALL_ACCESS);
    if (m_FenceEvent == nullptr)
        return EResult::Fail;

    const auto diagOptions = GetDx12DiagnosticOptions();
    {
        // SRV/Sampler는 여전히 Descriptor Table로 유지 (여러 개를 묶어서 바인딩)
        CD3DX12_DESCRIPTOR_RANGE srvRanges[4];
        srvRanges[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 16, 0, 1);     // Material SRV: t0-t15, space1
        srvRanges[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 0, 1);  // Material Sampler: s0-s7, space1
        srvRanges[2].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 2);      // Object SRV: t0, space2
        srvRanges[3].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, MAX_PASS_TEXTURE_SLOTS, 0, 3);     // Pass SRV: t0-t23, space3

        CD3DX12_ROOT_PARAMETER rootParameters[15];
        UINT rootParameterCount = 12;

        // [0] Global CBV (b0, space0) — Root Descriptor (직접 GPU 주소 바인딩)
        rootParameters[0].InitAsConstantBufferView(0, 0, D3D12_SHADER_VISIBILITY_ALL);

        // [1] Material SRV Table (t0-t15, space1) — Descriptor Table
        rootParameters[1].InitAsDescriptorTable(1, &srvRanges[0], D3D12_SHADER_VISIBILITY_ALL);

        // [2] Material Sampler Table (s0-s7, space1) — Descriptor Table
        rootParameters[2].InitAsDescriptorTable(1, &srvRanges[1], D3D12_SHADER_VISIBILITY_ALL);

        // [3] Object CBV (b0, space2) — Root Descriptor
        rootParameters[3].InitAsConstantBufferView(0, 2, D3D12_SHADER_VISIBILITY_ALL);

        // [4] Object Instance SRV (t0, space2) — Root Descriptor (초고속 GPU 가상 주소 바인딩)
        rootParameters[4].InitAsShaderResourceView(0, 2, D3D12_SHADER_VISIBILITY_VERTEX);

        // [5] Pass CBV #0 (b0, space3) — Root Descriptor
        rootParameters[5].InitAsConstantBufferView(0, 3, D3D12_SHADER_VISIBILITY_ALL);

        // [6] Pass CBV #1 (b1, space3) — Root Descriptor (기존 테이블에서 분리!)
        rootParameters[6].InitAsConstantBufferView(1, 3, D3D12_SHADER_VISIBILITY_ALL);

        // [7] Pass SRV Table (t0-t15, space3) — Descriptor Table
        rootParameters[7].InitAsDescriptorTable(1, &srvRanges[3], D3D12_SHADER_VISIBILITY_ALL);

        // [8] Pass Sampler Table (s0-s7, space3) — Descriptor Table (기존 7번 → 8번으로 이동)
        // Note: 샘플러 range를 재사용하거나 별도 선언 필요
        CD3DX12_DESCRIPTOR_RANGE passSamplerRange;
        passSamplerRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 0, 3);
        rootParameters[8].InitAsDescriptorTable(1, &passSamplerRange, D3D12_SHADER_VISIBILITY_PIXEL);

        // [9] Pass UAV #0 (u0, space3) — Tile Light Grid 버퍼
        rootParameters[9].InitAsUnorderedAccessView(0, 3, D3D12_SHADER_VISIBILITY_ALL);
        // [10] Pass UAV #1 (u1, space3) — Tile Light Index List 버퍼
        rootParameters[10].InitAsUnorderedAccessView(1, 3, D3D12_SHADER_VISIBILITY_ALL);

        // [11] Compute Storage Texture UAV Table (u2-u5, space3) — RWTexture2D 쓰기 대상
        // 루트 UAV는 버퍼만 가리킬 수 있으므로 텍스처 UAV는 디스크립터 테이블로 묶는다.
        CD3DX12_DESCRIPTOR_RANGE computeUavRange;
        computeUavRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, UAV_TABLE_SIZE, 2, 3);
        rootParameters[COMPUTE_UAV_TABLE_ROOT_INDEX].InitAsDescriptorTable(1, &computeUavRange, D3D12_SHADER_VISIBILITY_ALL);

        // [12], [13] 번호로 읽는 2D 텍스처(t0.., space4)와 원시 버퍼(t0.., space5) — SRV 힙 전체. Graphics+Compute 통합 바인딩.
        // [14] Bindless 리소스 인덱스용 32비트 루트 상수(b0, space4).
        // SRV를 무제한으로 둘 수 있는 Binding Tier 2 이상에서만 추가한다. SM 6.6 + Tier 3이면 Direct Heap Indexing 플래그도 활성화한다.
        D3D12_FEATURE_DATA_D3D12_OPTIONS bindingOptions = {};
        const bool hasOptions = SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &bindingOptions, sizeof(bindingOptions)));
        m_ResourceHeapTier = hasOptions ? bindingOptions.ResourceHeapTier : D3D12_RESOURCE_HEAP_TIER_1;
        m_BindlessSupported = hasOptions && (bindingOptions.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_2);

        D3D12_FEATURE_DATA_SHADER_MODEL sm66Check = { D3D_SHADER_MODEL_6_6 };
        const bool hasSM66 = SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm66Check, sizeof(sm66Check))) &&
            sm66Check.HighestShaderModel >= D3D_SHADER_MODEL_6_6;
        m_SM66DynamicResourcesSupported = !diagOptions.noSm66Heap && hasOptions &&
            (bindingOptions.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_3) && hasSM66;

        CD3DX12_DESCRIPTOR_RANGE bindlessRanges[2];
        bindlessRanges[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 4);
        bindlessRanges[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 5);
        // s0, space4: 번호로 읽는 텍스처의 샘플러. Compute에는 패스 샘플러 테이블이 없어 정적으로 둔다.
        CD3DX12_STATIC_SAMPLER_DESC bindlessSampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR);
        bindlessSampler.RegisterSpace = 4;
        if (m_BindlessSupported)
        {
            rootParameters[BINDLESS_TEXTURE_ROOT_INDEX].InitAsDescriptorTable(1, &bindlessRanges[0], D3D12_SHADER_VISIBILITY_ALL);
            rootParameters[BINDLESS_BUFFER_ROOT_INDEX].InitAsDescriptorTable(1, &bindlessRanges[1], D3D12_SHADER_VISIBILITY_ALL);
            rootParameters[BINDLESS_CONSTANTS_ROOT_INDEX].InitAsConstants(MAX_BINDLESS_ROOT_CONSTANTS, 0, 4, D3D12_SHADER_VISIBILITY_ALL);
            rootParameterCount = 15;
        }

        D3D12_ROOT_SIGNATURE_FLAGS rootFlags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        if (m_SM66DynamicResourcesSupported)
        {
            rootFlags |= D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED |
                D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED;
        }

        ComPtr<ID3DBlob> signature;
        ComPtr<ID3DBlob> error;
        HRESULT serializeHr = E_FAIL;
        bool usedRootSig11 = false;

        if (diagOptions.rootSig11)
        {
            D3D12_FEATURE_DATA_ROOT_SIGNATURE rootSigFeature = { D3D_ROOT_SIGNATURE_VERSION_1_1 };
            const bool supportsRootSig11 = SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_ROOT_SIGNATURE, &rootSigFeature, sizeof(rootSigFeature))) &&
                rootSigFeature.HighestVersion >= D3D_ROOT_SIGNATURE_VERSION_1_1;
            if (supportsRootSig11)
            {
                constexpr auto volatileSrvUavFlags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
                constexpr auto volatileSamplerFlags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE;

                auto makeRange1 = [](D3D12_DESCRIPTOR_RANGE_TYPE type, UINT num, UINT baseReg, UINT space, D3D12_DESCRIPTOR_RANGE_FLAGS flags)
                {
                    D3D12_DESCRIPTOR_RANGE1 r = {};
                    r.RangeType = type;
                    r.NumDescriptors = num;
                    r.BaseShaderRegister = baseReg;
                    r.RegisterSpace = space;
                    r.Flags = flags;
                    r.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
                    return r;
                };
                auto makeTable1 = [](const D3D12_DESCRIPTOR_RANGE1* range, D3D12_SHADER_VISIBILITY vis)
                {
                    D3D12_ROOT_PARAMETER1 p = {};
                    p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                    p.DescriptorTable.NumDescriptorRanges = 1;
                    p.DescriptorTable.pDescriptorRanges = range;
                    p.ShaderVisibility = vis;
                    return p;
                };
                auto makeRootDesc1 = [](D3D12_ROOT_PARAMETER_TYPE type, UINT reg, UINT space, D3D12_SHADER_VISIBILITY vis)
                {
                    D3D12_ROOT_PARAMETER1 p = {};
                    p.ParameterType = type;
                    p.Descriptor.ShaderRegister = reg;
                    p.Descriptor.RegisterSpace = space;
                    p.Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_VOLATILE;
                    p.ShaderVisibility = vis;
                    return p;
                };

                const D3D12_DESCRIPTOR_RANGE1 matSrv1 = makeRange1(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 16, 0, 1, volatileSrvUavFlags);
                const D3D12_DESCRIPTOR_RANGE1 matSamp1 = makeRange1(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 0, 1, volatileSamplerFlags);
                const D3D12_DESCRIPTOR_RANGE1 passSrv1 = makeRange1(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, MAX_PASS_TEXTURE_SLOTS, 0, 3, volatileSrvUavFlags);
                const D3D12_DESCRIPTOR_RANGE1 passSamp1 = makeRange1(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 0, 3, volatileSamplerFlags);
                const D3D12_DESCRIPTOR_RANGE1 compUav1 = makeRange1(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, UAV_TABLE_SIZE, 2, 3, volatileSrvUavFlags);
                const D3D12_DESCRIPTOR_RANGE1 bindlessTex1 = makeRange1(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 4, volatileSrvUavFlags);
                const D3D12_DESCRIPTOR_RANGE1 bindlessBuf1 = makeRange1(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 5, volatileSrvUavFlags);

                D3D12_ROOT_PARAMETER1 rootParams1[15] = {};
                rootParams1[0] = makeRootDesc1(D3D12_ROOT_PARAMETER_TYPE_CBV, 0, 0, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[1] = makeTable1(&matSrv1, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[2] = makeTable1(&matSamp1, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[3] = makeRootDesc1(D3D12_ROOT_PARAMETER_TYPE_CBV, 0, 2, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[4] = makeRootDesc1(D3D12_ROOT_PARAMETER_TYPE_SRV, 0, 2, D3D12_SHADER_VISIBILITY_VERTEX);
                rootParams1[5] = makeRootDesc1(D3D12_ROOT_PARAMETER_TYPE_CBV, 0, 3, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[6] = makeRootDesc1(D3D12_ROOT_PARAMETER_TYPE_CBV, 1, 3, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[7] = makeTable1(&passSrv1, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[8] = makeTable1(&passSamp1, D3D12_SHADER_VISIBILITY_PIXEL);
                rootParams1[9] = makeRootDesc1(D3D12_ROOT_PARAMETER_TYPE_UAV, 0, 3, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[10] = makeRootDesc1(D3D12_ROOT_PARAMETER_TYPE_UAV, 1, 3, D3D12_SHADER_VISIBILITY_ALL);
                rootParams1[COMPUTE_UAV_TABLE_ROOT_INDEX] = makeTable1(&compUav1, D3D12_SHADER_VISIBILITY_ALL);
                if (m_BindlessSupported)
                {
                    rootParams1[BINDLESS_TEXTURE_ROOT_INDEX] = makeTable1(&bindlessTex1, D3D12_SHADER_VISIBILITY_ALL);
                    rootParams1[BINDLESS_BUFFER_ROOT_INDEX] = makeTable1(&bindlessBuf1, D3D12_SHADER_VISIBILITY_ALL);
                    rootParams1[BINDLESS_CONSTANTS_ROOT_INDEX].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
                    rootParams1[BINDLESS_CONSTANTS_ROOT_INDEX].Constants.ShaderRegister = 0;
                    rootParams1[BINDLESS_CONSTANTS_ROOT_INDEX].Constants.RegisterSpace = 4;
                    rootParams1[BINDLESS_CONSTANTS_ROOT_INDEX].Constants.Num32BitValues = MAX_BINDLESS_ROOT_CONSTANTS;
                    rootParams1[BINDLESS_CONSTANTS_ROOT_INDEX].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                }

                D3D12_VERSIONED_ROOT_SIGNATURE_DESC versionedDesc = {};
                versionedDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
                versionedDesc.Desc_1_1.NumParameters = rootParameterCount;
                versionedDesc.Desc_1_1.pParameters = rootParams1;
                versionedDesc.Desc_1_1.NumStaticSamplers = m_BindlessSupported ? 1 : 0;
                versionedDesc.Desc_1_1.pStaticSamplers = m_BindlessSupported ? &bindlessSampler : nullptr;
                versionedDesc.Desc_1_1.Flags = rootFlags;

                serializeHr = D3D12SerializeVersionedRootSignature(&versionedDesc, &signature, &error);
                if (FAILED(serializeHr) && m_SM66DynamicResourcesSupported)
                {
                    m_SM66DynamicResourcesSupported = false;
                    rootFlags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
                    versionedDesc.Desc_1_1.Flags = rootFlags;
                    error.Reset();
                    serializeHr = D3D12SerializeVersionedRootSignature(&versionedDesc, &signature, &error);
                }
                usedRootSig11 = SUCCEEDED(serializeHr);
                if (!usedRootSig11 && error)
                    ENGINE_LOG_WARN("DX12Diagnostic: Root Signature 1.1 serialization failed ({}); falling back to 1.0.", static_cast<const char*>(error->GetBufferPointer()));
            }
            else
            {
                ENGINE_LOG_WARN("DX12Diagnostic: --dx12-root-sig-1-1 requested but device does not support Root Signature 1.1.");
            }
        }

        if (!usedRootSig11)
        {
            CD3DX12_ROOT_SIGNATURE_DESC rootSigDesc;
            rootSigDesc.Init(rootParameterCount, rootParameters, m_BindlessSupported ? 1 : 0, m_BindlessSupported ? &bindlessSampler : nullptr,
                rootFlags);
            error.Reset();
            serializeHr = D3D12SerializeRootSignature(&rootSigDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error);
            if (FAILED(serializeHr) && m_SM66DynamicResourcesSupported)
            {
                // Fallback for older D3D12 runtimes that reject SM 6.6 directly-indexed heap flags.
                m_SM66DynamicResourcesSupported = false;
                rootFlags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
                rootSigDesc.Init(rootParameterCount, rootParameters, m_BindlessSupported ? 1 : 0, m_BindlessSupported ? &bindlessSampler : nullptr,
                    rootFlags);
                error.Reset();
                serializeHr = D3D12SerializeRootSignature(&rootSigDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error);
            }
        }
        if (FAILED(serializeHr))
        {
            if (error) fmt::print(stderr, "Root signature error: {}\n", (char*)error->GetBufferPointer());
            return EResult::Fail;
        }
        if (FAILED(m_Device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&m_GlobalRootSignature))))
        {
            return EResult::Fail;
        }
        if (diagOptions.noSm66Heap || diagOptions.noPsoCache || diagOptions.rootSig11)
        {
            ENGINE_LOG_INFO("DX12Diagnostic: rootSig={} sm66Heap={} psoCache={} (flags: noSm66Heap={} noPsoCache={} rootSig11={})",
                usedRootSig11 ? "1.1" : "1.0", m_SM66DynamicResourcesSupported ? "on" : "off",
                "disabled", diagOptions.noSm66Heap, diagOptions.noPsoCache, diagOptions.rootSig11);
        }
    }

    if (IsFailure(InitializeConstantBuffers()) || IsFailure(InitializeInstanceBuffers()))
    {
        ENGINE_LOG_ERROR("Failed to initialize dynamic buffers.");
        return EResult::Fail;
    }

    // DrawIndexedInstanced 한 개짜리 명령 서명. 인자 구조가 고정이라 루트 시그니처는 필요 없다. 실패하면 SupportsIndirectDraw가 꺼진다.
    {
        static_assert(sizeof(D3D12_DRAW_INDEXED_ARGUMENTS) == INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE);
        D3D12_INDIRECT_ARGUMENT_DESC argument = {};
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        D3D12_COMMAND_SIGNATURE_DESC signatureDesc = {};
        signatureDesc.ByteStride = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
        signatureDesc.NumArgumentDescs = 1;
        signatureDesc.pArgumentDescs = &argument;
        if (FAILED(m_Device->CreateCommandSignature(&signatureDesc, nullptr, IID_PPV_ARGS(&m_DrawIndexedIndirectSignature))))
            ENGINE_LOG_ERROR("Failed to create the DrawIndexed command signature. Indirect draw is disabled.");
    }

    InitializeTimestampQueries();
    if (!diagOptions.noPsoCache && !diagOptions.noSm66Heap && !diagOptions.rootSig11)
        InitializePipelineLibrary();
    else
        ENGINE_LOG_INFO("DX12Diagnostic: skipping Pipeline Library cache for diagnostic root signature / PSO run.");
    InitializeCapabilities();
    InitializeExplicitRHI();
    return EResult::Success;
}

DirectX12RHI* DirectX12RHI::Create(void* arg)
{
	DirectX12RHI* instance = new DirectX12RHI();
    const EResult result = instance->Initialize(arg);
    if (result != EResult::Success)
    {
        fmt::print(stderr, "DirectX12RHI Creation Failed: {}\n", ResultToString(result));
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

void DirectX12RHI::Free()
{
    if (m_CommandQueue && m_Fence && IsFailure(WaitForGPU()))
    {
        ENGINE_LOG_ERROR("GPU synchronization failed during DirectX12RHI shutdown. Proceeding with resource cleanup.");
    }
    DestroyExplicitRHI();
    m_ComputeCommandQueue.Reset();
    m_CopyCommandQueue.Reset();
    m_CommandList7.Reset();
    SavePipelineLibrary();
    m_PipelineLibrary.Reset();
    m_PipelineLibraryData.clear();
    m_PipelineLibraryData.shrink_to_fit();
    for (auto& buffers : m_TextureUploadBuffers)
        buffers.clear();

    for (auto& arena : m_FrameUploadArenas)
        arena.clear();

    for (auto& cursor : m_TextureUploadCursors)
        cursor = 0;

    // 백버퍼 배열 원소를 가리키는 비소유 포인터입니다.
    m_BackBuffer = nullptr;

    // 바인딩된 리소스를 allocator가 살아 있는 동안 해제합니다.
    RHI::Free();

    for (auto& backBuffer : m_SwapChainBuffers)
    {
        Safe_Release(backBuffer);
        backBuffer = nullptr;
    }

    if (!m_DeferredReleases.empty() && IsFailure(WaitForGPU()))
    {
        ENGINE_LOG_ERROR("Deferred resource synchronization failed during DirectX12RHI shutdown. Clearing deferred list.");
    }

    Safe_Delete(m_RtvAllocator);
    Safe_Delete(m_DsvAllocator);
    m_NullDescriptorTemplateHeap.Reset();
    Safe_Delete(m_SrvAllocator);
    Safe_Delete(m_SamplerAllocator);

    if (m_FenceEvent)
    {
        CloseHandle(m_FenceEvent);
        m_FenceEvent = nullptr;
    }
    if (m_ValidationInfoQueue)
    {
        m_ValidationInfoQueue->UnregisterMessageCallback(m_ValidationCallbackCookie);
        m_ValidationInfoQueue.Reset();
    }
}
#pragma endregion

EResult DirectX12RHI::Resize(uint32 width, uint32 height)
{
    if (width == 0 || height == 0)
        return EResult::Success;

    if (!m_Device || !m_SwapChain || !m_CommandQueue || !m_Fence || !m_FenceEvent)
        return EResult::Fail;

    if (!m_CommandList || m_FrameFailed || m_FrameRecording || m_CurrentRenderPass)
        return EResult::Fail;

    if (m_SwapChainBufferCount == 0 || m_SwapChainBufferCount > MAX_SWAPCHAIN_BUFFERS)
        return EResult::Fail;

    if (width == m_SwapChainWidth && height == m_SwapChainHeight)
        return EResult::Success;

    DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
    if (FAILED(m_SwapChain->GetDesc1(&swapChainDesc)))
        return EResult::Fail;

    if (IsFailure(WaitForGPU()))
        return EResult::Fail;

    // 완료된 이전 프레임의 명령 기록도 비웁니다.
    for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
    {
        auto& allocator = m_CommandAllocators[i];
        if (!allocator || FAILED(allocator->Reset()))
            return EResult::Fail;
    }

    if (FAILED(m_CommandList->Reset(m_CommandAllocators[0].Get(), nullptr)))
        return EResult::Fail;

    if (FAILED(m_CommandList->Close()))
        return EResult::Fail;

    // 기존 RTV 슬롯은 재사용합니다.
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandles[MAX_SWAPCHAIN_BUFFERS] = {};
    for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
    {
        if (!m_SwapChainBuffers[i])
            return EResult::Fail;

        auto* texture = static_cast<DirectX12Texture*>(m_SwapChainBuffers[i]);
        rtvHandles[i] = texture->GetRTVHandle();
    }

    for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
        BindTexture(nullptr, slot);

    // m_BackBuffer는 배열 원소를 가리키는 참조용 포인터입니다.
    m_BackBuffer = nullptr;
    for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
        Safe_Release(m_SwapChainBuffers[i]);

    const HRESULT hr = m_SwapChain->ResizeBuffers(
        m_SwapChainBufferCount, width, height, swapChainDesc.Format, swapChainDesc.Flags);

    if (FAILED(hr))
    {
        fmt::print(stderr, "ResizeBuffers failed: HRESULT=0x{:08X}\n", static_cast<uint32>(hr));
        return EResult::Fail;
    }

    for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
    {
        ComPtr<ID3D12Resource> backBuffer;
        if (FAILED(m_SwapChain->GetBuffer(i, IID_PPV_ARGS(&backBuffer))))
            return EResult::Fail;

        m_Device->CreateRenderTargetView(backBuffer.Get(), nullptr, rtvHandles[i]);

        DirectX12TextureDesc textureDesc = {};
        textureDesc.width = width;
        textureDesc.height = height;
        textureDesc.format = ETextureFormat::R8G8B8A8_UNORM;
        textureDesc.usage = ETextureUsage::RenderTarget;
        textureDesc.nativeHandle = backBuffer.Get();
        textureDesc.rtvHandle = rtvHandles[i];
        textureDesc.initialState = D3D12_RESOURCE_STATE_PRESENT;

        m_SwapChainBuffers[i] = DirectX12Texture::Create(this, textureDesc, false);
        if (!m_SwapChainBuffers[i])
            return EResult::Fail;
    }

    m_SwapChainWidth = width;
    m_SwapChainHeight = height;
    m_CurrentBackBufferIndex = m_SwapChain->GetCurrentBackBufferIndex();
    m_BackBuffer = m_SwapChainBuffers[m_CurrentBackBufferIndex];

    return EResult::Success;
}

#pragma region Frame
EResult DirectX12RHI::BeginFrame()
{
    if (m_FrameFailed || m_FrameRecording || m_CurrentRenderPass)
        return EResult::Fail;
	m_CurrentBackBufferIndex = m_SwapChain->GetCurrentBackBufferIndex();
    if (m_CurrentBackBufferIndex >= m_SwapChainBufferCount || m_CurrentBackBufferIndex >= MAX_SWAPCHAIN_BUFFERS)
        return EResult::Fail;
    const EResult waitResult = WaitForFence(m_FrameFenceValues[m_CurrentBackBufferIndex]);
    if (IsFailure(waitResult))
    {
        m_FrameFailed = true;
        return waitResult;
    }

    // ── 완료된 프레임의 타임스탬프 회수 (GPU 스톨 없는 지연 회수) ──
    const uint32 frameIdx = m_CurrentBackBufferIndex;
    if (m_ResolvedQueryCounts[frameIdx] > 0 && m_TimestampFrequency > 0 && m_TimestampReadbackBuffers[frameIdx])
    {
        D3D12_RANGE readRange = { 0, m_ResolvedQueryCounts[frameIdx] * sizeof(uint64) };
        uint64* timestampData = nullptr;
        if (SUCCEEDED(m_TimestampReadbackBuffers[frameIdx]->Map(0, &readRange, reinterpret_cast<void**>(&timestampData))))
        {
            ++m_TimestampReadbackIndex;
            for (const auto& passQuery : m_CompletedPassQueries[frameIdx])
            {
                if (passQuery.startIndex < m_ResolvedQueryCounts[frameIdx] && passQuery.endIndex < m_ResolvedQueryCounts[frameIdx])
                {
                    const uint64 start = timestampData[passQuery.startIndex];
                    const uint64 end = timestampData[passQuery.endIndex];
                    if (end >= start)
                    {
                        const f32 ms = static_cast<f32>(end - start) / static_cast<f32>(m_TimestampFrequency) * 1000.0f;
                        m_LastGPUTimestampResults[passQuery.passName] = { ms, m_TimestampReadbackIndex };
                    }
                }
            }
            std::erase_if(m_LastGPUTimestampResults, [this](const auto& result)
                {
                    return m_TimestampReadbackIndex - result.second.ReadbackIndex > TIMESTAMP_RESULT_RETENTION;
                });
            m_TimestampReadbackBuffers[frameIdx]->Unmap(0, nullptr);
        }
        m_ResolvedQueryCounts[frameIdx] = 0;
    }

    m_TimestampQueryCount = 0;
    m_ActivePassQueries.clear();
    m_OpenPassQueries.clear();
    m_OpenTimestampCount = 0;

    m_TextureUploadCursors[m_CurrentBackBufferIndex] = 0;
    ResetFrameUploadArena();
	m_BackBuffer = m_SwapChainBuffers[m_CurrentBackBufferIndex];
	m_DynamicHeapCursor = 0;
	if (++m_LegacyTableCacheFrameId == 0u)
	{
		m_MaterialTableCache.fill({});
		m_PassTableCache.fill({});
		m_LegacyTableCacheFrameId = 1u;
	}
	m_MaterialSrvDirty = true;
	m_PassSrvDirty = true;
	m_ComputeUavDirty = true;
	m_LastMaterialTableWasLighting = false;
	m_LastPassTableWasLighting = false;
	m_LastAppliedMaterialTableIndex = UINT32_MAX;
	m_LastAppliedPassTableIndex = UINT32_MAX;
    m_DiagnosticLastShadowTableResource = 0;
	m_LastAppliedComputeUavTableIndex = UINT32_MAX;
	m_LastAppliedWasCompute = false;
	m_BindlessGraphicsTablesBound = false;
	m_BindlessComputeTablesBound = false;
	m_BindlessGraphicsConstantsDirty = true;
	m_BindlessComputeConstantsDirty = true;
	m_ExplicitBindlessConstants = false;
	for (auto& c : m_BindlessRootConstants) c = INVALID_BINDLESS_INDEX;
	m_CurrentPassOutputCount = 0;
	std::fill(std::begin(m_ComputeStorageTextures), std::end(m_ComputeStorageTextures), nullptr);
	m_ComputeAccelerationStructure = nullptr;
	m_ComputeAccelerationStructureSlot = UINT32_MAX;
	m_BuffersTransitionedThisFrame.clear();

	// 다이내믹 CBV 링 버퍼 커서 초기화 (화이트보드 되감기)
	m_DynamicBufferCursor = 0;
    m_DynamicInstancePageIndex = 0;
    m_DynamicInstanceBufferCursor = 0;
    ResetDynamicVertexBindings();
	// 캐시 장부에서 동적 데이터(임시 구조체)만 초기화 (객체 바인딩은 유지)
	for (auto& cache : m_ConstantBuffers)
	{
		if (cache.isDynamic)
		{
			cache.buffer = nullptr;
			cache.offset = 0;
			cache.isDynamic = false;
		}
	}

    auto& allocator = m_CommandAllocators[m_CurrentBackBufferIndex];
    if (!allocator || FAILED(allocator->Reset()))
        return EResult::Fail;

    if (FAILED(m_CommandList->Reset(allocator.Get(), nullptr)))
        return EResult::Fail;

    m_CurrentPipeline = nullptr;

    // SM 6.6 HEAP_DIRECTLY_INDEXED root signature requires SetDescriptorHeaps BEFORE SetGraphicsRootSignature.
    ID3D12DescriptorHeap* heaps[] = { m_SrvAllocator->GetHeap(), m_SamplerAllocator->GetHeap() };
    m_CommandList->SetDescriptorHeaps(_countof(heaps), heaps);
    m_CommandList->SetGraphicsRootSignature(m_GlobalRootSignature.Get());
    EnsureBindlessRootTablesBound(false);
    m_FrameRecording = true;
    if (m_PrimaryCommandList)
        m_PrimaryCommandList->SyncExternalRecordingState(true);

    return EResult::Success;
}

EResult DirectX12RHI::EndFrame()
{
    if (m_FrameFailed || !m_FrameRecording)
        return EResult::Fail;

    auto* dxBackBuffer = static_cast<DirectX12Texture*>(m_BackBuffer);
    if (dxBackBuffer && dxBackBuffer->GetCurrentState() == D3D12_RESOURCE_STATE_RENDER_TARGET)
    {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = static_cast<ID3D12Resource*>(dxBackBuffer->GetNativeHandle());
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        m_CommandList->ResourceBarrier(1, &barrier);
        dxBackBuffer->SetCurrentState(D3D12_RESOURCE_STATE_PRESENT);
    }

    // ── 타임스탬프 쿼리 결과 리졸브 ──
    if (m_TimestampQueryCount > 0 && m_TimestampQueryHeap && m_TimestampReadbackBuffers[m_CurrentBackBufferIndex])
    {
        m_CommandList->ResolveQueryData(m_TimestampQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
            0, m_TimestampQueryCount, m_TimestampReadbackBuffers[m_CurrentBackBufferIndex].Get(), 0);
        m_ResolvedQueryCounts[m_CurrentBackBufferIndex] = m_TimestampQueryCount;
        m_CompletedPassQueries[m_CurrentBackBufferIndex] = m_ActivePassQueries;
    }

    const HRESULT closeResult = m_CommandList->Close();
    if (FAILED(closeResult))
    {
        m_FrameFailed = true;
        ENGINE_LOG_ERROR("Command list Close failed: HRESULT=0x{:08X}", static_cast<uint32>(closeResult));
        return EResult::Fail;
    }

    ID3D12CommandList* commandLists[] = { m_CommandList.Get() };
    m_FrameRecording = false;
    if (m_PrimaryCommandList)
        m_PrimaryCommandList->SyncExternalRecordingState(false);
    m_CommandQueue->ExecuteCommandLists(_countof(commandLists), commandLists);

    const UINT syncInterval = m_VSyncEnabled ? 1u : 0u;
    const HRESULT presentResult = m_SwapChain->Present(syncInterval, 0);
    if (FAILED(presentResult))
        ENGINE_LOG_ERROR("Present failed: HRESULT=0x{:08X}", static_cast<uint32>(presentResult));

    uint64 frameFenceValue = 0;
    const EResult signalResult = SignalFence(frameFenceValue);
    if (IsFailure(signalResult))
    {
        m_FrameFailed = true;
        return signalResult;
    }

    m_FrameFenceValues[m_CurrentBackBufferIndex] = frameFenceValue;

    // Diagnostic only: remove overlap of successive graphics frames without enabling the debug layer.
    bool serializeFrame = false;
#if !BAM_SHIPPING
    serializeFrame = Engine::ConsoleRegistry::Get().GetBool("r.DX12SerializeFrame", false);
#endif
    if (FAILED(presentResult) || serializeFrame)
    {
        const EResult waitResult = WaitForFence(frameFenceValue);
        if (IsFailure(waitResult))
        {
            m_FrameFailed = true;
            return waitResult;
        }

        return FAILED(presentResult) ? EResult::Fail : EResult::Success;
    }

    CollectDeferredReleases();
    return EResult::Success;
}
#pragma endregion

#pragma region Presentation
bool DirectX12RHI::SupportsVSync(bool) const
{
    return m_SwapChain.Get() != nullptr && !m_FrameFailed;
}

EResult DirectX12RHI::SetVSync(bool enabled)
{
    if (!m_SwapChain)
        return EResult::InvalidArgument;

    if (m_FrameFailed)
        return EResult::Fail;

    if (m_FrameRecording || m_CurrentRenderPass)
        return EResult::AccessDenied;

    m_VSyncEnabled = enabled;
    return EResult::Success;
}
#pragma endregion

#pragma region Create Resources
EResult DirectX12RHI::ReadTexturePixel(RHITexture* texture, uint32 x, uint32 y, vec4& pixel)
{
	auto* sourceTexture = dynamic_cast<DirectX12Texture*>(texture);
	const ETextureFormat format = texture->GetFormat();
	const bool isRgba32f = (format == ETextureFormat::R32G32B32A32_FLOAT);
	const bool isR32f = (format == ETextureFormat::R32_FLOAT);
	if (!m_Device || !m_CommandQueue || m_FrameRecording || !sourceTexture || !texture->GetNativeHandle() ||
		(!isRgba32f && !isR32f) ||
		texture->GetSampleCount() != ETextureSampleCount::TextureSampleCount1 ||
		x >= texture->GetWidth() || y >= texture->GetHeight()) return EResult::InvalidArgument;

	ComPtr<ID3D12Resource> readback;
	const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
	const auto bufferDesc = CD3DX12_RESOURCE_DESC::Buffer(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
	if (FAILED(m_Device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)))) return EResult::Fail;

	ComPtr<ID3D12CommandAllocator> allocator;
	ComPtr<ID3D12GraphicsCommandList> list;
	ComPtr<ID3D12Fence> fence;
	if (FAILED(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
		FAILED(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
			IID_PPV_ARGS(&list))) ||
		FAILED(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return EResult::Fail;

	D3D12_RESOURCE_BARRIER barrier{};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = sourceTexture->GetCurrentState();
	barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
	const bool transition = barrier.Transition.StateBefore != barrier.Transition.StateAfter;
	if (transition) list->ResourceBarrier(1, &barrier);

	D3D12_TEXTURE_COPY_LOCATION source{};
	source.pResource = barrier.Transition.pResource;
	source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	D3D12_TEXTURE_COPY_LOCATION destination{};
	destination.pResource = readback.Get();
	destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	destination.PlacedFootprint.Footprint.Format = isR32f ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT;
	destination.PlacedFootprint.Footprint.Width = 1;
	destination.PlacedFootprint.Footprint.Height = 1;
	destination.PlacedFootprint.Footprint.Depth = 1;
	destination.PlacedFootprint.Footprint.RowPitch = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
	const D3D12_BOX region{ x, y, 0, x + 1, y + 1, 1 };
	list->CopyTextureRegion(&destination, 0, 0, 0, &source, &region);
	if (transition)
	{
		std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
		list->ResourceBarrier(1, &barrier);
	}
	if (FAILED(list->Close())) return EResult::Fail;
	ID3D12CommandList* lists[] = { list.Get() };
	m_CommandQueue->ExecuteCommandLists(1, lists);
	// Match the existing upload path: submitted resources must outlive the GPU copy.
    if (FAILED(m_CommandQueue->Signal(fence.Get(), 1)) || FAILED(fence->SetEventOnCompletion(1, nullptr)))
    {
        ENGINE_LOG_ERROR("DirectX12RHI::ReadTexturePixel failed to signal or wait on fence.");
        return EResult::Fail;
    }
	if (FAILED(m_Device->GetDeviceRemovedReason())) return EResult::Fail;
	void* data = nullptr;
	const size_t pixelBytes = isR32f ? sizeof(float) : sizeof(float) * 4;
	const D3D12_RANGE readRange{ 0, pixelBytes };
	if (FAILED(readback->Map(0, &readRange, &data))) return EResult::Fail;
	if (isR32f)
	{
		float value = 0.0f;
		std::memcpy(&value, data, sizeof(float));
		pixel = vec4(value, 0.0f, 0.0f, 0.0f);
	}
	else
	{
		std::memcpy(&pixel, data, sizeof(float) * 4);
	}
	const D3D12_RANGE writeRange{ 0, 0 };
	readback->Unmap(0, &writeRange);
	return EResult::Success;
}

EResult DirectX12RHI::ReadTexturePixels(RHITexture* texture, void* dstBuffer, uint32 dstBufferSize)
{
    auto* sourceTexture = dynamic_cast<DirectX12Texture*>(texture);
    if (!m_Device || !m_CommandQueue || m_FrameRecording || !sourceTexture || !texture->GetNativeHandle() || !dstBuffer)
        return EResult::InvalidArgument;
    const uint32 width = texture->GetWidth();
    const uint32 height = texture->GetHeight();
    if (width == 0 || height == 0)
        return EResult::InvalidArgument;

    uint32 bytesPerPixel = 0;
    DXGI_FORMAT copyFormat = DXGI_FORMAT_UNKNOWN;
    switch (texture->GetFormat())
    {
    case ETextureFormat::R8G8B8A8_UNORM:
    case ETextureFormat::R8G8B8A8_UNORM_SRGB:
        bytesPerPixel = 4;
        copyFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        break;
    case ETextureFormat::B8G8R8A8_UNORM:
    case ETextureFormat::B8G8R8A8_UNORM_SRGB:
        bytesPerPixel = 4;
        copyFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
        break;
    case ETextureFormat::R16G16B16A16_FLOAT:
        bytesPerPixel = 8;
        copyFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        break;
    case ETextureFormat::R32G32B32A32_FLOAT:
        bytesPerPixel = 16;
        copyFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
        break;
    case ETextureFormat::R11G11B10_UFLOAT:
        bytesPerPixel = 4;
        copyFormat = DXGI_FORMAT_R11G11B10_FLOAT;
        break;
    case ETextureFormat::R32_FLOAT:
    case ETextureFormat::D32_FLOAT:
        bytesPerPixel = 4;
        copyFormat = DXGI_FORMAT_R32_FLOAT;
        break;
    default:
        return EResult::InvalidArgument;
    }

    const uint64 copyRowBytes64 = static_cast<uint64>(width) * bytesPerPixel;
    const uint64 requiredDstBytes = copyRowBytes64 * height;
    const uint64 rowPitch64 = (copyRowBytes64 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~static_cast<uint64>(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
    const uint64 totalBufferBytes64 = rowPitch64 * height;
    if (requiredDstBytes == 0 || static_cast<uint64>(dstBufferSize) < requiredDstBytes ||
        rowPitch64 > (std::numeric_limits<uint32>::max)() || totalBufferBytes64 > (std::numeric_limits<size_t>::max)())
        return EResult::InvalidArgument;

    const uint32 rowPitch = static_cast<uint32>(rowPitch64);
    const size_t totalBufferBytes = static_cast<size_t>(totalBufferBytes64);
    ComPtr<ID3D12Resource> readback;
    const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
    const auto bufferDesc = CD3DX12_RESOURCE_DESC::Buffer(totalBufferBytes64);
    if (FAILED(m_Device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)))) return EResult::Fail;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    if (FAILED(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
        FAILED(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) ||
        FAILED(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return EResult::Fail;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = sourceTexture->GetCurrentState();
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const bool transition = barrier.Transition.StateBefore != barrier.Transition.StateAfter;
    if (transition) list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = barrier.Transition.pResource;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    source.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = readback.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint.Offset = 0;
    destination.PlacedFootprint.Footprint.Format = copyFormat;
    destination.PlacedFootprint.Footprint.Width = width;
    destination.PlacedFootprint.Footprint.Height = height;
    destination.PlacedFootprint.Footprint.Depth = 1;
    destination.PlacedFootprint.Footprint.RowPitch = rowPitch;
    const D3D12_BOX region{ 0, 0, 0, width, height, 1 };
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, &region);
    if (transition)
    {
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
    }
    if (FAILED(list->Close())) return EResult::Fail;
    ID3D12CommandList* lists[] = { list.Get() };
    m_CommandQueue->ExecuteCommandLists(1, lists);
    if (FAILED(m_CommandQueue->Signal(fence.Get(), 1)) || FAILED(fence->SetEventOnCompletion(1, nullptr)))
        return EResult::Fail;
    if (FAILED(m_Device->GetDeviceRemovedReason()))
        return EResult::Fail;
    void* mapped = nullptr;
    const D3D12_RANGE readRange{ 0, totalBufferBytes };
    if (FAILED(readback->Map(0, &readRange, &mapped))) return EResult::Fail;
    auto* srcBytes = static_cast<const uint8_t*>(mapped);
    auto* dstBytes = static_cast<uint8_t*>(dstBuffer);
    const size_t copyRowBytes = static_cast<size_t>(copyRowBytes64);
    for (uint32 y = 0; y < height; ++y)
    {
        std::memcpy(dstBytes + (static_cast<size_t>(y) * copyRowBytes), srcBytes + (static_cast<size_t>(y) * rowPitch), copyRowBytes);
    }
    const D3D12_RANGE writeRange{ 0, 0 };
    readback->Unmap(0, &writeRange);
    return EResult::Success;
}

EResult DirectX12RHI::BlitTexture(RHITexture* src, RHITexture* dst)
{
    if (!src || !dst || !m_Device || !m_CommandQueue)
        return EResult::InvalidArgument;

    auto* dxSrc = static_cast<DirectX12Texture*>(src);
    auto* dxDst = static_cast<DirectX12Texture*>(dst);
    auto* srcRes = static_cast<ID3D12Resource*>(dxSrc->GetNativeHandle());
    auto* dstRes = static_cast<ID3D12Resource*>(dxDst->GetNativeHandle());

    if (!srcRes || !dstRes)
        return EResult::Fail;

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;

    if (FAILED(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
        FAILED(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) ||
        FAILED(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
    {
        return EResult::Fail;
    }

    D3D12_RESOURCE_BARRIER barriers[2] = {};
    barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barriers[0].Transition.pResource = srcRes;
    barriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barriers[0].Transition.StateBefore = dxSrc->GetCurrentState();
    barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;

    barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barriers[1].Transition.pResource = dstRes;
    barriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barriers[1].Transition.StateBefore = dxDst->GetCurrentState();
    barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;

    list->ResourceBarrier(2, barriers);
    list->CopyResource(dstRes, srcRes);

    barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barriers[0].Transition.StateAfter = dxSrc->GetCurrentState();

    barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;

    list->ResourceBarrier(2, barriers);
    dxDst->SetCurrentState(D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);

    if (FAILED(list->Close()))
        return EResult::Fail;

    ID3D12CommandList* lists[] = { list.Get() };
    m_CommandQueue->ExecuteCommandLists(1, lists);

    if (FAILED(m_CommandQueue->Signal(fence.Get(), 1)) || FAILED(fence->SetEventOnCompletion(1, nullptr)))
        return EResult::Fail;

    return EResult::Success;
}

EResult DirectX12RHI::CopyTexture(RHITexture* src, RHITexture* dst)
{
    if (!m_CommandList || !src || !dst)
        return EResult::InvalidArgument;

    auto* dxSrc = static_cast<DirectX12Texture*>(src);
    auto* dxDst = static_cast<DirectX12Texture*>(dst);
    auto* srcRes = static_cast<ID3D12Resource*>(dxSrc->GetNativeHandle());
    auto* dstRes = static_cast<ID3D12Resource*>(dxDst->GetNativeHandle());

    if (!srcRes || !dstRes)
        return EResult::Fail;

    const D3D12_RESOURCE_STATES srcBefore = dxSrc->GetCurrentState();
    const D3D12_RESOURCE_STATES dstBefore = dxDst->GetCurrentState();

    D3D12_RESOURCE_BARRIER barriers[2] = {};
    uint32 barrierCount = 0;

    if (srcBefore != D3D12_RESOURCE_STATE_COPY_SOURCE)
    {
        barriers[barrierCount].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[barrierCount].Transition.pResource = srcRes;
        barriers[barrierCount].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[barrierCount].Transition.StateBefore = srcBefore;
        barriers[barrierCount].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        ++barrierCount;
    }

    if (dstBefore != D3D12_RESOURCE_STATE_COPY_DEST)
    {
        barriers[barrierCount].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[barrierCount].Transition.pResource = dstRes;
        barriers[barrierCount].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[barrierCount].Transition.StateBefore = dstBefore;
        barriers[barrierCount].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        ++barrierCount;
    }

    if (barrierCount > 0)
        m_CommandList->ResourceBarrier(barrierCount, barriers);

    m_CommandList->CopyResource(dstRes, srcRes);

    barrierCount = 0;
    if (srcBefore != D3D12_RESOURCE_STATE_COPY_SOURCE)
    {
        barriers[barrierCount].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[barrierCount].Transition.pResource = srcRes;
        barriers[barrierCount].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[barrierCount].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barriers[barrierCount].Transition.StateAfter = srcBefore;
        ++barrierCount;
    }

    barriers[barrierCount].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barriers[barrierCount].Transition.pResource = dstRes;
    barriers[barrierCount].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barriers[barrierCount].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barriers[barrierCount].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    ++barrierCount;

    m_CommandList->ResourceBarrier(barrierCount, barriers);
    dxDst->SetCurrentState(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

    return EResult::Success;
}

#pragma region Buffer
RHIBuffer* DirectX12RHI::CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type)
{
    RHIBufferDesc desc = {};
    desc.bufferType = type;
    desc.size = size;
    desc.stride = stride;
    desc.initialData = data;

    const f64 uploadBefore = m_BufferUploadStats.UploadMilliseconds;
    const auto createStart = std::chrono::steady_clock::now();
    RHIBuffer* buffer = DirectX12Buffer::Create(this, desc);
    const f64 elapsed = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - createStart).count();
    // 업로드 시간은 따로 세므로 빼고 GPU 객체를 만든 시간만 더한다.
    m_BufferUploadStats.CreateMilliseconds += elapsed - (m_BufferUploadStats.UploadMilliseconds - uploadBefore);
    ++m_BufferUploadStats.CreateCount;
    return buffer;
}

RHIBuffer* DirectX12RHI::CreateVertexBuffer(void* data, uint32 size, uint32 stride)
{
    return CreateBuffer(data, size, stride, ERHIBufferType::Vertex);
}

RHIBuffer* DirectX12RHI::CreateIndexBuffer(void* data, uint32 size, uint32 stride)
{
    return CreateBuffer(data, size, stride, ERHIBufferType::Index);
}

EResult DirectX12RHI::UploadBufferData(RHIBuffer* buffer, const void* data, uint32 size, uint32 offset)
{
    if (!buffer || !data || size == 0 || !m_Device || !m_CommandQueue)
        return EResult::InvalidArgument;

    if (buffer->GetBufferType() == ERHIBufferType::Readback)
        return EResult::InvalidArgument;

    auto* dxBuffer = static_cast<DirectX12Buffer*>(buffer);
    auto* destination = static_cast<ID3D12Resource*>(dxBuffer->GetNativeHandle());
    if (!destination)
        return EResult::Fail;

    if (offset > dxBuffer->GetSize() || size > dxBuffer->GetSize() - offset)
        return EResult::InvalidArgument;

    if (void* mappedPtr = dxBuffer->GetMappedPointer())
    {
        std::memcpy(static_cast<uint8*>(mappedPtr) + offset, data, size);
        return EResult::Success;
    }

    if (m_FrameFailed)
        return EResult::Fail;

    const bool recordInFrame = m_FrameRecording && (m_CommandList != nullptr);

    const auto uploadStart = std::chrono::steady_clock::now();
    ComPtr<ID3D12Resource> uploadBuffer;
    UINT64 uploadOffset = 0;
    uint8* uploadMemory = nullptr;
    if (recordInFrame && AllocateFrameUpload(size, uploadBuffer, uploadOffset, uploadMemory))
    {
        std::memcpy(uploadMemory, data, size);
    }
    else if (recordInFrame)
    {
        auto& buffers = m_TextureUploadBuffers[m_CurrentBackBufferIndex];
        auto& cursor = m_TextureUploadCursors[m_CurrentBackBufferIndex];

        if (cursor == buffers.size())
            buffers.emplace_back();

        auto& cachedBuffer = buffers[cursor];
        if (!cachedBuffer || cachedBuffer->GetDesc().Width < size)
        {
            auto newBuffer = CreateTextureUploadBuffer(size);
            if (!newBuffer)
                return EResult::Fail;
            cachedBuffer = newBuffer;
        }

        uploadBuffer = cachedBuffer;
        ++cursor;
    }
    else
    {
        uploadBuffer = CreateTextureUploadBuffer(size);
        if (!uploadBuffer)
            return EResult::Fail;
    }

    if (!uploadMemory)
    {
        void* mapped = nullptr;
        D3D12_RANGE readRange = { 0, 0 };
        if (FAILED(uploadBuffer->Map(0, &readRange, &mapped)))
            return EResult::Fail;

        std::memcpy(mapped, data, size);
        uploadBuffer->Unmap(0, nullptr);
    }

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ID3D12GraphicsCommandList* copyList = nullptr;

    if (recordInFrame)
    {
        copyList = m_CommandList.Get();
    }
    else
    {
        if (FAILED(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))))
            return EResult::Fail;

        if (FAILED(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))))
            return EResult::Fail;

        if (FAILED(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
            return EResult::Fail;

        copyList = list.Get();
    }

    const D3D12_RESOURCE_STATES previousState = dxBuffer->GetCurrentState();
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = destination;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

    if (previousState != D3D12_RESOURCE_STATE_COPY_DEST)
    {
        barrier.Transition.StateBefore = previousState;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        copyList->ResourceBarrier(1, &barrier);
    }

    copyList->CopyBufferRegion(destination, offset, uploadBuffer.Get(), uploadOffset, size);

    D3D12_RESOURCE_STATES targetState = D3D12_RESOURCE_STATE_GENERIC_READ;
    if (dxBuffer->GetBufferType() == ERHIBufferType::Vertex)
        targetState = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    else if (dxBuffer->GetBufferType() == ERHIBufferType::Index)
        targetState = D3D12_RESOURCE_STATE_INDEX_BUFFER;

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = targetState;
    copyList->ResourceBarrier(1, &barrier);

    if (recordInFrame)
    {
        dxBuffer->SetCurrentState(targetState);
        m_BuffersTransitionedThisFrame.insert(buffer);
        ++m_BufferUploadStats.UploadCount;
        m_BufferUploadStats.UploadMilliseconds += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - uploadStart).count();
        return EResult::Success;
    }

    if (FAILED(list->Close()))
        return EResult::Fail;

    ID3D12CommandList* lists[] = { list.Get() };
    m_CommandQueue->ExecuteCommandLists(1, lists);

    if (FAILED(m_CommandQueue->Signal(fence.Get(), 1)))
    {
        ENGINE_LOG_ERROR("Buffer upload: CommandQueue signal failed.");
        return EResult::Fail;
    }
    if (FAILED(fence->SetEventOnCompletion(1, nullptr)))
    {
        ENGINE_LOG_ERROR("Buffer upload: Fence wait failed.");
        return EResult::Fail;
    }

    if (FAILED(m_Device->GetDeviceRemovedReason()))
        return EResult::Fail;

    dxBuffer->SetCurrentState(targetState);
    return EResult::Success;
}
#pragma endregion

#pragma region Texture
RHITexture* DirectX12RHI::CreateTextureFromFile(const char* filename)
{
    return nullptr;
}

RHITexture* DirectX12RHI::CreateTextureFromFile(const wchar* filename)
{
    return nullptr;
}

RHITexture* DirectX12RHI::CreateTexture(const RHITextureDesc& desc)
{
    DirectX12TextureDesc dxDesc{ desc };
    dxDesc.nativeHandle = nullptr; // Ensure native handle is null for new texture creation
    dxDesc.rtvHandle.ptr = 0; // Reset RTV handle
    dxDesc.initialState = D3D12_RESOURCE_STATE_COMMON; // Set initial state
    DirectX12Texture* texture = DirectX12Texture::Create(this, dxDesc);
    if (!texture)
        return nullptr;

    if (desc.data)
    {
        if (IsFailure(UploadTextureData(texture, desc)))
        {
            Safe_Release(texture);
            return nullptr;
        }
    }

    return texture;
}

RHITexture* DirectX12RHI::CreateTextureFromNativeHandle(void* nativeHandle)
{
    return nullptr;
}

void DirectX12RHI::ResetFrameUploadArena()
{
    // 이 백버퍼의 이전 프레임은 GPU 실행이 끝났다. 지난번에 쓰지 않은 구역은 돌려주고 하나만 남긴다.
    auto& arena = m_FrameUploadArenas[m_CurrentBackBufferIndex];
    size_t used = 0;
    for (const auto& chunk : arena)
        if (chunk.Used > 0) ++used;
    if (arena.size() > std::max<size_t>(used, 1)) arena.resize(std::max<size_t>(used, 1));
    for (auto& chunk : arena) chunk.Used = 0;
}

bool DirectX12RHI::AllocateFrameUpload(UINT64 size, ComPtr<ID3D12Resource>& outBuffer, UINT64& outOffset, uint8*& outMemory)
{
    if (size == 0 || size > FRAME_UPLOAD_CHUNK_SIZE) return false;

    // 앞 구역부터 채우므로 사용한 구역은 항상 앞에 모인다.
    auto& arena = m_FrameUploadArenas[m_CurrentBackBufferIndex];
    const UINT64 alignedSize = (size + 15) & ~UINT64{ 15 };
    for (auto& chunk : arena)
    {
        if (chunk.Used + alignedSize > FRAME_UPLOAD_CHUNK_SIZE) continue;
        outBuffer = chunk.Buffer;
        outOffset = chunk.Used;
        outMemory = chunk.Memory + chunk.Used;
        chunk.Used += alignedSize;
        return true;
    }

    FrameUploadChunk chunk;
    chunk.Buffer = CreateTextureUploadBuffer(FRAME_UPLOAD_CHUNK_SIZE);
    if (!chunk.Buffer) return false;

    void* mapped = nullptr;
    const D3D12_RANGE readRange = { 0, 0 };
    if (FAILED(chunk.Buffer->Map(0, &readRange, &mapped))) return false;
    chunk.Memory = static_cast<uint8*>(mapped); // 업로드 힙은 해제할 때까지 매핑해 둔다.
    chunk.Used = alignedSize;
    outBuffer = chunk.Buffer;
    outOffset = 0;
    outMemory = chunk.Memory;
    arena.push_back(std::move(chunk));
    return true;
}

ComPtr<ID3D12Resource> DirectX12RHI::CreateTextureUploadBuffer(UINT64 size)
{
    ++m_BufferUploadStats.UploadHeapCount;
    if (!m_Device || size == 0)
        return {};

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC bufferDesc = {};
    bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width = size;
    bufferDesc.Height = 1;
    bufferDesc.DepthOrArraySize = 1;
    bufferDesc.MipLevels = 1;
    bufferDesc.SampleDesc.Count = 1;
    bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> buffer;

    const HRESULT result = m_Device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buffer));

    if (FAILED(result))
        return {};

    return buffer;
}

EResult DirectX12RHI::UploadTextureData(RHITexture* texture, const RHITextureDesc& desc, uint32 dstX, uint32 dstY)
{
    if (!texture || !desc.data || !m_Device || !m_CommandQueue)
        return EResult::InvalidArgument;

    const bool recordInFrame = m_FrameRecording;

    // 렌더 패스가 열려 있으면 복사 명령을 기록할 수 없다. 원인을 바로 알 수 있도록 텍스처당 한 번 로그를 남긴다.
    if (recordInFrame && m_CommandList && m_CurrentRenderPass && !m_FrameFailed &&
        m_PassUploadRejectedLogged.insert(texture).second)
    {
        ENGINE_LOG_ERROR("UploadTextureData rejected inside render pass {} ({}x{}, {} mips, format {}): textures cannot be uploaded while a render pass is open. Call EnsureResident() on the Texture during the submit stage, before the pass lambda runs.",
            m_CurrentRenderPass->GetID(), desc.width, desc.height, desc.mipLevels, static_cast<int>(desc.format));
    }

    if (m_FrameFailed ||
        (recordInFrame && (!m_CommandList || m_CurrentRenderPass)))
        return EResult::Fail;

    const bool is3D = (desc.dimension == ETextureDimension::Texture3D);
    const bool isCube = (desc.dimension == ETextureDimension::TextureCube);
    const bool isArray = (desc.dimension == ETextureDimension::Texture2DArray); // 큐브처럼 슬라이스별 전체 업로드
    const uint32 depth = is3D ? desc.depth : 1;
    const uint32 arraySlices = is3D ? 1 : desc.arraySize;

    const bool isBlockCompressed = IsBlockCompressed(desc.format);
    const bool isSupportedFormat = (desc.format == ETextureFormat::R8_UNORM ||
                                    desc.format == ETextureFormat::R8G8B8A8_UNORM ||
                                    desc.format == ETextureFormat::R8G8B8A8_UNORM_SRGB ||
                                    desc.format == ETextureFormat::B8G8R8A8_UNORM ||
                                    desc.format == ETextureFormat::B8G8R8A8_UNORM_SRGB ||
                                    desc.format == ETextureFormat::R16G16_FLOAT ||
                                    desc.format == ETextureFormat::R16G16B16A16_FLOAT ||
                                    desc.format == ETextureFormat::R32_FLOAT ||
                                    desc.format == ETextureFormat::R32G32_FLOAT ||
                                    desc.format == ETextureFormat::R32G32B32A32_FLOAT ||
                                    isBlockCompressed);
    const bool isValidDimension = (desc.dimension == ETextureDimension::Texture2D && desc.arraySize == 1) ||
                                  (is3D && desc.arraySize == 1) ||
                                  (isCube && desc.arraySize == 6) ||
                                  (isArray && desc.arraySize > 1);
    if (!isSupportedFormat ||
        !isValidDimension ||
        desc.mipLevels == 0 ||
        depth == 0 ||
        desc.sampleCount != ETextureSampleCount::TextureSampleCount1 ||
        desc.width == 0 ||
        desc.height == 0)
    {
        return EResult::InvalidArgument;
    }

    if (is3D && (desc.mipLevels != 1 || isBlockCompressed))
    {
        return EResult::InvalidArgument;
    }

    // 부분 업로드는 단일 밉(mipLevels == 1)이며 비압축 2D 포맷일 때만 지원
    if ((dstX != 0 || dstY != 0) && (desc.mipLevels > 1 || isBlockCompressed || isCube || isArray))
    {
        return EResult::InvalidArgument;
    }

    auto* dxTexture = static_cast<DirectX12Texture*>(texture);
    auto* destination = static_cast<ID3D12Resource*>(dxTexture->GetNativeHandle());

    if (!destination)
        return EResult::Fail;

    // 1. 목적지 범위를 검사하고 전송 영역의 업로드 배치를 계산합니다.
    const D3D12_RESOURCE_DESC resourceDesc = destination->GetDesc();
    const auto expectedDimension = is3D
        ? D3D12_RESOURCE_DIMENSION_TEXTURE3D
        : D3D12_RESOURCE_DIMENSION_TEXTURE2D;

    if (resourceDesc.Dimension != expectedDimension ||
        dxTexture->GetFormat() != desc.format ||
        resourceDesc.MipLevels != desc.mipLevels ||
        resourceDesc.SampleDesc.Count != 1 ||
        (!is3D && resourceDesc.DepthOrArraySize != arraySlices) ||
        UINT64(dstX) + desc.width > resourceDesc.Width ||
        UINT64(dstY) + desc.height > resourceDesc.Height)
    {
        return EResult::InvalidArgument;
    }

    if ((desc.mipLevels > 1 || isCube || isArray) && (desc.width != resourceDesc.Width || desc.height != resourceDesc.Height))
    {
        return EResult::InvalidArgument;
    }

    // 이번 부분 업로드는 2D만 지원합니다. 기존 3D 전체 업로드는 유지합니다.
    if (is3D && (dstX != 0 || dstY != 0 ||
        desc.width != resourceDesc.Width ||
        desc.height != resourceDesc.Height ||
        depth != resourceDesc.DepthOrArraySize))
    {
        return EResult::InvalidArgument;
    }

    const UINT bytesPerPixel = isBlockCompressed ? 0 : GetUncompressedBytesPerPixel(desc.format);
    const UINT numSubresources = desc.mipLevels * arraySlices;

    D3D12_RESOURCE_DESC copyDesc = resourceDesc;
    copyDesc.Alignment = 0;
    copyDesc.Width = desc.width;
    copyDesc.Height = desc.height;
    copyDesc.DepthOrArraySize = static_cast<UINT16>(is3D ? depth : arraySlices);
    copyDesc.MipLevels = static_cast<UINT16>(desc.mipLevels);

    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(numSubresources);
    std::vector<UINT> numRows(numSubresources);
    std::vector<UINT64> rowSizesInBytes(numSubresources);
    UINT64 uploadBytes = 0;

    m_Device->GetCopyableFootprints(
        &copyDesc, 0, numSubresources, 0,
        footprints.data(), numRows.data(), rowSizesInBytes.data(), &uploadBytes);

    if (uploadBytes == 0 || uploadBytes == UINT64_MAX)
    {
        return EResult::Fail;
    }

    if (desc.mipLevels == 1)
    {
        UINT64 sourceRowBytes = 0;
        UINT expectedRows = 0;
        if (isBlockCompressed)
        {
            const UINT blockW = (desc.width + 3) / 4;
            const UINT blockH = (desc.height + 3) / 4;
            const UINT blockSize = GetBlockCompressedBlockSize(desc.format);
            sourceRowBytes = UINT64(blockW) * blockSize;
            expectedRows = blockH;
        }
        else
        {
            sourceRowBytes = UINT64(desc.width) * bytesPerPixel;
            expectedRows = desc.height;
        }

        if (numRows[0] != expectedRows ||
            rowSizesInBytes[0] != sourceRowBytes ||
            footprints[0].Footprint.Depth != depth)
        {
            return EResult::Fail;
        }
    }

    // 2. 프레임별 업로드 버퍼를 재사용합니다.
    ComPtr<ID3D12Resource> uploadBuffer;

    if (recordInFrame)
    {
        auto& buffers = m_TextureUploadBuffers[m_CurrentBackBufferIndex];
        auto& cursor = m_TextureUploadCursors[m_CurrentBackBufferIndex];

        if (cursor == buffers.size())
            buffers.emplace_back();

        auto& cachedBuffer = buffers[cursor];

        if (!cachedBuffer || cachedBuffer->GetDesc().Width < uploadBytes)
        {
            auto newBuffer = CreateTextureUploadBuffer(uploadBytes);
            if (!newBuffer)
                return EResult::Fail;

            cachedBuffer = newBuffer;
        }

        uploadBuffer = cachedBuffer;
        ++cursor;
    }
    else
    {
        uploadBuffer = CreateTextureUploadBuffer(uploadBytes);
        if (!uploadBuffer)
            return EResult::Fail;
    }

    // 3. CPU 픽셀 → 업로드 버퍼 (모든 배열 슬라이스, 밉 레벨 및 3D 슬라이스 순회)
    void* mapped = nullptr;
    D3D12_RANGE readRange = { 0, 0 };

    if (FAILED(uploadBuffer->Map(0, &readRange, &mapped)))
        return EResult::Fail;

    auto* mappedBase = static_cast<std::uint8_t*>(mapped);
    const auto* src = static_cast<const std::uint8_t*>(desc.data);
    UINT64 srcOffset = 0;

    for (UINT slice = 0; slice < arraySlices; ++slice)
    {
        for (UINT mip = 0; mip < desc.mipLevels; ++mip)
        {
            const UINT subresource = slice * desc.mipLevels + mip;
            const UINT curW = (std::max)(1u, desc.width >> mip);
            const UINT curH = (std::max)(1u, desc.height >> mip);
            const UINT curDepth = is3D ? (std::max)(1u, depth >> mip) : 1;
            const auto& fp = footprints[subresource];

            UINT64 sourceRowBytes = 0;
            UINT64 sourceRowCount = 0;
            if (isBlockCompressed)
            {
                const UINT blockW = (curW + 3) / 4;
                const UINT blockH = (curH + 3) / 4;
                const UINT blockSize = GetBlockCompressedBlockSize(desc.format);
                sourceRowBytes = UINT64(blockW) * blockSize;
                sourceRowCount = blockH;
            }
            else
            {
                sourceRowBytes = UINT64(curW) * bytesPerPixel;
                sourceRowCount = curH;
            }

            const SIZE_T slicePitchDst = SIZE_T(fp.Footprint.RowPitch) * fp.Footprint.Height;
            const SIZE_T slicePitchSrc = SIZE_T(sourceRowBytes) * sourceRowCount;
            if (desc.dataSize > 0 && srcOffset + slicePitchSrc * curDepth > desc.dataSize)
            {
                uploadBuffer->Unmap(0, nullptr);
                return EResult::InvalidArgument;
            }

            auto* dstSub = mappedBase + fp.Offset;
            for (UINT z = 0; z < curDepth; ++z)
            {
                auto* dstSlice = dstSub + z * slicePitchDst;
                const auto* srcSlice = src + srcOffset + z * slicePitchSrc;

                for (UINT y = 0; y < numRows[subresource]; ++y)
                {
                    std::memcpy(
                        dstSlice + SIZE_T(y) * fp.Footprint.RowPitch,
                        srcSlice + SIZE_T(y) * sourceRowBytes,
                        static_cast<SIZE_T>(sourceRowBytes));
                }
            }

            srcOffset += slicePitchSrc * curDepth;
        }
    }

    uploadBuffer->Unmap(0, nullptr);

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ID3D12GraphicsCommandList* copyList = nullptr;

    if (recordInFrame)
    {
        copyList = m_CommandList.Get();
    }
    else
    {
        if (FAILED(m_Device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))))
            return EResult::Fail;

        if (FAILED(m_Device->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))))
            return EResult::Fail;

        if (FAILED(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
            return EResult::Fail;

        copyList = list.Get();
    }

    // 5. 텍스처를 복사 대상 상태로 전환
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = destination;
    barrier.Transition.Subresource =
        D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

    const auto previousState = dxTexture->GetCurrentState();

    if (previousState != D3D12_RESOURCE_STATE_COPY_DEST)
    {
        barrier.Transition.StateBefore = previousState;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        copyList->ResourceBarrier(1, &barrier);
    }

    // 6. 업로드 버퍼 → 텍스처 (모든 서브리소스 복사)
    for (UINT slice = 0; slice < arraySlices; ++slice)
    {
        for (UINT mip = 0; mip < desc.mipLevels; ++mip)
        {
            const UINT subresource = slice * desc.mipLevels + mip;
            D3D12_TEXTURE_COPY_LOCATION sourceLoc = {};
            sourceLoc.pResource = uploadBuffer.Get();
            sourceLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            sourceLoc.PlacedFootprint = footprints[subresource];

            D3D12_TEXTURE_COPY_LOCATION targetLoc = {};
            targetLoc.pResource = destination;
            targetLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            targetLoc.SubresourceIndex = subresource;

            copyList->CopyTextureRegion(&targetLoc, (subresource == 0 ? dstX : 0), (subresource == 0 ? dstY : 0), 0, &sourceLoc, nullptr);
        }
    }

    // 7. 셰이더(VS/PS)에서 읽을 수 있도록 전환
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;

    copyList->ResourceBarrier(1, &barrier);

    if (recordInFrame)
    {
        // 프레임별 목록이 업로드 버퍼를 소유합니다.
        dxTexture->SetCurrentState(D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        return EResult::Success;
    }

    if (FAILED(list->Close()))
        return EResult::Fail;

    // 8. 실행 및 완료 대기
    ID3D12CommandList* lists[] = { list.Get() };
    m_CommandQueue->ExecuteCommandLists(1, lists);

    if (FAILED(m_CommandQueue->Signal(fence.Get(), 1)))
    {
        ENGINE_LOG_ERROR("Texture upload: CommandQueue signal failed.");
        return EResult::Fail;
    }
    if (FAILED(fence->SetEventOnCompletion(1, nullptr)))
    {
        ENGINE_LOG_ERROR("Texture upload: Fence wait failed.");
        return EResult::Fail;
    }

    if (FAILED(m_Device->GetDeviceRemovedReason()))
        return EResult::Fail;

    dxTexture->SetCurrentState(D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);

    return EResult::Success;
}
#pragma endregion

#pragma region Pipeline
RHIPipeline* DirectX12RHI::CreatePipeline(const RHIPipelineDesc& desc)
{
    return DirectX12Pipeline::Create(this, desc);
}
#pragma endregion

#pragma region Sampler
RHISampler* DirectX12RHI::CreateSampler(const SamplerDesc& desc)
{
    return DirectX12Sampler::Create(this, desc);
}
#pragma endregion

#pragma region Shader
RHIShader* DirectX12RHI::CreateShader(const RHIShaderDesc& desc)
{
    return DirectX12Shader::Create(this, desc);
}
#pragma endregion
#pragma endregion

#pragma region Bind Resources
EResult DirectX12RHI::BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil)
{
    if (!renderTarget)
    {
        return BindRenderTargets(0, &renderTarget, depthStencil);
    }
    return BindRenderTargets(1, &renderTarget, depthStencil);
}

EResult DirectX12RHI::BindDepthSlice(RHITexture* depthStencil, uint32 sliceIndex)
{
    if (!m_CommandList || !depthStencil) return EResult::Fail;
    DirectX12Texture* dxDepthStencil = static_cast<DirectX12Texture*>(depthStencil);
    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = dxDepthStencil->GetDSVHandle(sliceIndex);
    m_CommandList->OMSetRenderTargets(0, nullptr, FALSE, &dsvHandle);
    return EResult::Success;
}

EResult DirectX12RHI::BindTexture(RHITexture* texture, uint32 slot)
{
    if (slot < MAX_TEXTURE_SLOTS && m_CurrentTextures[slot] == texture)
    {
        // 같은 텍스처가 슬롯에 유지되어 있더라도 중간에 UAV/RT/Copy/다른 파이프라인 상태로 바뀌었으면
        // ApplyShaderResources Fast Path가 배리어 전환을 건너뛰지 않도록 dirty로 표시한다.
        if (texture)
        {
            const bool isCompute = m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Compute;
            const D3D12_RESOURCE_STATES target = isCompute
                ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
                : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            if ((static_cast<DirectX12Texture*>(texture)->GetCurrentState() & target) != target)
            {
                if (slot < MAX_MATERIAL_TEXTURE_SLOTS)
                    m_MaterialSrvDirty = true;
                else
                    m_PassSrvDirty = true;
            }
        }
        return EResult::Success;
    }
    const EResult result = RHI::BindTexture(texture, slot);
    if (IsSuccess(result))
    {
        if (slot < MAX_MATERIAL_TEXTURE_SLOTS)
            m_MaterialSrvDirty = true;
        else
            m_PassSrvDirty = true;

        // 레거시 슬롯 0..3 바인딩을 루트 상수 기본 슬롯에도 투명하게 반영(명시적 SetBindlessRootConstants 미사용 시).
        if (!m_ExplicitBindlessConstants && slot < MAX_BINDLESS_ROOT_CONSTANTS)
        {
            const uint32 bindlessIdx = m_BoundBindlessTextureIndices[slot];
            if (m_BindlessRootConstants[slot] != bindlessIdx)
            {
                m_BindlessRootConstants[slot] = bindlessIdx;
                m_BindlessGraphicsConstantsDirty = true;
                m_BindlessComputeConstantsDirty = true;
            }
        }
    }
    return result;
}

EResult DirectX12RHI::BindStorageBuffer(RHIBuffer* buffer, uint32 slot)
{
    if (slot < MAX_STORAGE_BUFFERS && m_StorageBuffers[slot] == buffer)
        return EResult::Success;
    const EResult result = RHI::BindStorageBuffer(buffer, slot);
    if (IsSuccess(result))
    {
        m_PassSrvDirty = true;
        if (buffer && m_BindlessSupported)
        {
            const uint32 idx = static_cast<const DirectX12Buffer*>(buffer)->GetBindlessDescriptorIndex();
            m_BoundBindlessStorageBufferIndices[slot] = (idx == UINT32_MAX) ? INVALID_BINDLESS_INDEX : idx;
        }
    }
    return result;
}

EResult DirectX12RHI::BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot)
{
    if (!m_CommandList || !texture || !sampler || slot >= MAX_TEXTURE_SLOTS)
        return EResult::InvalidArgument;

    if (IsFailure(BindTexture(texture, slot)))
        return EResult::Fail;

    // 표는 ApplyShaderResources(BindSamplerTables)에서 확정한다. 여기서는 슬롯 설정만 기록한다.
    // 재질 t0-t7은 같은 번호의 s0-s7에 기록한다. 재질 t8 이상은 s0(슬롯 0의 샘플러)을 함께 쓰므로 바꾸지 않는다.
    // 패스 셰이더는 s0(space3)만 선언하고 지금까지 "마지막으로 묶은 샘플러 = s0"으로 동작했으므로 패스 슬롯은 모두 s0에 기록한다.
    const uint32 group = slot < MAX_MATERIAL_TEXTURE_SLOTS ? 0 : 1;
    const uint32 index = group == 0 ? slot : 0;
    if (index >= SAMPLER_TABLE_SIZE) return EResult::Success;
    const D3D12_SAMPLER_DESC& desc = static_cast<DirectX12Sampler*>(sampler)->GetD3D12Desc();
    if (std::memcmp(&m_BoundSamplers[group][index], &desc, sizeof(desc)) != 0)
    {
        m_BoundSamplers[group][index] = desc;
        m_BoundSamplerTables[group] = UINT32_MAX;
    }
    return EResult::Success;
}

EResult DirectX12RHI::BindMaterialSampler(RHISampler* sampler, uint32 samplerRegister)
{
    if (!sampler || samplerRegister >= SAMPLER_TABLE_SIZE)
        return EResult::InvalidArgument;
    const D3D12_SAMPLER_DESC& desc = static_cast<DirectX12Sampler*>(sampler)->GetD3D12Desc();
    if (std::memcmp(&m_BoundSamplers[0][samplerRegister], &desc, sizeof(desc)) != 0)
    {
        m_BoundSamplers[0][samplerRegister] = desc;
        m_BoundSamplerTables[0] = UINT32_MAX;
    }
    return EResult::Success;
}

EResult DirectX12RHI::BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil)
{
    if (!m_CommandList) return EResult::Fail;
    if (count > MAX_RENDER_TARGET_COUNT) return EResult::InvalidArgument;
    for (uint32 i = 0; i < 2; ++i)
        m_DiagnosticBoundColors[i] = renderTargets && i < count && renderTargets[i]
            ? reinterpret_cast<uintptr_t>(renderTargets[i]->GetNativeHandle()) : 0;
    //Clear RenderTarget
    if (count == 0 || renderTargets == nullptr)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = {};
        D3D12_CPU_DESCRIPTOR_HANDLE* pDsvHandle = nullptr;
        if (depthStencil)
        {
            DirectX12Texture* dxDepthStencil = static_cast<DirectX12Texture*>(depthStencil);
            pDsvHandle = &dsvHandle;
            dsvHandle = dxDepthStencil->GetDSVHandle();
        }
        m_CommandList->OMSetRenderTargets(0, nullptr, FALSE, pDsvHandle);
        return EResult::Success;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandles[MAX_RENDER_TARGET_COUNT] = {};
    for (uint32 i = 0; i < count; ++i)
    {
        DirectX12Texture* dxTex = static_cast<DirectX12Texture*>(renderTargets[i]);
        rtvHandles[i] = dxTex->GetRTVHandle();
    }
    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = {};
    if (depthStencil)
    {
        DirectX12Texture* dxDepthStencil = static_cast<DirectX12Texture*>(depthStencil);
        dsvHandle = dxDepthStencil->GetDSVHandle();
    }
    m_CommandList->OMSetRenderTargets(
        count,
        rtvHandles,
        FALSE,
        depthStencil ? &dsvHandle : nullptr);
    return EResult::Success;
}

EResult DirectX12RHI::BindShader(RHIShader* shader)
{
    return EResult::Success;
}
EResult DirectX12RHI::BindPipeline(RHIPipeline* pipeline)
{
    if (!m_CommandList || !pipeline)
        return EResult::Fail;

    const bool typeChanged = !m_CurrentPipeline || (m_CurrentPipeline->GetPipelineType() != pipeline->GetPipelineType());
    if (m_CurrentPipeline == pipeline && !typeChanged)
        return EResult::Success;

    ID3D12PipelineState* pipelineState = static_cast<ID3D12PipelineState*>(pipeline->GetNativeHandle());
    if (!pipelineState)
        return EResult::Fail;

    m_CommandList->SetPipelineState(pipelineState);

    const bool isCompute = (pipeline->GetPipelineType() == EPipelineType::Compute);
    if (isCompute)
    {
        m_CommandList->SetComputeRootSignature(m_GlobalRootSignature.Get());
        m_BindlessComputeTablesBound = false;
    }
    else
    {
        m_CommandList->SetGraphicsRootSignature(m_GlobalRootSignature.Get());
        m_BindlessGraphicsTablesBound = false;
        D3D_PRIMITIVE_TOPOLOGY dxTopo = ToD3D12PrimitiveTopology(pipeline->GetTopology());
        m_CommandList->IASetPrimitiveTopology(dxTopo);
    }

    m_CurrentPipeline = pipeline;
    EnsureBindlessRootTablesBound(isCompute);
    if (typeChanged)
    {
        m_MaterialSrvDirty = true;
        m_PassSrvDirty = true;
        m_ComputeUavDirty = true;
        m_BindlessGraphicsConstantsDirty = true;
        m_BindlessComputeConstantsDirty = true;
    }
    return EResult::Success;
}
EResult DirectX12RHI::BindSampler(RHISampler* sampler)
{
    if (!m_CommandList || !sampler)
        return EResult::Fail;
    // 이전과 같은 대상: Compute는 재질 표 s0(space1), 그래픽스는 패스 표 s0(space3).
    const bool isCompute = m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Compute;
    const uint32 group = isCompute ? 0 : 1;
    const D3D12_SAMPLER_DESC& desc = static_cast<DirectX12Sampler*>(sampler)->GetD3D12Desc();
    if (std::memcmp(&m_BoundSamplers[group][0], &desc, sizeof(desc)) != 0)
    {
        m_BoundSamplers[group][0] = desc;
        m_BoundSamplerTables[group] = UINT32_MAX;
    }
    return EResult::Success;
}
EResult DirectX12RHI::BindConstantRangeBuffer(void* arg, uint32 slot, uint32 offset, uint32 size)
{
    return EResult();
}
EResult DirectX12RHI::BindInstanceBuffer(RHIBuffer* buffer, uint32 offset)
{
    if (!m_CommandList || !buffer) return EResult::InvalidArgument;

    auto* resource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
    if (!resource) return EResult::Fail;

    const D3D12_GPU_VIRTUAL_ADDRESS gpuAddress = resource->GetGPUVirtualAddress() + offset;
    m_CommandList->SetGraphicsRootShaderResourceView(4, gpuAddress);
    return EResult::Success;
}
EResult DirectX12RHI::BindDynamicVertexBuffer(uint32 slot, const void* data, uint32 vertexCount, uint32 stride)
{
    if (slot >= MAX_BUFFER_SLOTS || !data || vertexCount == 0 || stride == 0 || vertexCount > UINT32_MAX / stride)
        return EResult::InvalidArgument;

    RHIBuffer* ringBuffer = nullptr;
    uint32 offset = 0;
    const uint32 size = vertexCount * stride;
    if (const EResult result = CopyToDynamicRingBuffer(data, size, ringBuffer, offset); IsFailure(result))
        return result;

    Safe_Release(m_VertexBuffers[slot]);
    m_VertexBuffers[slot] = ringBuffer;
    Safe_AddRef(m_VertexBuffers[slot]);
    m_DynamicVertexBindings[slot] = { offset, size, stride, true };
    m_NumVertexBuffersBound = std::max(m_NumVertexBuffersBound, slot + 1);
    return EResult::Success;
}

D3D12_VERTEX_BUFFER_VIEW DirectX12RHI::GetBoundVertexBufferView(uint32 slot) const
{
    auto* buffer = static_cast<DirectX12Buffer*>(m_VertexBuffers[slot]);
    if (!buffer) return {};

    const DynamicVertexBinding& binding = m_DynamicVertexBindings[slot];
    if (!binding.isActive) return buffer->GetVertexBufferView();

    // 링 버퍼는 업로드 힙(GENERIC_READ)이므로 상태 전환 없이 정점 버퍼로 읽을 수 있다.
    auto* resource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
    if (!resource) return {};
    return { resource->GetGPUVirtualAddress() + binding.offset, binding.size, binding.stride };
}
EResult DirectX12RHI::BindComputeStorageBuffer(RHIBuffer* buffer, uint32 slot)
{
    if (!m_CommandList || !m_FrameRecording || !buffer)
        return EResult::Fail;
    auto* resource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
    if (!resource)
        return EResult::Fail;
    const uint32 rootParamIndex = 9 + slot;
    if (rootParamIndex > 10)
        return EResult::InvalidArgument;
    m_CommandList->SetComputeRootUnorderedAccessView(rootParamIndex, resource->GetGPUVirtualAddress());
    return EResult::Success;
}
EResult DirectX12RHI::BindComputeStorageTexture(RHITexture* texture, uint32 slot, uint32 mip)
{
    if (!m_CommandList || !m_FrameRecording)
        return EResult::Fail;
    if (slot >= UAV_TABLE_SIZE || (texture && mip >= texture->GetMipLevels()))
        return EResult::InvalidArgument;
    if (texture && !HasFlag(texture->GetUsage(), ETextureUsage::ComputeReadWrite))
    {
        ENGINE_LOG_ERROR("Compute storage texture requires ETextureUsage::ComputeReadWrite.");
        return EResult::InvalidArgument;
    }
    m_ComputeStorageTextures[slot] = texture;
    m_ComputeStorageTextureMips[slot] = mip;
    if (texture && m_BindlessSupported)
        (void)GetBindlessUAVIndex(texture, mip);
    m_ComputeUavDirty = true;
    return EResult::Success;
}
#pragma endregion

#pragma region RenderPass
EResult  DirectX12RHI::BeginRenderPass(RenderPass* renderPass)
{
    if (!m_CommandList || !renderPass) return EResult::Fail;
    if (m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Compute)
        m_CurrentPipeline = nullptr;
    for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
    {
        if (IsFailure(BindTexture(nullptr, slot)))
            return EResult::Fail;
    }
    RHITexture* renderTargets[MAX_RENDER_TARGET_COUNT] = {};
    uint32 renderTargetCount = 0;
    RHITexture* depthTarget = nullptr;
    const uint32 requestedRenderTargetCount = renderPass->GetRenderTargetCount();
    if (requestedRenderTargetCount > MAX_RENDER_TARGET_COUNT)
        return EResult::InvalidArgument;
    if (requestedRenderTargetCount == 0 && renderPass->GetDepthStencilName().empty())
    {
        if (m_BackBuffer) renderTargets[renderTargetCount++] = m_BackBuffer;
    }
    else
    {
        for (uint32 i = 0; i < requestedRenderTargetCount; ++i)
        {
            RenderTarget* rt = RenderTargetManager::Get().GetRenderTarget(renderPass->GetRenderTargetName(i));
            if (rt && rt->GetTexture()) renderTargets[renderTargetCount++] = rt->GetTexture();
        }
    }
    if (!renderPass->GetDepthStencilName().empty())
    {
        RenderTarget* ds = RenderTargetManager::Get().GetRenderTarget(renderPass->GetDepthStencilName());
        if (ds && ds->GetTexture()) depthTarget = ds->GetTexture();
    }
    D3D12_RESOURCE_BARRIER barriers[MAX_RENDER_TARGET_COUNT + 1] = {};
    uint32 barrierCount = 0;
    for (uint32 i = 0; i < renderTargetCount; ++i)
    {
        DirectX12Texture* dxTex = static_cast<DirectX12Texture*>(renderTargets[i]);
        if (dxTex->GetCurrentState() != D3D12_RESOURCE_STATE_RENDER_TARGET)
        {
            D3D12_RESOURCE_BARRIER& barrier = barriers[barrierCount++];
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = static_cast<ID3D12Resource*>(dxTex->GetNativeHandle());
            barrier.Transition.StateBefore = dxTex->GetCurrentState();
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            dxTex->SetCurrentState(D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
    }
    if (depthTarget)
    {
        DirectX12Texture* dxDepth = static_cast<DirectX12Texture*>(depthTarget);
        if (dxDepth->GetCurrentState() != D3D12_RESOURCE_STATE_DEPTH_WRITE)
        {
            D3D12_RESOURCE_BARRIER& barrier = barriers[barrierCount++];
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = static_cast<ID3D12Resource*>(dxDepth->GetNativeHandle());
            barrier.Transition.StateBefore = dxDepth->GetCurrentState();
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            dxDepth->SetCurrentState(D3D12_RESOURCE_STATE_DEPTH_WRITE);
        }
    }
    if (barrierCount > 0)
    {
        m_CommandList->ResourceBarrier(barrierCount, barriers);
    }
    const EResult bindResult = BindRenderTargets(renderTargetCount, renderTargets, depthTarget);
    if (IsFailure(bindResult))
    {
        ENGINE_LOG_ERROR("BeginRenderPass: BindRenderTargets failed for pass: {}", renderPass->GetID());
        return bindResult;
    }
    if (renderPass->GetLoadOperation() == ERenderPassLoadOperation::RPLO_Clear)
    {
        for (uint32 i = 0; i < renderTargetCount; ++i)
        {
            RHITexture* tex = renderTargets[i];
            vec4 clearColor = tex->GetClearColor();
            if (renderPass->HasOverrideClearColor())
                clearColor = renderPass->GetOverrideClearColor();
            ClearRenderTarget(tex, clearColor);
        }
    }
    if (depthTarget && renderPass->GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Clear)
    {
        ClearDepthStencil(depthTarget, 1.0f, 0);
    }
    m_CurrentRenderPass = renderPass;
    m_CurrentPassOutputCount = 0;
    for (uint32 i = 0; i < renderTargetCount; ++i)
        m_CurrentPassOutputTextures[m_CurrentPassOutputCount++] = renderTargets[i];
    if (depthTarget)
        m_CurrentPassOutputTextures[m_CurrentPassOutputCount++] = depthTarget;
    m_MaterialSrvDirty = true;
    m_PassSrvDirty = true;
    m_ExplicitBindlessConstants = false;
    return EResult::Success;
}
EResult DirectX12RHI::EndRenderPass()
{
    if (!m_CommandList) return EResult::Fail;
    if (!m_CurrentRenderPass) return EResult::Success;
    if (IsFailure(BindRenderTarget(nullptr, nullptr)))
        return EResult::Fail;
    D3D12_RESOURCE_BARRIER barriers[MAX_RENDER_TARGET_COUNT] = {};
    uint32 barrierCount = 0;
    const uint32 rtCount = std::min<uint32>(m_CurrentRenderPass->GetRenderTargetCount(), MAX_RENDER_TARGET_COUNT);
    for (uint32 i = 0; i < rtCount; ++i)
    {
        const wstring& name = m_CurrentRenderPass->GetRenderTargetName(i);
        RenderTarget* rt = RenderTargetManager::Get().GetRenderTarget(name);
        if (!rt || !rt->GetTexture()) return EResult::Fail;
        auto* texture = static_cast<DirectX12Texture*>(rt->GetTexture());
        if (!HasFlag(texture->GetUsage(), ETextureUsage::Sampler)) continue;
        const D3D12_RESOURCE_STATES before = texture->GetCurrentState();
        if ((before & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) != 0) continue;
        D3D12_RESOURCE_BARRIER& barrier = barriers[barrierCount++];
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        texture->SetCurrentState(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (rtCount == 0 && !m_CurrentRenderPass->GetDepthStencilName().empty())
    {
        if (RenderTarget* ds = RenderTargetManager::Get().GetRenderTarget(m_CurrentRenderPass->GetDepthStencilName()))
        {
            if (auto* depthTex = static_cast<DirectX12Texture*>(ds->GetTexture());
                depthTex && HasFlag(depthTex->GetUsage(), ETextureUsage::Sampler))
            {
                const D3D12_RESOURCE_STATES before = depthTex->GetCurrentState();
                // 차폐 깊이는 바인드리스로 정점(적설 변위)과 픽셀(표면 퇴적)에서 함께 읽는다.
                const auto depthRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                if ((before & depthRead) != depthRead)
                {
                    D3D12_RESOURCE_BARRIER& barrier = barriers[barrierCount++];
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = static_cast<ID3D12Resource*>(depthTex->GetNativeHandle());
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    barrier.Transition.StateBefore = before;
                    barrier.Transition.StateAfter = depthRead;
                    depthTex->SetCurrentState(depthRead);
                }
            }
        }
    }
    if (barrierCount > 0)
        m_CommandList->ResourceBarrier(barrierCount, barriers);
    m_CurrentRenderPass = nullptr;
    m_CurrentPassOutputCount = 0;
    m_MaterialSrvDirty = true;
    m_PassSrvDirty = true;
    m_ExplicitBindlessConstants = false;
    return EResult::Success;
}
EResult DirectX12RHI::ClearRenderPass()
{
    return EndRenderPass();
}
#pragma endregion

#pragma region Clear 
EResult DirectX12RHI::ClearRenderTarget(RHITexture* renderTarget, vec4 color)
{
    if (!m_CommandList || !renderTarget) return EResult::Fail;
    DirectX12Texture* dxTex = static_cast<DirectX12Texture*>(renderTarget);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = dxTex->GetRTVHandle();
    if (rtvHandle.ptr == 0)
    {
        ENGINE_LOG_ERROR("ClearRenderTarget: RTV descriptor handle is null.");
        return EResult::Fail;
    }

    f32 clearColor[4] = { color.x, color.y, color.z, color.w };
    m_CommandList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);
    return EResult::Success;
}

EResult DirectX12RHI::ClearDepthStencil(RHITexture* depthStencil, f32 depth, uint8 stencil)
{
    if (!m_CommandList || !depthStencil) return EResult::Fail;
    DirectX12Texture* dxTex = static_cast<DirectX12Texture*>(depthStencil);
    const DXGI_FORMAT format = ToDXGIFormat(dxTex->GetFormat());
    const D3D12_CLEAR_FLAGS clearFlags = (format == DXGI_FORMAT_D24_UNORM_S8_UINT)
        ? (D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL)
        : D3D12_CLEAR_FLAG_DEPTH;

    if (dxTex->GetDimension() == ETextureDimension::TextureCube)
    {
        for (uint32 slice = 0; slice < 6; ++slice)
        {
            D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = dxTex->GetDSVHandle(slice);
            m_CommandList->ClearDepthStencilView(dsvHandle, clearFlags, depth, stencil, 0, nullptr);
        }
        return EResult::Success;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = dxTex->GetDSVHandle();
    m_CommandList->ClearDepthStencilView(dsvHandle, clearFlags, depth, stencil, 0, nullptr);
    return EResult::Success;
}

EResult DirectX12RHI::ClearDepthSlice(RHITexture* depthStencil, uint32 sliceIndex, f32 depth, uint8 stencil)
{
    if (!m_CommandList || !depthStencil) return EResult::Fail;
    DirectX12Texture* dxTex = static_cast<DirectX12Texture*>(depthStencil);
    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = dxTex->GetDSVHandle(sliceIndex);
    const DXGI_FORMAT format = ToDXGIFormat(dxTex->GetFormat());
    const D3D12_CLEAR_FLAGS clearFlags = (format == DXGI_FORMAT_D24_UNORM_S8_UINT)
        ? (D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL)
        : D3D12_CLEAR_FLAG_DEPTH;
    m_CommandList->ClearDepthStencilView(dsvHandle, clearFlags, depth, stencil, 0, nullptr);
    return EResult::Success;
}
#pragma endregion

#pragma region MyRegion
bool DirectX12RHI::CreatePlacedGeometryBuffer(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES initialState,
    ComPtr<ID3D12Resource>& outResource, GpuHeapAllocation& outAllocation)
{
    if (!m_Device || desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || desc.Width == 0 || desc.Width > MAX_PLACED_GEOMETRY_SIZE)
        return false;

    const auto pageCount = static_cast<uint32>((desc.Width + GEOMETRY_HEAP_PAGE_SIZE - 1) / GEOMETRY_HEAP_PAGE_SIZE);
    auto allocation = m_GeometryPages.Allocate(pageCount);
    if (!allocation)
    {
        D3D12_HEAP_DESC heapDesc = {};
        heapDesc.SizeInBytes = GEOMETRY_HEAP_SIZE;
        heapDesc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        heapDesc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS; // Heap Tier 1 장치도 지원한다.
        ComPtr<ID3D12Heap> heap;
        if (FAILED(m_Device->CreateHeap(&heapDesc, IID_PPV_ARGS(&heap))))
            return false;

        const uint32 index = m_GeometryPages.AddHeap();
        if (index >= m_GeometryHeaps.size()) m_GeometryHeaps.resize(index + 1);
        m_GeometryHeaps[index] = std::move(heap);
        ++m_BufferUploadStats.GeometryHeapCount;
        allocation = m_GeometryPages.Allocate(pageCount);
        if (!allocation) return false;
    }

    if (FAILED(m_Device->CreatePlacedResource(m_GeometryHeaps[allocation->Heap].Get(), UINT64(allocation->FirstPage) * GEOMETRY_HEAP_PAGE_SIZE,
        &desc, initialState, nullptr, IID_PPV_ARGS(&outResource))))
    {
        m_GeometryPages.Free(*allocation);
        return false;
    }
    outAllocation = *allocation;
    return true;
}

void DirectX12RHI::DeferRelease(ID3D12Object* object, const GpuHeapAllocation& heapAllocation)
{
    if (!object) return;

    m_DeferredReleases.emplace_back();
    auto& entry = m_DeferredReleases.back();
    entry.fenceValue = m_CurrentFenceValue + 1;
    entry.object = object;
    entry.heapAllocation = heapAllocation;
}

void DirectX12RHI::DeferDescriptorFree(DirectX12DescriptorAllocator* allocator, uint32 index)
{
    if (!allocator || index == UINT32_MAX) return;

    m_DeferredReleases.emplace_back();
    auto& entry = m_DeferredReleases.back();
    entry.fenceValue = m_CurrentFenceValue + 1;
    entry.descriptorAllocator = allocator;
    entry.descriptorIndex = index;
}

bool DirectX12RHI::GetDX12ImGuiInteropInfo(RHIDx12ImGuiInteropInfo& outInfo) const
{
    outInfo = {};
    if (!m_Device || !m_CommandQueue || !m_SrvAllocator || !m_SrvAllocator->GetHeap())
        return false;

    outInfo.Device = m_Device.Get();
    outInfo.CommandQueue = m_CommandQueue.Get();
    outInfo.SrvDescriptorHeap = m_SrvAllocator->GetHeap();
    outInfo.SrvDescriptorSize = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    outInfo.FramesInFlight = GetFrameResourceCount();
    return outInfo.SrvDescriptorSize > 0u;
}

bool DirectX12RHI::AllocateImGuiSrvDescriptor(uint64& outCpuHandle, uint64& outGpuHandle)
{
    outCpuHandle = 0ull;
    outGpuHandle = 0ull;
    if (!m_SrvAllocator)
        return false;

    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle{};
    uint32 index = 0u;
    if (!m_SrvAllocator->Allocate(cpuHandle, index))
        return false;

    outCpuHandle = static_cast<uint64>(cpuHandle.ptr);
    outGpuHandle = static_cast<uint64>(m_SrvAllocator->GetGPUHandle(index).ptr);
    return true;
}

void DirectX12RHI::FreeImGuiSrvDescriptor(uint64 cpuHandle)
{
    if (cpuHandle == 0ull || !m_Device || !m_SrvAllocator || !m_SrvAllocator->GetHeap())
        return;

    const uint32 descriptorSize = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (descriptorSize == 0u)
        return;

    const D3D12_CPU_DESCRIPTOR_HANDLE start = m_SrvAllocator->GetHeap()->GetCPUDescriptorHandleForHeapStart();
    if (cpuHandle < static_cast<uint64>(start.ptr))
        return;

    const uint64 delta = cpuHandle - static_cast<uint64>(start.ptr);
    if ((delta % descriptorSize) != 0ull)
        return;

    const uint64 index = delta / descriptorSize;
    if (index >= m_SrvAllocator->GetMaxCount())
        return;

    DeferDescriptorFree(m_SrvAllocator, static_cast<uint32>(index));
}

EResult DirectX12RHI::BeginImGuiBackbufferPass(std::span<RHITexture* const> sampledTextures, const vec4& clearColor)
{
    (void)clearColor;
    if (!m_CommandList || !m_BackBuffer || !m_SrvAllocator || !m_SrvAllocator->GetHeap())
        return EResult::Fail;

    auto* backBuffer = static_cast<DirectX12Texture*>(m_BackBuffer);
    if (backBuffer->GetCurrentState() != D3D12_RESOURCE_STATE_RENDER_TARGET)
    {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = static_cast<ID3D12Resource*>(backBuffer->GetNativeHandle());
        barrier.Transition.StateBefore = backBuffer->GetCurrentState();
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        m_CommandList->ResourceBarrier(1, &barrier);
        backBuffer->SetCurrentState(D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    m_ImGuiBarrierScratch.clear();
    m_ImGuiBarrierScratch.reserve(sampledTextures.size());
    for (RHITexture* tex : sampledTextures)
    {
        auto* dxTex = static_cast<DirectX12Texture*>(tex);
        if (!dxTex || !dxTex->GetNativeHandle())
            continue;
        const D3D12_RESOURCE_STATES before = dxTex->GetCurrentState();
        if ((before & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) != 0)
            continue;
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = static_cast<ID3D12Resource*>(dxTex->GetNativeHandle());
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        m_ImGuiBarrierScratch.push_back(barrier);
        dxTex->SetCurrentState(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (!m_ImGuiBarrierScratch.empty())
        m_CommandList->ResourceBarrier(static_cast<UINT>(m_ImGuiBarrierScratch.size()), m_ImGuiBarrierScratch.data());

    const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = backBuffer->GetRTVHandle();
    m_CommandList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);

    ID3D12DescriptorHeap* heaps[] = { m_SrvAllocator->GetHeap() };
    m_CommandList->SetDescriptorHeaps(1, heaps);
    return EResult::Success;
}

EResult DirectX12RHI::SignalFence(uint64& fenceValue)
{
    if (!m_CommandQueue || !m_Fence) return EResult::Fail;

    const uint64 nextValue = m_CurrentFenceValue + 1;
    if (FAILED(m_CommandQueue->Signal(m_Fence.Get(), nextValue)))
        return EResult::Fail;

    m_CurrentFenceValue = nextValue;
    fenceValue = nextValue;
    return EResult::Success;
}

EResult DirectX12RHI::WaitForFence(uint64 fenceValue)
{
    if (!m_Fence) return EResult::Fail;

    uint64 completedValue = m_Fence->GetCompletedValue();
    if (completedValue == UINT64_MAX) return EResult::Fail;

    if (completedValue < fenceValue)
    {
        if (FAILED(m_Fence->SetEventOnCompletion(fenceValue, m_FenceEvent)))
            return EResult::Fail;

        if (m_FenceEvent && ::WaitForSingleObject(m_FenceEvent, INFINITE) != WAIT_OBJECT_0)
            return EResult::Fail;

        completedValue = m_Fence->GetCompletedValue();
        if (completedValue == UINT64_MAX || completedValue < fenceValue)
            return EResult::Fail;
    }

    CollectDeferredReleases();
    return EResult::Success;
}

EResult DirectX12RHI::WaitForGPU()
{
    uint64 fenceValue = 0;
    const EResult result = SignalFence(fenceValue);
    if (IsFailure(result)) return result;

    return WaitForFence(fenceValue);
}

void DirectX12RHI::CollectDeferredReleases()
{
    if (!m_Fence) return;

    const uint64 completedValue = m_Fence->GetCompletedValue();
    if (completedValue == UINT64_MAX) return;

    std::vector<GpuHeapAllocation> releasedPages;
    std::erase_if(m_DeferredReleases, [completedValue, &releasedPages](const DeferredReleaseEntry& entry)
        {
            if (entry.fenceValue > completedValue) return false;

            if (entry.descriptorAllocator)
                entry.descriptorAllocator->Free(entry.descriptorIndex);
            if (entry.heapAllocation.IsValid())
                releasedPages.push_back(entry.heapAllocation);

            return true;
        });

    // 배치된 버퍼를 놓은 뒤에 페이지를 돌려준다. 빈 힙은 하나만 남긴다.
    for (const auto& pages : releasedPages)
    {
        if (!m_GeometryPages.Free(pages))
        {
            ENGINE_LOG_ERROR("Geometry heap pages were released twice. Heap: {}, page: {}", pages.Heap, pages.FirstPage);
            continue;
        }
        if (m_GeometryPages.IsHeapEmpty(pages.Heap) && m_GeometryPages.GetEmptyHeapCount() > 1 && m_GeometryPages.RemoveHeap(pages.Heap))
            m_GeometryHeaps[pages.Heap].Reset();
    }
}
#pragma endregion

#pragma region Pipeline Library
void DirectX12RHI::InitializePipelineLibrary()
{
    if (!m_Device) return;
    ComPtr<ID3D12Device1> device1;
    if (FAILED(m_Device.As(&device1)) || !device1)
    {
        ENGINE_LOG_WARN("ID3D12Device1 not supported. Pipeline Library disabled.");
        return;
    }
    const auto cacheDir = PlatformPath::GetProjectRoot() / ".bam" / "cache" / "shaders";
    const auto cachePath = cacheDir / "pipeline_v2.library";
    const auto namesPath = cacheDir / "pipeline_v2.names";
    std::error_code ec;
    const bool hasLibrary = std::filesystem::exists(cachePath, ec);
    const bool hasNames = std::filesystem::exists(namesPath, ec);
    // 둘 중 하나만 존재하면 정합성이 깨진 것이므로 모두 삭제하고 새로 시작합니다.
    if (hasLibrary != hasNames)
    {
        std::filesystem::remove(cachePath, ec);
        std::filesystem::remove(namesPath, ec);
    }
    m_PipelineLibraryData.clear();
    m_PipelineNames.clear();
    if (hasLibrary && hasNames)
    {
        std::wifstream namesFile(namesPath);
        std::wstring line;
        while (std::getline(namesFile, line))
        {
            if (!line.empty()) m_PipelineNames.insert(line);
        }
        std::ifstream file(cachePath, std::ios::binary | std::ios::ate);
        if (file.is_open())
        {
            const auto size = file.tellg();
            if (size > 0 && size < 128 * 1024 * 1024)
            {
                m_PipelineLibraryData.resize(static_cast<size_t>(size));
                file.seekg(0, std::ios::beg);
                file.read(reinterpret_cast<char*>(m_PipelineLibraryData.data()), size);
            }
        }
    }
    HRESULT hr = E_FAIL;
    if (!m_PipelineLibraryData.empty())
    {
        hr = device1->CreatePipelineLibrary(m_PipelineLibraryData.data(), m_PipelineLibraryData.size(), IID_PPV_ARGS(&m_PipelineLibrary));
        if (SUCCEEDED(hr))
        {
            ENGINE_LOG_INFO("Loaded D3D12 Pipeline Library ({} bytes, {} PSOs)", m_PipelineLibraryData.size(), m_PipelineNames.size());
            return;
        }
        ENGINE_LOG_WARN("Failed to load cached Pipeline Library: HRESULT=0x{:08X}. Resetting.", static_cast<uint32>(hr));
        std::filesystem::remove(cachePath, ec);
        std::filesystem::remove(namesPath, ec);
        m_PipelineLibraryData.clear();
        m_PipelineNames.clear();
    }
    hr = device1->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&m_PipelineLibrary));
    if (FAILED(hr))
    {
        ENGINE_LOG_WARN("CreatePipelineLibrary not supported: HRESULT=0x{:08X}", static_cast<uint32>(hr));
        m_PipelineLibrary.Reset();
    }
}

void DirectX12RHI::SavePipelineLibrary()
{
    if (!m_PipelineLibrary || !m_PipelineLibraryDirty) return;

    if (m_Device && FAILED(m_Device->GetDeviceRemovedReason()))
    {
        ENGINE_LOG_WARN("Cannot serialize Pipeline Library: Device is removed (Reason=0x{:08X})",
            static_cast<uint32>(m_Device->GetDeviceRemovedReason()));
        return;
    }

    const size_t librarySize = m_PipelineLibrary->GetSerializedSize();
    if (librarySize == 0) return;

    std::vector<uint8_t> buffer(librarySize);
    const HRESULT hr = m_PipelineLibrary->Serialize(buffer.data(), librarySize);
    if (FAILED(hr))
    {
        const HRESULT reason = m_Device ? m_Device->GetDeviceRemovedReason() : E_FAIL;
        ENGINE_LOG_WARN("Failed to serialize Pipeline Library: HRESULT=0x{:08X}, DeviceRemovedReason=0x{:08X}",
            static_cast<uint32>(hr), static_cast<uint32>(reason));
        return;
    }

    const auto cacheDir = PlatformPath::GetProjectRoot() / ".bam" / "cache" / "shaders";
    std::error_code ec;
    std::filesystem::create_directories(cacheDir, ec);

    const auto cachePath = cacheDir / "pipeline_v2.library";
    const auto tmpPath = cacheDir / "pipeline_v2.library.tmp";
    const auto namesPath = cacheDir / "pipeline_v2.names";
    const auto tmpNamesPath = cacheDir / "pipeline_v2.names.tmp";

    // 바이너리 라이브러리 저장
    std::ofstream outFile(tmpPath, std::ios::binary | std::ios::trunc);
    if (outFile.is_open())
    {
        outFile.write(reinterpret_cast<const char*>(buffer.data()), buffer.size());
        outFile.close();
        std::filesystem::rename(tmpPath, cachePath, ec);
    }

    // 파이프라인 이름 목록 저장 (임시 파일 거쳐 rename)
    std::wofstream namesFile(tmpNamesPath, std::ios::trunc);
    if (namesFile.is_open())
    {
        for (const auto& name : m_PipelineNames)
            namesFile << name << L"\n";
        namesFile.close();
        std::filesystem::rename(tmpNamesPath, namesPath, ec);
    }

    ENGINE_LOG_INFO("Saved D3D12 Pipeline Library ({} bytes, {} PSOs)", buffer.size(), m_PipelineNames.size());
    m_PipelineLibraryDirty = false;
}
#pragma endregion


#pragma region Draw
EResult DirectX12RHI::BindSamplerTables(bool isCompute)
{
    static constexpr uint32 rootParameters[2] = { 2, 8 };
    const uint32 descriptorSize = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    // 루트 파라미터 8(패스 샘플러)은 PIXEL 가시성이라 Compute에서 설정하면 디버그 레이어가 멈춘다. Compute 셰이더는 space1 샘플러만 쓴다.
    const uint32 groupCount = isCompute ? 1 : 2;
    for (uint32 group = 0; group < groupCount; ++group)
    {
        uint32& tableIndex = m_BoundSamplerTables[group];
        if (tableIndex == UINT32_MAX)
        {
            const auto cached = m_SamplerTables.find(m_BoundSamplers[group]);
            if (cached != m_SamplerTables.end())
            {
                tableIndex = cached->second;
            }
            else
            {
                // shortcut: 표를 지우지 않는다. 설정 조합이 약 240개를 넘는 장면이 생기면 LRU 회수(GPU 완료 후)를 넣는다.
                D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
                uint32 start = 0;
                if (!m_SamplerAllocator->Allocate(destination, start, SAMPLER_TABLE_SIZE))
                {
                    if (!m_SamplerHeapFullReported)
                        ENGINE_LOG_ERROR("Sampler heap is full: cannot create a new material/pass sampler table.");
                    m_SamplerHeapFullReported = true;
                    return EResult::OutOfMemory;
                }
                for (const auto& desc : m_BoundSamplers[group])
                {
                    m_Device->CreateSampler(&desc, destination);
                    destination.ptr += descriptorSize;
                }
                m_SamplerTables.emplace(m_BoundSamplers[group], start);
                tableIndex = start;
            }
        }

        // 루트 시그니처를 다시 설정하면 루트 인자가 지워지므로 드로우마다 다시 묶는다(값 설정만이라 비용이 작다).
        const D3D12_GPU_DESCRIPTOR_HANDLE handle = m_SamplerAllocator->GetGPUHandle(tableIndex);
        if (isCompute)
            m_CommandList->SetComputeRootDescriptorTable(rootParameters[group], handle);
        else
            m_CommandList->SetGraphicsRootDescriptorTable(rootParameters[group], handle);
    }
    return EResult::Success;
}

void DirectX12RHI::EnsureBindlessRootTablesBound(bool isCompute)
{
    if (!m_BindlessSupported || !m_CommandList || !m_SrvAllocator)
        return;

    if (isCompute)
    {
        if (!m_BindlessComputeTablesBound)
        {
            const D3D12_GPU_DESCRIPTOR_HANDLE heapBase = m_SrvAllocator->GetGPUHandle(0);
            m_CommandList->SetComputeRootDescriptorTable(BINDLESS_TEXTURE_ROOT_INDEX, heapBase);
            m_CommandList->SetComputeRootDescriptorTable(BINDLESS_BUFFER_ROOT_INDEX, heapBase);
            m_BindlessComputeTablesBound = true;
            m_BindlessComputeConstantsDirty = true;
        }
        if (m_BindlessComputeConstantsDirty)
        {
            m_CommandList->SetComputeRoot32BitConstants(BINDLESS_CONSTANTS_ROOT_INDEX,
                MAX_BINDLESS_ROOT_CONSTANTS, m_BindlessRootConstants, 0);
            m_BindlessComputeConstantsDirty = false;
        }
    }
    else
    {
        if (!m_BindlessGraphicsTablesBound)
        {
            const D3D12_GPU_DESCRIPTOR_HANDLE heapBase = m_SrvAllocator->GetGPUHandle(0);
            m_CommandList->SetGraphicsRootDescriptorTable(BINDLESS_TEXTURE_ROOT_INDEX, heapBase);
            m_CommandList->SetGraphicsRootDescriptorTable(BINDLESS_BUFFER_ROOT_INDEX, heapBase);
            m_BindlessGraphicsTablesBound = true;
            m_BindlessGraphicsConstantsDirty = true;
        }
        if (m_BindlessGraphicsConstantsDirty)
        {
            m_CommandList->SetGraphicsRoot32BitConstants(BINDLESS_CONSTANTS_ROOT_INDEX,
                MAX_BINDLESS_ROOT_CONSTANTS, m_BindlessRootConstants, 0);
            m_BindlessGraphicsConstantsDirty = false;
        }
    }
}

EResult DirectX12RHI::ApplyShaderResources()
{
    if (!m_CommandList) return EResult::Fail;

    const bool isCompute = m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Compute;
    static constexpr uint32 rootParameterMap[MAX_CONSTANT_BUFFER_SLOTS] = { 0, 3, 5, 6 };

    for (uint32 slot = 0; slot < MAX_CONSTANT_BUFFER_SLOTS; ++slot)
    {
        const ConstantBufferBinding& binding = m_ConstantBuffers[slot];
        if (!binding.buffer) continue;

        auto* resource = static_cast<ID3D12Resource*>(binding.buffer->GetNativeHandle());
        if (!resource) return EResult::Fail;

        D3D12_GPU_VIRTUAL_ADDRESS address = resource->GetGPUVirtualAddress();
        if (binding.isDynamic) address += binding.offset;

        if (isCompute)
        {
            if (rootParameterMap[slot] == 3) continue; // Vertex 전용 Object CBV는 Compute에서 바인딩 스킵
            m_CommandList->SetComputeRootConstantBufferView(rootParameterMap[slot], address);
        }
        else
        {
            m_CommandList->SetGraphicsRootConstantBufferView(rootParameterMap[slot], address);
        }
    }

    if (!m_CurrentRenderPass && !isCompute) return EResult::Fail;
    if (const EResult samplerResult = BindSamplerTables(isCompute); IsFailure(samplerResult)) return samplerResult;

    // 영속 전역 Bindless 힙 테이블([12]/[13])과 루트 상수([14])를 Graphics/Compute 공통으로 먼저 보장한다.
    EnsureBindlessRootTablesBound(isCompute);

    const bool isLightingGraphics = !isCompute && m_CurrentRenderPass && m_CurrentRenderPass->GetPassType() == ERenderPassType::Lighting;
    const bool isLighting = isCompute || isLightingGraphics;
    const bool isWaterTransparent = !isCompute && m_CurrentRenderPass &&
        m_CurrentRenderPass->GetPassType() == ERenderPassType::ForwardTransparent;
    const bool hasComputeTlas = isCompute && (m_ComputeAccelerationStructure != nullptr);

    const D3D12_RESOURCE_STATES sampledTargetState = isCompute
        ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
        : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const bool pipelineDomainChanged = (m_LastAppliedWasCompute != isCompute);
    auto hasUntransitionedSlot = [&](uint32 beginSlot, uint32 endSlot, bool passTable) -> bool
    {
        for (uint32 slot = beginSlot; slot < endSlot; ++slot)
        {
            RHITexture* src = m_CurrentTextures[slot];
            if (!src) continue;
            D3D12_RESOURCE_STATES target = sampledTargetState;
            if (passTable && !isCompute)
            {
                const uint32 passSlot = slot - MAX_MATERIAL_TEXTURE_SLOTS;
                if (passSlot == 8u || passSlot == 11u)
                    target |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            }
            if ((static_cast<DirectX12Texture*>(src)->GetCurrentState() & target) != target)
                return true;
        }
        return false;
    };

    bool needMaterialUpdate = m_MaterialSrvDirty || pipelineDomainChanged || (m_LastAppliedMaterialTableIndex == UINT32_MAX) ||
        (m_LastMaterialTableWasLighting != isLightingGraphics);
    if (!needMaterialUpdate && hasUntransitionedSlot(0u, MAX_MATERIAL_TEXTURE_SLOTS, false))
        needMaterialUpdate = true;
    bool needPassUpdate = m_PassSrvDirty || pipelineDomainChanged || (m_LastAppliedPassTableIndex == UINT32_MAX) ||
        (m_LastPassTableWasLighting != isLighting) || hasComputeTlas;
    if (!needPassUpdate && hasUntransitionedSlot(MAX_MATERIAL_TEXTURE_SLOTS, SRV_TABLE_SIZE, true))
        needPassUpdate = true;
    const bool needUavUpdate = isCompute && (m_ComputeUavDirty || (m_LastAppliedComputeUavTableIndex == UINT32_MAX));

    // Fast path: 3개 영역(Material / Pass / ComputeUAV) 모두 clean이고 상태 전환도 완료된 경우에만 즉시 반환.
    if (!needMaterialUpdate && !needPassUpdate && !needUavUpdate)
    {
        if (isCompute)
        {
            m_CommandList->SetComputeRootDescriptorTable(1, m_SrvAllocator->GetGPUHandle(m_LastAppliedMaterialTableIndex));
            m_CommandList->SetComputeRootDescriptorTable(7, m_SrvAllocator->GetGPUHandle(m_LastAppliedPassTableIndex));
            m_CommandList->SetComputeRootDescriptorTable(COMPUTE_UAV_TABLE_ROOT_INDEX, m_SrvAllocator->GetGPUHandle(m_LastAppliedComputeUavTableIndex));
        }
        else
        {
            m_CommandList->SetGraphicsRootDescriptorTable(1, m_SrvAllocator->GetGPUHandle(m_LastAppliedMaterialTableIndex));
            m_CommandList->SetGraphicsRootDescriptorTable(7, m_SrvAllocator->GetGPUHandle(m_LastAppliedPassTableIndex));
        }
        m_LastAppliedWasCompute = isCompute;
        return EResult::Success;
    }

    const uint32 descriptorSize = m_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const D3D12_CPU_DESCRIPTOR_HANDLE srvHeapStart = m_SrvAllocator->GetHeap()->GetCPUDescriptorHandleForHeapStart();

    auto hashCombinePair = [](uint64& hA, uint64& hB, uint64 v)
    {
        hA ^= v;
        hA *= 1099511628211ull;
        hB ^= (v + 0x9e3779b97f4a7c15ull + (hB << 6) + (hB >> 2));
        hB *= 0xbf58476d1ce4e5b9ull;
    };

    auto prepareTextureSrv = [&](uint32 slot, ID3D12Resource*& outResource, DirectX12Texture*& outTexture,
        D3D12_SHADER_RESOURCE_VIEW_DESC& view) -> EResult
    {
        RHITexture* source = m_CurrentTextures[slot];
        if (!source) return EResult::Success;
        if (!HasFlag(source->GetUsage(), ETextureUsage::Sampler)) return EResult::Fail;

        auto* texture = static_cast<DirectX12Texture*>(source);
        auto* resource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
        if (!resource) return EResult::Fail;

        const auto resourceDesc = resource->GetDesc();
        const bool isTex2DArray = texture->GetDimension() == Engine::ETextureDimension::Texture2DArray
            && resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && resourceDesc.SampleDesc.Count == 1;
        const bool isTexCube = !isTex2DArray && ((texture->GetDimension() == Engine::ETextureDimension::TextureCube)
            || (resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && resourceDesc.DepthOrArraySize == 6));
        const bool isTex2D = (resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D
            && resourceDesc.DepthOrArraySize == 1 && resourceDesc.SampleDesc.Count == 1);
        const bool isTex3D = (resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D && resourceDesc.SampleDesc.Count == 1);

        if (!isTex2D && !isTex3D && !isTexCube && !isTex2DArray)
        {
            ENGINE_LOG_ERROR("SRV binding supports single-sample Texture2D, Texture2DArray, Texture3D, and TextureCube inputs.");
            return EResult::NotImplemented;
        }

        if (m_CurrentPassOutputCount > 0)
        {
            for (uint32 i = 0; i < m_CurrentPassOutputCount; ++i)
            {
                if (m_CurrentPassOutputTextures[i] == source)
                    return EResult::InvalidArgument;
            }
        }

        const DXGI_FORMAT format = ToDXGIFormat(texture->GetFormat());
        view.Format = IsDepthFormat(format) ? ToDepthSRVFormat(format) : resourceDesc.Format;
        if (isTex3D)
        {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            view.Texture3D.MipLevels = resourceDesc.MipLevels;
        }
        else if (isTex2DArray)
        {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray.MipLevels = resourceDesc.MipLevels;
            view.Texture2DArray.ArraySize = resourceDesc.DepthOrArraySize;
        }
        else if (isTexCube)
        {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            view.TextureCube.MipLevels = resourceDesc.MipLevels;
            view.TextureCube.MostDetailedMip = 0;
            view.TextureCube.ResourceMinLODClamp = 0.0f;
        }
        else
        {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = resourceDesc.MipLevels;
        }

        outResource = resource;
        outTexture = texture;
        return EResult::Success;
    };

    auto transitionSampledTextures = [&](DirectX12Texture* const* textures, uint32 count, bool passTable)
    {
        for (uint32 i = 0; i < count; ++i)
        {
            DirectX12Texture* texture = textures[i];
            if (!texture) continue;
            const D3D12_RESOURCE_STATES before = texture->GetCurrentState();
            // 지형 높이와 속성 마스크는 space3의 정점 및 픽셀 공용 입력이다.
            auto target = sampledTargetState;
            if (passTable && !isCompute && (i == 8u || i == 11u))
                target |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            if ((before & target) == target) continue;

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = target;
            m_CommandList->ResourceBarrier(1, &barrier);
            texture->SetCurrentState(target);
        }
    };

    // 1) Material SRV Table (t0-t15, space1) — Material 슬롯 변경 시에만 갱신, 고정 크기 캐시로 해시맵 제거
    if (needMaterialUpdate)
    {
        ID3D12Resource* matResources[MAX_MATERIAL_TEXTURE_SLOTS] = {};
        DirectX12Texture* matTextures[MAX_MATERIAL_TEXTURE_SLOTS] = {};
        D3D12_SHADER_RESOURCE_VIEW_DESC matViews[MAX_MATERIAL_TEXTURE_SLOTS] = {};

        uint64 hA = 14695981039346656037ull;
        uint64 hB = 0x243f6a8885a308d3ull;
        hashCombinePair(hA, hB, isLightingGraphics ? 1ull : 0ull);
        for (uint32 slot = 0; slot < MAX_MATERIAL_TEXTURE_SLOTS; ++slot)
        {
            auto& view = matViews[slot];
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;

            if (const EResult r = prepareTextureSrv(slot, matResources[slot], matTextures[slot], view); IsFailure(r))
                return r;

            hashCombinePair(hA, hB, reinterpret_cast<uintptr_t>(matResources[slot]));
            hashCombinePair(hA, hB, reinterpret_cast<uintptr_t>(matTextures[slot]));
        }

        // lightingPS.hlsl declares Texture3D<float4> gCloudBaseShape at t0, space1.
        // When unbound, write a TEXTURE3D null SRV instead of copying a TEXTURE2D null SRV.
        const bool needLightingCloud3DNull = isLightingGraphics && (matResources[0] == nullptr);
        if (needLightingCloud3DNull)
        {
            auto& view0 = matViews[0];
            view0.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            view0.Texture3D.MostDetailedMip = 0;
            view0.Texture3D.MipLevels = 1;
            view0.Texture3D.ResourceMinLODClamp = 0.0f;
        }

        transitionSampledTextures(matTextures, MAX_MATERIAL_TEXTURE_SLOTS, false);

        auto& cacheSlot = m_MaterialTableCache[static_cast<std::size_t>(hA & (LEGACY_TABLE_CACHE_SIZE - 1u))];
        const bool cacheHit = (cacheSlot.FrameId == m_LegacyTableCacheFrameId) &&
            (cacheSlot.HashA == hA) && (cacheSlot.HashB == hB) && (cacheSlot.TableIndex != UINT32_MAX);

        uint32 matTableIndex = cacheSlot.TableIndex;
        if (!cacheHit)
        {
            if (m_DynamicHeapCursor > FRAME_SRV_DESCRIPTOR_COUNT - MAX_MATERIAL_TEXTURE_SLOTS)
            {
                ENGINE_LOG_ERROR("Frame SRV table capacity exceeded (Material table).");
                return EResult::Fail;
            }
            matTableIndex = m_SRVTableStartIndices[m_CurrentBackBufferIndex] + m_DynamicHeapCursor;
            D3D12_CPU_DESCRIPTOR_HANDLE destination = srvHeapStart;
            destination.ptr += static_cast<SIZE_T>(matTableIndex) * descriptorSize;

            if (m_NullDescriptorTemplateHeap)
            {
                const D3D12_CPU_DESCRIPTOR_HANDLE tmplHandle = m_NullDescriptorTemplateHeap->GetCPUDescriptorHandleForHeapStart();
                m_Device->CopyDescriptorsSimple(MAX_MATERIAL_TEXTURE_SLOTS, destination, tmplHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                for (uint32 slot = 0; slot < MAX_MATERIAL_TEXTURE_SLOTS; ++slot)
                {
                    if (matResources[slot] != nullptr || (slot == 0u && needLightingCloud3DNull))
                    {
                        D3D12_CPU_DESCRIPTOR_HANDLE slotDst = destination;
                        slotDst.ptr += static_cast<SIZE_T>(slot) * descriptorSize;
                        m_Device->CreateShaderResourceView(matResources[slot], &matViews[slot], slotDst);
                    }
                }
            }
            else
            {
                for (uint32 slot = 0; slot < MAX_MATERIAL_TEXTURE_SLOTS; ++slot)
                {
                    m_Device->CreateShaderResourceView(matResources[slot], &matViews[slot], destination);
                    destination.ptr += descriptorSize;
                }
            }

            m_DynamicHeapCursor += MAX_MATERIAL_TEXTURE_SLOTS;
            cacheSlot = { hA, hB, matTableIndex, m_LegacyTableCacheFrameId };
        }

        m_LastAppliedMaterialTableIndex = matTableIndex;
        m_LastMaterialTableWasLighting = isLightingGraphics;
        m_MaterialSrvDirty = false;
    }

    // 2) Pass SRV Table (t0-t23, space3) — Pass 슬롯/조명/TLAS 변경 시에만 갱신
    if (needPassUpdate)
    {
        ID3D12Resource* passResources[MAX_PASS_TEXTURE_SLOTS] = {};
        DirectX12Texture* passTextures[MAX_PASS_TEXTURE_SLOTS] = {};
        D3D12_SHADER_RESOURCE_VIEW_DESC passViews[MAX_PASS_TEXTURE_SLOTS] = {};
        bool customNullOrTlas[MAX_PASS_TEXTURE_SLOTS] = {};

        uint64 hA = 14695981039346656037ull;
        uint64 hB = 0x13198a2e03707344ull;
        hashCombinePair(hA, hB, (isLighting ? 1ull : 0ull) | (isWaterTransparent ? 2ull : 0ull));

        for (uint32 passSlot = 0; passSlot < MAX_PASS_TEXTURE_SLOTS; ++passSlot)
        {
            const uint32 slot = MAX_MATERIAL_TEXTURE_SLOTS + passSlot;
            auto& view = passViews[passSlot];
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

            if (isCompute && m_ComputeAccelerationStructure && slot == m_ComputeAccelerationStructureSlot)
            {
                if (m_CurrentTextures[slot])
                {
                    ENGINE_LOG_ERROR("A texture and an acceleration structure are bound to the same compute SRV slot.");
                    return EResult::InvalidArgument;
                }
                view.Format = DXGI_FORMAT_UNKNOWN;
                view.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
                view.RaytracingAccelerationStructure.Location =
                    static_cast<DirectX12AccelerationStructure*>(m_ComputeAccelerationStructure)->GetGPUAddress();
                customNullOrTlas[passSlot] = true;
                continue;
            }

            const bool hasLightBuffer = m_StorageBuffers[0] && m_StorageBuffers[0]->GetNativeHandle();
            if (isLighting && passSlot == 6u && (hasLightBuffer || !isCompute))
            {
                RHIBuffer* buffer = m_StorageBuffers[0];
                if (!buffer || !buffer->GetNativeHandle()) return EResult::Fail;

                passResources[passSlot] = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
                const auto bufferDesc = passResources[passSlot]->GetDesc();
                if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) return EResult::Fail;
                if (bufferDesc.Width == 0 || bufferDesc.Width % 4 != 0) return EResult::Fail;
                if (bufferDesc.Width / 4 > 0xFFFFFFFFull) return EResult::Fail;

                view.Format = DXGI_FORMAT_R32_TYPELESS;
                view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                view.Buffer.NumElements = static_cast<UINT>(bufferDesc.Width / 4);
                view.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
                hashCombinePair(hA, hB, reinterpret_cast<uintptr_t>(passResources[passSlot]) ^ 0x1001ull);
                continue;
            }

            if (isLighting && passSlot == 8u)
            {
                RHIBuffer* buffer = m_StorageBuffers[1];
                if (buffer && buffer->GetNativeHandle())
                {
                    passResources[passSlot] = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
                    const auto bufferDesc = passResources[passSlot]->GetDesc();
                    const uint32 stride = buffer->GetStride() > 0u ? buffer->GetStride() : 8u;
                    if (bufferDesc.Width >= stride && (bufferDesc.Width / stride) <= 0xFFFFFFFFull)
                    {
                        view.Format = DXGI_FORMAT_UNKNOWN;
                        view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                        view.Buffer.FirstElement = 0;
                        view.Buffer.NumElements = static_cast<UINT>(bufferDesc.Width / stride);
                        view.Buffer.StructureByteStride = stride;
                        view.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
                        hashCombinePair(hA, hB, reinterpret_cast<uintptr_t>(passResources[passSlot]) ^ 0x1002ull);
                        hashCombinePair(hA, hB, static_cast<uint64>(stride));
                        continue;
                    }
                    passResources[passSlot] = nullptr;
                }
            }

            if (isLighting && passSlot == 9u)
            {
                RHIBuffer* buffer = m_StorageBuffers[2];
                if (buffer && buffer->GetNativeHandle())
                {
                    passResources[passSlot] = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
                    const auto bufferDesc = passResources[passSlot]->GetDesc();
                    const uint32 stride = buffer->GetStride() > 0u ? buffer->GetStride() : 4u;
                    if (bufferDesc.Width >= stride && (bufferDesc.Width / stride) <= 0xFFFFFFFFull)
                    {
                        view.Format = DXGI_FORMAT_UNKNOWN;
                        view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                        view.Buffer.FirstElement = 0;
                        view.Buffer.NumElements = static_cast<UINT>(bufferDesc.Width / stride);
                        view.Buffer.StructureByteStride = stride;
                        view.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
                        hashCombinePair(hA, hB, reinterpret_cast<uintptr_t>(passResources[passSlot]) ^ 0x1003ull);
                        hashCombinePair(hA, hB, static_cast<uint64>(stride));
                        continue;
                    }
                    passResources[passSlot] = nullptr;
                }
            }

            view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            const bool isWaterReflectionSlot = isWaterTransparent && (passSlot == 11u);
            if (isWaterReflectionSlot || (isLighting && (passSlot == 7u || passSlot == 10u || passSlot == 11u)))
            {
                view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
                view.TextureCube.MipLevels = 1;
                view.TextureCube.MostDetailedMip = 0;
                if (isWaterReflectionSlot && !isLighting)
                    customNullOrTlas[passSlot] = true;
            }
            else
            {
                view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                view.Texture2D.MipLevels = 1;
            }

            if (const EResult r = prepareTextureSrv(slot, passResources[passSlot], passTextures[passSlot], view); IsFailure(r))
                return r;

            hashCombinePair(hA, hB, reinterpret_cast<uintptr_t>(passResources[passSlot]));
            hashCombinePair(hA, hB, reinterpret_cast<uintptr_t>(passTextures[passSlot]));
        }

        transitionSampledTextures(passTextures, MAX_PASS_TEXTURE_SLOTS, true);

        auto& cacheSlot = m_PassTableCache[static_cast<std::size_t>(hA & (LEGACY_TABLE_CACHE_SIZE - 1u))];
        const bool cacheHit = !hasComputeTlas && (cacheSlot.FrameId == m_LegacyTableCacheFrameId) &&
            (cacheSlot.HashA == hA) && (cacheSlot.HashB == hB) && (cacheSlot.TableIndex != UINT32_MAX);

        uint32 passTableIndex = cacheSlot.TableIndex;
        if (!cacheHit)
        {
            if (m_DynamicHeapCursor > FRAME_SRV_DESCRIPTOR_COUNT - MAX_PASS_TEXTURE_SLOTS)
            {
                ENGINE_LOG_ERROR("Frame SRV table capacity exceeded (Pass table).");
                return EResult::Fail;
            }
            passTableIndex = m_SRVTableStartIndices[m_CurrentBackBufferIndex] + m_DynamicHeapCursor;
            D3D12_CPU_DESCRIPTOR_HANDLE destination = srvHeapStart;
            destination.ptr += static_cast<SIZE_T>(passTableIndex) * descriptorSize;

            if (m_NullDescriptorTemplateHeap)
            {
                D3D12_CPU_DESCRIPTOR_HANDLE tmplHandle = m_NullDescriptorTemplateHeap->GetCPUDescriptorHandleForHeapStart();
                if (isLighting)
                    tmplHandle.ptr += static_cast<SIZE_T>(NULL_TEMPLATE_STRIDE) * descriptorSize;
                tmplHandle.ptr += static_cast<SIZE_T>(MAX_MATERIAL_TEXTURE_SLOTS) * descriptorSize;
                m_Device->CopyDescriptorsSimple(MAX_PASS_TEXTURE_SLOTS, destination, tmplHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

                for (uint32 passSlot = 0; passSlot < MAX_PASS_TEXTURE_SLOTS; ++passSlot)
                {
                    if (passResources[passSlot] != nullptr || customNullOrTlas[passSlot])
                    {
                        D3D12_CPU_DESCRIPTOR_HANDLE slotDst = destination;
                        slotDst.ptr += static_cast<SIZE_T>(passSlot) * descriptorSize;
                        m_Device->CreateShaderResourceView(passResources[passSlot], &passViews[passSlot], slotDst);
                    }
                }
            }
            else
            {
                for (uint32 passSlot = 0; passSlot < MAX_PASS_TEXTURE_SLOTS; ++passSlot)
                {
                    m_Device->CreateShaderResourceView(passResources[passSlot], &passViews[passSlot], destination);
                    destination.ptr += descriptorSize;
                }
            }

            m_DynamicHeapCursor += MAX_PASS_TEXTURE_SLOTS;
            if (!hasComputeTlas)
                cacheSlot = { hA, hB, passTableIndex, m_LegacyTableCacheFrameId };
        }

        m_LastAppliedPassTableIndex = passTableIndex;
        m_DiagnosticLastShadowTableResource = static_cast<uint64>(reinterpret_cast<uintptr_t>(passResources[5]));
        m_LastPassTableWasLighting = isLighting;
        m_PassSrvDirty = false;
    }

    // 3) Compute Storage Texture UAV Table (u2-u5, space3) — Compute UAV 변경 시에만 갱신
    if (needUavUpdate)
    {
        ID3D12Resource* uavResources[UAV_TABLE_SIZE] = {};
        DirectX12Texture* storageTextures[UAV_TABLE_SIZE] = {};
        D3D12_UNORDERED_ACCESS_VIEW_DESC uavViews[UAV_TABLE_SIZE] = {};

        for (uint32 slot = 0; slot < UAV_TABLE_SIZE; ++slot)
        {
            auto& uavView = uavViews[slot];
            uavView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            uavView.Format = DXGI_FORMAT_R8G8B8A8_UNORM;

            RHITexture* source = m_ComputeStorageTextures[slot];
            if (!source) continue;

            auto* texture = static_cast<DirectX12Texture*>(source);
            for (uint32 srvSlot = 0; srvSlot < SRV_TABLE_SIZE; ++srvSlot)
            {
                if (m_CurrentTextures[srvSlot] == source)
                {
                    ENGINE_LOG_ERROR("A texture cannot be bound as both a compute SRV and a storage UAV in one dispatch.");
                    return EResult::InvalidArgument;
                }
            }

            auto* resource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
            if (!resource) return EResult::Fail;

            const auto resourceDesc = resource->GetDesc();
            const bool isCube = texture->GetDimension() == ETextureDimension::TextureCube && resourceDesc.DepthOrArraySize == 6;
            const bool isTex2D = resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D
                && (resourceDesc.DepthOrArraySize == 1 || isCube) && resourceDesc.SampleDesc.Count == 1;
            const bool isTex3D = texture->GetDimension() == ETextureDimension::Texture3D
                && resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D && resourceDesc.SampleDesc.Count == 1;
            if ((!isTex2D && !isTex3D) || IsDepthFormat(ToDXGIFormat(texture->GetFormat())) ||
                (resourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0)
            {
                ENGINE_LOG_ERROR("Compute storage texture must be a single-sample color Texture2D, Texture3D, or TextureCube created with UAV access.");
                return EResult::NotImplemented;
            }

            uavView.Format = resourceDesc.Format;
            const uint32 mip = m_ComputeStorageTextureMips[slot];
            if (isTex3D)
            {
                uavView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
                uavView.Texture3D.MipSlice = mip;
                uavView.Texture3D.FirstWSlice = 0;
                uavView.Texture3D.WSize = (std::max)(1u, static_cast<uint32>(resourceDesc.DepthOrArraySize) >> mip);
            }
            else if (isCube)
            {
                uavView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                uavView.Texture2DArray.MipSlice = mip;
                uavView.Texture2DArray.ArraySize = resourceDesc.DepthOrArraySize;
            }
            else
            {
                uavView.Texture2D.MipSlice = mip;
            }
            uavResources[slot] = resource;
            storageTextures[slot] = texture;
        }

        for (auto* texture : storageTextures)
        {
            if (!texture) continue;
            const D3D12_RESOURCE_STATES before = texture->GetCurrentState();
            if (before == D3D12_RESOURCE_STATE_UNORDERED_ACCESS) continue;

            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            m_CommandList->ResourceBarrier(1, &barrier);
            texture->SetCurrentState(D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }

        if (m_DynamicHeapCursor > FRAME_SRV_DESCRIPTOR_COUNT - UAV_TABLE_SIZE)
        {
            ENGINE_LOG_ERROR("Frame SRV/UAV table capacity exceeded (Compute UAV table).");
            return EResult::Fail;
        }
        const uint32 uavTableIndex = m_SRVTableStartIndices[m_CurrentBackBufferIndex] + m_DynamicHeapCursor;
        D3D12_CPU_DESCRIPTOR_HANDLE destination = srvHeapStart;
        destination.ptr += static_cast<SIZE_T>(uavTableIndex) * descriptorSize;

        if (m_NullDescriptorTemplateHeap)
        {
            D3D12_CPU_DESCRIPTOR_HANDLE tmplHandle = m_NullDescriptorTemplateHeap->GetCPUDescriptorHandleForHeapStart();
            tmplHandle.ptr += static_cast<SIZE_T>(SRV_TABLE_SIZE) * descriptorSize;
            m_Device->CopyDescriptorsSimple(UAV_TABLE_SIZE, destination, tmplHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            for (uint32 slot = 0; slot < UAV_TABLE_SIZE; ++slot)
            {
                if (uavResources[slot] != nullptr)
                {
                    D3D12_CPU_DESCRIPTOR_HANDLE uavDst = destination;
                    uavDst.ptr += static_cast<SIZE_T>(slot) * descriptorSize;
                    m_Device->CreateUnorderedAccessView(uavResources[slot], nullptr, &uavViews[slot], uavDst);
                }
            }
        }
        else
        {
            for (uint32 slot = 0; slot < UAV_TABLE_SIZE; ++slot)
            {
                m_Device->CreateUnorderedAccessView(uavResources[slot], nullptr, &uavViews[slot], destination);
                destination.ptr += descriptorSize;
            }
        }

        m_DynamicHeapCursor += UAV_TABLE_SIZE;
        m_LastAppliedComputeUavTableIndex = uavTableIndex;
        m_ComputeUavDirty = false;
    }

    if (isCompute)
    {
        m_CommandList->SetComputeRootDescriptorTable(1, m_SrvAllocator->GetGPUHandle(m_LastAppliedMaterialTableIndex));
        m_CommandList->SetComputeRootDescriptorTable(7, m_SrvAllocator->GetGPUHandle(m_LastAppliedPassTableIndex));
        m_CommandList->SetComputeRootDescriptorTable(COMPUTE_UAV_TABLE_ROOT_INDEX, m_SrvAllocator->GetGPUHandle(m_LastAppliedComputeUavTableIndex));
    }
    else
    {
        m_CommandList->SetGraphicsRootDescriptorTable(1, m_SrvAllocator->GetGPUHandle(m_LastAppliedMaterialTableIndex));
        m_CommandList->SetGraphicsRootDescriptorTable(7, m_SrvAllocator->GetGPUHandle(m_LastAppliedPassTableIndex));
    }

    m_LastAppliedWasCompute = isCompute;
    return EResult::Success;
}
EResult DirectX12RHI::Draw(uint32 count)
{
    if(!m_CommandList) return EResult::Fail;
#if !BAM_SHIPPING
    if (m_CurrentRenderPass && m_CurrentRenderPass->GetPassType() == ERenderPassType::Lighting &&
        m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Graphics &&
        Engine::ConsoleRegistry::Get().GetBool("r.DX12LightingFullRebind", false))
    {
        auto* pipeline = m_CurrentPipeline;
        // Keep every previously recorded table intact. Invalidate only CPU lookups:
        // ApplyShaderResources allocates new table ranges in the current fenced frame.
        m_MaterialTableCache.fill({});
        m_PassTableCache.fill({});
        m_LastAppliedMaterialTableIndex = UINT32_MAX;
        m_LastAppliedPassTableIndex = UINT32_MAX;
        m_BindlessGraphicsTablesBound = false;
        m_BindlessComputeTablesBound = false;
        m_BindlessGraphicsConstantsDirty = true;
        m_BindlessComputeConstantsDirty = true;
        ID3D12DescriptorHeap* heaps[] = { m_SrvAllocator->GetHeap(), m_SamplerAllocator->GetHeap() };
        m_CommandList->SetDescriptorHeaps(_countof(heaps), heaps);
        m_CurrentPipeline = nullptr;
        if (IsFailure(BindPipeline(pipeline))) return EResult::Fail;
    }
#endif

    if (m_VertexBuffers[0])
    {
        const D3D12_VERTEX_BUFFER_VIEW vbView = GetBoundVertexBufferView(0);
        m_CommandList->IASetVertexBuffers(0, 1, &vbView);
    }

    if (m_IndexBuffer)
    {
        DirectX12Buffer* dxBuffer = static_cast<DirectX12Buffer*>(m_IndexBuffer);
		D3D12_INDEX_BUFFER_VIEW ibView = dxBuffer->GetIndexBufferView();
		m_CommandList->IASetIndexBuffer(&ibView);
    }

    if (IsFailure(ApplyShaderResources()))
    {
		return EResult::Fail;
    }

    m_CommandList->DrawInstanced(count, 1, 0, 0);
    RecordDraw(count);
    return EResult::Success;
}

EResult DirectX12RHI::DrawIndexed(uint32 count)
{
    if(!m_CommandList) return EResult::Fail;

    if (m_NumVertexBuffersBound > MAX_BUFFER_SLOTS)
        return EResult::Fail;

    D3D12_VERTEX_BUFFER_VIEW views[MAX_BUFFER_SLOTS] = {};

    for (uint32 slot = 0; slot < m_NumVertexBuffersBound; ++slot)
    {
        if (m_VertexBuffers[slot])
            views[slot] = GetBoundVertexBufferView(slot);
    }

    if (m_NumVertexBuffersBound > 0)
    {
        m_CommandList->IASetVertexBuffers(
            0,
            m_NumVertexBuffersBound,
            views);
    }

    if (m_IndexBuffer)
    {
        DirectX12Buffer* dxBuffer = static_cast<DirectX12Buffer*>(m_IndexBuffer);
        D3D12_INDEX_BUFFER_VIEW ibView = dxBuffer->GetIndexBufferView();
        m_CommandList->IASetIndexBuffer(&ibView);
    }

    // CBV 슬롯 → 루트 파라미터 인덱스 매핑
    // slot 0 = Global CBV  → Root Param 0
    // slot 1 = Object CBV  → Root Param 3
    // slot 2 = Pass CBV #0 → Root Param 5
    // slot 3 = Pass CBV #1 → Root Param 6
    if (IsFailure(ApplyShaderResources()))
        return EResult::Fail;

    m_CommandList->DrawIndexedInstanced(count, 1, 0, 0, 0);
    RecordIndexedDraw(count);
    return EResult::Success;
}

EResult DirectX12RHI::DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation, uint32 startInstanceLocation)
{
    if (!m_CommandList || instanceCount == 0 || vertexCountPerInstance == 0)
        return EResult::InvalidArgument;

    if (m_NumVertexBuffersBound > MAX_BUFFER_SLOTS)
        return EResult::Fail;

    D3D12_VERTEX_BUFFER_VIEW views[MAX_BUFFER_SLOTS] = {};
    for (uint32 slot = 0; slot < m_NumVertexBuffersBound; ++slot)
    {
        if (m_VertexBuffers[slot])
            views[slot] = GetBoundVertexBufferView(slot);
    }

    if (m_NumVertexBuffersBound > 0)
        m_CommandList->IASetVertexBuffers(0, m_NumVertexBuffersBound, views);

    if (IsFailure(ApplyShaderResources()))
        return EResult::Fail;

    m_CommandList->DrawInstanced(vertexCountPerInstance, instanceCount, startVertexLocation, startInstanceLocation);
    RecordDraw(vertexCountPerInstance * instanceCount);
    return EResult::Success;
}

EResult DirectX12RHI::DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation, int32 baseVertexLocation, uint32 startInstanceLocation)
{
    if (!m_CommandList || instanceCount == 0 || indexCountPerInstance == 0)
        return EResult::InvalidArgument;

    if (m_NumVertexBuffersBound > MAX_BUFFER_SLOTS)
        return EResult::Fail;

    D3D12_VERTEX_BUFFER_VIEW views[MAX_BUFFER_SLOTS] = {};
    for (uint32 slot = 0; slot < m_NumVertexBuffersBound; ++slot)
    {
        if (m_VertexBuffers[slot])
            views[slot] = GetBoundVertexBufferView(slot);
    }

    if (m_NumVertexBuffersBound > 0)
        m_CommandList->IASetVertexBuffers(0, m_NumVertexBuffersBound, views);

    if (m_IndexBuffer)
    {
        DirectX12Buffer* dxBuffer = static_cast<DirectX12Buffer*>(m_IndexBuffer);
        D3D12_INDEX_BUFFER_VIEW ibView = dxBuffer->GetIndexBufferView();
        m_CommandList->IASetIndexBuffer(&ibView);
    }

    if (IsFailure(ApplyShaderResources()))
        return EResult::Fail;

    m_CommandList->DrawIndexedInstanced(indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
    RecordIndexedDraw(indexCountPerInstance * instanceCount);
    return EResult::Success;
}

EResult DirectX12RHI::DrawIndexedInstancedIndirect(RHIBuffer* argumentBuffer, uint32 argumentOffset, uint32 drawCount)
{
    if (!m_CommandList || !m_FrameRecording || !m_DrawIndexedIndirectSignature || !m_IndexBuffer || drawCount == 0)
        return EResult::InvalidArgument;
    if (!argumentBuffer || argumentBuffer->GetBufferType() != ERHIBufferType::IndirectArgs || !argumentBuffer->GetNativeHandle())
        return EResult::InvalidArgument;
    const uint64 argumentEnd = static_cast<uint64>(argumentOffset) + static_cast<uint64>(drawCount) * INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE;
    if ((argumentOffset % 4) != 0 || argumentEnd > argumentBuffer->GetSize())
        return EResult::InvalidArgument;
    if (!IsBufferStateRecordedThisFrame(argumentBuffer))
    {
        ENGINE_LOG_ERROR("Indirect argument buffer was not transitioned this frame.");
        return EResult::Fail;
    }
    if (m_NumVertexBuffersBound > MAX_BUFFER_SLOTS)
        return EResult::Fail;

    D3D12_VERTEX_BUFFER_VIEW views[MAX_BUFFER_SLOTS] = {};
    for (uint32 slot = 0; slot < m_NumVertexBuffersBound; ++slot)
    {
        if (m_VertexBuffers[slot])
            views[slot] = GetBoundVertexBufferView(slot);
    }
    if (m_NumVertexBuffersBound > 0)
        m_CommandList->IASetVertexBuffers(0, m_NumVertexBuffersBound, views);

    D3D12_INDEX_BUFFER_VIEW ibView = static_cast<DirectX12Buffer*>(m_IndexBuffer)->GetIndexBufferView();
    m_CommandList->IASetIndexBuffer(&ibView);

    if (IsFailure(ApplyShaderResources()))
        return EResult::Fail;

    m_CommandList->ExecuteIndirect(m_DrawIndexedIndirectSignature.Get(), drawCount,
        static_cast<ID3D12Resource*>(argumentBuffer->GetNativeHandle()), argumentOffset, nullptr, 0);
    RecordIndexedDraw(0); // 그려지는 인덱스 수는 GPU가 정하므로 제출 인덱스에는 더하지 않는다.
    return EResult::Success;
}

EResult DirectX12RHI::DrawTexture(RHITexture* texture)
{
    return EResult::Fail;
}
#pragma endregion

#pragma region Compute
EResult DirectX12RHI::Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ)
{
    if (!m_CommandList || !m_FrameRecording)
        return EResult::Fail;

    if (threadGroupCountX == 0 || threadGroupCountY == 0 || threadGroupCountZ == 0)
        return EResult::InvalidArgument;

    const EResult applyResult = ApplyShaderResources();
    if (IsSuccess(applyResult))
        m_CommandList->Dispatch(threadGroupCountX, threadGroupCountY, threadGroupCountZ);

    // 쓰기 텍스처·TLAS 바인딩은 이번 Dispatch에만 적용한다. 다음 Compute(예: 타일 컬링)가 이전 출력을 다시 쓰지 않게 한다.
    bool clearedTlas = (m_ComputeAccelerationStructure != nullptr);
    bool clearedUav = false;
    for (uint32 i = 0; i < UAV_TABLE_SIZE; ++i)
    {
        if (m_ComputeStorageTextures[i] != nullptr)
        {
            m_ComputeStorageTextures[i] = nullptr;
            clearedUav = true;
        }
    }
    m_ComputeAccelerationStructure = nullptr;
    m_ComputeAccelerationStructureSlot = UINT32_MAX;
    if (clearedTlas)
        m_PassSrvDirty = true;
    if (clearedUav)
        m_ComputeUavDirty = true;
    return IsSuccess(applyResult) ? EResult::Success : EResult::Fail;
}
RHIAccelerationStructure* DirectX12RHI::CreateBottomLevelAS(const RHIRaytracingGeometryDesc& desc)
{
    return DirectX12AccelerationStructure::CreateBottomLevel(this, desc);
}
EResult DirectX12RHI::UpdateBottomLevelAS(RHIAccelerationStructure* bottomLevel, const RHIRaytracingGeometryDesc& desc)
{
    return DirectX12AccelerationStructure::UpdateBottomLevel(this, bottomLevel, desc);
}
EResult DirectX12RHI::BuildTopLevelAS(RHIAccelerationStructure*& topLevel, const RHIRaytracingInstanceDesc* instances, uint32 instanceCount)
{
    return DirectX12AccelerationStructure::BuildTopLevel(this, topLevel, instances, instanceCount);
}
uint32 DirectX12RHI::GetBindlessIndex(RHITexture* texture)
{
    if (!m_BindlessSupported || !m_CommandList || !m_FrameRecording || !texture || !texture->GetNativeHandle()) return INVALID_BINDLESS_INDEX;
    if (texture->GetDimension() != ETextureDimension::Texture2D || !HasFlag(texture->GetUsage(), ETextureUsage::Sampler)) return INVALID_BINDLESS_INDEX;

    auto* dxTexture = static_cast<DirectX12Texture*>(texture);
    if (dxTexture->GetSRVDescriptorIndex() == UINT32_MAX) return INVALID_BINDLESS_INDEX;

    // 같은 프레임의 픽셀 셰이더도 읽으므로 두 상태를 함께 둔다.
    constexpr D3D12_RESOURCE_STATES readState = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES before = dxTexture->GetCurrentState();
    if ((before & readState) != readState)
    {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = readState;
        m_CommandList->ResourceBarrier(1, &barrier);
        dxTexture->SetCurrentState(readState);
    }
    return dxTexture->GetSRVDescriptorIndex();
}
uint32 DirectX12RHI::PeekBindlessIndex(RHITexture* texture) const
{
    if (!m_BindlessSupported || !texture || !texture->GetNativeHandle()) return INVALID_BINDLESS_INDEX;
    if (texture->GetDimension() != ETextureDimension::Texture2D || !HasFlag(texture->GetUsage(), ETextureUsage::Sampler)) return INVALID_BINDLESS_INDEX;
    const auto* dxTexture = static_cast<const DirectX12Texture*>(texture);
    const uint32 index = dxTexture->GetSRVDescriptorIndex();
    return index == UINT32_MAX ? INVALID_BINDLESS_INDEX : index;
}

uint32 DirectX12RHI::GetBindlessIndex(RHIBuffer* buffer)
{
    if (!m_BindlessSupported || !m_CommandList || !m_FrameRecording || !buffer || !buffer->GetNativeHandle()) return INVALID_BINDLESS_INDEX;

    auto* dxBuffer = static_cast<DirectX12Buffer*>(buffer);
    if (dxBuffer->GetBindlessDescriptorIndex() == UINT32_MAX)
    {
        auto* resource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
        const D3D12_RESOURCE_DESC resourceDesc = resource->GetDesc();
        if (resourceDesc.Width < 4 || m_BindlessBufferCount >= MAX_BINDLESS_BUFFERS) return INVALID_BINDLESS_INDEX;

        D3D12_CPU_DESCRIPTOR_HANDLE handle = {};
        uint32 index = UINT32_MAX;
        if (!m_SrvAllocator->Allocate(handle, index)) return INVALID_BINDLESS_INDEX;

        D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = DXGI_FORMAT_R32_TYPELESS;
        view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Buffer.NumElements = static_cast<UINT>(resourceDesc.Width / 4);
        view.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        m_Device->CreateShaderResourceView(resource, &view, handle);
        dxBuffer->SetBindlessDescriptorIndex(index);
        ++m_BindlessBufferCount;
    }
    DirectX12AccelerationStructure::TransitionToShaderRead(*this, m_CommandList.Get(), *dxBuffer);
    return dxBuffer->GetBindlessDescriptorIndex();
}

void DirectX12RHI::ReleaseBindlessBuffer(uint32 descriptorIndex)
{
    if (descriptorIndex == UINT32_MAX) return;
    DeferDescriptorFree(m_SrvAllocator, descriptorIndex);
    if (m_BindlessBufferCount > 0) --m_BindlessBufferCount;
}

uint32 DirectX12RHI::GetBindlessUAVIndex(RHITexture* texture, uint32 mip)
{
    if (!m_BindlessSupported || !m_Device || !m_SrvAllocator || !texture || !texture->GetNativeHandle())
        return INVALID_BINDLESS_INDEX;
    if (!HasFlag(texture->GetUsage(), ETextureUsage::ComputeReadWrite) || mip >= texture->GetMipLevels())
        return INVALID_BINDLESS_INDEX;

    auto* dxTexture = static_cast<DirectX12Texture*>(texture);
    uint32 uavIndex = dxTexture->GetUAVDescriptorIndex(mip);
    if (uavIndex == UINT32_MAX)
    {
        auto* resource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
        const auto resourceDesc = resource->GetDesc();
        if ((resourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0)
            return INVALID_BINDLESS_INDEX;

        D3D12_CPU_DESCRIPTOR_HANDLE handle = {};
        if (!m_SrvAllocator->Allocate(handle, uavIndex))
            return INVALID_BINDLESS_INDEX;

        D3D12_UNORDERED_ACCESS_VIEW_DESC uavView = {};
        uavView.Format = resourceDesc.Format;
        const bool isCube = texture->GetDimension() == ETextureDimension::TextureCube && resourceDesc.DepthOrArraySize == 6;
        const bool isTex3D = texture->GetDimension() == ETextureDimension::Texture3D && resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        if (isTex3D)
        {
            uavView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            uavView.Texture3D.MipSlice = mip;
            uavView.Texture3D.FirstWSlice = 0;
            uavView.Texture3D.WSize = (std::max)(1u, static_cast<uint32>(resourceDesc.DepthOrArraySize) >> mip);
        }
        else if (isCube || resourceDesc.DepthOrArraySize > 1)
        {
            uavView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            uavView.Texture2DArray.MipSlice = mip;
            uavView.Texture2DArray.ArraySize = resourceDesc.DepthOrArraySize;
        }
        else
        {
            uavView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            uavView.Texture2D.MipSlice = mip;
        }
        m_Device->CreateUnorderedAccessView(resource, nullptr, &uavView, handle);
        dxTexture->SetUAVDescriptorIndex(mip, uavIndex);
    }
    return uavIndex;
}

uint32 DirectX12RHI::GetBindlessSamplerIndex(RHISampler* sampler)
{
    if (!m_BindlessSupported || !sampler)
        return INVALID_BINDLESS_INDEX;
    const uint32 index = static_cast<DirectX12Sampler*>(sampler)->GetHeapIndex();
    return (index == UINT32_MAX) ? INVALID_BINDLESS_INDEX : index;
}

EResult DirectX12RHI::SetBindlessRootConstants(const uint32* constants, uint32 count, uint32 offset)
{
    const EResult res = RHI::SetBindlessRootConstants(constants, count, offset);
    if (IsFailure(res))
        return res;
    m_ExplicitBindlessConstants = true;
    m_BindlessGraphicsConstantsDirty = true;
    m_BindlessComputeConstantsDirty = true;
    if (m_BindlessSupported && m_CommandList && m_FrameRecording)
    {
        const bool isCompute = m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Compute;
        EnsureBindlessRootTablesBound(isCompute);
    }
    return EResult::Success;
}

RHIResourceMemoryRequirements DirectX12RHI::GetTextureMemoryRequirements(const RHITextureDesc& desc) const
{
    if (!m_Device || desc.width == 0u || desc.height == 0u || desc.format == ETextureFormat::UNKNOWN)
        return RHI::GetTextureMemoryRequirements(desc);

    const DXGI_FORMAT dxgiFormat = ToDXGIFormat(desc.format);
    const bool isDepth = IsDepthFormat(dxgiFormat);
    const bool needsSRV = HasFlag(desc.usage, ETextureUsage::Sampler);

    D3D12_RESOURCE_DESC resourceDesc = {};
    resourceDesc.Width = desc.width;
    resourceDesc.Height = desc.height;
    resourceDesc.Dimension = ToD3D12ResourceDimension(desc.dimension);
    resourceDesc.Alignment = 0;
    resourceDesc.DepthOrArraySize = static_cast<UINT16>(
        desc.dimension == ETextureDimension::Texture3D ? (std::max)(1u, desc.depth) : (std::max)(1u, desc.arraySize));
    resourceDesc.MipLevels = static_cast<UINT16>((std::max)(1u, desc.mipLevels));
    resourceDesc.Format = (isDepth && needsSRV) ? ToTypelessFormat(dxgiFormat) : dxgiFormat;
    resourceDesc.SampleDesc.Count = static_cast<UINT>(desc.sampleCount);
    resourceDesc.SampleDesc.Quality = 0;
    resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    resourceDesc.Flags = ToD3D12ResourceFlags(desc.usage);
    if (isDepth && !needsSRV)
        resourceDesc.Flags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;

    const D3D12_RESOURCE_ALLOCATION_INFO info = m_Device->GetResourceAllocationInfo(0, 1, &resourceDesc);
    if (info.SizeInBytes == UINT64_MAX)
        return RHI::GetTextureMemoryRequirements(desc);

    RHIResourceMemoryRequirements reqs{};
    reqs.sizeBytes = info.SizeInBytes;
    reqs.alignment = (info.Alignment > 0ull) ? info.Alignment : D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    return reqs;
}

RHIResourceMemoryRequirements DirectX12RHI::GetBufferMemoryRequirements(uint64 sizeBytes, uint32 stride, ERHIBufferType type) const
{
    if (!m_Device || sizeBytes == 0ull)
        return RHI::GetBufferMemoryRequirements(sizeBytes, stride, type);

    D3D12_RESOURCE_DESC resourceDesc = {};
    resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resourceDesc.Alignment = 0;
    resourceDesc.Width = (sizeBytes + 3ull) & ~3ull;
    resourceDesc.Height = 1;
    resourceDesc.DepthOrArraySize = 1;
    resourceDesc.MipLevels = 1;
    resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
    resourceDesc.SampleDesc.Count = 1;
    resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    resourceDesc.Flags = (type == ERHIBufferType::Storage || type == ERHIBufferType::IndirectArgs || type == ERHIBufferType::Structured)
        ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;

    const D3D12_RESOURCE_ALLOCATION_INFO info = m_Device->GetResourceAllocationInfo(0, 1, &resourceDesc);
    if (info.SizeInBytes == UINT64_MAX)
        return RHI::GetBufferMemoryRequirements(sizeBytes, stride, type);

    RHIResourceMemoryRequirements reqs{};
    reqs.sizeBytes = info.SizeInBytes;
    reqs.alignment = (info.Alignment > 0ull) ? info.Alignment : D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    return reqs;
}

RHITransientHeap* DirectX12RHI::AllocateTransientHeap(const RHITransientHeapDesc& desc)
{
    if (!m_Device || desc.sizeBytes == 0ull)
        return nullptr;
    return DX12TransientHeap::Create(this, m_Device.Get(), desc, m_ResourceHeapTier);
}

RHITexture* DirectX12RHI::CreateAliasedTexture(RHITransientHeap* heap, uint64 heapOffset, const RHITextureDesc& desc)
{
    if (!m_Device || !heap)
        return nullptr;
    auto* dxHeap = static_cast<ID3D12Heap*>(heap->GetNativeHandle());
    if (!dxHeap)
        return nullptr;

    DirectX12TextureDesc dxDesc(desc);
    dxDesc.placedHeap = dxHeap;
    dxDesc.placedHeapOffset = heapOffset;
    dxDesc.placedHeapOwner = heap;
    return DirectX12Texture::Create(this, dxDesc, true);
}

RHIBuffer* DirectX12RHI::CreateAliasedBuffer(RHITransientHeap* heap, uint64 heapOffset, uint32 size, uint32 stride, ERHIBufferType type)
{
    if (!m_Device || !heap || size == 0u)
        return nullptr;
    auto* dxHeap = static_cast<ID3D12Heap*>(heap->GetNativeHandle());
    if (!dxHeap)
        return nullptr;

    RHIBufferDesc bufDesc{};
    bufDesc.bufferType = type;
    bufDesc.size = size;
    bufDesc.stride = stride;
    return DirectX12Buffer::CreatePlaced(this, bufDesc, dxHeap, heapOffset, heap);
}

EResult DirectX12RHI::ResourceBarrierAliasing(RHIResource* beforeResource, RHIResource* afterResource)
{
    if (!m_CommandList || !m_FrameRecording)
        return EResult::Fail;
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
    barrier.Aliasing.pResourceBefore = beforeResource ? static_cast<ID3D12Resource*>(beforeResource->GetNativeHandle()) : nullptr;
    barrier.Aliasing.pResourceAfter = afterResource ? static_cast<ID3D12Resource*>(afterResource->GetNativeHandle()) : nullptr;
    m_CommandList->ResourceBarrier(1, &barrier);
    return EResult::Success;
}

EResult DirectX12RHI::BindAccelerationStructure(RHIAccelerationStructure* topLevel, uint32 slot)
{
    if (!m_CommandList || !m_FrameRecording)
        return EResult::Fail;
    if (slot < MAX_MATERIAL_TEXTURE_SLOTS || slot >= SRV_TABLE_SIZE)
        return EResult::InvalidArgument;
    if (topLevel && (topLevel->GetType() != ERHIAccelerationStructureType::TopLevel || !topLevel->GetNativeHandle()))
        return EResult::InvalidArgument;
    m_ComputeAccelerationStructure = topLevel;
    m_ComputeAccelerationStructureSlot = topLevel ? slot : UINT32_MAX;
    m_PassSrvDirty = true;
    return EResult::Success;
}
static D3D12_RESOURCE_STATES ToD3D12ResourceState(RHI::ERHIResourceState state) noexcept
{
    return ToD3D12LegacyResourceState(state);
}

EResult DirectX12RHI::ResourceBarriers(const RHIResourceBarrier* barriers, uint32 count)
{
    if (count == 0)
        return EResult::Success;
    if (!m_CommandList || !m_FrameRecording || !barriers)
        return EResult::Fail;

    std::vector<D3D12_RESOURCE_BARRIER> nativeBarriers;
    nativeBarriers.reserve(count);

    for (uint32 i = 0; i < count; ++i)
    {
        const auto& req = barriers[i];
        if (req.isUAV)
        {
            ID3D12Resource* resource = nullptr;
            if (req.texture)
                resource = static_cast<ID3D12Resource*>(req.texture->GetNativeHandle());
            else if (req.buffer)
                resource = static_cast<ID3D12Resource*>(req.buffer->GetNativeHandle());

            D3D12_RESOURCE_BARRIER uavBarrier = {};
            uavBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            uavBarrier.UAV.pResource = resource;
            nativeBarriers.push_back(uavBarrier);
            continue;
        }

        const D3D12_RESOURCE_STATES targetState = ToD3D12ResourceState(req.targetState);
        if (req.texture && req.texture->GetNativeHandle())
        {
            auto* dxTex = static_cast<DirectX12Texture*>(req.texture);
            const D3D12_RESOURCE_STATES currentState = dxTex->GetCurrentState();
            if (currentState != targetState)
            {
                D3D12_RESOURCE_BARRIER trans = {};
                trans.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                trans.Transition.pResource = static_cast<ID3D12Resource*>(req.texture->GetNativeHandle());
                trans.Transition.StateBefore = currentState;
                trans.Transition.StateAfter = targetState;
                trans.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                nativeBarriers.push_back(trans);
                dxTex->SetCurrentState(targetState);
            }
        }
        else if (req.buffer && req.buffer->GetNativeHandle())
        {
            auto* dxBuf = static_cast<DirectX12Buffer*>(req.buffer);
            // 제출을 마친 버퍼는 COMMON으로 감쇠한다. 같은 프레임의 다음 뷰는 직전 전환 상태를 쓴다.
            const bool firstStorageUse = dxBuf->GetBufferType() == ERHIBufferType::Storage &&
                !IsBufferStateRecordedThisFrame(req.buffer);
            const D3D12_RESOURCE_STATES currentState = firstStorageUse ? D3D12_RESOURCE_STATE_COMMON : dxBuf->GetCurrentState();
            if (currentState != targetState)
            {
                D3D12_RESOURCE_BARRIER trans = {};
                trans.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                trans.Transition.pResource = static_cast<ID3D12Resource*>(req.buffer->GetNativeHandle());
                trans.Transition.StateBefore = currentState;
                trans.Transition.StateAfter = targetState;
                trans.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                nativeBarriers.push_back(trans);
                dxBuf->SetCurrentState(targetState);
                MarkBufferStateRecordedThisFrame(req.buffer);
            }
        }
    }

    if (!nativeBarriers.empty())
        m_CommandList->ResourceBarrier(static_cast<UINT>(nativeBarriers.size()), nativeBarriers.data());

    return EResult::Success;
}

void DirectX12RHI::RestoreDescriptorHeaps()
{
    if (!m_CommandList || !m_FrameRecording || !m_SrvAllocator || !m_SamplerAllocator)
        return;
    ID3D12DescriptorHeap* heaps[] = { m_SrvAllocator->GetHeap(), m_SamplerAllocator->GetHeap() };
    m_CommandList->SetDescriptorHeaps(_countof(heaps), heaps);
    m_CurrentPipeline = nullptr;
    m_BindlessGraphicsTablesBound = false;
    m_BindlessComputeTablesBound = false;
    m_BindlessGraphicsConstantsDirty = true;
    m_BindlessComputeConstantsDirty = true;
    m_MaterialSrvDirty = true;
    m_PassSrvDirty = true;
    m_ComputeUavDirty = true;
}

EResult DirectX12RHI::ResourceBarrierUAV(RHITexture* texture)
{
    if (!m_CommandList || !m_FrameRecording || !texture)
        return EResult::Fail;
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
    m_CommandList->ResourceBarrier(1, &barrier);
    return EResult::Success;
}
EResult DirectX12RHI::ResourceBarrierUAV(RHIBuffer* buffer)
{
    if (!m_CommandList || !m_FrameRecording)
        return EResult::Fail;
    ID3D12Resource* resource = buffer ? static_cast<ID3D12Resource*>(buffer->GetNativeHandle()) : nullptr;
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = resource;
    m_CommandList->ResourceBarrier(1, &barrier);
    return EResult::Success;
}
EResult DirectX12RHI::TransitionStorageBufferToShaderRead(RHIBuffer* buffer)
{
    if (!m_CommandList || !m_FrameRecording || !buffer || !buffer->GetNativeHandle() || buffer->GetBufferType() != ERHIBufferType::Storage)
        return EResult::InvalidArgument;

    // 이번 프레임에 이미 상태가 기록된 버퍼는 추적 중인 현재 상태를 사용하고,
    // 아직 기록되지 않은 버퍼는 루트 UAV 쓰기로 COMMON에서 UNORDERED_ACCESS로 암시적 승격되어 있다(제출이 끝나면 COMMON으로 감쇠).
    // 쓰기 상태에서 읽기 상태로는 명시적 전환이 필요하며, 전환이 앞선 쓰기의 완료도 보장한다.
    auto* dxBuffer = static_cast<DirectX12Buffer*>(buffer);
    constexpr D3D12_RESOURCE_STATES readState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const bool recordedThisFrame = IsBufferStateRecordedThisFrame(buffer);
    const D3D12_RESOURCE_STATES beforeState = recordedThisFrame
        ? dxBuffer->GetCurrentState()
        : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (recordedThisFrame && (beforeState & readState) == readState)
        return EResult::Success;

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = beforeState;
    barrier.Transition.StateAfter = readState;
    m_CommandList->ResourceBarrier(1, &barrier);
    dxBuffer->SetCurrentState(readState);
    MarkBufferStateRecordedThisFrame(buffer);
    return EResult::Success;
}
EResult DirectX12RHI::TransitionStorageBufferToCopySource(RHIBuffer* buffer)
{
    if (!m_CommandList || !m_FrameRecording || !buffer || !buffer->GetNativeHandle() || buffer->GetBufferType() != ERHIBufferType::Storage)
        return EResult::InvalidArgument;

    // 이번 프레임에 이미 상태가 기록된 버퍼는 추적 중인 현재 상태를 사용하고,
    // 첫 전환 버퍼는 루트 UAV 쓰기로 UNORDERED_ACCESS로 승격되어 있다. 전환이 앞선 쓰기의 완료도 보장한다.
    auto* dxBuffer = static_cast<DirectX12Buffer*>(buffer);
    constexpr D3D12_RESOURCE_STATES copyState = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const bool recordedThisFrame = IsBufferStateRecordedThisFrame(buffer);
    const D3D12_RESOURCE_STATES beforeState = recordedThisFrame
        ? dxBuffer->GetCurrentState()
        : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (recordedThisFrame && (beforeState & copyState) == copyState)
        return EResult::Success;

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = beforeState;
    barrier.Transition.StateAfter = copyState;
    m_CommandList->ResourceBarrier(1, &barrier);
    dxBuffer->SetCurrentState(copyState);
    MarkBufferStateRecordedThisFrame(buffer);
    return EResult::Success;
}
EResult DirectX12RHI::TransitionBufferToIndirectArgument(RHIBuffer* buffer)
{
    if (!m_CommandList || !m_FrameRecording || !buffer || !buffer->GetNativeHandle() || buffer->GetBufferType() != ERHIBufferType::IndirectArgs)
        return EResult::InvalidArgument;

    // 이번 프레임에 이미 상태가 기록된 버퍼는 추적 중인 현재 상태를 사용하고,
    // 루트 UAV로 쓴 버퍼는 COMMON에서 UNORDERED_ACCESS로 암시적 승격되어 있다. 읽기 상태끼리는 합칠 수 있어 복사 원본도 함께 둔다(디버그 비교용 복사).
    auto* dxBuffer = static_cast<DirectX12Buffer*>(buffer);
    constexpr D3D12_RESOURCE_STATES readState = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_COPY_SOURCE;
    const bool recordedThisFrame = IsBufferStateRecordedThisFrame(buffer);
    const D3D12_RESOURCE_STATES beforeState = recordedThisFrame
        ? dxBuffer->GetCurrentState()
        : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (recordedThisFrame && (beforeState & readState) == readState)
        return EResult::Success;

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = beforeState;
    barrier.Transition.StateAfter = readState;
    m_CommandList->ResourceBarrier(1, &barrier);
    dxBuffer->SetCurrentState(readState);
    MarkBufferStateRecordedThisFrame(buffer);
    return EResult::Success;
}

void DirectX12RHI::GetDiagnosticShadowBinding(uint64& boundAtlas, uint64& tableAtlas, uint32& tableIndex, uint32& resourceState) const
{
    const auto* texture = static_cast<const DirectX12Texture*>(m_CurrentTextures[MAX_MATERIAL_TEXTURE_SLOTS + 5u]);
    // TableAtlas is CPU descriptor provenance, not a GPU-side read of the descriptor.
    boundAtlas = texture ? static_cast<uint64>(reinterpret_cast<uintptr_t>(texture->GetNativeHandle())) : 0;
    tableAtlas = m_DiagnosticLastShadowTableResource;
    tableIndex = m_LastAppliedPassTableIndex;
    resourceState = texture ? static_cast<uint32>(texture->GetCurrentState()) : 0u;
}

EResult DirectX12RHI::BindDiagnosticConstantFromInstanceRing(const void* data, uint32 size, uint32 slot)
{
    if (slot >= MAX_CONSTANT_BUFFER_SLOTS || !m_FrameRecording) return EResult::InvalidArgument;
    RHIBuffer* buffer = nullptr;
    uint32 offset = 0;
    const auto result = CopyToDynamicRingBuffer(data, size, buffer, offset);
    if (IsFailure(result)) return result;
    if (!buffer || offset % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT != 0) return EResult::Fail;
    auto& state = m_ConstantBuffers[slot];
    if (!state.isDynamic && state.buffer) Safe_Release(state.buffer);
    state.buffer = buffer;
    state.offset = offset;
    state.isDynamic = true;
    return EResult::Success;
}

void DirectX12RHI::ReadDiagnosticConstantBinding(uint32 slot, uint32 byteOffset, uint32& value,
    uint64& address, uint64& pipelineId) const
{
    pipelineId = m_CurrentPipeline ? reinterpret_cast<uintptr_t>(m_CurrentPipeline->GetNativeHandle()) : 0;
    if (slot >= MAX_CONSTANT_BUFFER_SLOTS) return;
    const auto& cb = m_ConstantBuffers[slot];
    if (!cb.buffer || !cb.buffer->GetNativeHandle()) return;
    const auto offset = cb.isDynamic ? cb.offset : 0u;
    auto* native = static_cast<ID3D12Resource*>(cb.buffer->GetNativeHandle());
    address = native->GetGPUVirtualAddress() + offset;
    const auto* data = static_cast<const uint8*>(cb.buffer->GetMappedPointer());
    if (data && uint64(offset) + byteOffset + sizeof(value) <= cb.buffer->GetSize())
        std::memcpy(&value, data + offset + byteOffset, sizeof(value));
}

EResult DirectX12RHI::CopyDiagnosticMappedBuffer(bool storage, uint32 slot, uint32 size,
    RHIBuffer* readback, uint32 destinationOffset, uint64& cpuHash)
{
    if (!m_CommandList || !m_FrameRecording || !m_CurrentRenderPass ||
        m_CurrentRenderPass->GetPassType() != ERenderPassType::Lighting || !readback ||
        readback->GetBufferType() != ERHIBufferType::Readback || !readback->GetNativeHandle() ||
        !size || uint64(destinationOffset) + size > readback->GetSize()) return EResult::InvalidArgument;
    RHIBuffer* source = nullptr;
    uint32 offset = 0;
    if (storage)
    {
        if (slot >= MAX_STORAGE_BUFFERS) return EResult::InvalidArgument;
        source = m_StorageBuffers[slot];
    }
    else
    {
        if (slot >= MAX_CONSTANT_BUFFER_SLOTS) return EResult::InvalidArgument;
        const auto& binding = m_ConstantBuffers[slot];
        source = binding.buffer;
        offset = binding.isDynamic ? binding.offset : 0u;
    }
    if (!source || !source->GetNativeHandle() || !source->GetMappedPointer() ||
        uint64(offset) + size > source->GetSize()) return EResult::InvalidArgument;
    auto* resource = static_cast<ID3D12Resource*>(source->GetNativeHandle());
    D3D12_HEAP_PROPERTIES heap{};
    D3D12_HEAP_FLAGS flags{};
    if (FAILED(resource->GetHeapProperties(&heap, &flags)) || heap.Type != D3D12_HEAP_TYPE_UPLOAD)
        return EResult::NotImplemented;
    const auto* sourceBytes = static_cast<const uint8*>(source->GetMappedPointer()) + offset;
    cpuHash = 14695981039346656037ull;
    for (uint32 i = 0; i < size; ++i) { cpuHash ^= sourceBytes[i]; cpuHash *= 1099511628211ull; }
    // UPLOAD stays GENERIC_READ (includes COPY_SOURCE), READBACK stays COPY_DEST.
    m_CommandList->CopyBufferRegion(static_cast<ID3D12Resource*>(readback->GetNativeHandle()),
        destinationOffset, resource, offset, size);
    return EResult::Success;
}

EResult DirectX12RHI::CopyDiagnosticColorRoi(RHITexture* texture, RHIBuffer* readback, uint32 x, uint32 y, uint32 readbackOffset, bool allowUnboundLightingPass)
{
    constexpr uint32 extent = 8u;
    constexpr uint32 pitch = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
    // DX12 BeginRenderPass is a logical pass with OMSetRenderTargets, not a native
    // D3D12 BeginRenderPass. Only the diagnostic draw capture may copy after unbinding.
    const bool activePassAllowed = allowUnboundLightingPass && m_CurrentRenderPass &&
        m_CurrentRenderPass->GetPassType() == ERenderPassType::Lighting &&
        m_CurrentRenderPass->GetRenderTargetCount() == 2u &&
        m_CurrentRenderPass->GetDepthStencilName().empty() &&
        m_DiagnosticBoundColors[0] == 0 && m_DiagnosticBoundColors[1] == 0;
    if (!m_CommandList || !m_FrameRecording || (m_CurrentRenderPass && !activePassAllowed) || !texture || !readback ||
        readback->GetBufferType() != ERHIBufferType::Readback || readbackOffset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT != 0 ||
        uint64(readbackOffset) + extent * pitch > readback->GetSize() ||
        !readback->GetNativeHandle() || !texture->GetNativeHandle() ||
        texture->GetSampleCount() != ETextureSampleCount::TextureSampleCount1 ||
        x > texture->GetWidth() || y > texture->GetHeight() ||
        texture->GetWidth() - x < extent || texture->GetHeight() - y < extent)
        return EResult::InvalidArgument;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    switch (texture->GetFormat())
    {
    case ETextureFormat::R8G8B8A8_UNORM: case ETextureFormat::R8G8B8A8_UNORM_SRGB: format = DXGI_FORMAT_R8G8B8A8_UNORM; break;
    case ETextureFormat::B8G8R8A8_UNORM: case ETextureFormat::B8G8R8A8_UNORM_SRGB: format = DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case ETextureFormat::R16G16B16A16_FLOAT: format = DXGI_FORMAT_R16G16B16A16_FLOAT; break;
    case ETextureFormat::R32G32B32A32_FLOAT: format = DXGI_FORMAT_R32G32B32A32_FLOAT; break;
    case ETextureFormat::R11G11B10_UFLOAT: format = DXGI_FORMAT_R11G11B10_FLOAT; break;
    case ETextureFormat::R32_FLOAT: format = DXGI_FORMAT_R32_FLOAT; break;
    default: return EResult::NotImplemented;
    }
    auto* dxTexture = static_cast<DirectX12Texture*>(texture);
    auto* resource = static_cast<ID3D12Resource*>(texture->GetNativeHandle());
    if ((resource->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0)
        return EResult::NotImplemented;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = dxTexture->GetCurrentState();
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const bool transition = barrier.Transition.StateBefore != barrier.Transition.StateAfter;
    if (transition) m_CommandList->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
    src.pResource = resource;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    dst.pResource = static_cast<ID3D12Resource*>(readback->GetNativeHandle());
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = readbackOffset;
    dst.PlacedFootprint.Footprint = { format, extent, extent, 1u, pitch };
    const D3D12_BOX region{ x, y, 0, x + extent, y + extent, 1 };
    m_CommandList->CopyTextureRegion(&dst, 0, 0, 0, &src, &region);
    if (transition)
    {
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        m_CommandList->ResourceBarrier(1, &barrier);
    }
    return EResult::Success;
}

EResult DirectX12RHI::CopyBufferToReadback(RHIBuffer* source, RHIBuffer* readback, uint32 size)
{
    if (!m_CommandList || !m_FrameRecording || !source || !readback || size == 0)
        return EResult::InvalidArgument;
    if (readback->GetBufferType() != ERHIBufferType::Readback || !readback->GetNativeHandle() || !source->GetNativeHandle())
        return EResult::InvalidArgument;
    if (size > source->GetSize() || size > readback->GetSize())
        return EResult::InvalidArgument;
    auto* dxSource = static_cast<DirectX12Buffer*>(source);
    if (!IsBufferStateRecordedThisFrame(source) || (dxSource->GetCurrentState() & D3D12_RESOURCE_STATE_COPY_SOURCE) == 0)
        return EResult::Fail;

    // Readback 버퍼는 만들 때부터 COPY_DEST이고 이 함수 밖에서 상태를 바꾸지 않는다.
    m_CommandList->CopyBufferRegion(static_cast<ID3D12Resource*>(readback->GetNativeHandle()), 0,
        static_cast<ID3D12Resource*>(source->GetNativeHandle()), 0, size);
    return EResult::Success;
}
#pragma endregion

#pragma region Setter
EResult DirectX12RHI::SetClearColor(vec4 color)
{
    m_ClearColor = color;
    return EResult::Success;
}

EResult DirectX12RHI::SetViewport(int32 x, int32 y, uint32 width, uint32 height)
{
    if (!m_CommandList) return EResult::Fail;
    D3D12_VIEWPORT viewport = {};
    viewport.TopLeftX = static_cast<FLOAT>(x);
    viewport.TopLeftY = static_cast<FLOAT>(y);
    viewport.Width = static_cast<FLOAT>(width);
    viewport.Height = static_cast<FLOAT>(height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor = { x, y, x + (LONG)width, y + (LONG)height };
    m_CommandList->RSSetViewports(1, &viewport);
    m_CommandList->RSSetScissorRects(1, &scissor);
    return EResult::Success;
}

EResult DirectX12RHI::SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom)
{
    if (!m_CommandList || left >= right || top >= bottom || right > INT32_MAX || bottom > INT32_MAX)
        return EResult::InvalidArgument;
    const D3D12_RECT rect{ static_cast<LONG>(left), static_cast<LONG>(top), static_cast<LONG>(right),
        static_cast<LONG>(bottom) };
    m_CommandList->RSSetScissorRects(1, &rect);
    return EResult::Success;
}
#pragma endregion

#pragma region Frame Metrics
void DirectX12RHI::InitializeCapabilities()
{
    m_Capabilities.SupportsCompute = true;      // D3D12 기본 지원
    m_Capabilities.SupportsIndirectDraw = m_DrawIndexedIndirectSignature != nullptr; // ExecuteIndirect 명령 서명을 만들었을 때만
    m_Capabilities.SupportsInstancing = true;
    m_Capabilities.SupportsDynamicVertexBuffers = true;
    m_Capabilities.SupportsStorageTextures = true;
    m_Capabilities.SupportsTextureReadback = true;
    m_Capabilities.SupportsAdvancedDeferredPasses = true;
    m_Capabilities.SupportsExternalUpscaler = true;
    m_Capabilities.MaxComputeWorkGroupInvocations = 1024;

    // Mesh Shader 지원 여부
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7 = {};
    if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7))))
        m_Capabilities.SupportsMeshShaders = (options7.MeshShaderTier >= D3D12_MESH_SHADER_TIER_1);

    // DXR (Raytracing) 지원 여부
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5 = {};
    if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))))
    {
        m_Capabilities.SupportsRaytracing = (options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0);
        if (options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1)
            m_Capabilities.RaytracingTier = 11;
        else if (m_Capabilities.SupportsRaytracing)
            m_Capabilities.RaytracingTier = 10;
    }

    // 최고 Shader Model: 런타임이 모르는 버전을 요청하면 실패하므로 높은 버전부터 낮춰 가며 조회한다.
    constexpr D3D_SHADER_MODEL shaderModelCandidates[] = {
        D3D_SHADER_MODEL_6_7, D3D_SHADER_MODEL_6_6, D3D_SHADER_MODEL_6_5, D3D_SHADER_MODEL_6_4,
        D3D_SHADER_MODEL_6_3, D3D_SHADER_MODEL_6_2, D3D_SHADER_MODEL_6_1, D3D_SHADER_MODEL_6_0 };
    for (const D3D_SHADER_MODEL candidate : shaderModelCandidates)
    {
        D3D12_FEATURE_DATA_SHADER_MODEL shaderModel = { candidate };
        if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel))))
        {
            m_Capabilities.HighestShaderModel = static_cast<uint32>(shaderModel.HighestShaderModel);
            break;
        }
    }

    // 인라인 RayQuery: DXR Tier 1.1 + Shader Model 6.5 + 가속 구조 생성·기록용 인터페이스.
    m_Capabilities.SupportsInlineRaytracing = m_Device5 && m_CommandList4 && m_Capabilities.RaytracingTier >= 11 &&
        m_Capabilities.HighestShaderModel >= static_cast<uint32>(D3D_SHADER_MODEL_6_5);

    ENGINE_LOG_INFO("D3D12 raytracing tier: {}, highest shader model: 0x{:X}, inline raytracing: {}",
        m_Capabilities.RaytracingTier, m_Capabilities.HighestShaderModel, m_Capabilities.SupportsInlineRaytracing);

    // Bindless (Descriptor Indexing) 지원 여부
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
    if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))))
        m_Capabilities.SupportsDescriptorIndexing = (options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_3);
    m_Capabilities.SupportsBindlessResources = m_BindlessSupported;

    // Enhanced Barriers (D3D12_OPTIONS12) 지원 여부 조회
    D3D12_FEATURE_DATA_D3D12_OPTIONS12 options12 = {};
    if (SUCCEEDED(m_Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &options12, sizeof(options12))))
        m_EnhancedBarriersSupported = (options12.EnhancedBarriersSupported == TRUE) && (m_CommandList7 != nullptr);
    else
        m_EnhancedBarriersSupported = false;

    ComPtr<IDXGIAdapter3> adapter3;
    const bool hasMemoryBudget = m_Adapter && SUCCEEDED(m_Adapter.As(&adapter3));

    m_Capabilities.SupportsAsyncCompute = m_AsyncComputeSupported;
    m_Capabilities.SupportsCopyQueue = m_CopyQueueSupported;
    m_Capabilities.SupportsEnhancedBarriers = m_EnhancedBarriersSupported;
    m_Capabilities.SupportsTimestampQueries = (m_TimestampQueryHeap != nullptr) && (m_TimestampFrequency > 0);
    m_Capabilities.SupportsMemoryBudgetQuery = hasMemoryBudget;
    m_Capabilities.SupportsPipelineCache = (m_PipelineLibrary != nullptr);
    m_Capabilities.SupportsTransientHeapAliasing = (m_Device != nullptr);
    m_Capabilities.SupportsSM66DynamicResources = m_SM66DynamicResourcesSupported;

    ENGINE_LOG_INFO("D3D12 Explicit RHI 2.0: enhancedBarriers={}, asyncCompute={}, copyQueue={}, timestamps={}, memoryBudget={}, pipelineCache={}",
        m_EnhancedBarriersSupported, m_AsyncComputeSupported, m_CopyQueueSupported,
        m_Capabilities.SupportsTimestampQueries, m_Capabilities.SupportsMemoryBudgetQuery, m_Capabilities.SupportsPipelineCache);
}

void DirectX12RHI::InitializeTimestampQueries()
{
    if (FAILED(m_CommandQueue->GetTimestampFrequency(&m_TimestampFrequency)))
        m_TimestampFrequency = 0;

    D3D12_QUERY_HEAP_DESC heapDesc = {};
    heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    heapDesc.Count = MAX_TIMESTAMP_QUERIES;
    if (FAILED(m_Device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&m_TimestampQueryHeap))))
        return;

    const uint64 bufferSize = MAX_TIMESTAMP_QUERIES * sizeof(uint64);
    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC resDesc = {};
    resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resDesc.Width = bufferSize;
    resDesc.Height = 1;
    resDesc.DepthOrArraySize = 1;
    resDesc.MipLevels = 1;
    resDesc.Format = DXGI_FORMAT_UNKNOWN;
    resDesc.SampleDesc.Count = 1;
    resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    for (uint32 i = 0; i < MAX_SWAPCHAIN_BUFFERS; ++i)
    {
        m_Device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_TimestampReadbackBuffers[i]));
    }
}

void DirectX12RHI::BeginPassMetrics(const std::wstring& passName)
{
    RHI::BeginPassMetrics(passName);

    // 열린 구간마다 종료 쿼리 하나를 남겨 두어 중첩되어도 종료 시각을 기록할 수 있게 한다.
    uint32 openIndex = UINT32_MAX;
    if (m_CommandList && m_TimestampQueryHeap && (m_TimestampQueryCount + m_OpenTimestampCount + 2 <= MAX_TIMESTAMP_QUERIES))
    {
        const uint32 startIndex = m_TimestampQueryCount++;
        m_CommandList->EndQuery(m_TimestampQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, startIndex);

        PassQueryRange range{};
        range.passName = passName;
        range.startIndex = startIndex;
        range.depth = static_cast<uint32>(m_OpenPassQueries.size());
        openIndex = static_cast<uint32>(m_ActivePassQueries.size());
        m_ActivePassQueries.push_back(range);
        ++m_OpenTimestampCount;
    }
    m_OpenPassQueries.push_back(openIndex);
}

void DirectX12RHI::EndPassMetrics()
{
    if (m_OpenPassQueries.empty())
        return;

    const uint32 openIndex = m_OpenPassQueries.back();
    m_OpenPassQueries.pop_back();
    if (openIndex != UINT32_MAX)
    {
        const uint32 endIndex = m_TimestampQueryCount++;
        m_CommandList->EndQuery(m_TimestampQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, endIndex);
        m_ActivePassQueries[openIndex].endIndex = endIndex;
        --m_OpenTimestampCount;
    }

    RHI::EndPassMetrics();

    // 직전 회수된 해당 패스의 GPU 시간 주입
    if (!m_CurrentFrameMetrics.PassMetrics.empty())
    {
        auto& metric = m_CurrentFrameMetrics.PassMetrics.back();
        if (auto it = m_LastGPUTimestampResults.find(metric.PassName); it != m_LastGPUTimestampResults.end())
            metric.GPUTimeMs = it->second.TimeMs;
    }
}

void DirectX12RHI::EndMetricsFrame(bool renderSucceeded)
{
    RHI::EndMetricsFrame(renderSucceeded);
    // 이 렌더 호출에 속한 최상위 패스만 합산한다. 회수된 스왑체인 프레임 하나의 합은 호출(뷰)과 무관하다.
    f32 totalGpuMs = 0.0f;
    for (const auto& pass : m_CurrentFrameMetrics.PassMetrics)
    {
        if (pass.Depth == 0)
            totalGpuMs += pass.GPUTimeMs;
    }
    m_CurrentFrameMetrics.TotalGPUTimeMs = totalGpuMs;
    m_LastFrameMetrics = m_CurrentFrameMetrics;
}

void DirectX12RHI::InitializeExplicitRHI()
{
    if (!m_Device || !m_CommandQueue)
        return;

    m_DirectQueue = DX12Queue::Create(m_Device.Get(), m_CommandQueue.Get(), ERHIQueueType::Direct);
    if (m_ComputeCommandQueue)
        m_AsyncComputeQueue = DX12Queue::Create(m_Device.Get(), m_ComputeCommandQueue.Get(), ERHIQueueType::AsyncCompute);
    if (m_CopyCommandQueue)
        m_CopyQueue = DX12Queue::Create(m_Device.Get(), m_CopyCommandQueue.Get(), ERHIQueueType::Copy);

    if (m_CommandList)
        m_PrimaryCommandList = DX12CommandList::CreatePrimaryWrapper(this, m_CommandList.Get(), m_CommandList7.Get(), m_EnhancedBarriersSupported);

    m_ExplicitDevice = DX12Device::Create(this);
}

void DirectX12RHI::DestroyExplicitRHI()
{
    Safe_Release(m_ExplicitDevice);
    Safe_Release(m_PrimaryCommandList);
    Safe_Release(m_CopyQueue);
    Safe_Release(m_AsyncComputeQueue);
    Safe_Release(m_DirectQueue);
}

RHIDevice* DirectX12RHI::GetRHIDevice() const
{
    return m_ExplicitDevice;
}

RHIQueue* DirectX12RHI::GetQueue(ERHIQueueType type) const
{
    switch (type)
    {
    case ERHIQueueType::Direct:
        return m_DirectQueue;
    case ERHIQueueType::AsyncCompute:
        return m_AsyncComputeQueue ? m_AsyncComputeQueue : m_DirectQueue;
    case ERHIQueueType::Copy:
        return m_CopyQueue ? m_CopyQueue : m_DirectQueue;
    default:
        return m_DirectQueue;
    }
}

RHICommandList* DirectX12RHI::CreateCommandList(ERHIQueueType type)
{
    if (!m_Device)
        return nullptr;
    ERHIQueueType effectiveType = type;
    if (type == ERHIQueueType::AsyncCompute && !m_AsyncComputeSupported)
        effectiveType = ERHIQueueType::Direct;
    else if (type == ERHIQueueType::Copy && !m_CopyQueueSupported)
        effectiveType = ERHIQueueType::Direct;
    return DX12CommandList::CreateStandalone(this, m_Device.Get(), effectiveType, m_EnhancedBarriersSupported);
}

RHIFence* DirectX12RHI::CreateFence(uint64 initialValue)
{
    if (!m_Device)
        return nullptr;
    return DX12Fence::Create(m_Device.Get(), initialValue);
}

RHICommandList* DirectX12RHI::GetPrimaryCommandList() const
{
    return m_PrimaryCommandList;
}

EResult DirectX12RHI::GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const
{
    outStats = {};
    // 열거 순서의 첫 어댑터가 아니라 실제로 장치를 생성한 어댑터의 메모리를 조회한다.
    ComPtr<IDXGIAdapter3> adapter3;
    if (m_Adapter && SUCCEEDED(m_Adapter.As(&adapter3)))
    {
        DXGI_QUERY_VIDEO_MEMORY_INFO localInfo{};
        if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &localInfo)))
        {
            outStats.vramBudgetBytes = localInfo.Budget;
            outStats.vramUsageBytes = localInfo.CurrentUsage;
            outStats.vramBudgetMB = localInfo.Budget / (1024ull * 1024ull);
            outStats.vramUsageMB = localInfo.CurrentUsage / (1024ull * 1024ull);
            outStats.budgetQuerySupported = true;
        }
        DXGI_QUERY_VIDEO_MEMORY_INFO nonLocalInfo{};
        if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonLocalInfo)))
        {
            outStats.sharedBudgetBytes = nonLocalInfo.Budget;
            outStats.sharedUsageBytes = nonLocalInfo.CurrentUsage;
            outStats.sharedUsageMB = nonLocalInfo.CurrentUsage / (1024ull * 1024ull);
        }
    }

    if (m_RtvAllocator) outStats.allocatedDescriptors += m_RtvAllocator->GetAllocatedCount();
    if (m_DsvAllocator) outStats.allocatedDescriptors += m_DsvAllocator->GetAllocatedCount();
    if (m_SrvAllocator) outStats.allocatedDescriptors += m_SrvAllocator->GetAllocatedCount();
    if (m_SamplerAllocator) outStats.allocatedDescriptors += m_SamplerAllocator->GetAllocatedCount();

    return outStats.budgetQuerySupported ? EResult::Success : EResult::NotImplemented;
}

RHIMemoryStats DirectX12RHI::QueryMemoryStats()
{
    RHIGpuMemoryStats gpuStats{};
    GetGpuMemoryStats(gpuStats);
    return gpuStats.ToLegacyMemoryStats();
}
#pragma endregion
