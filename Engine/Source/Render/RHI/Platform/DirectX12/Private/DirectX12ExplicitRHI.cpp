#if defined(_WIN32) && !defined(__EMSCRIPTEN__)

#include "DirectX12ExplicitRHI.h"
#include "DirectX12RHI.h"
#include "DirectX12Buffer.h"
#include "DirectX12Texture.h"
#include "DirectX12Pipeline.h"
#include <vector>

BEGIN(Engine)

D3D12_COMMAND_LIST_TYPE ToD3D12CommandListType(ERHIQueueType queueType) noexcept
{
    switch (queueType)
    {
    case ERHIQueueType::Direct: return D3D12_COMMAND_LIST_TYPE_DIRECT;
    case ERHIQueueType::AsyncCompute: return D3D12_COMMAND_LIST_TYPE_COMPUTE;
    case ERHIQueueType::Copy: return D3D12_COMMAND_LIST_TYPE_COPY;
    default: return D3D12_COMMAND_LIST_TYPE_DIRECT;
    }
}

D3D12_RESOURCE_STATES ToD3D12LegacyResourceState(ERHIResourceState state) noexcept
{
    switch (state)
    {
    case ERHIResourceState::Undefined:        return D3D12_RESOURCE_STATE_COMMON;
    case ERHIResourceState::Common:           return D3D12_RESOURCE_STATE_COMMON;
    case ERHIResourceState::VertexBuffer:     return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    case ERHIResourceState::IndexBuffer:      return D3D12_RESOURCE_STATE_INDEX_BUFFER;
    case ERHIResourceState::ConstantBuffer:   return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    case ERHIResourceState::ShaderResource:   return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    case ERHIResourceState::UnorderedAccess:  return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    case ERHIResourceState::RenderTarget:     return D3D12_RESOURCE_STATE_RENDER_TARGET;
    case ERHIResourceState::DepthWrite:       return D3D12_RESOURCE_STATE_DEPTH_WRITE;
    case ERHIResourceState::DepthRead:        return D3D12_RESOURCE_STATE_DEPTH_READ;
    case ERHIResourceState::CopySource:       return D3D12_RESOURCE_STATE_COPY_SOURCE;
    case ERHIResourceState::CopyDest:         return D3D12_RESOURCE_STATE_COPY_DEST;
    case ERHIResourceState::IndirectArgument: return D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
    case ERHIResourceState::Present:          return D3D12_RESOURCE_STATE_PRESENT;
    default:                                  return D3D12_RESOURCE_STATE_COMMON;
    }
}

