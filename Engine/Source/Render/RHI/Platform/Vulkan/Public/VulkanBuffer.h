#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHIBuffer.h"
#include "VulkanTypes.h"

BEGIN(Engine)

class VulkanRHI;
class RHITransientHeap;

class VulkanBuffer final : public RHIBuffer
{
private:
	VulkanBuffer(RHI* rhi, const DESC& desc) : RHIBuffer(rhi, desc) {}
	virtual ~VulkanBuffer() = default;
	EResult Initialize(const DESC& desc);
	EResult InitializeAliased(const DESC& desc, VkDeviceMemory memory, uint64 memoryOffset, RHITransientHeap* heapOwner);

public:
	static VulkanBuffer* Create(RHI* rhi, const DESC& desc);
	static VulkanBuffer* CreateAliased(RHI* rhi, const DESC& desc, VkDeviceMemory memory, uint64 memoryOffset, RHITransientHeap* heapOwner);
	virtual void Free() override;

public:
	VkBuffer GetVkBuffer() const { return m_Buffer; }
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Buffer); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Buffer = FromNativeVkHandle<VkBuffer>(nativeHandle); }

public:
	virtual void SetData(const void* data, uint32 size) override;
	virtual EResult UpdateData(const void* data, uint32 size) override;
	virtual void* GetMappedPointer() const override { return m_MappedData; }
	VkDeviceAddress GetDeviceAddress() const { return m_DeviceAddress; }
	uint32 GetBindlessIndex() const { return m_BindlessIndex; }
	void SetBindlessIndex(uint32 index) { m_BindlessIndex = index; }

private:
	VkBuffer m_Buffer = VK_NULL_HANDLE;
	VkDeviceMemory m_Memory = VK_NULL_HANDLE;
	RHITransientHeap* m_AliasedHeapOwner = nullptr;
	bool m_OwnsMemory = true;
	void* m_MappedData = nullptr;
	VkDeviceAddress m_DeviceAddress = 0;
	uint32 m_BindlessIndex = 0xFFFFFFFFu;
};

END

#endif
