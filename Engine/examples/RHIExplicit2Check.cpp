#include "RHI.h"
#include "RHICommandList.h"
#include "RHIBuffer.h"
#include "RHITexture.h"
#include "Renderer.h"

#if !defined(__EMSCRIPTEN__)
#include "VulkanExplicitRHI.h"
#endif
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "DirectX12ExplicitRHI.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <cstdio>
#include <cstring>
#include <string>

using namespace Engine;

namespace
{
    int g_Failures = 0;

    void Expect(bool condition, const char* message)
    {
        if (condition)
            return;
        std::fprintf(stderr, "RHIExplicit2Check failed: %s\n", message);
        ++g_Failures;
    }

    class DummyBuffer final : public RHIBuffer
    {
    public:
        DummyBuffer() : RHIBuffer(nullptr, ERHIBufferType::Storage, 256u, 4u) {}
        void Free() override {}
        void* GetNativeHandle() const override { return const_cast<DummyBuffer*>(this); }
        void SetNativeHandle(void*) override {}
        void SetData(const void*, uint32) override {}
    };

    class DummyTexture final : public RHITexture
    {
    public:
        DummyTexture() : RHITexture(nullptr, 64u, 64u) {}
        void Free() override {}
        void* GetNativeHandle() const override { return const_cast<DummyTexture*>(this); }
        void SetNativeHandle(void*) override {}
    };

    class FallbackStubRHI final : public RHI
    {
    protected:
        EResult Initialize(void*) override { return EResult::Success; }

    public:
        EResult BeginFrame() override { return EResult::Success; }
        EResult EndFrame() override { return EResult::Success; }
        RHIBuffer* CreateBuffer(void*, uint32, uint32, ERHIBufferType) override { return nullptr; }
        RHIBuffer* CreateVertexBuffer(void*, uint32, uint32) override { return nullptr; }
        RHIBuffer* CreateIndexBuffer(void*, uint32, uint32) override { return nullptr; }
        RHITexture* CreateTextureFromFile(const char*) override { return nullptr; }
        RHITexture* CreateTextureFromFile(const wchar_t*) override { return nullptr; }
        RHITexture* CreateTexture(const RHITextureDesc&) override { return nullptr; }
        RHITexture* CreateTextureFromNativeHandle(void*) override { return nullptr; }
        RHIPipeline* CreatePipeline(const RHIPipelineDesc&) override { return nullptr; }
        RHISampler* CreateSampler(const SamplerDesc&) override { return nullptr; }
        RHIShader* CreateShader(const RHIShaderDesc&) override { return nullptr; }
        EResult BindRenderTarget(RHITexture*, RHITexture*) override { return EResult::Success; }
        EResult BindTextureSampler(RHITexture*, RHISampler*, uint32) override { return EResult::Success; }
        EResult BindRenderTargets(uint32, RHITexture**, RHITexture*) override { return EResult::Success; }
        EResult BindShader(RHIShader*) override { return EResult::Success; }
        EResult BindPipeline(RHIPipeline*) override { return EResult::Success; }
        EResult BindSampler(RHISampler*) override { return EResult::Success; }
        EResult ClearRenderTarget(RHITexture*, vec4) override { return EResult::Success; }
        EResult ClearDepthStencil(RHITexture*, f32, uint8) override { return EResult::Success; }
        EResult Draw(uint32) override { return EResult::Success; }
        EResult DrawIndexed(uint32) override { return EResult::Success; }
        EResult DrawInstanced(uint32, uint32, uint32, uint32) override { return EResult::Success; }
        EResult DrawIndexedInstanced(uint32, uint32, uint32, int32, uint32) override { return EResult::Success; }
        EResult DrawTexture(RHITexture*) override { return EResult::Success; }
        EResult SetClearColor(vec4) override { return EResult::Success; }
        EResult SetViewport(int32, int32, uint32, uint32) override { return EResult::Success; }
        EResult SetScissorRect(uint32, uint32, uint32, uint32) override { return EResult::Success; }
        void* GetNativeRHI() const override { return nullptr; }
        void* GetWindowHandle() const override { return nullptr; }
    };

