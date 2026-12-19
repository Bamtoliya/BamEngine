#if !defined(__EMSCRIPTEN__)

#include "VulkanTexture.h"
#include "VulkanRHI.h"
#include "Logger.h"

BEGIN(Engine)

namespace
{
	VkImageUsageFlags ToVkImageUsageFlags(ETextureUsage usage, bool isDepth)
	{
		VkImageUsageFlags flags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		if (HasFlag(usage, ETextureUsage::Sampler))
			flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
		if (HasFlag(usage, ETextureUsage::RenderTarget) && !isDepth)
			flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		if (HasFlag(usage, ETextureUsage::DepthStencilTarget) || isDepth)
			flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		if (HasFlag(usage, ETextureUsage::ComputeReadWrite))
			flags |= VK_IMAGE_USAGE_STORAGE_BIT;
		return flags;
	}

	void DescribeVkLayoutTransition(
		VkImageLayout layout,
		VkPipelineStageFlags2& outStage,
		VkAccessFlags2& outAccess)
	{
		switch (layout)
		{
		case VK_IMAGE_LAYOUT_UNDEFINED:
			// 스왑체인 획득 세마포어 대기(COLOR_ATTACHMENT_OUTPUT) 이후 안전하게 체인되도록 스테이지를 맞춘다.
			outStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			outAccess = 0;
			break;
		case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			outAccess = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
			outAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			outAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
				VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			outAccess = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			outAccess = VK_ACCESS_2_TRANSFER_READ_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			outAccess = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
			outStage = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
			outAccess = 0;
			break;
		case VK_IMAGE_LAYOUT_GENERAL:
		default:
			outStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
			outAccess = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
			break;
		}
	}
}

EResult VulkanTexture::Initialize(const DESC& desc)
{
	if (!m_RHI)
		return EResult::InvalidArgument;

	ApplyCommonTextureDesc(desc);
	m_ClearColor = desc.clearColor;
	m_ClearDepth = desc.clearDepth;
	m_ClearStencil = desc.clearStencil;

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return EResult::Fail;

	if (!m_IsOwned)
	{
		m_Image = desc.nativeImage;
		m_ImageView = desc.nativeImageView;
		m_VkFormat = (desc.nativeFormat != VK_FORMAT_UNDEFINED) ? desc.nativeFormat : ToVkFormat(m_Format);
		m_CurrentLayout = desc.initialLayout;
		return (m_Image != VK_NULL_HANDLE && m_ImageView != VK_NULL_HANDLE) ? EResult::Success : EResult::InvalidArgument;
	}

	if (m_Width == 0 || m_Height == 0 || m_Format == ETextureFormat::UNKNOWN)
		return EResult::InvalidArgument;

	m_VkFormat = ToVkFormat(m_Format);
	if (m_VkFormat == VK_FORMAT_UNDEFINED)
	{
		ENGINE_LOG_ERROR("VulkanTexture: unsupported ETextureFormat ({}).", static_cast<uint32>(m_Format));
		return EResult::InvalidArgument;
	}

	const bool isDepth = IsDepthVkFormat(m_VkFormat);
	const uint32 mipLevels = (m_MipLevels > 0) ? m_MipLevels : 1u;
	const uint32 arrayLayers = (m_Dimension == ETextureDimension::Texture3D) ? 1u : ((m_ArraySize > 0) ? m_ArraySize : 1u);
	const uint32 depth = (m_Dimension == ETextureDimension::Texture3D && m_Depth > 0) ? m_Depth : 1u;

	VkImageCreateInfo imageInfo{};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = ToVkImageType(m_Dimension);
	imageInfo.format = m_VkFormat;
	imageInfo.extent = { m_Width, m_Height, depth };
	imageInfo.mipLevels = mipLevels;
	imageInfo.arrayLayers = arrayLayers;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.usage = ToVkImageUsageFlags(m_Usage, isDepth);
	imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (m_Dimension == ETextureDimension::TextureCube || m_Dimension == ETextureDimension::TextureCubeArray)
		imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
	if (desc.aliasedMemory != VK_NULL_HANDLE)
		imageInfo.flags |= VK_IMAGE_CREATE_ALIAS_BIT;

	if (vkCreateImage(device, &imageInfo, nullptr, &m_Image) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanTexture: vkCreateImage failed ({}x{}).", m_Width, m_Height);
		return EResult::Fail;
	}

	if (desc.aliasedMemory != VK_NULL_HANDLE)
	{
		m_OwnsMemory = false;
		m_Memory = desc.aliasedMemory;
		if (vkBindImageMemory(device, m_Image, desc.aliasedMemory, desc.aliasedMemoryOffset) != VK_SUCCESS)
			return EResult::Fail;
		if (desc.aliasedHeapOwner != nullptr)
		{
			m_AliasedHeapOwner = desc.aliasedHeapOwner;
			Safe_AddRef(m_AliasedHeapOwner);
		}
	}
	else
	{
		m_OwnsMemory = true;
		VkMemoryRequirements memReqs{};
		vkGetImageMemoryRequirements(device, m_Image, &memReqs);

		uint32 memoryTypeIndex = 0;
		if (!vkRHI->FindMemoryType(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memoryTypeIndex))
		{
			ENGINE_LOG_ERROR("VulkanTexture: failed to find device-local memory type.");
			return EResult::OutOfMemory;
		}

		VkMemoryAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		allocInfo.allocationSize = memReqs.size;
		allocInfo.memoryTypeIndex = memoryTypeIndex;

		if (vkAllocateMemory(device, &allocInfo, nullptr, &m_Memory) != VK_SUCCESS)
		{
			ENGINE_LOG_ERROR("VulkanTexture: vkAllocateMemory failed.");
			return EResult::OutOfMemory;
		}

		if (vkBindImageMemory(device, m_Image, m_Memory, 0) != VK_SUCCESS)
			return EResult::Fail;
	}

	VkImageViewCreateInfo viewInfo{};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = m_Image;
	viewInfo.viewType = ToVkImageViewType(m_Dimension);
	viewInfo.format = m_VkFormat;
	viewInfo.subresourceRange.aspectMask = isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	viewInfo.subresourceRange.baseMipLevel = 0;
	viewInfo.subresourceRange.levelCount = mipLevels;
	viewInfo.subresourceRange.baseArrayLayer = 0;
	viewInfo.subresourceRange.layerCount = arrayLayers;

	if (vkCreateImageView(device, &viewInfo, nullptr, &m_ImageView) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanTexture: vkCreateImageView failed.");
		return EResult::Fail;
	}

	m_CurrentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (m_Dimension == ETextureDimension::Texture2D && HasFlag(m_Usage, ETextureUsage::Sampler) && vkRHI->IsBindlessSupported())
		m_BindlessIndex = vkRHI->RegisterBindlessTexture(this);
	return EResult::Success;
}

