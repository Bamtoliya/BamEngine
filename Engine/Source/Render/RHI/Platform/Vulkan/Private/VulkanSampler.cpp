#if !defined(__EMSCRIPTEN__)

#include "VulkanSampler.h"
#include "VulkanRHI.h"
#include "Logger.h"
#include <algorithm>

BEGIN(Engine)

EResult VulkanSampler::Initialize(const DESC& desc)
{
	if (!m_RHI)
		return EResult::InvalidArgument;

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return EResult::Fail;

	const bool useAnisotropy = vkRHI->IsSamplerAnisotropySupported() &&
		(desc.MinFilter == ESamplerFilter::Anisotropic ||
		desc.MagFilter == ESamplerFilter::Anisotropic ||
		desc.MipFilter == ESamplerFilter::Anisotropic) && desc.MaxAnisotropy > 1;
	const f32 clampedAnisotropy = useAnisotropy
		? (std::min)(static_cast<f32>(desc.MaxAnisotropy), vkRHI->GetMaxSamplerAnisotropy())
		: 1.0f;

	VkSamplerCreateInfo samplerInfo{};
	samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	samplerInfo.magFilter = ToVkFilter(desc.MagFilter);
	samplerInfo.minFilter = ToVkFilter(desc.MinFilter);
	samplerInfo.mipmapMode = ToVkMipmapMode(desc.MipFilter);
	samplerInfo.addressModeU = ToVkAddressMode(desc.AddressU);
	samplerInfo.addressModeV = ToVkAddressMode(desc.AddressV);
	samplerInfo.addressModeW = ToVkAddressMode(desc.AddressW);
	samplerInfo.mipLodBias = desc.MipLODBias;
	samplerInfo.anisotropyEnable = useAnisotropy ? VK_TRUE : VK_FALSE;
	samplerInfo.maxAnisotropy = clampedAnisotropy;
	samplerInfo.compareEnable = VK_FALSE;
	samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
	samplerInfo.minLod = 0.0f;
	samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
	samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
	samplerInfo.unnormalizedCoordinates = VK_FALSE;

	if (vkCreateSampler(device, &samplerInfo, nullptr, &m_Sampler) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanSampler: vkCreateSampler failed.");
		return EResult::Fail;
	}
	return EResult::Success;
}

VulkanSampler* VulkanSampler::Create(RHI* rhi, const DESC& desc)
{
	auto* instance = new VulkanSampler(rhi, desc);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void VulkanSampler::Free()
{
	if (m_Sampler != VK_NULL_HANDLE && m_RHI)
	{
		auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
		vkRHI->InvalidateSamplerBinding(this);
		if (m_BindlessIndex != RHI::INVALID_BINDLESS_INDEX)
		{
			vkRHI->ReleaseBindlessSampler(m_BindlessIndex);
			m_BindlessIndex = RHI::INVALID_BINDLESS_INDEX;
		}
		vkRHI->DeferDestroySampler(m_Sampler);
		m_Sampler = VK_NULL_HANDLE;
	}
	RHIResource::Free();
}

END

#endif