D3D12EnhancedBarrierState ToD3D12EnhancedBarrierState(ERHIResourceState state, ERHIQueueType queueType) noexcept
{
    D3D12EnhancedBarrierState out{};
    switch (state)
    {
    case ERHIResourceState::Undefined:
        out.sync = D3D12_BARRIER_SYNC_NONE;
        out.access = D3D12_BARRIER_ACCESS_NO_ACCESS;
        out.layout = D3D12_BARRIER_LAYOUT_UNDEFINED;
        break;
    case ERHIResourceState::Common:
        out.sync = D3D12_BARRIER_SYNC_ALL;
        out.access = D3D12_BARRIER_ACCESS_COMMON;
        out.layout = D3D12_BARRIER_LAYOUT_COMMON;
        break;
    case ERHIResourceState::VertexBuffer:
        out.sync = D3D12_BARRIER_SYNC_VERTEX_SHADING;
        out.access = D3D12_BARRIER_ACCESS_VERTEX_BUFFER;
        out.layout = D3D12_BARRIER_LAYOUT_COMMON;
        break;
    case ERHIResourceState::IndexBuffer:
        out.sync = D3D12_BARRIER_SYNC_INDEX_INPUT;
        out.access = D3D12_BARRIER_ACCESS_INDEX_BUFFER;
        out.layout = D3D12_BARRIER_LAYOUT_COMMON;
        break;
    case ERHIResourceState::ConstantBuffer:
        out.sync = (queueType == ERHIQueueType::AsyncCompute) ? D3D12_BARRIER_SYNC_COMPUTE_SHADING : D3D12_BARRIER_SYNC_ALL_SHADING;
        out.access = D3D12_BARRIER_ACCESS_CONSTANT_BUFFER;
        out.layout = D3D12_BARRIER_LAYOUT_COMMON;
        break;
    case ERHIResourceState::ShaderResource:
        out.sync = (queueType == ERHIQueueType::AsyncCompute) ? D3D12_BARRIER_SYNC_COMPUTE_SHADING : D3D12_BARRIER_SYNC_ALL_SHADING;
        out.access = D3D12_BARRIER_ACCESS_SHADER_RESOURCE;
        out.layout = D3D12_BARRIER_LAYOUT_SHADER_RESOURCE;
        break;
    case ERHIResourceState::UnorderedAccess:
        out.sync = (queueType == ERHIQueueType::AsyncCompute) ? D3D12_BARRIER_SYNC_COMPUTE_SHADING : D3D12_BARRIER_SYNC_ALL_SHADING;
        out.access = D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;
        out.layout = D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS;
        break;
    case ERHIResourceState::RenderTarget:
        out.sync = D3D12_BARRIER_SYNC_RENDER_TARGET;
        out.access = D3D12_BARRIER_ACCESS_RENDER_TARGET;
        out.layout = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
        break;
    case ERHIResourceState::DepthWrite:
        out.sync = D3D12_BARRIER_SYNC_DEPTH_STENCIL;
        out.access = D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE;
        out.layout = D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE;
        break;
    case ERHIResourceState::DepthRead:
        out.sync = D3D12_BARRIER_SYNC_DEPTH_STENCIL | D3D12_BARRIER_SYNC_PIXEL_SHADING;
        out.access = D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ | D3D12_BARRIER_ACCESS_SHADER_RESOURCE;
        out.layout = D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ;
        break;
    case ERHIResourceState::CopySource:
        out.sync = D3D12_BARRIER_SYNC_COPY;
        out.access = D3D12_BARRIER_ACCESS_COPY_SOURCE;
        out.layout = D3D12_BARRIER_LAYOUT_COPY_SOURCE;
        break;
    case ERHIResourceState::CopyDest:
        out.sync = D3D12_BARRIER_SYNC_COPY;
        out.access = D3D12_BARRIER_ACCESS_COPY_DEST;
        out.layout = D3D12_BARRIER_LAYOUT_COPY_DEST;
        break;
    case ERHIResourceState::IndirectArgument:
        out.sync = D3D12_BARRIER_SYNC_EXECUTE_INDIRECT;
        out.access = D3D12_BARRIER_ACCESS_INDIRECT_ARGUMENT;
        out.layout = D3D12_BARRIER_LAYOUT_COMMON;
        break;
    case ERHIResourceState::Present:
        out.sync = D3D12_BARRIER_SYNC_NONE;
        out.access = D3D12_BARRIER_ACCESS_NO_ACCESS;
        out.layout = D3D12_BARRIER_LAYOUT_PRESENT;
        break;
    default:
        out.sync = D3D12_BARRIER_SYNC_ALL;
        out.access = D3D12_BARRIER_ACCESS_COMMON;
        out.layout = D3D12_BARRIER_LAYOUT_COMMON;
        break;
    }

    // Copy 큐에서는 Copy/All/None 이외의 동기화·접근 비트를 제거한다.
    if (queueType == ERHIQueueType::Copy)
    {
        if (out.sync != D3D12_BARRIER_SYNC_NONE && out.sync != D3D12_BARRIER_SYNC_COPY)
            out.sync = D3D12_BARRIER_SYNC_ALL;
        if (out.access != D3D12_BARRIER_ACCESS_NO_ACCESS &&
            out.access != D3D12_BARRIER_ACCESS_COPY_SOURCE &&
            out.access != D3D12_BARRIER_ACCESS_COPY_DEST)
            out.access = (out.sync == D3D12_BARRIER_SYNC_NONE) ? D3D12_BARRIER_ACCESS_NO_ACCESS : D3D12_BARRIER_ACCESS_COMMON;
    }

    // D3D12 Enhanced Barriers 규칙: SYNC_NONE일 때 Access는 반드시 NO_ACCESS여야 한다.
    if (out.sync == D3D12_BARRIER_SYNC_NONE)
        out.access = D3D12_BARRIER_ACCESS_NO_ACCESS;

    return out;
}