    class MockFence final : public RHIFence
    {
    public:
        explicit MockFence(uint64 init = 0ull) : m_Completed(init) { m_LastSignaledValue = init; }
        void Free() override {}
        uint64 GetCompletedValue() const override { return m_Completed; }
        EResult SignalOnCPU(uint64 value) override
        {
            if (value > m_Completed)
                m_Completed = value;
            NotifyQueuedSignalValue(value);
            return EResult::Success;
        }
        EResult WaitOnCPU(uint64 value, uint64) override
        {
            return (m_Completed >= value) ? EResult::Success : EResult::Fail;
        }
    private:
        uint64 m_Completed = 0ull;
    };

    class MockCommandList final : public RHICommandList
    {
    public:
        explicit MockCommandList(ERHIQueueType queueType) : RHICommandList(queueType) {}
        void Free() override {}

        EResult Begin() override
        {
            if (!IsSuccess(ValidateBeginTransition()))
                return EResult::Fail;
            m_RecordedCommandCount = 0u;
            m_RecordedBarrierCount = 0u;
            m_State = ERHICommandListState::Recording;
            return EResult::Success;
        }

        EResult End() override
        {
            if (!IsSuccess(ValidateEndTransition()))
                return EResult::Fail;
            m_State = ERHICommandListState::Closed;
            return EResult::Success;
        }

        using RHICommandList::ResourceBarrier;
        EResult ResourceBarrier(const RHIBarrierDesc& desc) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            if (desc.IsEmpty())
                return EResult::Success;
            if (!IsSuccess(ValidateRHIBarrierDesc(m_QueueType, desc)))
                return EResult::InvalidArgument;
            m_RecordedBarrierCount += desc.textureBarrierCount + desc.bufferBarrierCount;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult SetPipeline(RHIPipeline*) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            if (m_QueueType == ERHIQueueType::Copy)
                return EResult::InvalidArgument;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult SetRenderTargets(uint32, RHITexture* const*, RHITexture*) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            if (m_QueueType != ERHIQueueType::Direct)
                return EResult::InvalidArgument;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult DrawIndexedInstanced(uint32, uint32, uint32, int32, uint32) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            if (m_QueueType != ERHIQueueType::Direct)
                return EResult::InvalidArgument;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult Dispatch(uint32 x, uint32 y, uint32 z) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            if (m_QueueType == ERHIQueueType::Copy || x == 0u || y == 0u || z == 0u)
                return EResult::InvalidArgument;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult CopyBuffer(RHIBuffer* src, uint64, RHIBuffer* dst, uint64, uint64 size) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            if (!src || !dst || size == 0ull)
                return EResult::InvalidArgument;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult CopyTexture(RHITexture* src, RHITexture* dst) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            if (!src || !dst)
                return EResult::InvalidArgument;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult BeginTimestampQuery(uint32) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }

