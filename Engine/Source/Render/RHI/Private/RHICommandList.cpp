#include "RHICommandList.h"

BEGIN(Engine)

const char* RHIQueueTypeToString(ERHIQueueType type) noexcept
{
    switch (type)
    {
    case ERHIQueueType::Direct: return "Direct";
    case ERHIQueueType::AsyncCompute: return "AsyncCompute";
    case ERHIQueueType::Copy: return "Copy";
    default: return "Unknown";
    }
}

const char* RHIResourceStateToString(ERHIResourceState state) noexcept
{
    switch (state)
    {
    case ERHIResourceState::Undefined: return "Undefined";
    case ERHIResourceState::Common: return "Common";
    case ERHIResourceState::VertexBuffer: return "VertexBuffer";
    case ERHIResourceState::IndexBuffer: return "IndexBuffer";
    case ERHIResourceState::ConstantBuffer: return "ConstantBuffer";
    case ERHIResourceState::ShaderResource: return "ShaderResource";
    case ERHIResourceState::UnorderedAccess: return "UnorderedAccess";
    case ERHIResourceState::RenderTarget: return "RenderTarget";
    case ERHIResourceState::DepthWrite: return "DepthWrite";
    case ERHIResourceState::DepthRead: return "DepthRead";
    case ERHIResourceState::CopySource: return "CopySource";
    case ERHIResourceState::CopyDest: return "CopyDest";
    case ERHIResourceState::IndirectArgument: return "IndirectArgument";
    case ERHIResourceState::Present: return "Present";
    default: return "Unknown";
    }
}

bool IsRHIResourceWriteState(ERHIResourceState state) noexcept
{
    switch (state)
    {
    case ERHIResourceState::UnorderedAccess:
    case ERHIResourceState::RenderTarget:
    case ERHIResourceState::DepthWrite:
    case ERHIResourceState::CopyDest:
        return true;
    default:
        return false;
    }
}

bool IsRHIResourceStateValidForQueue(ERHIQueueType queueType, ERHIResourceState state) noexcept
{
    if (queueType == ERHIQueueType::Direct)
        return true;

    if (queueType == ERHIQueueType::AsyncCompute)
    {
        switch (state)
        {
        case ERHIResourceState::Undefined:
        case ERHIResourceState::Common:
        case ERHIResourceState::ConstantBuffer:
        case ERHIResourceState::ShaderResource:
        case ERHIResourceState::UnorderedAccess:
        case ERHIResourceState::CopySource:
        case ERHIResourceState::CopyDest:
        case ERHIResourceState::IndirectArgument:
            return true;
        default:
            return false;
        }
    }

    // ERHIQueueType::Copy
    switch (state)
    {
    case ERHIResourceState::Undefined:
    case ERHIResourceState::Common:
    case ERHIResourceState::CopySource:
    case ERHIResourceState::CopyDest:
        return true;
    default:
        return false;
    }
}

EResult ValidateRHIBarrierDesc(ERHIQueueType queueType, const RHIBarrierDesc& desc) noexcept
{
    if (desc.textureBarrierCount > 0u && !desc.textureBarriers)
        return EResult::InvalidArgument;
    if (desc.bufferBarrierCount > 0u && !desc.bufferBarriers)
        return EResult::InvalidArgument;

    for (uint32 i = 0u; i < desc.textureBarrierCount; ++i)
    {
        const RHITextureBarrierDesc& tb = desc.textureBarriers[i];
        if (!tb.resource)
            return EResult::InvalidArgument;
        if (!IsRHIResourceStateValidForQueue(queueType, tb.beforeState) ||
            !IsRHIResourceStateValidForQueue(queueType, tb.afterState))
            return EResult::InvalidArgument;
        if (tb.afterState == ERHIResourceState::Undefined)
            return EResult::InvalidArgument;
        if (tb.subresourceRange.mipLevelCount == 0u || tb.subresourceRange.arrayLayerCount == 0u)
            return EResult::InvalidArgument;
    }

    for (uint32 i = 0u; i < desc.bufferBarrierCount; ++i)
    {
        const RHIBufferBarrierDesc& bb = desc.bufferBarriers[i];
        if (!bb.resource)
            return EResult::InvalidArgument;
        if (!IsRHIResourceStateValidForQueue(queueType, bb.beforeState) ||
            !IsRHIResourceStateValidForQueue(queueType, bb.afterState))
            return EResult::InvalidArgument;
        if (bb.afterState == ERHIResourceState::Undefined ||
            bb.afterState == ERHIResourceState::RenderTarget ||
            bb.afterState == ERHIResourceState::DepthWrite ||
            bb.afterState == ERHIResourceState::DepthRead ||
            bb.afterState == ERHIResourceState::Present)
            return EResult::InvalidArgument;
        if (bb.size == 0ull)
            return EResult::InvalidArgument;
    }

    return EResult::Success;
}

EResult RHICommandList::ValidateBeginTransition() noexcept
{
    if (m_State == ERHICommandListState::Recording)
        return EResult::Fail;
    return EResult::Success;
}

EResult RHICommandList::ValidateEndTransition() noexcept
{
    if (m_State != ERHICommandListState::Recording)
        return EResult::Fail;
    return EResult::Success;
}

EResult RHICommandList::ValidateRecordingState() const noexcept
{
    if (m_State != ERHICommandListState::Recording)
        return EResult::Fail;
    return EResult::Success;
}

END
