#pragma once

#include "Base.h"
#include "RHITypes.h"
#include "RHIFrameMetrics.h"
#include <cstdint>

BEGIN(Engine)

class RHIBuffer;
class RHITexture;
class RHIPipeline;

// 명시적 커맨드 큐 유형 (DX12 DIRECT/COMPUTE/COPY, Vulkan Graphics/Compute/Transfer)
enum class ERHIQueueType : uint8
{
    Direct = 0,
    AsyncCompute = 1,
    Copy = 2
};

// 명시적 리소스 동기화·레이아웃 상태 (DX12 Enhanced Barriers & Vulkan 1.3 Sync2 공용 계약)
enum class ERHIResourceState : uint32
{
    Undefined = 0,
    Common,
    VertexBuffer,
    IndexBuffer,
    ConstantBuffer,
    ShaderResource,
    UnorderedAccess,
    RenderTarget,
    DepthWrite,
    DepthRead,
    CopySource,
    CopyDest,
    IndirectArgument,
    Present
};

// 명시적 커맨드 리스트 녹화 수명 상태
enum class ERHICommandListState : uint8
{
    Initial = 0,
    Recording,
    Closed,
    Submitted
};

// 텍스처 배리어 서브리소스 범위 (기본값은 전체 mip/layer)
struct RHISubresourceRange
{
    static constexpr uint32 ALL_MIPS = 0xFFFFFFFFu;
    static constexpr uint32 ALL_LAYERS = 0xFFFFFFFFu;

    uint32 baseMipLevel = 0u;
    uint32 mipLevelCount = ALL_MIPS;
    uint32 baseArrayLayer = 0u;
    uint32 arrayLayerCount = ALL_LAYERS;

    bool IsAllSubresources() const noexcept
    {
        return baseMipLevel == 0u && mipLevelCount == ALL_MIPS &&
            baseArrayLayer == 0u && arrayLayerCount == ALL_LAYERS;
    }
};

// 텍스처 명시적 배리어 기술자
struct RHITextureBarrierDesc
{
    RHITexture* resource = nullptr;
    ERHIResourceState beforeState = ERHIResourceState::Undefined;
    ERHIResourceState afterState = ERHIResourceState::Common;
    RHISubresourceRange subresourceRange{};
    bool discard = false;
};

// 버퍼 명시적 배리어 기술자
struct RHIBufferBarrierDesc
{
    static constexpr uint64 WHOLE_SIZE = 0xFFFFFFFFFFFFFFFFull;

    RHIBuffer* resource = nullptr;
    ERHIResourceState beforeState = ERHIResourceState::Common;
    ERHIResourceState afterState = ERHIResourceState::Common;
    uint64 offset = 0ull;
    uint64 size = WHOLE_SIZE;
};

// 일괄 배리어 제출 기술자
struct RHIBarrierDesc
{
    const RHITextureBarrierDesc* textureBarriers = nullptr;
    uint32 textureBarrierCount = 0u;
    const RHIBufferBarrierDesc* bufferBarriers = nullptr;
    uint32 bufferBarrierCount = 0u;

    bool IsEmpty() const noexcept
    {
        return textureBarrierCount == 0u && bufferBarrierCount == 0u;
    }
};

ENGINE_API const char* RHIQueueTypeToString(ERHIQueueType type) noexcept;
ENGINE_API const char* RHIResourceStateToString(ERHIResourceState state) noexcept;
ENGINE_API bool IsRHIResourceWriteState(ERHIResourceState state) noexcept;
ENGINE_API bool IsRHIResourceStateValidForQueue(ERHIQueueType queueType, ERHIResourceState state) noexcept;
ENGINE_API EResult ValidateRHIBarrierDesc(ERHIQueueType queueType, const RHIBarrierDesc& desc) noexcept;

// 큐 간 및 CPU-GPU 타임라인 동기화 펜스 (DX12 ID3D12Fence / Vulkan Timeline VkSemaphore)
class ENGINE_API RHIFence : public Base
{
protected:
    RHIFence() = default;
    virtual ~RHIFence() = default;

public:
    virtual uint64 GetCompletedValue() const BAM_PURE;
    virtual uint64 GetLastSignaledValue() const { return m_LastSignaledValue; }
    virtual EResult SignalOnCPU(uint64 value) { (void)value; return EResult::NotImplemented; }
    virtual EResult WaitOnCPU(uint64 value, uint64 timeoutMs = 0xFFFFFFFFFFFFFFFFull) BAM_PURE;
    virtual void* GetNativeHandle() const { return nullptr; }

    void NotifyQueuedSignalValue(uint64 value) noexcept
    {
        if (value > m_LastSignaledValue)
            m_LastSignaledValue = value;
    }

protected:
    uint64 m_LastSignaledValue = 0ull;
};

// 명시적 GPU 커맨드 녹화 인터페이스
class ENGINE_API RHICommandList : public Base
{
protected:
    explicit RHICommandList(ERHIQueueType queueType) : m_QueueType(queueType) {}
    virtual ~RHICommandList() = default;

public:
    ERHIQueueType GetQueueType() const noexcept { return m_QueueType; }
    ERHICommandListState GetState() const noexcept { return m_State; }
    bool IsRecording() const noexcept { return m_State == ERHICommandListState::Recording; }
    uint32 GetRecordedCommandCount() const noexcept { return m_RecordedCommandCount; }
    uint32 GetRecordedBarrierCount() const noexcept { return m_RecordedBarrierCount; }

public:
    virtual EResult Begin() BAM_PURE;
    virtual EResult End() BAM_PURE;
    virtual EResult Reset() { m_State = ERHICommandListState::Initial; m_RecordedCommandCount = 0u; m_RecordedBarrierCount = 0u; return EResult::Success; }