VulkanTexture* VulkanTexture::Create(VulkanRHI* rhi, const DESC& desc, bool isOwned)
{
	auto* instance = new VulkanTexture(rhi);
	instance->m_IsOwned = isOwned;
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void VulkanTexture::Free()
{
	if (m_RHI)
	{
		auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
		vkRHI->InvalidateTextureBinding(this);
		if (m_BindlessIndex != RHI::INVALID_BINDLESS_INDEX)
		{
			vkRHI->ReleaseBindlessTexture(m_BindlessIndex);
			m_BindlessIndex = RHI::INVALID_BINDLESS_INDEX;
		}
		for (uint32 uavIndex : m_BindlessUAVIndices)
		{
			if (uavIndex != RHI::INVALID_BINDLESS_INDEX)
				vkRHI->ReleaseBindlessStorageImage(uavIndex);
		}
		m_BindlessUAVIndices.clear();

		std::vector<VkImageView> viewsToDestroy;
		viewsToDestroy.reserve(m_MipImageViews.size() + m_SliceImageViews.size() + 1u);
		for (VkImageView mipView : m_MipImageViews)
		{
			if (mipView != VK_NULL_HANDLE)
				viewsToDestroy.push_back(mipView);
		}
		m_MipImageViews.clear();
		for (VkImageView sliceView : m_SliceImageViews)
		{
			if (sliceView != VK_NULL_HANDLE)
				viewsToDestroy.push_back(sliceView);
		}
		m_SliceImageViews.clear();
		if (m_ImageView != VK_NULL_HANDLE)
		{
			viewsToDestroy.push_back(m_ImageView);
			m_ImageView = VK_NULL_HANDLE;
		}

		VkImage imageToDestroy = m_IsOwned ? m_Image : VK_NULL_HANDLE;
		VkDeviceMemory memToDestroy = (m_IsOwned && m_OwnsMemory) ? m_Memory : VK_NULL_HANDLE;
		m_Image = VK_NULL_HANDLE;
		m_Memory = VK_NULL_HANDLE;

		if (imageToDestroy != VK_NULL_HANDLE || memToDestroy != VK_NULL_HANDLE || !viewsToDestroy.empty())
			vkRHI->DeferDestroyImage(imageToDestroy, memToDestroy, std::move(viewsToDestroy));
	}
	Safe_Release(m_AliasedHeapOwner);
	RHIResource::Free();
}

VkImageView VulkanTexture::GetMipImageView(uint32 mipLevel)
{
	if (mipLevel == 0u && m_MipLevels <= 1u && m_Dimension != ETextureDimension::TextureCube)
		return m_ImageView;
	if (!m_RHI || m_Image == VK_NULL_HANDLE || mipLevel >= m_MipLevels)
		return VK_NULL_HANDLE;

	if (m_MipImageViews.size() < m_MipLevels)
		m_MipImageViews.resize(m_MipLevels, VK_NULL_HANDLE);
	if (m_MipImageViews[mipLevel] != VK_NULL_HANDLE)
		return m_MipImageViews[mipLevel];

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return VK_NULL_HANDLE;

	const uint32 arrayLayers = (m_Dimension == ETextureDimension::Texture3D) ? 1u : ((m_ArraySize > 0u) ? m_ArraySize : 1u);
	VkImageViewCreateInfo viewInfo{};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = m_Image;
	viewInfo.viewType = (m_Dimension == ETextureDimension::TextureCube)
		? VK_IMAGE_VIEW_TYPE_2D_ARRAY : ToVkImageViewType(m_Dimension);
	viewInfo.format = m_VkFormat;
	viewInfo.subresourceRange.aspectMask = IsDepthVkFormat(m_VkFormat) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	viewInfo.subresourceRange.baseMipLevel = mipLevel;
	viewInfo.subresourceRange.levelCount = 1u;
	viewInfo.subresourceRange.baseArrayLayer = 0u;
	viewInfo.subresourceRange.layerCount = arrayLayers;

	VkImageView view = VK_NULL_HANDLE;
	if (vkCreateImageView(device, &viewInfo, nullptr, &view) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	m_MipImageViews[mipLevel] = view;
	return view;
}

VkImageView VulkanTexture::GetSliceImageView(uint32 sliceIndex)
{
	if (sliceIndex == 0u && m_ArraySize <= 1u && m_MipLevels <= 1u && m_Dimension == ETextureDimension::Texture2D)
		return m_ImageView;
	const uint32 arrayLayers = (m_Dimension == ETextureDimension::Texture3D) ? 1u : ((m_ArraySize > 0u) ? m_ArraySize : 1u);
	if (!m_RHI || m_Image == VK_NULL_HANDLE || sliceIndex >= arrayLayers)
		return VK_NULL_HANDLE;

	if (m_SliceImageViews.size() < arrayLayers)
		m_SliceImageViews.resize(arrayLayers, VK_NULL_HANDLE);
	if (m_SliceImageViews[sliceIndex] != VK_NULL_HANDLE)
		return m_SliceImageViews[sliceIndex];

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return VK_NULL_HANDLE;

	VkImageViewCreateInfo viewInfo{};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = m_Image;
	viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	viewInfo.format = m_VkFormat;
	viewInfo.subresourceRange.aspectMask = IsDepthVkFormat(m_VkFormat) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	viewInfo.subresourceRange.baseMipLevel = 0u;
	viewInfo.subresourceRange.levelCount = 1u;
	viewInfo.subresourceRange.baseArrayLayer = sliceIndex;
	viewInfo.subresourceRange.layerCount = 1u;

	VkImageView view = VK_NULL_HANDLE;
	if (vkCreateImageView(device, &viewInfo, nullptr, &view) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	m_SliceImageViews[sliceIndex] = view;
	return view;
}

void VulkanTexture::TransitionLayout(VkCommandBuffer cmd, VkImageLayout newLayout)
{
	if (!cmd || m_Image == VK_NULL_HANDLE || m_CurrentLayout == newLayout)
		return;

	VkPipelineStageFlags2 srcStage = 0;
	VkAccessFlags2 srcAccess = 0;
	VkPipelineStageFlags2 dstStage = 0;
	VkAccessFlags2 dstAccess = 0;
	DescribeVkLayoutTransition(m_CurrentLayout, srcStage, srcAccess);
	DescribeVkLayoutTransition(newLayout, dstStage, dstAccess);

	VkImageMemoryBarrier2 barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	barrier.srcStageMask = srcStage;
	barrier.srcAccessMask = srcAccess;
	barrier.dstStageMask = dstStage;
	barrier.dstAccessMask = dstAccess;
	barrier.oldLayout = m_CurrentLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = m_Image;
	barrier.subresourceRange.aspectMask = GetVkImageAspectFlags(m_VkFormat);
	barrier.subresourceRange.baseMipLevel = 0;
	barrier.subresourceRange.levelCount = (m_MipLevels > 0) ? m_MipLevels : 1u;
	barrier.subresourceRange.baseArrayLayer = 0;
	barrier.subresourceRange.layerCount = (m_Dimension == ETextureDimension::Texture3D) ? 1u : ((m_ArraySize > 0) ? m_ArraySize : 1u);

	VkDependencyInfo depInfo{};
	depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	depInfo.imageMemoryBarrierCount = 1;
	depInfo.pImageMemoryBarriers = &barrier;

	vkCmdPipelineBarrier2(cmd, &depInfo);
	m_CurrentLayout = newLayout;
}

END

#endif
