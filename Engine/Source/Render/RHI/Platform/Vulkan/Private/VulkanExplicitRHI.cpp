#if !defined(__EMSCRIPTEN__)

#include "VulkanExplicitRHI.h"
#include "VulkanRHI.h"
#include "VulkanBuffer.h"
#include "VulkanTexture.h"
#include "VulkanPipeline.h"
#include <algorithm>
#include <limits>

BEGIN(Engine)

VulkanBarrierState ToVulkanBarrierState(ERHIResourceState state, ERHIQueueType queueType) noexcept
{
    VulkanBarrierState out{};
    switch (state)
    {
    case ERHIResourceState::Undefined:
        out.stage = VK_PIPELINE_STAGE_2_NONE;
        out.access = VK_ACCESS_2_NONE;
        out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        break;
    case ERHIResourceState::Common:
        out.stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        out.access = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        out.layout = VK_IMAGE_LAYOUT_GENERAL;
        break;
    case ERHIResourceState::VertexBuffer:
        out.stage = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;
        out.access = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
        out.layout = VK_IMAGE_LAYOUT_GENERAL;
        break;
    case ERHIResourceState::IndexBuffer:
        out.stage = VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
        out.access = VK_ACCESS_2_INDEX_READ_BIT;
        out.layout = VK_IMAGE_LAYOUT_GENERAL;
        break;
    case ERHIResourceState::ConstantBuffer:
        out.stage = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        out.access = VK_ACCESS_2_UNIFORM_READ_BIT;
        out.layout = VK_IMAGE_LAYOUT_GENERAL;
        break;
    case ERHIResourceState::ShaderResource:
        out.stage = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        out.access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        break;
    case ERHIResourceState::UnorderedAccess:
        out.stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        out.access = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        out.layout = VK_IMAGE_LAYOUT_GENERAL;
        break;
    case ERHIResourceState::RenderTarget:
        out.stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        out.access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        out.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        break;
    case ERHIResourceState::DepthWrite:
        out.stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        out.access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        out.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        break;
    case ERHIResourceState::DepthRead:
        out.stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        out.access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        out.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        break;
    case ERHIResourceState::CopySource:
        out.stage = VK_PIPELINE_STAGE_2_COPY_BIT;
        out.access = VK_ACCESS_2_TRANSFER_READ_BIT;
        out.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        break;
    case ERHIResourceState::CopyDest:
        out.stage = VK_PIPELINE_STAGE_2_COPY_BIT;
        out.access = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        out.layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        break;
    case ERHIResourceState::IndirectArgument:
        out.stage = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
        out.access = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
        out.layout = VK_IMAGE_LAYOUT_GENERAL;
        break;
    case ERHIResourceState::Present:
        out.stage = VK_PIPELINE_STAGE_2_NONE;
        out.access = VK_ACCESS_2_NONE;
        out.layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        break;
    default:
        out.stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        out.access = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        out.layout = VK_IMAGE_LAYOUT_GENERAL;
        break;
    }

    if (queueType == ERHIQueueType::AsyncCompute)
    {
        if ((out.stage & (VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT |
            VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT)) != 0)
        {
            out.stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        }
    }
    else if (queueType == ERHIQueueType::Copy)
    {
        if (out.stage != VK_PIPELINE_STAGE_2_NONE &&
            out.stage != VK_PIPELINE_STAGE_2_COPY_BIT &&
            out.stage != VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)
        {
            out.stage = VK_PIPELINE_STAGE_2_COPY_BIT;
        }
        if (out.access != VK_ACCESS_2_NONE &&
            out.access != VK_ACCESS_2_TRANSFER_READ_BIT &&
            out.access != VK_ACCESS_2_TRANSFER_WRITE_BIT &&
            out.access != (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT))
        {
            out.access = (out.stage == VK_PIPELINE_STAGE_2_NONE) ? VK_ACCESS_2_NONE : (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        }
    }

    return out;
}

#pragma region VulkanFence
VulkanFence* VulkanFence::Create(VkDevice device, uint64 initialValue)
{
    auto* instance = new VulkanFence();
    if (IsFailure(instance->Initialize(device, initialValue)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

EResult VulkanFence::Initialize(VkDevice device, uint64 initialValue)
{
    if (device == VK_NULL_HANDLE)
        return EResult::InvalidArgument;

    VkSemaphoreTypeCreateInfo timelineInfo{};
    timelineInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    timelineInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    timelineInfo.initialValue = initialValue;

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    semInfo.pNext = &timelineInfo;

    if (vkCreateSemaphore(device, &semInfo, nullptr, &m_Semaphore) != VK_SUCCESS)
        return EResult::Fail;

    m_Device = device;
    m_LastSignaledValue = initialValue;
    return EResult::Success;
}

void VulkanFence::Free()
{
    if (m_Device != VK_NULL_HANDLE && m_Semaphore != VK_NULL_HANDLE)
    {
        vkDestroySemaphore(m_Device, m_Semaphore, nullptr);
        m_Semaphore = VK_NULL_HANDLE;
    }
    m_Device = VK_NULL_HANDLE;
}

uint64 VulkanFence::GetCompletedValue() const
{
    if (m_Device == VK_NULL_HANDLE || m_Semaphore == VK_NULL_HANDLE)
        return 0ull;
    uint64 value = 0ull;
    if (vkGetSemaphoreCounterValue(m_Device, m_Semaphore, &value) != VK_SUCCESS)
        return 0ull;
    return value;
}

EResult VulkanFence::SignalOnCPU(uint64 value)
{
    if (m_Device == VK_NULL_HANDLE || m_Semaphore == VK_NULL_HANDLE)
        return EResult::Fail;

    VkSemaphoreSignalInfo signalInfo{};
    signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
    signalInfo.semaphore = m_Semaphore;
    signalInfo.value = value;
    if (vkSignalSemaphore(m_Device, &signalInfo) != VK_SUCCESS)
        return EResult::Fail;
    NotifyQueuedSignalValue(value);
    return EResult::Success;
}

EResult VulkanFence::WaitOnCPU(uint64 value, uint64 timeoutMs)
{
    if (m_Device == VK_NULL_HANDLE || m_Semaphore == VK_NULL_HANDLE)
        return EResult::Fail;

    VkSemaphoreWaitInfo waitInfo{};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    waitInfo.semaphoreCount = 1u;
    waitInfo.pSemaphores = &m_Semaphore;
    waitInfo.pValues = &value;

    constexpr uint64 kMaxMsBeforeOverflow = (std::numeric_limits<uint64>::max)() / 1000000ull;
    const uint64 timeoutNs = (timeoutMs >= kMaxMsBeforeOverflow) ? UINT64_MAX : (timeoutMs * 1000000ull);
    const VkResult res = vkWaitSemaphores(m_Device, &waitInfo, timeoutNs);
    return (res == VK_SUCCESS) ? EResult::Success : EResult::Fail;
}
#pragma endregion

#pragma region VulkanCommandList
VulkanCommandList::VulkanCommandList(VulkanRHI* rhi, ERHIQueueType queueType, bool ownsResources)
    : RHICommandList(queueType), m_RHI(rhi), m_OwnsResources(ownsResources)
{
}

VulkanCommandList* VulkanCommandList::CreateStandalone(VulkanRHI* rhi, VkDevice device, uint32 queueFamilyIndex, ERHIQueueType queueType)
{
    auto* instance = new VulkanCommandList(rhi, queueType, true);
    if (IsFailure(instance->InitializeStandalone(device, queueFamilyIndex)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

VulkanCommandList* VulkanCommandList::CreatePrimaryWrapper(VulkanRHI* rhi, VkCommandBuffer cmdBuffer)
{
    auto* instance = new VulkanCommandList(rhi, ERHIQueueType::Direct, false);
    if (IsFailure(instance->InitializePrimaryWrapper(cmdBuffer)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

EResult VulkanCommandList::InitializeStandalone(VkDevice device, uint32 queueFamilyIndex)
{
    if (device == VK_NULL_HANDLE || queueFamilyIndex == UINT32_MAX)
        return EResult::InvalidArgument;

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamilyIndex;
    if (vkCreateCommandPool(device, &poolInfo, nullptr, &m_CommandPool) != VK_SUCCESS)
        return EResult::Fail;

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = m_CommandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1u;
    if (vkAllocateCommandBuffers(device, &allocInfo, &m_CommandBuffer) != VK_SUCCESS)
    {
        vkDestroyCommandPool(device, m_CommandPool, nullptr);
        m_CommandPool = VK_NULL_HANDLE;
        return EResult::Fail;
    }

    m_Device = device;
    m_QueueFamilyIndex = queueFamilyIndex;
    m_State = ERHICommandListState::Initial;
    return EResult::Success;
}

EResult VulkanCommandList::InitializePrimaryWrapper(VkCommandBuffer cmdBuffer)
{
    m_CommandBuffer = cmdBuffer;
    m_State = (cmdBuffer != VK_NULL_HANDLE) ? ERHICommandListState::Recording : ERHICommandListState::Initial;
    return EResult::Success;
}

void VulkanCommandList::SyncPrimaryWrapperCommandBuffer(VkCommandBuffer cmdBuffer, bool recording) noexcept
{
    if (m_OwnsResources)
        return;
    m_CommandBuffer = cmdBuffer;
    if (recording && cmdBuffer != VK_NULL_HANDLE)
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

void VulkanCommandList::Free()
{
    if (m_OwnsResources && m_Device != VK_NULL_HANDLE && m_CommandPool != VK_NULL_HANDLE)
    {
        vkDestroyCommandPool(m_Device, m_CommandPool, nullptr);
        m_CommandPool = VK_NULL_HANDLE;
    }
    m_CommandBuffer = VK_NULL_HANDLE;
    m_Device = VK_NULL_HANDLE;
    m_RHI = nullptr;
    m_LocalDynamicRenderingActive = false;
    m_State = ERHICommandListState::Initial;
}

void VulkanCommandList::EndLocalDynamicRenderingIfActive()
{
    if (m_LocalDynamicRenderingActive && m_CommandBuffer != VK_NULL_HANDLE)
    {
        vkCmdEndRendering(m_CommandBuffer);
        m_LocalDynamicRenderingActive = false;
    }
}

EResult VulkanCommandList::Begin()
{
    if (IsFailure(ValidateBeginTransition()))
        return EResult::Fail;

    if (m_OwnsResources)
    {
        if (m_Device == VK_NULL_HANDLE || m_CommandPool == VK_NULL_HANDLE || m_CommandBuffer == VK_NULL_HANDLE)
            return EResult::Fail;
        if (vkResetCommandPool(m_Device, m_CommandPool, 0) != VK_SUCCESS)
            return EResult::Fail;

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(m_CommandBuffer, &beginInfo) != VK_SUCCESS)
            return EResult::Fail;
    }
    else if (m_CommandBuffer == VK_NULL_HANDLE)
    {
        return EResult::Fail;
    }

    m_LocalDynamicRenderingActive = false;
    m_RecordedCommandCount = 0u;
    m_RecordedBarrierCount = 0u;
    m_State = ERHICommandListState::Recording;
    return EResult::Success;
}

EResult VulkanCommandList::End()
{
    if (IsFailure(ValidateEndTransition()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;

    EndLocalDynamicRenderingIfActive();

    if (m_OwnsResources)
    {
        if (vkEndCommandBuffer(m_CommandBuffer) != VK_SUCCESS)
            return EResult::Fail;
    }

    m_State = ERHICommandListState::Closed;
    return EResult::Success;
}

EResult VulkanCommandList::Reset()
{
    if (m_State == ERHICommandListState::Recording)
        return EResult::Fail;
    m_LocalDynamicRenderingActive = false;
    return RHICommandList::Reset();
}

EResult VulkanCommandList::ResourceBarrier(const RHIBarrierDesc& desc)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (desc.IsEmpty())
        return EResult::Success;
    if (IsFailure(ValidateRHIBarrierDesc(m_QueueType, desc)))
        return EResult::InvalidArgument;

    EndLocalDynamicRenderingIfActive();
    if (!m_OwnsResources && m_RHI)
        m_RHI->SuspendDynamicRenderingForComputeOrRT();

    std::vector<VkImageMemoryBarrier2> imageBarriers;
    std::vector<VkBufferMemoryBarrier2> bufferBarriers;
    imageBarriers.reserve(desc.textureBarrierCount);
    bufferBarriers.reserve(desc.bufferBarrierCount);

    for (uint32 i = 0u; i < desc.textureBarrierCount; ++i)
    {
        const RHITextureBarrierDesc& tb = desc.textureBarriers[i];
        auto* vkTex = static_cast<VulkanTexture*>(tb.resource);
        if (!vkTex || vkTex->GetVkImage() == VK_NULL_HANDLE)
            continue;

        const VulkanBarrierState before = ToVulkanBarrierState(tb.beforeState, m_QueueType);
        const VulkanBarrierState after = ToVulkanBarrierState(tb.afterState, m_QueueType);

        VkImageMemoryBarrier2 barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barrier.srcStageMask = before.stage;
        barrier.srcAccessMask = before.access;
        barrier.dstStageMask = after.stage;
        barrier.dstAccessMask = after.access;
        barrier.oldLayout = tb.discard ? VK_IMAGE_LAYOUT_UNDEFINED : before.layout;
        barrier.newLayout = after.layout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = vkTex->GetVkImage();
        barrier.subresourceRange.aspectMask = GetVkImageAspectFlags(vkTex->GetVkFormat());
        barrier.subresourceRange.baseMipLevel = tb.subresourceRange.baseMipLevel;
        barrier.subresourceRange.levelCount = (tb.subresourceRange.mipLevelCount == RHISubresourceRange::ALL_MIPS)
            ? VK_REMAINING_MIP_LEVELS : tb.subresourceRange.mipLevelCount;
        barrier.subresourceRange.baseArrayLayer = tb.subresourceRange.baseArrayLayer;
        barrier.subresourceRange.layerCount = (tb.subresourceRange.arrayLayerCount == RHISubresourceRange::ALL_LAYERS)
            ? VK_REMAINING_ARRAY_LAYERS : tb.subresourceRange.arrayLayerCount;
        imageBarriers.push_back(barrier);

        vkTex->SetCurrentLayout(after.layout);
    }

    for (uint32 i = 0u; i < desc.bufferBarrierCount; ++i)
    {
        const RHIBufferBarrierDesc& bb = desc.bufferBarriers[i];
        auto* vkBuf = static_cast<VulkanBuffer*>(bb.resource);
        if (!vkBuf || vkBuf->GetVkBuffer() == VK_NULL_HANDLE)
            continue;

        const VulkanBarrierState before = ToVulkanBarrierState(bb.beforeState, m_QueueType);
        const VulkanBarrierState after = ToVulkanBarrierState(bb.afterState, m_QueueType);

        VkBufferMemoryBarrier2 barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
        barrier.srcStageMask = before.stage;
        barrier.srcAccessMask = before.access;
        barrier.dstStageMask = after.stage;
        barrier.dstAccessMask = after.access;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = vkBuf->GetVkBuffer();
        barrier.offset = bb.offset;
        barrier.size = (bb.size == RHIBufferBarrierDesc::WHOLE_SIZE) ? VK_WHOLE_SIZE : bb.size;
        bufferBarriers.push_back(barrier);
    }

    if (!imageBarriers.empty() || !bufferBarriers.empty())
    {
        VkDependencyInfo depInfo{};
        depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        depInfo.bufferMemoryBarrierCount = static_cast<uint32>(bufferBarriers.size());
        depInfo.pBufferMemoryBarriers = bufferBarriers.empty() ? nullptr : bufferBarriers.data();
        depInfo.imageMemoryBarrierCount = static_cast<uint32>(imageBarriers.size());
        depInfo.pImageMemoryBarriers = imageBarriers.empty() ? nullptr : imageBarriers.data();
        vkCmdPipelineBarrier2(m_CommandBuffer, &depInfo);

        m_RecordedBarrierCount += static_cast<uint32>(imageBarriers.size() + bufferBarriers.size());
        ++m_RecordedCommandCount;
    }

    return EResult::Success;
}

EResult VulkanCommandList::SetPipeline(RHIPipeline* pipeline)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (!pipeline)
        return EResult::InvalidArgument;
    if (m_QueueType == ERHIQueueType::Copy)
        return EResult::InvalidArgument;
    if (m_QueueType == ERHIQueueType::AsyncCompute && pipeline->GetPipelineType() != EPipelineType::Compute)
        return EResult::InvalidArgument;

    auto* vkPipe = static_cast<VulkanPipeline*>(pipeline);
    if (vkPipe->GetVkPipeline() == VK_NULL_HANDLE)
        return EResult::InvalidArgument;

    const VkPipelineBindPoint bindPoint = (pipeline->GetPipelineType() == EPipelineType::Compute)
        ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
    vkCmdBindPipeline(m_CommandBuffer, bindPoint, vkPipe->GetVkPipeline());
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::SetRenderTargets(uint32 count, RHITexture* const* renderTargets, RHITexture* depthStencil)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct)
        return EResult::InvalidArgument;
    if (count > MAX_RENDER_TARGET_COUNT || (count > 0u && !renderTargets))
        return EResult::InvalidArgument;

    EndLocalDynamicRenderingIfActive();

    if (count == 0u && !depthStencil)
        return EResult::Success;

    uint32 width = 0u;
    uint32 height = 0u;
    VkRenderingAttachmentInfo colorAttachments[MAX_RENDER_TARGET_COUNT]{};
    uint32 validColorCount = 0u;

    for (uint32 i = 0u; i < count; ++i)
    {
        auto* vkTex = static_cast<VulkanTexture*>(renderTargets[i]);
        if (!vkTex || vkTex->GetVkImageView() == VK_NULL_HANDLE)
            return EResult::InvalidArgument;
        width = (width == 0u) ? vkTex->GetWidth() : (std::min)(width, vkTex->GetWidth());
        height = (height == 0u) ? vkTex->GetHeight() : (std::min)(height, vkTex->GetHeight());

        auto& att = colorAttachments[validColorCount++];
        att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        att.imageView = vkTex->GetVkImageView();
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }

    VkRenderingAttachmentInfo depthAttachment{};
    VkRenderingAttachmentInfo* depthPtr = nullptr;
    if (depthStencil)
    {
        auto* vkDepth = static_cast<VulkanTexture*>(depthStencil);
        if (vkDepth->GetVkImageView() == VK_NULL_HANDLE)
            return EResult::InvalidArgument;
        width = (width == 0u) ? vkDepth->GetWidth() : (std::min)(width, vkDepth->GetWidth());
        height = (height == 0u) ? vkDepth->GetHeight() : (std::min)(height, vkDepth->GetHeight());

        depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAttachment.imageView = vkDepth->GetVkImageView();
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depthPtr = &depthAttachment;
    }

    if (width == 0u || height == 0u)
        return EResult::InvalidArgument;

    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea.offset = { 0, 0 };
    renderingInfo.renderArea.extent = { width, height };
    renderingInfo.layerCount = 1u;
    renderingInfo.colorAttachmentCount = validColorCount;
    renderingInfo.pColorAttachments = (validColorCount > 0u) ? colorAttachments : nullptr;
    renderingInfo.pDepthAttachment = depthPtr;

    vkCmdBeginRendering(m_CommandBuffer, &renderingInfo);
    m_LocalDynamicRenderingActive = true;
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::SetViewport(int32 x, int32 y, uint32 width, uint32 height)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct || width == 0u || height == 0u)
        return EResult::InvalidArgument;

    // Vulkan 1.1+ 음수 viewport height로 D3D12와 동일한 상하좌표(+Y down)를 맞춘다.
    VkViewport vp{};
    vp.x = static_cast<float>(x);
    vp.y = static_cast<float>(y) + static_cast<float>(height);
    vp.width = static_cast<float>(width);
    vp.height = -static_cast<float>(height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(m_CommandBuffer, 0u, 1u, &vp);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct || left >= right || top >= bottom)
        return EResult::InvalidArgument;

    VkRect2D scissor{};
    scissor.offset = { static_cast<int32>(left), static_cast<int32>(top) };
    scissor.extent = { right - left, bottom - top };
    vkCmdSetScissor(m_CommandBuffer, 0u, 1u, &scissor);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount,
    uint32 startIndexLocation, int32 baseVertexLocation, uint32 startInstanceLocation)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (m_QueueType != ERHIQueueType::Direct)
        return EResult::InvalidArgument;

    vkCmdDrawIndexed(m_CommandBuffer, indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (m_QueueType == ERHIQueueType::Copy || threadGroupCountX == 0u || threadGroupCountY == 0u || threadGroupCountZ == 0u)
        return EResult::InvalidArgument;

    EndLocalDynamicRenderingIfActive();
    if (!m_OwnsResources && m_RHI)
        m_RHI->SuspendDynamicRenderingForComputeOrRT();

    vkCmdDispatch(m_CommandBuffer, threadGroupCountX, threadGroupCountY, threadGroupCountZ);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::CopyBuffer(RHIBuffer* src, uint64 srcOffset, RHIBuffer* dst, uint64 dstOffset, uint64 size)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (!src || !dst || size == 0ull)
        return EResult::InvalidArgument;
    if (srcOffset > src->GetSize() || size > src->GetSize() - srcOffset ||
        dstOffset > dst->GetSize() || size > dst->GetSize() - dstOffset)
        return EResult::InvalidArgument;

    auto* vkSrc = static_cast<VulkanBuffer*>(src);
    auto* vkDst = static_cast<VulkanBuffer*>(dst);
    if (vkSrc->GetVkBuffer() == VK_NULL_HANDLE || vkDst->GetVkBuffer() == VK_NULL_HANDLE)
        return EResult::InvalidArgument;

    EndLocalDynamicRenderingIfActive();
    if (!m_OwnsResources && m_RHI)
        m_RHI->SuspendDynamicRenderingForComputeOrRT();

    VkBufferCopy region{};
    region.srcOffset = srcOffset;
    region.dstOffset = dstOffset;
    region.size = size;
    vkCmdCopyBuffer(m_CommandBuffer, vkSrc->GetVkBuffer(), vkDst->GetVkBuffer(), 1u, &region);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::CopyTexture(RHITexture* src, RHITexture* dst)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE)
        return EResult::Fail;
    if (!src || !dst)
        return EResult::InvalidArgument;

    auto* vkSrc = static_cast<VulkanTexture*>(src);
    auto* vkDst = static_cast<VulkanTexture*>(dst);
    if (vkSrc->GetVkImage() == VK_NULL_HANDLE || vkDst->GetVkImage() == VK_NULL_HANDLE)
        return EResult::InvalidArgument;

    EndLocalDynamicRenderingIfActive();
    if (!m_OwnsResources && m_RHI)
        m_RHI->SuspendDynamicRenderingForComputeOrRT();

    VkImageCopy region{};
    region.srcSubresource.aspectMask = GetVkImageAspectFlags(vkSrc->GetVkFormat());
    region.srcSubresource.mipLevel = 0u;
    region.srcSubresource.baseArrayLayer = 0u;
    region.srcSubresource.layerCount = 1u;
    region.dstSubresource.aspectMask = GetVkImageAspectFlags(vkDst->GetVkFormat());
    region.dstSubresource.mipLevel = 0u;
    region.dstSubresource.baseArrayLayer = 0u;
    region.dstSubresource.layerCount = 1u;
    region.extent.width = (std::min)(vkSrc->GetWidth(), vkDst->GetWidth());
    region.extent.height = (std::min)(vkSrc->GetHeight(), vkDst->GetHeight());
    region.extent.depth = (std::max)(1u, (std::min)(vkSrc->GetDepth(), vkDst->GetDepth()));

    vkCmdCopyImage(m_CommandBuffer,
        vkSrc->GetVkImage(), vkSrc->GetCurrentLayout(),
        vkDst->GetVkImage(), vkDst->GetCurrentLayout(),
        1u, &region);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::BeginTimestampQuery(uint32 queryIndex)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE || !m_RHI)
        return EResult::Fail;
    VkQueryPool pool = m_RHI->GetCurrentTimestampQueryPool();
    if (pool == VK_NULL_HANDLE || queryIndex >= m_RHI->GetMaxTimestampQueries())
        return EResult::InvalidArgument;

    vkCmdWriteTimestamp2(m_CommandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, pool, queryIndex);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::EndTimestampQuery(uint32 queryIndex)
{
    if (IsFailure(ValidateRecordingState()) || m_CommandBuffer == VK_NULL_HANDLE || !m_RHI)
        return EResult::Fail;
    VkQueryPool pool = m_RHI->GetCurrentTimestampQueryPool();
    if (pool == VK_NULL_HANDLE || queryIndex >= m_RHI->GetMaxTimestampQueries())
        return EResult::InvalidArgument;

    vkCmdWriteTimestamp2(m_CommandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, pool, queryIndex);
    ++m_RecordedCommandCount;
    return EResult::Success;
}

EResult VulkanCommandList::ResolveTimestampQueries(uint32 firstQuery, uint32 queryCount)
{
    if (IsFailure(ValidateRecordingState()) || !m_RHI)
        return EResult::Fail;
    if (m_RHI->GetCurrentTimestampQueryPool() == VK_NULL_HANDLE || queryCount == 0u ||
        firstQuery + queryCount > m_RHI->GetMaxTimestampQueries())
        return EResult::InvalidArgument;
    // Vulkan 타임스탬프는 프레임 완료 후 CPU에서 vkGetQueryPoolResults로 직접 회수한다.
    return EResult::Success;
}
#pragma endregion

#pragma region VulkanQueue
VulkanQueue* VulkanQueue::Create(VkDevice device, VkQueue queue, uint32 queueFamilyIndex, ERHIQueueType queueType, f32 timestampPeriodNs)
{
    auto* instance = new VulkanQueue(queueType);
    if (IsFailure(instance->Initialize(device, queue, queueFamilyIndex, timestampPeriodNs)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

EResult VulkanQueue::Initialize(VkDevice device, VkQueue queue, uint32 queueFamilyIndex, f32 timestampPeriodNs)
{
    if (device == VK_NULL_HANDLE || queue == VK_NULL_HANDLE || queueFamilyIndex == UINT32_MAX)
        return EResult::InvalidArgument;
    m_Device = device;
    m_Queue = queue;
    m_QueueFamilyIndex = queueFamilyIndex;
    m_TimestampPeriodNs = timestampPeriodNs;
    return EResult::Success;
}

void VulkanQueue::Free()
{
    m_PendingWaits.clear();
    m_Queue = VK_NULL_HANDLE;
    m_Device = VK_NULL_HANDLE;
}

EResult VulkanQueue::Submit(RHICommandList* const* commandLists, uint32 count)
{
    if (m_Queue == VK_NULL_HANDLE)
        return EResult::Fail;
    if (count == 0u && m_PendingWaits.empty())
        return EResult::Success;
    if (count > 0u && !commandLists)
        return EResult::InvalidArgument;

    std::vector<VkCommandBufferSubmitInfo> cmdInfos;
    cmdInfos.reserve(count);
    for (uint32 i = 0u; i < count; ++i)
    {
        if (!commandLists[i] || commandLists[i]->GetState() != ERHICommandListState::Closed)
            return EResult::InvalidArgument;
        auto* vkCmd = static_cast<VulkanCommandList*>(commandLists[i]);
        if (vkCmd->GetVkCommandBuffer() == VK_NULL_HANDLE)
            return EResult::InvalidArgument;

        VkCommandBufferSubmitInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        info.commandBuffer = vkCmd->GetVkCommandBuffer();
        cmdInfos.push_back(info);
    }

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = static_cast<uint32>(m_PendingWaits.size());
    submitInfo.pWaitSemaphoreInfos = m_PendingWaits.empty() ? nullptr : m_PendingWaits.data();
    submitInfo.commandBufferInfoCount = static_cast<uint32>(cmdInfos.size());
    submitInfo.pCommandBufferInfos = cmdInfos.empty() ? nullptr : cmdInfos.data();

    const VkResult res = vkQueueSubmit2(m_Queue, 1u, &submitInfo, VK_NULL_HANDLE);
    m_PendingWaits.clear();
    if (res != VK_SUCCESS)
        return EResult::Fail;

    for (uint32 i = 0u; i < count; ++i)
        commandLists[i]->NotifySubmitted();
    return EResult::Success;
}

EResult VulkanQueue::Signal(RHIFence* fence, uint64 value)
{
    if (m_Queue == VK_NULL_HANDLE || !fence)
        return EResult::InvalidArgument;
    auto* vkFence = static_cast<VulkanFence*>(fence);
    if (vkFence->GetVkSemaphore() == VK_NULL_HANDLE)
        return EResult::InvalidArgument;

    VkSemaphoreSubmitInfo signalInfo{};
    signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalInfo.semaphore = vkFence->GetVkSemaphore();
    signalInfo.value = value;
    signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = static_cast<uint32>(m_PendingWaits.size());
    submitInfo.pWaitSemaphoreInfos = m_PendingWaits.empty() ? nullptr : m_PendingWaits.data();
    submitInfo.signalSemaphoreInfoCount = 1u;
    submitInfo.pSignalSemaphoreInfos = &signalInfo;

    const VkResult res = vkQueueSubmit2(m_Queue, 1u, &submitInfo, VK_NULL_HANDLE);
    m_PendingWaits.clear();
    if (res != VK_SUCCESS)
        return EResult::Fail;

    fence->NotifyQueuedSignalValue(value);
    return EResult::Success;
}

EResult VulkanQueue::Wait(RHIFence* fence, uint64 value)
{
    if (m_Queue == VK_NULL_HANDLE || !fence)
        return EResult::InvalidArgument;
    auto* vkFence = static_cast<VulkanFence*>(fence);
    if (vkFence->GetVkSemaphore() == VK_NULL_HANDLE)
        return EResult::InvalidArgument;

    VkSemaphoreSubmitInfo waitInfo{};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitInfo.semaphore = vkFence->GetVkSemaphore();
    waitInfo.value = value;
    waitInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    m_PendingWaits.push_back(waitInfo);
    return EResult::Success;
}

EResult VulkanQueue::WaitIdle()
{
    if (m_Queue == VK_NULL_HANDLE)
        return EResult::Fail;
    m_PendingWaits.clear();
    return (vkQueueWaitIdle(m_Queue) == VK_SUCCESS) ? EResult::Success : EResult::Fail;
}

uint64 VulkanQueue::GetTimestampFrequency() const
{
    if (m_TimestampPeriodNs <= 0.0f)
        return 0ull;
    return static_cast<uint64>(1e9 / static_cast<f64>(m_TimestampPeriodNs));
}
#pragma endregion

#pragma region VulkanDevice
VulkanDevice* VulkanDevice::Create(VulkanRHI* rhi)
{
    if (!rhi)
        return nullptr;
    return new VulkanDevice(rhi);
}

RHIQueue* VulkanDevice::GetQueue(ERHIQueueType type) const
{
    return m_RHI ? m_RHI->GetQueue(type) : nullptr;
}

RHICommandList* VulkanDevice::CreateCommandList(ERHIQueueType type)
{
    return m_RHI ? m_RHI->CreateCommandList(type) : nullptr;
}

RHIFence* VulkanDevice::CreateFence(uint64 initialValue)
{
    return m_RHI ? m_RHI->CreateFence(initialValue) : nullptr;
}

bool VulkanDevice::SupportsAsyncCompute() const
{
    return m_RHI && m_RHI->SupportsAsyncCompute();
}

bool VulkanDevice::SupportsCopyQueue() const
{
    return m_RHI && m_RHI->GetCapabilities().SupportsCopyQueue;
}

bool VulkanDevice::SupportsEnhancedBarriers() const
{
    return m_RHI && m_RHI->SupportsEnhancedBarriers();
}

bool VulkanDevice::SupportsTimestampQueries() const
{
    return m_RHI && m_RHI->GetCapabilities().SupportsTimestampQueries;
}

EResult VulkanDevice::GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const
{
    return m_RHI ? m_RHI->GetGpuMemoryStats(outStats) : EResult::Fail;
}

void VulkanDevice::WaitIdle()
{
    if (m_RHI)
        m_RHI->WaitForGPU();
}

#pragma region VulkanTransientHeap
EResult VulkanTransientHeap::Initialize(VkDevice device, uint32 memoryTypeIndex)
{
    if (device == VK_NULL_HANDLE || m_SizeBytes == 0ull)
        return EResult::InvalidArgument;

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = m_SizeBytes;
    allocInfo.memoryTypeIndex = memoryTypeIndex;

    if (vkAllocateMemory(device, &allocInfo, nullptr, &m_Memory) != VK_SUCCESS)
        return EResult::OutOfMemory;

    m_MemoryTypeIndex = memoryTypeIndex;
    return EResult::Success;
}

VulkanTransientHeap* VulkanTransientHeap::Create(VulkanRHI* rhi, VkDevice device, const RHITransientHeapDesc& desc, uint32 memoryTypeIndex)
{
    auto* instance = new VulkanTransientHeap(rhi, desc.sizeBytes, desc.alignment, desc.heapType);
    if (IsFailure(instance->Initialize(device, memoryTypeIndex)))
    {
        Safe_Release(instance);
        return nullptr;
    }
    return instance;
}

void VulkanTransientHeap::Free()
{
    if (m_RHI && m_Memory != VK_NULL_HANDLE)
        m_RHI->DeferDestroyBuffer(VK_NULL_HANDLE, m_Memory);
    m_Memory = VK_NULL_HANDLE;
    m_RHI = nullptr;
}
#pragma endregion

void* VulkanDevice::GetNativeHandle() const
{
    return m_RHI ? m_RHI->GetNativeRHI() : nullptr;
}
#pragma endregion

END

#endif