    virtual EResult ResourceBarrier(const RHIBarrierDesc& desc) BAM_PURE;

    EResult ResourceBarrier(const RHITextureBarrierDesc& barrier)
    {
        RHIBarrierDesc desc{};
        desc.textureBarriers = &barrier;
        desc.textureBarrierCount = 1u;
        return ResourceBarrier(desc);
    }

    EResult ResourceBarrier(const RHIBufferBarrierDesc& barrier)
    {
        RHIBarrierDesc desc{};
        desc.bufferBarriers = &barrier;
        desc.bufferBarrierCount = 1u;
        return ResourceBarrier(desc);
    }

    EResult ResourceBarrier(const RHITextureBarrierDesc* texBarriers, uint32 texCount,
        const RHIBufferBarrierDesc* bufBarriers = nullptr, uint32 bufCount = 0u)
    {
        RHIBarrierDesc desc{};
        desc.textureBarriers = texBarriers;
        desc.textureBarrierCount = texCount;
        desc.bufferBarriers = bufBarriers;
        desc.bufferBarrierCount = bufCount;
        return ResourceBarrier(desc);
    }

    virtual EResult SetPipeline(RHIPipeline* pipeline) BAM_PURE;
    virtual EResult SetRenderTargets(uint32 count, RHITexture* const* renderTargets, RHITexture* depthStencil = nullptr) BAM_PURE;
    virtual EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) { (void)x; (void)y; (void)width; (void)height; return EResult::NotImplemented; }
    virtual EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) { (void)left; (void)top; (void)right; (void)bottom; return EResult::NotImplemented; }

    virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount,
        uint32 startIndexLocation = 0u, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0u) BAM_PURE;
    virtual EResult Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ) BAM_PURE;
    virtual EResult CopyBuffer(RHIBuffer* src, uint64 srcOffset, RHIBuffer* dst, uint64 dstOffset, uint64 size) BAM_PURE;
    virtual EResult CopyTexture(RHITexture* src, RHITexture* dst) BAM_PURE;

    virtual EResult BeginTimestampQuery(uint32 queryIndex) { (void)queryIndex; return EResult::NotImplemented; }
    virtual EResult EndTimestampQuery(uint32 queryIndex) { (void)queryIndex; return EResult::NotImplemented; }
    virtual EResult ResolveTimestampQueries(uint32 firstQuery, uint32 queryCount) { (void)firstQuery; (void)queryCount; return EResult::NotImplemented; }

    virtual void* GetNativeHandle() const { return nullptr; }

    void NotifySubmitted() noexcept
    {
        if (m_State == ERHICommandListState::Closed)
            m_State = ERHICommandListState::Submitted;
    }

protected:
    EResult ValidateBeginTransition() noexcept;
    EResult ValidateEndTransition() noexcept;
    EResult ValidateRecordingState() const noexcept;

protected:
    ERHIQueueType m_QueueType = ERHIQueueType::Direct;
    ERHICommandListState m_State = ERHICommandListState::Initial;
    uint32 m_RecordedCommandCount = 0u;
    uint32 m_RecordedBarrierCount = 0u;
};

// 명시적 GPU 커맨드 큐 (Direct / AsyncCompute / Copy)
class ENGINE_API RHIQueue : public Base
{
protected:
    explicit RHIQueue(ERHIQueueType queueType) : m_QueueType(queueType) {}
    virtual ~RHIQueue() = default;

public:
    ERHIQueueType GetQueueType() const noexcept { return m_QueueType; }

    virtual EResult Submit(RHICommandList* const* commandLists, uint32 count) BAM_PURE;
    EResult Submit(RHICommandList* commandList)
    {
        if (!commandList)
            return EResult::InvalidArgument;
        return Submit(&commandList, 1u);
    }

    virtual EResult Signal(RHIFence* fence, uint64 value) BAM_PURE;
    virtual EResult Wait(RHIFence* fence, uint64 value) BAM_PURE;

    EResult SignalFence(RHIFence* fence, uint64 value) { return Signal(fence, value); }
    EResult WaitFence(RHIFence* fence, uint64 value) { return Wait(fence, value); }

    virtual EResult WaitIdle() { return EResult::Success; }
    virtual uint64 GetTimestampFrequency() const { return 0ull; }
    virtual void* GetNativeHandle() const { return nullptr; }

protected:
    ERHIQueueType m_QueueType = ERHIQueueType::Direct;
};

// 명시적 RHI 2.0 디바이스 파사드 (큐·커맨드 리스트·펜스·메모리 예산 조회)
class ENGINE_API RHIDevice : public Base
{
protected:
    RHIDevice() = default;
    virtual ~RHIDevice() = default;

public:
    virtual RHIQueue* GetQueue(ERHIQueueType type) const BAM_PURE;
    virtual RHICommandList* CreateCommandList(ERHIQueueType type) BAM_PURE;
    virtual RHIFence* CreateFence(uint64 initialValue = 0ull) BAM_PURE;

    virtual bool SupportsAsyncCompute() const { return false; }
    virtual bool SupportsCopyQueue() const { return false; }
    virtual bool SupportsEnhancedBarriers() const { return false; }
    virtual bool SupportsTimestampQueries() const { return false; }
    virtual EResult GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const { outStats = {}; return EResult::NotImplemented; }
    virtual void WaitIdle() {}
    virtual void* GetNativeHandle() const { return nullptr; }
};

END