#pragma region DX12Fence
DX12Fence* DX12Fence::Create(ID3D12Device* device, uint64 initialValue)
{
    auto* instance = new DX12Fence();
    if (IsFailure(instance->Initialize(device, initialValue)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

EResult DX12Fence::Initialize(ID3D12Device* device, uint64 initialValue)
{
    if (!device)
        return EResult::InvalidArgument;
    if (FAILED(device->CreateFence(initialValue, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence))))
        return EResult::Fail;
    m_Event = CreateEventEx(nullptr, FALSE, FALSE, EVENT_ALL_ACCESS);
    if (!m_Event)
        return EResult::Fail;
    m_LastSignaledValue = initialValue;
    return EResult::Success;
}

void DX12Fence::Free()
{
    if (m_Event)
    {
        CloseHandle(m_Event);
        m_Event = nullptr;
    }
    m_Fence.Reset();
}

uint64 DX12Fence::GetCompletedValue() const
{
    return m_Fence ? m_Fence->GetCompletedValue() : 0ull;
}

EResult DX12Fence::SignalOnCPU(uint64 value)
{
    if (!m_Fence)
        return EResult::Fail;
    if (FAILED(m_Fence->Signal(value)))
        return EResult::Fail;
    NotifyQueuedSignalValue(value);
    return EResult::Success;
}

EResult DX12Fence::WaitOnCPU(uint64 value, uint64 timeoutMs)
{
    if (!m_Fence || !m_Event)
        return EResult::Fail;
    if (m_Fence->GetCompletedValue() >= value)
        return EResult::Success;
    if (FAILED(m_Fence->SetEventOnCompletion(value, m_Event)))
        return EResult::Fail;
    const DWORD waitMs = (timeoutMs >= static_cast<uint64>(INFINITE)) ? INFINITE : static_cast<DWORD>(timeoutMs);
    const DWORD waitRes = WaitForSingleObjectEx(m_Event, waitMs, FALSE);
    return (waitRes == WAIT_OBJECT_0) ? EResult::Success : EResult::Fail;
}
#pragma endregion

#pragma region DX12CommandList
DX12CommandList::DX12CommandList(DirectX12RHI* rhi, ERHIQueueType queueType, bool ownsResources)
    : RHICommandList(queueType), m_RHI(rhi), m_OwnsResources(ownsResources)
{
}

DX12CommandList* DX12CommandList::CreateStandalone(DirectX12RHI* rhi, ID3D12Device* device, ERHIQueueType queueType, bool useEnhancedBarriers)
{
    auto* instance = new DX12CommandList(rhi, queueType, true);
    if (IsFailure(instance->InitializeStandalone(device, useEnhancedBarriers)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

DX12CommandList* DX12CommandList::CreatePrimaryWrapper(DirectX12RHI* rhi, ID3D12GraphicsCommandList* cmdList,
    ID3D12GraphicsCommandList7* cmdList7, bool useEnhancedBarriers)
{
    auto* instance = new DX12CommandList(rhi, ERHIQueueType::Direct, false);
    if (IsFailure(instance->InitializePrimaryWrapper(cmdList, cmdList7, useEnhancedBarriers)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

EResult DX12CommandList::InitializeStandalone(ID3D12Device* device, bool useEnhancedBarriers)
{
    if (!device)
        return EResult::InvalidArgument;

    const D3D12_COMMAND_LIST_TYPE listType = ToD3D12CommandListType(m_QueueType);
    if (FAILED(device->CreateCommandAllocator(listType, IID_PPV_ARGS(&m_CommandAllocator))))
        return EResult::Fail;
    if (FAILED(device->CreateCommandList(0, listType, m_CommandAllocator.Get(), nullptr, IID_PPV_ARGS(&m_CommandList))))
        return EResult::Fail;
    if (FAILED(m_CommandList->Close()))
        return EResult::Fail;

    m_CommandList.As(&m_CommandList7);
    m_UseEnhancedBarriers = useEnhancedBarriers && (m_CommandList7 != nullptr);
    m_State = ERHICommandListState::Initial;
    return EResult::Success;
}

EResult DX12CommandList::InitializePrimaryWrapper(ID3D12GraphicsCommandList* cmdList, ID3D12GraphicsCommandList7* cmdList7, bool useEnhancedBarriers)
{
    if (!cmdList)
        return EResult::InvalidArgument;
    m_CommandList = cmdList;
    m_CommandList7 = cmdList7;
    if (!m_CommandList7)
        m_CommandList.As(&m_CommandList7);
    m_UseEnhancedBarriers = useEnhancedBarriers && (m_CommandList7 != nullptr);
    m_State = ERHICommandListState::Initial;
    return EResult::Success;
}

void DX12CommandList::SyncPrimaryWrapperHandles(ID3D12GraphicsCommandList* cmdList, ID3D12GraphicsCommandList7* cmdList7, bool useEnhancedBarriers) noexcept
{
    if (m_OwnsResources)
        return;
    m_CommandList = cmdList;
    m_CommandList7 = cmdList7;
    if (!m_CommandList7 && m_CommandList)
        m_CommandList.As(&m_CommandList7);
    m_UseEnhancedBarriers = useEnhancedBarriers && (m_CommandList7 != nullptr);
}

void DX12CommandList::SyncExternalRecordingState(bool recording) noexcept
{
    if (m_OwnsResources)
        return;
    if (recording)
    {
        m_State = ERHICommandListState::Recording;
        m_RecordedCommandCount = 0u;
        m_RecordedBarrierCount = 0u;
    }
    else
    {
        m_State = ERHICommandListState::Closed;
    }
}

void DX12CommandList::Free()
{
    m_CommandList7.Reset();
    m_CommandList.Reset();
    m_CommandAllocator.Reset();
    m_RHI = nullptr;
    m_State = ERHICommandListState::Initial;
}

EResult DX12CommandList::Begin()
{
    if (IsFailure(ValidateBeginTransition()) || !m_CommandList)
        return EResult::Fail;

    if (m_OwnsResources)
    {
        if (!m_CommandAllocator || FAILED(m_CommandAllocator->Reset()))
            return EResult::Fail;
        if (FAILED(m_CommandList->Reset(m_CommandAllocator.Get(), nullptr)))
            return EResult::Fail;

        if (m_RHI && m_QueueType != ERHIQueueType::Copy)
        {
            // SM 6.6 HEAP_DIRECTLY_INDEXED root signature requires SetDescriptorHeaps BEFORE Set*RootSignature.
            if (m_RHI->GetSRVAllocator() && m_RHI->GetSamplerAllocator())
            {
                ID3D12DescriptorHeap* heaps[] = { m_RHI->GetSRVAllocator()->GetHeap(), m_RHI->GetSamplerAllocator()->GetHeap() };
                m_CommandList->SetDescriptorHeaps(_countof(heaps), heaps);
            }
            if (auto* rootSig = m_RHI->GetGlobalRootSignature())
            {
                if (m_QueueType == ERHIQueueType::Direct)
                    m_CommandList->SetGraphicsRootSignature(rootSig);
                m_CommandList->SetComputeRootSignature(rootSig);
            }
        }
    }

    m_RecordedCommandCount = 0u;
    m_RecordedBarrierCount = 0u;
    m_State = ERHICommandListState::Recording;
    return EResult::Success;
}

EResult DX12CommandList::End()
{
    if (IsFailure(ValidateEndTransition()) || !m_CommandList)
        return EResult::Fail;

    if (m_OwnsResources)
    {
        if (FAILED(m_CommandList->Close()))
            return EResult::Fail;
    }

    m_State = ERHICommandListState::Closed;
    return EResult::Success;
}

EResult DX12CommandList::Reset()
{
    if (m_State == ERHICommandListState::Recording)
        return EResult::Fail;
    return RHICommandList::Reset();
}

EResult DX12CommandList::RecordEnhancedBarriers(const RHIBarrierDesc& desc)
{
    if (!m_CommandList7)
        return RecordLegacyBarriers(desc);

    std::vector<D3D12_TEXTURE_BARRIER> texBarriers;
    std::vector<D3D12_BUFFER_BARRIER> bufBarriers;
    texBarriers.reserve(desc.textureBarrierCount);
    bufBarriers.reserve(desc.bufferBarrierCount);

    for (uint32 i = 0u; i < desc.textureBarrierCount; ++i)
    {
        const RHITextureBarrierDesc& tb = desc.textureBarriers[i];
        auto* resource = static_cast<ID3D12Resource*>(tb.resource->GetNativeHandle());
        if (!resource)
            continue;

        const D3D12EnhancedBarrierState before = ToD3D12EnhancedBarrierState(tb.beforeState, m_QueueType);
        const D3D12EnhancedBarrierState after = ToD3D12EnhancedBarrierState(tb.afterState, m_QueueType);

        D3D12_TEXTURE_BARRIER native{};
        native.SyncBefore = before.sync;
        native.SyncAfter = after.sync;
        native.AccessBefore = before.access;
        native.AccessAfter = after.access;
        native.LayoutBefore = before.layout;
        native.LayoutAfter = after.layout;
        native.pResource = resource;
        if (tb.subresourceRange.IsAllSubresources())
        {
            native.Subresources.IndexOrFirstMipLevel = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            native.Subresources.NumMipLevels = 0u;
            native.Subresources.FirstArraySlice = 0u;
            native.Subresources.NumArraySlices = 0u;
            native.Subresources.FirstPlane = 0u;
            native.Subresources.NumPlanes = 0u;
        }
        else
        {
            native.Subresources.IndexOrFirstMipLevel = tb.subresourceRange.baseMipLevel;
            native.Subresources.NumMipLevels = tb.subresourceRange.mipLevelCount;
            native.Subresources.FirstArraySlice = tb.subresourceRange.baseArrayLayer;
            native.Subresources.NumArraySlices = tb.subresourceRange.arrayLayerCount;
            native.Subresources.FirstPlane = 0u;
            native.Subresources.NumPlanes = 1u;
        }
        native.Flags = tb.discard ? D3D12_TEXTURE_BARRIER_FLAG_DISCARD : D3D12_TEXTURE_BARRIER_FLAG_NONE;
        texBarriers.push_back(native);

        static_cast<DirectX12Texture*>(tb.resource)->SetCurrentState(ToD3D12LegacyResourceState(tb.afterState));
    }

    for (uint32 i = 0u; i < desc.bufferBarrierCount; ++i)
    {
        const RHIBufferBarrierDesc& bb = desc.bufferBarriers[i];
        auto* resource = static_cast<ID3D12Resource*>(bb.resource->GetNativeHandle());
        if (!resource)
            continue;

        const D3D12EnhancedBarrierState before = ToD3D12EnhancedBarrierState(bb.beforeState, m_QueueType);
        const D3D12EnhancedBarrierState after = ToD3D12EnhancedBarrierState(bb.afterState, m_QueueType);

        D3D12_BUFFER_BARRIER native{};
        native.SyncBefore = before.sync;
        native.SyncAfter = after.sync;
        native.AccessBefore = before.access;
        native.AccessAfter = after.access;
        native.pResource = resource;
        // D3D12 Enhanced Barriers 규격상 Buffer Barrier는 Offset=0, Size=UINT64_MAX 전체 범위를 사용한다.
        native.Offset = 0ull;
        native.Size = UINT64_MAX;
        bufBarriers.push_back(native);

        static_cast<DirectX12Buffer*>(bb.resource)->SetCurrentState(ToD3D12LegacyResourceState(bb.afterState));
        if (m_RHI)
            m_RHI->MarkBufferStateRecordedThisFrame(bb.resource);
    }

    D3D12_BARRIER_GROUP groups[2]{};
    UINT32 groupCount = 0u;
    if (!texBarriers.empty())
    {
        groups[groupCount].Type = D3D12_BARRIER_TYPE_TEXTURE;
        groups[groupCount].NumBarriers = static_cast<UINT32>(texBarriers.size());
        groups[groupCount].pTextureBarriers = texBarriers.data();
        ++groupCount;
    }
    if (!bufBarriers.empty())
    {
        groups[groupCount].Type = D3D12_BARRIER_TYPE_BUFFER;
        groups[groupCount].NumBarriers = static_cast<UINT32>(bufBarriers.size());
        groups[groupCount].pBufferBarriers = bufBarriers.data();
        ++groupCount;
    }

    if (groupCount > 0u)
    {
        m_CommandList7->Barrier(groupCount, groups);
        m_RecordedBarrierCount += static_cast<uint32>(texBarriers.size() + bufBarriers.size());
        ++m_RecordedCommandCount;
    }

    return EResult::Success;
}

EResult DX12CommandList::RecordLegacyBarriers(const RHIBarrierDesc& desc)
{
    std::vector<D3D12_RESOURCE_BARRIER> legacyBarriers;
    legacyBarriers.reserve(desc.textureBarrierCount + desc.bufferBarrierCount);

    for (uint32 i = 0u; i < desc.textureBarrierCount; ++i)
    {
        const RHITextureBarrierDesc& tb = desc.textureBarriers[i];
        auto* resource = static_cast<ID3D12Resource*>(tb.resource->GetNativeHandle());
        if (!resource)
            continue;

        const D3D12_RESOURCE_STATES before = ToD3D12LegacyResourceState(tb.beforeState);
        const D3D12_RESOURCE_STATES after = ToD3D12LegacyResourceState(tb.afterState);
        if (before == D3D12_RESOURCE_STATE_UNORDERED_ACCESS && after == D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        {
            D3D12_RESOURCE_BARRIER uav{};
            uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            uav.UAV.pResource = resource;
            legacyBarriers.push_back(uav);
        }
        else if (before != after)
        {
            D3D12_RESOURCE_BARRIER trans{};
            trans.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            trans.Transition.pResource = resource;
            trans.Transition.StateBefore = before;
            trans.Transition.StateAfter = after;
            trans.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            legacyBarriers.push_back(trans);
        }
        static_cast<DirectX12Texture*>(tb.resource)->SetCurrentState(after);
    }

    for (uint32 i = 0u; i < desc.bufferBarrierCount; ++i)
    {
        const RHIBufferBarrierDesc& bb = desc.bufferBarriers[i];
        auto* resource = static_cast<ID3D12Resource*>(bb.resource->GetNativeHandle());
        if (!resource)
            continue;

        const D3D12_RESOURCE_STATES before = ToD3D12LegacyResourceState(bb.beforeState);
        const D3D12_RESOURCE_STATES after = ToD3D12LegacyResourceState(bb.afterState);
        if (before == D3D12_RESOURCE_STATE_UNORDERED_ACCESS && after == D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        {
            D3D12_RESOURCE_BARRIER uav{};
            uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            uav.UAV.pResource = resource;
            legacyBarriers.push_back(uav);
        }
        else if (before != after)
        {
            D3D12_RESOURCE_BARRIER trans{};
            trans.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            trans.Transition.pResource = resource;
            trans.Transition.StateBefore = before;
            trans.Transition.StateAfter = after;
            trans.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            legacyBarriers.push_back(trans);
        }
        static_cast<DirectX12Buffer*>(bb.resource)->SetCurrentState(after);
        if (m_RHI)
            m_RHI->MarkBufferStateRecordedThisFrame(bb.resource);
    }

    if (!legacyBarriers.empty())
    {
        m_CommandList->ResourceBarrier(static_cast<UINT>(legacyBarriers.size()), legacyBarriers.data());
        m_RecordedBarrierCount += static_cast<uint32>(legacyBarriers.size());
        ++m_RecordedCommandCount;
    }

    return EResult::Success;
}

EResult DX12CommandList::ResourceBarrier(const RHIBarrierDesc& desc)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (desc.IsEmpty())
        return EResult::Success;
    if (IsFailure(ValidateRHIBarrierDesc(m_QueueType, desc)))
        return EResult::InvalidArgument;

    if (m_UseEnhancedBarriers && m_CommandList7)
        return RecordEnhancedBarriers(desc);
    return RecordLegacyBarriers(desc);
}

EResult DX12CommandList::SetPipeline(RHIPipeline* pipeline)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (!pipeline || !pipeline->GetNativeHandle())
        return EResult::InvalidArgument;
    if (m_QueueType == ERHIQueueType::Copy)
        return EResult::InvalidArgument;
    if (m_QueueType == ERHIQueueType::AsyncCompute && pipeline->GetPipelineType() != EPipelineType::Compute)
        return EResult::InvalidArgument;

    auto* pso = static_cast<ID3D12PipelineState*>(pipeline->GetNativeHandle());
    m_CommandList->SetPipelineState(pso);
    if (pipeline->GetPipelineType() == EPipelineType::Graphics)
        m_CommandList->IASetPrimitiveTopology(ToD3D12PrimitiveTopology(pipeline->GetTopology()));
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::SetRenderTargets(uint32 count, RHITexture* const* renderTargets, RHITexture* depthStencil)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct)
        return EResult::InvalidArgument;
    if (count > MAX_RENDER_TARGET_COUNT || (count > 0u && !renderTargets))
        return EResult::InvalidArgument;

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandles[MAX_RENDER_TARGET_COUNT]{};
    uint32 validCount = 0u;
    for (uint32 i = 0u; i < count; ++i)
    {
        if (!renderTargets[i])
            return EResult::InvalidArgument;
        rtvHandles[validCount++] = static_cast<DirectX12Texture*>(renderTargets[i])->GetRTVHandle();
    }

    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle{};
    const D3D12_CPU_DESCRIPTOR_HANDLE* dsvPtr = nullptr;
    if (depthStencil)
    {
        dsvHandle = static_cast<DirectX12Texture*>(depthStencil)->GetDSVHandle();
        dsvPtr = &dsvHandle;
    }

    m_CommandList->OMSetRenderTargets(validCount, validCount > 0u ? rtvHandles : nullptr, FALSE, dsvPtr);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::SetViewport(int32 x, int32 y, uint32 width, uint32 height)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct || width == 0u || height == 0u)
        return EResult::InvalidArgument;

    D3D12_VIEWPORT vp{};
    vp.TopLeftX = static_cast<FLOAT>(x);
    vp.TopLeftY = static_cast<FLOAT>(y);
    vp.Width = static_cast<FLOAT>(width);
    vp.Height = static_cast<FLOAT>(height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    m_CommandList->RSSetViewports(1u, &vp);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct || left >= right || top >= bottom)
        return EResult::InvalidArgument;

    const D3D12_RECT rect{ static_cast<LONG>(left), static_cast<LONG>(top), static_cast<LONG>(right), static_cast<LONG>(bottom) };
    m_CommandList->RSSetScissorRects(1u, &rect);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount,
    uint32 startIndexLocation, int32 baseVertexLocation, uint32 startInstanceLocation)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct)
        return EResult::InvalidArgument;

    m_CommandList->DrawIndexedInstanced(indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (m_QueueType == ERHIQueueType::Copy || threadGroupCountX == 0u || threadGroupCountY == 0u || threadGroupCountZ == 0u)
        return EResult::InvalidArgument;

    m_CommandList->Dispatch(threadGroupCountX, threadGroupCountY, threadGroupCountZ);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::CopyBuffer(RHIBuffer* src, uint64 srcOffset, RHIBuffer* dst, uint64 dstOffset, uint64 size)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (!src || !dst || size == 0ull || !src->GetNativeHandle() || !dst->GetNativeHandle())
        return EResult::InvalidArgument;
    if (srcOffset > src->GetSize() || size > src->GetSize() - srcOffset ||
        dstOffset > dst->GetSize() || size > dst->GetSize() - dstOffset)
        return EResult::InvalidArgument;

    m_CommandList->CopyBufferRegion(
        static_cast<ID3D12Resource*>(dst->GetNativeHandle()), dstOffset,
        static_cast<ID3D12Resource*>(src->GetNativeHandle()), srcOffset, size);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::CopyTexture(RHITexture* src, RHITexture* dst)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList)
        return EResult::Fail;
    if (!src || !dst || !src->GetNativeHandle() || !dst->GetNativeHandle())
        return EResult::InvalidArgument;

    m_CommandList->CopyResource(
        static_cast<ID3D12Resource*>(dst->GetNativeHandle()),
        static_cast<ID3D12Resource*>(src->GetNativeHandle()));
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::BeginTimestampQuery(uint32 queryIndex)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList || !m_RHI)
        return EResult::Fail;
    if (m_QueueType == ERHIQueueType::Copy)
        return EResult::NotImplemented;
    ID3D12QueryHeap* heap = m_RHI->GetTimestampQueryHeap();
    if (!heap || queryIndex >= m_RHI->GetMaxTimestampQueries())
        return EResult::InvalidArgument;
    m_CommandList->EndQuery(heap, D3D12_QUERY_TYPE_TIMESTAMP, queryIndex);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult DX12CommandList::EndTimestampQuery(uint32 queryIndex)
{
    return BeginTimestampQuery(queryIndex);
}

EResult DX12CommandList::ResolveTimestampQueries(uint32 firstQuery, uint32 queryCount)
{
    if (IsFailure(ValidateRecordingState()) || !m_CommandList || !m_RHI)
        return EResult::Fail;
    if (m_QueueType == ERHIQueueType::Copy)
        return EResult::NotImplemented;
    ID3D12QueryHeap* heap = m_RHI->GetTimestampQueryHeap();
    ID3D12Resource* readback = m_RHI->GetCurrentTimestampReadbackBuffer();
    if (!heap || !readback || queryCount == 0u || firstQuery + queryCount > m_RHI->GetMaxTimestampQueries())
        return EResult::InvalidArgument;
    m_CommandList->ResolveQueryData(heap, D3D12_QUERY_TYPE_TIMESTAMP, firstQuery, queryCount,
        readback, static_cast<UINT64>(firstQuery) * sizeof(uint64));
    ++m_RecordedCommandCount;
    return EResult::Success;
}
#pragma endregion

#pragma region DX12Queue
DX12Queue* DX12Queue::Create(ID3D12Device* device, ID3D12CommandQueue* queue, ERHIQueueType queueType)
{
    auto* instance = new DX12Queue(queueType);
    if (IsFailure(instance->Initialize(device, queue)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

EResult DX12Queue::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue)
{
    if (!device || !queue)
        return EResult::InvalidArgument;
    m_Queue = queue;
    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_IdleFence))))
        return EResult::Fail;
    m_IdleEvent = CreateEventEx(nullptr, FALSE, FALSE, EVENT_ALL_ACCESS);
    if (!m_IdleEvent)
        return EResult::Fail;
    m_IdleFenceValue = 0ull;
    return EResult::Success;
}

void DX12Queue::Free()
{
    if (m_Queue && m_IdleFence && m_IdleEvent)
        WaitIdle();
    if (m_IdleEvent)
    {
        CloseHandle(m_IdleEvent);
        m_IdleEvent = nullptr;
    }
    m_IdleFence.Reset();
    m_Queue.Reset();
}

EResult DX12Queue::Submit(RHICommandList* const* commandLists, uint32 count)
{
    if (!m_Queue)
        return EResult::Fail;
    if (count == 0u)
        return EResult::Success;
    if (!commandLists)
        return EResult::InvalidArgument;

    std::vector<ID3D12CommandList*> nativeLists;
    nativeLists.reserve(count);
    for (uint32 i = 0u; i < count; ++i)
    {
        if (!commandLists[i] || commandLists[i]->GetState() != ERHICommandListState::Closed)
            return EResult::InvalidArgument;
        auto* dxCmdList = static_cast<DX12CommandList*>(commandLists[i]);
        if (!dxCmdList->GetD3D12CommandList())
            return EResult::InvalidArgument;
        nativeLists.push_back(dxCmdList->GetD3D12CommandList());
    }

    m_Queue->ExecuteCommandLists(static_cast<UINT>(nativeLists.size()), nativeLists.data());
    for (uint32 i = 0u; i < count; ++i)
        commandLists[i]->NotifySubmitted();
    return EResult::Success;
}

EResult DX12Queue::Signal(RHIFence* fence, uint64 value)
{
    if (!m_Queue || !fence)
        return EResult::InvalidArgument;
    auto* dxFence = static_cast<DX12Fence*>(fence);
    if (!dxFence->GetD3D12Fence())
        return EResult::InvalidArgument;
    if (FAILED(m_Queue->Signal(dxFence->GetD3D12Fence(), value)))
        return EResult::Fail;
    fence->NotifyQueuedSignalValue(value);
    return EResult::Success;
}

EResult DX12Queue::Wait(RHIFence* fence, uint64 value)
{
    if (!m_Queue || !fence)
        return EResult::InvalidArgument;
    auto* dxFence = static_cast<DX12Fence*>(fence);
    if (!dxFence->GetD3D12Fence())
        return EResult::InvalidArgument;
    return SUCCEEDED(m_Queue->Wait(dxFence->GetD3D12Fence(), value)) ? EResult::Success : EResult::Fail;
}

EResult DX12Queue::WaitIdle()
{
    if (!m_Queue || !m_IdleFence || !m_IdleEvent)
        return EResult::Fail;
    const uint64 target = ++m_IdleFenceValue;
    if (FAILED(m_Queue->Signal(m_IdleFence.Get(), target)))
        return EResult::Fail;
    if (m_IdleFence->GetCompletedValue() < target)
    {
        if (FAILED(m_IdleFence->SetEventOnCompletion(target, m_IdleEvent)))
            return EResult::Fail;
        if (WaitForSingleObjectEx(m_IdleEvent, INFINITE, FALSE) != WAIT_OBJECT_0)
            return EResult::Fail;
    }
    return EResult::Success;
}

uint64 DX12Queue::GetTimestampFrequency() const
{
    if (!m_Queue)
        return 0ull;
    UINT64 freq = 0ull;
    if (FAILED(m_Queue->GetTimestampFrequency(&freq)))
        return 0ull;
    return freq;
}
#pragma endregion

#pragma region DX12Device
DX12Device* DX12Device::Create(DirectX12RHI* rhi)
{
    if (!rhi)
        return nullptr;
    return new DX12Device(rhi);
}

RHIQueue* DX12Device::GetQueue(ERHIQueueType type) const
{
    return m_RHI ? m_RHI->GetQueue(type) : nullptr;
}

RHICommandList* DX12Device::CreateCommandList(ERHIQueueType type)
{
    return m_RHI ? m_RHI->CreateCommandList(type) : nullptr;
}

RHIFence* DX12Device::CreateFence(uint64 initialValue)
{
    return m_RHI ? m_RHI->CreateFence(initialValue) : nullptr;
}

bool DX12Device::SupportsAsyncCompute() const
{
    return m_RHI && m_RHI->SupportsAsyncCompute();
}

bool DX12Device::SupportsCopyQueue() const
{
    return m_RHI && m_RHI->GetCapabilities().SupportsCopyQueue;
}

bool DX12Device::SupportsEnhancedBarriers() const
{
    return m_RHI && m_RHI->SupportsEnhancedBarriers();
}

bool DX12Device::SupportsTimestampQueries() const
{
    return m_RHI && m_RHI->GetCapabilities().SupportsTimestampQueries;
}

EResult DX12Device::GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const
{
    return m_RHI ? m_RHI->GetGpuMemoryStats(outStats) : EResult::Fail;
}

void DX12Device::WaitIdle()
{
    if (!m_RHI)
        return;
    m_RHI->WaitForGPU();
    if (RHIQueue* computeQ = m_RHI->GetQueue(ERHIQueueType::AsyncCompute))
    {
        if (computeQ != m_RHI->GetQueue(ERHIQueueType::Direct))
            computeQ->WaitIdle();
    }
    if (RHIQueue* copyQ = m_RHI->GetQueue(ERHIQueueType::Copy))
    {
        if (copyQ != m_RHI->GetQueue(ERHIQueueType::Direct))
            copyQ->WaitIdle();
    }
}

#pragma region DX12TransientHeap
EResult DX12TransientHeap::Initialize(ID3D12Device* device, D3D12_RESOURCE_HEAP_TIER heapTier)
{
    if (!device || m_SizeBytes == 0ull)
        return EResult::InvalidArgument;

    D3D12_HEAP_FLAGS heapFlags = D3D12_HEAP_FLAG_NONE;
    if (heapTier >= D3D12_RESOURCE_HEAP_TIER_2 && m_HeapType == ERHITransientHeapType::Unified)
    {
        heapFlags = D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES;
    }
    else
    {
        switch (m_HeapType)
        {
        case ERHITransientHeapType::RenderTargetAndDepth:
            heapFlags = D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES;
            break;
        case ERHITransientHeapType::NonRTDSTexture:
            heapFlags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
            break;
        case ERHITransientHeapType::Buffer:
            heapFlags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
            break;
        case ERHITransientHeapType::Unified:
        default:
            heapFlags = (heapTier >= D3D12_RESOURCE_HEAP_TIER_2)
                ? D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES
                : D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES;
            break;
        }
    }

    D3D12_HEAP_DESC heapDesc = {};
    heapDesc.SizeInBytes = m_SizeBytes;
    heapDesc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    heapDesc.Properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heapDesc.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heapDesc.Properties.CreationNodeMask = 1;
    heapDesc.Properties.VisibleNodeMask = 1;
    heapDesc.Alignment = (m_Alignment >= D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)
        ? m_Alignment : D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    heapDesc.Flags = heapFlags;

    if (FAILED(device->CreateHeap(&heapDesc, IID_PPV_ARGS(&m_Heap))))
        return EResult::OutOfMemory;

    return EResult::Success;
}

DX12TransientHeap* DX12TransientHeap::Create(DirectX12RHI* rhi, ID3D12Device* device, const RHITransientHeapDesc& desc, D3D12_RESOURCE_HEAP_TIER heapTier)
{
    auto* instance = new DX12TransientHeap(rhi, desc.sizeBytes, desc.alignment, desc.heapType);
    if (IsFailure(instance->Initialize(device, heapTier)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

void DX12TransientHeap::Free()
{
    if (m_RHI && m_Heap)
        m_RHI->DeferRelease(m_Heap.Get());
    m_Heap.Reset();
    m_RHI = nullptr;
}
#pragma endregion

void* DX12Device::GetNativeHandle() const
{
    return m_RHI ? m_RHI->GetNativeRHI() : nullptr;
}
#pragma endregion

END

#endif
