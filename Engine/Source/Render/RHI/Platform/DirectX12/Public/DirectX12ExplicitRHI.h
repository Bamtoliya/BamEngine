#pragma once

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)

#include "RHICommandList.h"
#include "RHITransientHeap.h"
#include "DirectX12Types.h"
#include <wrl/client.h>

BEGIN(Engine)

class DirectX12RHI;

struct D3D12EnhancedBarrierState
{
    D3D12_BARRIER_SYNC sync = D3D12_BARRIER_SYNC_NONE;
    D3D12_BARRIER_ACCESS access = D3D12_BARRIER_ACCESS_NO_ACCESS;
    D3D12_BARRIER_LAYOUT layout = D3D12_BARRIER_LAYOUT_COMMON;
};

ENGINE_API D3D12_COMMAND_LIST_TYPE ToD3D12CommandListType(ERHIQueueType queueType) noexcept;
ENGINE_API D3D12_RESOURCE_STATES ToD3D12LegacyResourceState(ERHIResourceState state) noexcept;
ENGINE_API D3D12EnhancedBarrierState ToD3D12EnhancedBarrierState(ERHIResourceState state, ERHIQueueType queueType) noexcept;

class ENGINE_API DX12Fence final : public RHIFence
{
private:
    DX12Fence() = default;
    virtual ~DX12Fence() = default;
    EResult Initialize(ID3D12Device* device, uint64 initialValue);

public:
    static DX12Fence* Create(ID3D12Device* device, uint64 initialValue = 0ull);
    virtual void Free() override;

public:
    virtual uint64 GetCompletedValue() const override;
    virtual EResult SignalOnCPU(uint64 value) override;
    virtual EResult WaitOnCPU(uint64 value, uint64 timeoutMs = 0xFFFFFFFFFFFFFFFFull) override;
    virtual void* GetNativeHandle() const override { return m_Fence.Get(); }

    ID3D12Fence* GetD3D12Fence() const { return m_Fence.Get(); }

private:
    Microsoft::WRL::ComPtr<ID3D12Fence> m_Fence;
    HANDLE m_Event = nullptr;
};

class ENGINE_API DX12CommandList final : public RHICommandList
{
private:
    DX12CommandList(DirectX12RHI* rhi, ERHIQueueType queueType, bool ownsResources);
    virtual ~DX12CommandList() = default;
    EResult InitializeStandalone(ID3D12Device* device, bool useEnhancedBarriers);
    EResult InitializePrimaryWrapper(ID3D12GraphicsCommandList* cmdList, ID3D12GraphicsCommandList7* cmdList7, bool useEnhancedBarriers);

public:
    static DX12CommandList* CreateStandalone(DirectX12RHI* rhi, ID3D12Device* device, ERHIQueueType queueType, bool useEnhancedBarriers);
    static DX12CommandList* CreatePrimaryWrapper(DirectX12RHI* rhi, ID3D12GraphicsCommandList* cmdList,
        ID3D12GraphicsCommandList7* cmdList7, bool useEnhancedBarriers);
    virtual void Free() override;

    void SyncPrimaryWrapperHandles(ID3D12GraphicsCommandList* cmdList, ID3D12GraphicsCommandList7* cmdList7, bool useEnhancedBarriers) noexcept;
    void SyncExternalRecordingState(bool recording) noexcept;
    bool UsesEnhancedBarriers() const noexcept { return m_UseEnhancedBarriers && (m_CommandList7 != nullptr); }

public:
    virtual EResult Begin() override;
    virtual EResult End() override;
    virtual EResult Reset() override;

    virtual EResult ResourceBarrier(const RHIBarrierDesc& desc) override;
    virtual EResult SetPipeline(RHIPipeline* pipeline) override;
    virtual EResult SetRenderTargets(uint32 count, RHITexture* const* renderTargets, RHITexture* depthStencil = nullptr) override;
    virtual EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) override;
    virtual EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) override;
    virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount,
        uint32 startIndexLocation = 0u, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0u) override;
    virtual EResult Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ) override;
    virtual EResult CopyBuffer(RHIBuffer* src, uint64 srcOffset, RHIBuffer* dst, uint64 dstOffset, uint64 size) override;
    virtual EResult CopyTexture(RHITexture* src, RHITexture* dst) override;

    virtual EResult BeginTimestampQuery(uint32 queryIndex) override;
    virtual EResult EndTimestampQuery(uint32 queryIndex) override;
    virtual EResult ResolveTimestampQueries(uint32 firstQuery, uint32 queryCount) override;

    virtual void* GetNativeHandle() const override { return m_CommandList.Get(); }
    ID3D12GraphicsCommandList* GetD3D12CommandList() const { return m_CommandList.Get(); }
    ID3D12GraphicsCommandList7* GetD3D12CommandList7() const { return m_CommandList7.Get(); }

