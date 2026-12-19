#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHICommandList.h"
#include "RHITransientHeap.h"
#include "VulkanTypes.h"
#include <vector>

BEGIN(Engine)

class VulkanRHI;

struct VulkanBarrierState
{
    VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 access = VK_ACCESS_2_NONE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

ENGINE_API VulkanBarrierState ToVulkanBarrierState(ERHIResourceState state, ERHIQueueType queueType) noexcept;

class ENGINE_API VulkanFence final : public RHIFence
{
private:
    VulkanFence() = default;
    virtual ~VulkanFence() = default;
    EResult Initialize(VkDevice device, uint64 initialValue);

public:
    static VulkanFence* Create(VkDevice device, uint64 initialValue = 0ull);
    virtual void Free() override;

public:
    virtual uint64 GetCompletedValue() const override;
    virtual EResult SignalOnCPU(uint64 value) override;
    virtual EResult WaitOnCPU(uint64 value, uint64 timeoutMs = 0xFFFFFFFFFFFFFFFFull) override;
    virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Semaphore); }

    VkSemaphore GetVkSemaphore() const { return m_Semaphore; }

private:
    VkDevice m_Device = VK_NULL_HANDLE;
    VkSemaphore m_Semaphore = VK_NULL_HANDLE;
};

class ENGINE_API VulkanCommandList final : public RHICommandList
{
private:
    VulkanCommandList(VulkanRHI* rhi, ERHIQueueType queueType, bool ownsResources);
    virtual ~VulkanCommandList() = default;
    EResult InitializeStandalone(VkDevice device, uint32 queueFamilyIndex);
    EResult InitializePrimaryWrapper(VkCommandBuffer cmdBuffer);

public:
    static VulkanCommandList* CreateStandalone(VulkanRHI* rhi, VkDevice device, uint32 queueFamilyIndex, ERHIQueueType queueType);
    static VulkanCommandList* CreatePrimaryWrapper(VulkanRHI* rhi, VkCommandBuffer cmdBuffer);
    virtual void Free() override;

    void SyncPrimaryWrapperCommandBuffer(VkCommandBuffer cmdBuffer, bool recording) noexcept;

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

    virtual void* GetNativeHandle() const override { return m_CommandBuffer; }
    VkCommandBuffer GetVkCommandBuffer() const { return m_CommandBuffer; }

private:
    void EndLocalDynamicRenderingIfActive();

private:
    VulkanRHI* m_RHI = nullptr;
    VkDevice m_Device = VK_NULL_HANDLE;
    VkCommandPool m_CommandPool = VK_NULL_HANDLE;
    VkCommandBuffer m_CommandBuffer = VK_NULL_HANDLE;
    uint32 m_QueueFamilyIndex = UINT32_MAX;
    bool m_OwnsResources = false;
    bool m_LocalDynamicRenderingActive = false;
};

class ENGINE_API VulkanQueue final : public RHIQueue
{
private:
    explicit VulkanQueue(ERHIQueueType queueType) : RHIQueue(queueType) {}
    virtual ~VulkanQueue() = default;
    EResult Initialize(VkDevice device, VkQueue queue, uint32 queueFamilyIndex, f32 timestampPeriodNs);

public:
    static VulkanQueue* Create(VkDevice device, VkQueue queue, uint32 queueFamilyIndex, ERHIQueueType queueType, f32 timestampPeriodNs);
    virtual void Free() override;

public:
    virtual EResult Submit(RHICommandList* const* commandLists, uint32 count) override;
    virtual EResult Signal(RHIFence* fence, uint64 value) override;
    virtual EResult Wait(RHIFence* fence, uint64 value) override;
    virtual EResult WaitIdle() override;
    virtual uint64 GetTimestampFrequency() const override;
    virtual void* GetNativeHandle() const override { return m_Queue; }

    VkQueue GetVkQueue() const { return m_Queue; }
    uint32 GetQueueFamilyIndex() const { return m_QueueFamilyIndex; }

private:
    VkDevice m_Device = VK_NULL_HANDLE;
    VkQueue m_Queue = VK_NULL_HANDLE;
    uint32 m_QueueFamilyIndex = UINT32_MAX;
    f32 m_TimestampPeriodNs = 0.0f;
    std::vector<VkSemaphoreSubmitInfo> m_PendingWaits;
};

class ENGINE_API VulkanTransientHeap final : public RHITransientHeap
{
private:
    VulkanTransientHeap(VulkanRHI* rhi, uint64 sizeBytes, uint64 alignment, ERHITransientHeapType heapType)
        : RHITransientHeap(sizeBytes, alignment, heapType)
        , m_RHI(rhi)
    {
    }
    virtual ~VulkanTransientHeap() = default;
    EResult Initialize(VkDevice device, uint32 memoryTypeIndex);

public:
    static VulkanTransientHeap* Create(VulkanRHI* rhi, VkDevice device, const RHITransientHeapDesc& desc, uint32 memoryTypeIndex);
    virtual void Free() override;

    virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Memory); }
    VkDeviceMemory GetVkDeviceMemory() const { return m_Memory; }
    uint32 GetMemoryTypeIndex() const { return m_MemoryTypeIndex; }

private:
    VulkanRHI* m_RHI = nullptr;
    VkDeviceMemory m_Memory = VK_NULL_HANDLE;
    uint32 m_MemoryTypeIndex = 0u;
};

class ENGINE_API VulkanDevice final : public RHIDevice
{
private:
    explicit VulkanDevice(VulkanRHI* rhi) : m_RHI(rhi) {}
    virtual ~VulkanDevice() = default;

public:
    static VulkanDevice* Create(VulkanRHI* rhi);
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
    VulkanRHI* m_RHI = nullptr;
};

END

#endif
