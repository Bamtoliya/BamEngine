#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHITexture.h"
#include "VulkanTypes.h"

BEGIN(Engine)

class VulkanRHI;
class RHITransientHeap;

struct VulkanTextureDesc : public RHITextureDesc
{
	VkImage nativeImage = VK_NULL_HANDLE;
	VkImageView nativeImageView = VK_NULL_HANDLE;
	VkFormat nativeFormat = VK_FORMAT_UNDEFINED;
	VkImageLayout initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VkDeviceMemory aliasedMemory = VK_NULL_HANDLE;
	uint64 aliasedMemoryOffset = 0ull;
	RHITransientHeap* aliasedHeapOwner = nullptr;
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
	uint32 GetBindlessUAVIndex(uint32 mip = 0) const
	{
		return (mip < m_BindlessUAVIndices.size()) ? m_BindlessUAVIndices[mip] : 0xFFFFFFFFu;
	}
	void SetBindlessUAVIndex(uint32 mip, uint32 index)
	{
		if (mip >= m_BindlessUAVIndices.size())
			m_BindlessUAVIndices.resize(static_cast<std::size_t>(mip) + 1u, 0xFFFFFFFFu);
		m_BindlessUAVIndices[mip] = index;
	}

	void TransitionLayout(VkCommandBuffer cmd, VkImageLayout newLayout);

public:
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Image); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Image = FromNativeVkHandle<VkImage>(nativeHandle); }

private:
	VkImage m_Image = VK_NULL_HANDLE;
	VkDeviceMemory m_Memory = VK_NULL_HANDLE;
	RHITransientHeap* m_AliasedHeapOwner = nullptr;
	VkImageView m_ImageView = VK_NULL_HANDLE;
	std::vector<VkImageView> m_MipImageViews;
	std::vector<VkImageView> m_SliceImageViews;
	VkFormat m_VkFormat = VK_FORMAT_UNDEFINED;
	VkImageLayout m_CurrentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	bool m_IsOwned = true;
	bool m_OwnsMemory = true;
	uint32 m_BindlessIndex = 0xFFFFFFFFu;
	std::vector<uint32> m_BindlessUAVIndices;
};

END

#endif