private:
    EResult RecordEnhancedBarriers(const RHIBarrierDesc& desc);
    EResult RecordLegacyBarriers(const RHIBarrierDesc& desc);

private:
    DirectX12RHI* m_RHI = nullptr;
    bool m_OwnsResources = false;
    bool m_UseEnhancedBarriers = false;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_CommandAllocator;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_CommandList;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList7> m_CommandList7;
};

class ENGINE_API DX12Queue final : public RHIQueue
{
private:
    DX12Queue(ERHIQueueType queueType) : RHIQueue(queueType) {}
    virtual ~DX12Queue() = default;
    EResult Initialize(ID3D12Device* device, ID3D12CommandQueue* queue);

public:
    static DX12Queue* Create(ID3D12Device* device, ID3D12CommandQueue* queue, ERHIQueueType queueType);
    virtual void Free() override;

public:
    virtual EResult Submit(RHICommandList* const* commandLists, uint32 count) override;
    virtual EResult Signal(RHIFence* fence, uint64 value) override;
    virtual EResult Wait(RHIFence* fence, uint64 value) override;
    virtual EResult WaitIdle() override;
    virtual uint64 GetTimestampFrequency() const override;
    virtual void* GetNativeHandle() const override { return m_Queue.Get(); }

    ID3D12CommandQueue* GetD3D12Queue() const { return m_Queue.Get(); }

private:
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_Queue;
    Microsoft::WRL::ComPtr<ID3D12Fence> m_IdleFence;
    HANDLE m_IdleEvent = nullptr;
    uint64 m_IdleFenceValue = 0ull;
};

class ENGINE_API DX12TransientHeap final : public RHITransientHeap
{
private:
    DX12TransientHeap(DirectX12RHI* rhi, uint64 sizeBytes, uint64 alignment, ERHITransientHeapType heapType)
        : RHITransientHeap(sizeBytes, alignment, heapType)
        , m_RHI(rhi)
    {
    }
    virtual ~DX12TransientHeap() = default;
    EResult Initialize(ID3D12Device* device, D3D12_RESOURCE_HEAP_TIER heapTier);

public:
    static DX12TransientHeap* Create(DirectX12RHI* rhi, ID3D12Device* device, const RHITransientHeapDesc& desc, D3D12_RESOURCE_HEAP_TIER heapTier);
    virtual void Free() override;

    virtual void* GetNativeHandle() const override { return m_Heap.Get(); }
    ID3D12Heap* GetD3D12Heap() const { return m_Heap.Get(); }

private:
    DirectX12RHI* m_RHI = nullptr;
    Microsoft::WRL::ComPtr<ID3D12Heap> m_Heap;
};

class ENGINE_API DX12Device final : public RHIDevice
{
private:
    explicit DX12Device(DirectX12RHI* rhi) : m_RHI(rhi) {}
    virtual ~DX12Device() = default;

public:
    static DX12Device* Create(DirectX12RHI* rhi);
    virtual void Free() override { m_RHI = nullptr; }

public:
    virtual RHIQueue* GetQueue(ERHIQueueType type) const override;
    virtual RHICommandList* CreateCommandList(ERHIQueueType type) override;
    virtual RHIFence* CreateFence(uint64 initialValue = 0ull) override;
    virtual bool SupportsAsyncCompute() const override;
    virtual bool SupportsCopyQueue() const override;
    virtual bool SupportsEnhancedBarriers() const override;
    virtual bool SupportsTimestampQueries() const override;
    virtual EResult GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const override;
    virtual void WaitIdle() override;
    virtual void* GetNativeHandle() const override;

private:
    DirectX12RHI* m_RHI = nullptr;
};

END

#endif
