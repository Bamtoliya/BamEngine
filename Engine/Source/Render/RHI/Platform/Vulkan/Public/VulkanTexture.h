#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHITexture.h"
#include "VulkanTypes.h"

BEGIN(Engine)

class VulkanRHI;

struct VulkanTextureDesc : public RHITextureDesc
{
	VkImage nativeImage = VK_NULL_HANDLE;
	VkImageView nativeImageView = VK_NULL_HANDLE;
	VkFormat nativeFormat = VK_FORMAT_UNDEFINED;
	VkImageLayout initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
};

class VulkanTexture final : public RHITexture
{
public:
	using DESC = VulkanTextureDesc;

private:
	VulkanTexture(RHI* rhi) : RHITexture(rhi) {}
	virtual ~VulkanTexture() = default;
	EResult Initialize(const DESC& desc);

public:
	static VulkanTexture* Create(VulkanRHI* rhi, const DESC& desc, bool isOwned = true);
	virtual void Free() override;

public:
	VkImage GetVkImage() const { return m_Image; }
	VkImageView GetVkImageView() const { return m_ImageView; }
	VkImageView GetMipImageView(uint32 mipLevel);
	VkImageView GetSliceImageView(uint32 sliceIndex);
	VkFormat GetVkFormat() const { return m_VkFormat; }
	VkImageLayout GetCurrentLayout() const { return m_CurrentLayout; }
	void SetCurrentLayout(VkImageLayout layout) { m_CurrentLayout = layout; }
	bool IsOwned() const { return m_IsOwned; }
	uint32 GetBindlessIndex() const { return m_BindlessIndex; }
	void SetBindlessIndex(uint32 index) { m_BindlessIndex = index; }

	void TransitionLayout(VkCommandBuffer cmd, VkImageLayout newLayout);

public:
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Image); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Image = FromNativeVkHandle<VkImage>(nativeHandle); }

private:
	VkImage m_Image = VK_NULL_HANDLE;
	VkDeviceMemory m_Memory = VK_NULL_HANDLE;
	VkImageView m_ImageView = VK_NULL_HANDLE;
	std::vector<VkImageView> m_MipImageViews;
	std::vector<VkImageView> m_SliceImageViews;
	VkFormat m_VkFormat = VK_FORMAT_UNDEFINED;
	VkImageLayout m_CurrentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	bool m_IsOwned = true;
	uint32 m_BindlessIndex = 0xFFFFFFFFu;
};

END

#endif