        EResult EndTimestampQuery(uint32) override
        {
            if (!IsSuccess(ValidateRecordingState()))
                return EResult::Fail;
            ++m_RecordedCommandCount;
            return EResult::Success;
        }
    };

    class MockQueue final : public RHIQueue
    {
    public:
        explicit MockQueue(ERHIQueueType queueType) : RHIQueue(queueType) {}
        void Free() override {}

        using RHIQueue::Submit;
        EResult Submit(RHICommandList* const* lists, uint32 count) override
        {
            if (count == 0u)
                return EResult::Success;
            if (!lists)
                return EResult::InvalidArgument;
            for (uint32 i = 0u; i < count; ++i)
            {
                if (!lists[i] || lists[i]->GetState() != ERHICommandListState::Closed)
                    return EResult::InvalidArgument;
            }
            for (uint32 i = 0u; i < count; ++i)
                lists[i]->NotifySubmitted();
            return EResult::Success;
        }

        EResult Signal(RHIFence* fence, uint64 value) override
        {
            if (!fence)
                return EResult::InvalidArgument;
            return fence->SignalOnCPU(value);
        }

        EResult Wait(RHIFence* fence, uint64 value) override
        {
            if (!fence)
                return EResult::InvalidArgument;
            return fence->WaitOnCPU(value);
        }
    };

    void CheckQueueAndStateContracts()
    {
        Expect(std::strcmp(RHIQueueTypeToString(ERHIQueueType::Direct), "Direct") == 0, "Direct queue string");
        Expect(std::strcmp(RHIQueueTypeToString(ERHIQueueType::AsyncCompute), "AsyncCompute") == 0, "AsyncCompute queue string");
        Expect(std::strcmp(RHIQueueTypeToString(ERHIQueueType::Copy), "Copy") == 0, "Copy queue string");

        Expect(std::strcmp(RHIResourceStateToString(ERHIResourceState::Undefined), "Undefined") == 0, "Undefined state string");
        Expect(std::strcmp(RHIResourceStateToString(ERHIResourceState::RenderTarget), "RenderTarget") == 0, "RenderTarget state string");
        Expect(std::strcmp(RHIResourceStateToString(ERHIResourceState::Present), "Present") == 0, "Present state string");

        Expect(IsRHIResourceWriteState(ERHIResourceState::UnorderedAccess), "UAV must be a write state");
        Expect(IsRHIResourceWriteState(ERHIResourceState::RenderTarget), "RenderTarget must be a write state");
        Expect(IsRHIResourceWriteState(ERHIResourceState::DepthWrite), "DepthWrite must be a write state");
        Expect(IsRHIResourceWriteState(ERHIResourceState::CopyDest), "CopyDest must be a write state");
        Expect(!IsRHIResourceWriteState(ERHIResourceState::ShaderResource), "ShaderResource must not be a write state");
        Expect(!IsRHIResourceWriteState(ERHIResourceState::DepthRead), "DepthRead must not be a write state");

        // Direct 큐는 모든 상태 허용
        Expect(IsRHIResourceStateValidForQueue(ERHIQueueType::Direct, ERHIResourceState::RenderTarget), "Direct allows RenderTarget");
        Expect(IsRHIResourceStateValidForQueue(ERHIQueueType::Direct, ERHIResourceState::Present), "Direct allows Present");

        // AsyncCompute 큐는 그래픽 전용 상태 거부
        Expect(IsRHIResourceStateValidForQueue(ERHIQueueType::AsyncCompute, ERHIResourceState::UnorderedAccess), "Compute allows UAV");
        Expect(IsRHIResourceStateValidForQueue(ERHIQueueType::AsyncCompute, ERHIResourceState::ShaderResource), "Compute allows SRV");
        Expect(!IsRHIResourceStateValidForQueue(ERHIQueueType::AsyncCompute, ERHIResourceState::RenderTarget), "Compute rejects RenderTarget");
        Expect(!IsRHIResourceStateValidForQueue(ERHIQueueType::AsyncCompute, ERHIResourceState::DepthWrite), "Compute rejects DepthWrite");
        Expect(!IsRHIResourceStateValidForQueue(ERHIQueueType::AsyncCompute, ERHIResourceState::Present), "Compute rejects Present");

        // Copy 큐는 Copy/Common/Undefined만 허용
        Expect(IsRHIResourceStateValidForQueue(ERHIQueueType::Copy, ERHIResourceState::CopySource), "Copy allows CopySource");
        Expect(IsRHIResourceStateValidForQueue(ERHIQueueType::Copy, ERHIResourceState::CopyDest), "Copy allows CopyDest");
        Expect(IsRHIResourceStateValidForQueue(ERHIQueueType::Copy, ERHIResourceState::Common), "Copy allows Common");
        Expect(!IsRHIResourceStateValidForQueue(ERHIQueueType::Copy, ERHIResourceState::UnorderedAccess), "Copy rejects UAV");
        Expect(!IsRHIResourceStateValidForQueue(ERHIQueueType::Copy, ERHIResourceState::ShaderResource), "Copy rejects SRV");
    }

    void CheckBarrierValidationAndCommandListStateMachine()
    {
        DummyTexture tex;
        DummyBuffer buf;

        // 유효한 텍스처 + 버퍼 일괄 배리어
        RHITextureBarrierDesc validTexBarrier{};
        validTexBarrier.resource = &tex;
        validTexBarrier.beforeState = ERHIResourceState::RenderTarget;
        validTexBarrier.afterState = ERHIResourceState::ShaderResource;

        RHIBufferBarrierDesc validBufBarrier{};
        validBufBarrier.resource = &buf;
        validBufBarrier.beforeState = ERHIResourceState::UnorderedAccess;
        validBufBarrier.afterState = ERHIResourceState::ShaderResource;

        RHIBarrierDesc batch{};
        batch.textureBarriers = &validTexBarrier;
        batch.textureBarrierCount = 1u;
        batch.bufferBarriers = &validBufBarrier;
        batch.bufferBarrierCount = 1u;
        Expect(IsSuccess(ValidateRHIBarrierDesc(ERHIQueueType::Direct, batch)), "Direct queue must accept valid tex+buf batch");

        // 잘못된 배리어 거부 검증
        RHITextureBarrierDesc badUndefined = validTexBarrier;
        badUndefined.afterState = ERHIResourceState::Undefined;
        RHIBarrierDesc badDesc{};
        badDesc.textureBarriers = &badUndefined;
        badDesc.textureBarrierCount = 1u;
        Expect(ValidateRHIBarrierDesc(ERHIQueueType::Direct, badDesc) == EResult::InvalidArgument, "afterState=Undefined must be rejected");

        RHITextureBarrierDesc nullTex = validTexBarrier;
        nullTex.resource = nullptr;
        badDesc.textureBarriers = &nullTex;
        Expect(ValidateRHIBarrierDesc(ERHIQueueType::Direct, badDesc) == EResult::InvalidArgument, "null texture resource must be rejected");

        RHIBufferBarrierDesc badBufRT = validBufBarrier;
        badBufRT.afterState = ERHIResourceState::RenderTarget;
        RHIBarrierDesc badBufDesc{};
        badBufDesc.bufferBarriers = &badBufRT;
        badBufDesc.bufferBarrierCount = 1u;
        Expect(ValidateRHIBarrierDesc(ERHIQueueType::Direct, badBufDesc) == EResult::InvalidArgument, "buffer afterState=RenderTarget must be rejected");

        // AsyncCompute 큐에서 RenderTarget 배리어 거부
        RHIBarrierDesc rtOnCompute{};
        rtOnCompute.textureBarriers = &validTexBarrier;
        rtOnCompute.textureBarrierCount = 1u;
        Expect(ValidateRHIBarrierDesc(ERHIQueueType::AsyncCompute, rtOnCompute) == EResult::InvalidArgument, "RenderTarget barrier on AsyncCompute must be rejected");

        // 커맨드 리스트 상태 머신 검증
        MockCommandList cmd(ERHIQueueType::Direct);
        MockQueue queue(ERHIQueueType::Direct);
        MockFence fence(0ull);

        Expect(cmd.GetState() == ERHICommandListState::Initial, "CommandList must start in Initial state");
        Expect(!IsSuccess(cmd.End()), "End() before Begin() must fail");
        Expect(!IsSuccess(cmd.ResourceBarrier(validTexBarrier)), "ResourceBarrier() before Begin() must fail");
        Expect(!IsSuccess(cmd.Dispatch(1u, 1u, 1u)), "Dispatch() before Begin() must fail");
        Expect(!IsSuccess(queue.Submit(&cmd)), "Submit() on Initial command list must fail");

        Expect(IsSuccess(cmd.Begin()), "Begin() must succeed from Initial");
        Expect(cmd.IsRecording(), "CommandList must be Recording after Begin()");
        Expect(!IsSuccess(cmd.Begin()), "Nested Begin() must fail");
        Expect(IsSuccess(cmd.ResourceBarrier(batch)), "ResourceBarrier() while recording must succeed");
        Expect(cmd.GetRecordedBarrierCount() == 2u, "RecordedBarrierCount must equal 2");
        Expect(IsSuccess(cmd.BeginTimestampQuery(0u)), "BeginTimestampQuery while recording must succeed");
        Expect(IsSuccess(cmd.Dispatch(4u, 1u, 1u)), "Dispatch while recording must succeed");
        Expect(IsSuccess(cmd.EndTimestampQuery(1u)), "EndTimestampQuery while recording must succeed");
        Expect(!IsSuccess(queue.Submit(&cmd)), "Submit() while still Recording must fail");

        Expect(IsSuccess(cmd.End()), "End() must succeed from Recording");
        Expect(cmd.GetState() == ERHICommandListState::Closed, "CommandList must be Closed after End()");
        Expect(IsSuccess(queue.Submit(&cmd)), "Submit() on Closed command list must succeed");
        Expect(cmd.GetState() == ERHICommandListState::Submitted, "CommandList must be Submitted after Submit()");
        Expect(IsSuccess(queue.SignalFence(&fence, 5ull)), "SignalFence(5) must succeed");
        Expect(fence.GetCompletedValue() == 5ull && fence.GetLastSignaledValue() == 5ull, "Fence must advance to 5");
        Expect(IsSuccess(queue.WaitFence(&fence, 5ull)), "WaitFence(5) must succeed");
        Expect(IsSuccess(cmd.Begin()), "Re-recording Submitted command list via Begin() must succeed");
        Expect(IsSuccess(cmd.End()), "Closing re-recorded command list must succeed");

        // RHI 기본 폴백 계약 검증 (WebGPURHI / SDLGPURHI 호환성)
        FallbackStubRHI stub;
        Expect(stub.GetDevice() == nullptr, "Base RHI::GetDevice() must default to nullptr");
        Expect(stub.GetQueue(ERHIQueueType::Direct) == nullptr, "Base RHI::GetQueue() must default to nullptr");
        Expect(stub.CreateCommandList(ERHIQueueType::Direct) == nullptr, "Base RHI::CreateCommandList() must default to nullptr");
        Expect(stub.CreateFence(0ull) == nullptr, "Base RHI::CreateFence() must default to nullptr");
        Expect(stub.GetPrimaryCommandList() == nullptr, "Base RHI::GetPrimaryCommandList() must default to nullptr");
        Expect(!stub.SupportsAsyncCompute(), "Base RHI::SupportsAsyncCompute() must default to false");
        Expect(!stub.SupportsEnhancedBarriers(), "Base RHI::SupportsEnhancedBarriers() must default to false");
        RHIGpuMemoryStats memStats{};
        Expect(stub.GetGpuMemoryStats(memStats) == EResult::NotImplemented, "Base RHI::GetGpuMemoryStats() must default to NotImplemented");
    }

    void CheckBackendStateMappings()
    {
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
        Expect(ToD3D12CommandListType(ERHIQueueType::Direct) == D3D12_COMMAND_LIST_TYPE_DIRECT, "DX12 Direct queue mapping");
        Expect(ToD3D12CommandListType(ERHIQueueType::AsyncCompute) == D3D12_COMMAND_LIST_TYPE_COMPUTE, "DX12 Compute queue mapping");
        Expect(ToD3D12CommandListType(ERHIQueueType::Copy) == D3D12_COMMAND_LIST_TYPE_COPY, "DX12 Copy queue mapping");

        const D3D12EnhancedBarrierState dxUndef = ToD3D12EnhancedBarrierState(ERHIResourceState::Undefined, ERHIQueueType::Direct);
        Expect(dxUndef.sync == D3D12_BARRIER_SYNC_NONE && dxUndef.access == D3D12_BARRIER_ACCESS_NO_ACCESS &&
            dxUndef.layout == D3D12_BARRIER_LAYOUT_UNDEFINED, "DX12 Enhanced Barrier Undefined mapping");

        const D3D12EnhancedBarrierState dxPresent = ToD3D12EnhancedBarrierState(ERHIResourceState::Present, ERHIQueueType::Direct);
        Expect(dxPresent.sync == D3D12_BARRIER_SYNC_NONE && dxPresent.access == D3D12_BARRIER_ACCESS_NO_ACCESS &&
            dxPresent.layout == D3D12_BARRIER_LAYOUT_PRESENT, "DX12 Enhanced Barrier Present mapping");

        const D3D12EnhancedBarrierState dxRT = ToD3D12EnhancedBarrierState(ERHIResourceState::RenderTarget, ERHIQueueType::Direct);
        Expect(dxRT.sync == D3D12_BARRIER_SYNC_RENDER_TARGET && dxRT.access == D3D12_BARRIER_ACCESS_RENDER_TARGET &&
            dxRT.layout == D3D12_BARRIER_LAYOUT_RENDER_TARGET, "DX12 Enhanced Barrier RenderTarget mapping");

        const D3D12EnhancedBarrierState dxComputeUav = ToD3D12EnhancedBarrierState(ERHIResourceState::UnorderedAccess, ERHIQueueType::AsyncCompute);
        Expect(dxComputeUav.sync == D3D12_BARRIER_SYNC_COMPUTE_SHADING && dxComputeUav.access == D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            "DX12 Enhanced Barrier AsyncCompute UAV sync restriction");

        const D3D12EnhancedBarrierState dxCopyDst = ToD3D12EnhancedBarrierState(ERHIResourceState::CopyDest, ERHIQueueType::Copy);
        Expect(dxCopyDst.sync == D3D12_BARRIER_SYNC_COPY && dxCopyDst.access == D3D12_BARRIER_ACCESS_COPY_DEST &&
            dxCopyDst.layout == D3D12_BARRIER_LAYOUT_COPY_DEST, "DX12 Enhanced Barrier CopyDest mapping");
#endif

#if !defined(__EMSCRIPTEN__)
        const VulkanBarrierState vkUndef = ToVulkanBarrierState(ERHIResourceState::Undefined, ERHIQueueType::Direct);
        Expect(vkUndef.stage == VK_PIPELINE_STAGE_2_NONE && vkUndef.access == VK_ACCESS_2_NONE &&
            vkUndef.layout == VK_IMAGE_LAYOUT_UNDEFINED, "Vulkan Sync2 Undefined mapping");

        const VulkanBarrierState vkRT = ToVulkanBarrierState(ERHIResourceState::RenderTarget, ERHIQueueType::Direct);
        Expect(vkRT.stage == VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT &&
            vkRT.layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, "Vulkan Sync2 RenderTarget mapping");

        const VulkanBarrierState vkSrvCompute = ToVulkanBarrierState(ERHIResourceState::ShaderResource, ERHIQueueType::AsyncCompute);
        Expect(vkSrvCompute.stage == VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT &&
            vkSrvCompute.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "Vulkan Sync2 AsyncCompute stage restriction");

        const VulkanBarrierState vkCopySrc = ToVulkanBarrierState(ERHIResourceState::CopySource, ERHIQueueType::Copy);
        Expect(vkCopySrc.stage == VK_PIPELINE_STAGE_2_COPY_BIT && vkCopySrc.access == VK_ACCESS_2_TRANSFER_READ_BIT &&
            vkCopySrc.layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, "Vulkan Sync2 CopySource mapping");
#endif
    }

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
    struct HiddenWin32Window
    {
        HWND Handle = nullptr;
        HINSTANCE Instance = nullptr;
        static constexpr wchar_t kClassName[] = L"BamEngine_RHIExplicit2CheckWnd";

        bool Create(uint32 width, uint32 height)
        {
            Instance = GetModuleHandleW(nullptr);
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(WNDCLASSEXW);
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = Instance;
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);

            Handle = CreateWindowExW(0, kClassName, L"RHIExplicit2Check", WS_POPUP,
                0, 0, static_cast<int>(width), static_cast<int>(height), nullptr, nullptr, Instance, nullptr);
            return Handle != nullptr;
        }

        ~HiddenWin32Window()
        {
            if (Handle)
                DestroyWindow(Handle);
            if (Instance)
                UnregisterClassW(kClassName, Instance);
        }
    };

    void CheckLiveBackend(ERHIType rhiType)
    {
        HiddenWin32Window wnd;
        if (!wnd.Create(64u, 64u))
            return;

        RHIDesc rhiDesc{};
        rhiDesc.windowHandle = wnd.Handle;
        rhiDesc.width = 64u;
        rhiDesc.height = 64u;
        rhiDesc.isVSync = false;

        RendererDesc rendererDesc{};
        rendererDesc.rhiType = rhiType;
        rendererDesc.rhiDesc = &rhiDesc;

        if (!Renderer::Create(&rendererDesc) || !Renderer::Get().GetRHI())
        {
            std::printf("RHIExplicit2Check: live %s GPU init unavailable, skipping hardware test.\n", RHITypeToString(rhiType));
            if (Renderer::IsCreated())
                Renderer::Destroy();
            return;
        }

        RHI* rhi = Renderer::Get().GetRHI();
        RHIDevice* device = rhi->GetDevice();
        Expect(device != nullptr, "Live RHI::GetDevice() must return non-null RHIDevice");
        Expect(rhi->GetPrimaryCommandList() != nullptr, "Live RHI::GetPrimaryCommandList() must be non-null");

        RHIQueue* directQ = rhi->GetQueue(ERHIQueueType::Direct);
        RHIQueue* computeQ = rhi->GetQueue(ERHIQueueType::AsyncCompute);
        RHIQueue* copyQ = rhi->GetQueue(ERHIQueueType::Copy);
        Expect(directQ != nullptr, "Direct queue must be non-null");
        Expect(computeQ != nullptr, "AsyncCompute queue (or fallback) must be non-null");
        Expect(copyQ != nullptr, "Copy queue (or fallback) must be non-null");

        if (rhiType == ERHIType::Vulkan)
        {
            Expect(rhi->SupportsEnhancedBarriers(), "Vulkan 1.3 must report SupportsEnhancedBarriers (Sync2)");
            Expect(rhi->GetCapabilities().SupportsPipelineCache, "Vulkan must initialize VkPipelineCache");
        }

        RHIGpuMemoryStats memStats{};
        rhi->GetGpuMemoryStats(memStats);
        if (rhi->GetCapabilities().SupportsMemoryBudgetQuery)
            Expect(memStats.vramBudgetMB > 0ull, "Memory budget query must report positive VRAM budget");

        // 독립 커맨드 리스트 + 버퍼 복사 + 배리어 + 타임라인 펜스 동기화 검증
        RHICommandList* cmd = rhi->CreateCommandList(ERHIQueueType::Direct);
        RHIFence* fence = rhi->CreateFence(0ull);
        Expect(cmd != nullptr && fence != nullptr, "CreateCommandList and CreateFence must succeed");

        if (cmd && fence && directQ)
        {
            uint32 srcData[4] = { 11u, 22u, 33u, 44u };
            RHIBuffer* srcBuf = rhi->CreateBuffer(srcData, sizeof(srcData), sizeof(uint32), ERHIBufferType::Upload);
            RHIBuffer* dstBuf = rhi->CreateBuffer(nullptr, sizeof(srcData), sizeof(uint32), ERHIBufferType::Readback);
            RHITextureDesc texDesc{};
            texDesc.width = 16u;
            texDesc.height = 16u;
            texDesc.mipLevels = 1u;
            texDesc.format = ETextureFormat::R8G8B8A8_UNORM;
            texDesc.dimension = ETextureDimension::Texture2D;
            texDesc.usage = ETextureUsage::RenderTarget | ETextureUsage::Sampler;
            RHITexture* testTex = rhi->CreateTexture(texDesc);
            if (srcBuf && dstBuf)
            {
                Expect(IsSuccess(cmd->Begin()), "Live cmd->Begin() must succeed");
                if (testTex)
                {
                    RHITextureBarrierDesc texBarrier{};
                    texBarrier.resource = testTex;
                    texBarrier.beforeState = (rhiType == ERHIType::Vulkan) ? ERHIResourceState::Undefined : ERHIResourceState::Common;
                    texBarrier.afterState = ERHIResourceState::ShaderResource;
                    Expect(IsSuccess(cmd->ResourceBarrier(texBarrier)), "Live explicit texture ResourceBarrier must succeed");
                }
                Expect(IsSuccess(cmd->CopyBuffer(srcBuf, 0ull, dstBuf, 0ull, sizeof(srcData))), "Live cmd->CopyBuffer() must succeed");
                Expect(IsSuccess(cmd->End()), "Live cmd->End() must succeed");
                Expect(IsSuccess(directQ->Submit(cmd)), "Live directQ->Submit() must succeed");
                Expect(IsSuccess(directQ->Signal(fence, 1ull)), "Live directQ->Signal(1) must succeed");
                Expect(IsSuccess(fence->WaitOnCPU(1ull)), "Live fence->WaitOnCPU(1) must succeed");
                Expect(fence->GetCompletedValue() >= 1ull, "Live fence completed value must reach 1");

                if (const auto* readbackPtr = static_cast<const uint32*>(dstBuf->GetMappedPointer()))
                {
                    Expect(readbackPtr[0] == 11u && readbackPtr[1] == 22u && readbackPtr[2] == 33u && readbackPtr[3] == 44u,
                        "Live explicit CopyBuffer readback data must match source");
                }
            }
            Safe_Release(testTex);
            Safe_Release(dstBuf);
            Safe_Release(srcBuf);

            // 큐 간 GPU Wait/Signal 동기화 검증
            if (computeQ)
            {
                Expect(IsSuccess(computeQ->Signal(fence, 2ull)), "Compute queue Signal(2) must succeed");
                Expect(IsSuccess(directQ->Wait(fence, 2ull)), "Direct queue Wait(2) must succeed");
                Expect(IsSuccess(directQ->Signal(fence, 3ull)), "Direct queue Signal(3) must succeed");
                Expect(IsSuccess(fence->WaitOnCPU(3ull)), "Cross-queue fence WaitOnCPU(3) must succeed");
                Expect(fence->GetCompletedValue() >= 3ull, "Cross-queue fence must reach 3");
            }
        }

        // 타임스탬프 패스 메트릭 프레임 사이클 검증
        rhi->BeginMetricsFrame();
        if (IsSuccess(rhi->BeginFrame()))
        {
            rhi->BeginPassMetrics(L"Explicit2TestPass");
            rhi->EndPassMetrics();
            Expect(IsSuccess(rhi->EndFrame()), "Live EndFrame() with pass timestamps must succeed");
        }
        rhi->EndMetricsFrame(true);

        if (device)
            device->WaitIdle();

        Safe_Release(fence);
        Safe_Release(cmd);
        Renderer::Destroy();
    }
#endif
}

int main(int argc, char** argv)
{
    CheckQueueAndStateContracts();
    CheckBarrierValidationAndCommandListStateMachine();
    CheckBackendStateMappings();

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
    bool runDx12 = false;
    bool runVulkan = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--rhi") == 0 && i + 1 < argc)
        {
            ERHIType parsed = ERHIType::Unknown;
            if (ParseRHIType(argv[++i], parsed))
            {
                runDx12 = (parsed == ERHIType::DirectX12);
                runVulkan = (parsed == ERHIType::Vulkan);
            }
        }
    }
    if (runDx12)
        CheckLiveBackend(ERHIType::DirectX12);
    if (runVulkan)
        CheckLiveBackend(ERHIType::Vulkan);
#else
    (void)argc;
    (void)argv;
#endif

    if (g_Failures > 0)
    {
        std::fprintf(stderr, "RHIExplicit2Check failed with %d error(s).\n", g_Failures);
        return 1;
    }

    std::printf("RHIExplicit2Check passed.\n");
    return 0;
}
