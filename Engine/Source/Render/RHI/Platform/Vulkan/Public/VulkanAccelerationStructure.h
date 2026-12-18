#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHIAccelerationStructure.h"
#include "VulkanTypes.h"
#include <array>

BEGIN(Engine)

class VulkanRHI;

class VulkanAccelerationStructure final : public RHIAccelerationStructure
{
public:
	VulkanAccelerationStructure(VulkanRHI* rhi, ERHIAccelerationStructureType type) :
		RHIAccelerationStructure(reinterpret_cast<RHI*>(rhi), type) {}
	virtual ~VulkanAccelerationStructure() = default;

	static VulkanAccelerationStructure* CreateBottomLevel(VulkanRHI* rhi, const RHIRaytracingGeometryDesc& desc);
	static EResult UpdateBottomLevel(VulkanRHI* rhi, RHIAccelerationStructure* bottomLevel, const RHIRaytracingGeometryDesc& desc);
	static EResult BuildTopLevel(VulkanRHI* rhi, RHIAccelerationStructure*& topLevel,
		const RHIRaytracingInstanceDesc* instances, uint32 instanceCount);
	static VulkanAccelerationStructure* CreateEmptyTopLevelImmediate(VulkanRHI* rhi);

	VkAccelerationStructureKHR GetVkHandle() const { return m_Handle; }
	VkDeviceAddress GetDeviceAddress() const { return m_DeviceAddress; }
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Handle); }
	virtual void Free() override;

private:
	EResult EnsureInstanceCapacity(VulkanRHI* rhi, uint32 frameIndex, uint32 instanceCount);

private:
	VkAccelerationStructureKHR m_Handle = VK_NULL_HANDLE;
	VkDeviceAddress m_DeviceAddress = 0;

	VkBuffer m_ResultBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_ResultMemory = VK_NULL_HANDLE;

	VkBuffer m_ScratchBuffer = VK_NULL_HANDLE;
	VkDeviceMemory m_ScratchMemory = VK_NULL_HANDLE;
	uint64 m_ScratchSizeInBytes = 0;

	bool m_AllowUpdate = false;
	uint32 m_VertexCount = 0;
	uint32 m_IndexCount = 0;

	std::array<VkBuffer, MAX_SWAPCHAIN_BUFFERS> m_InstanceBuffers{};
	std::array<VkDeviceMemory, MAX_SWAPCHAIN_BUFFERS> m_InstanceMemories{};
	std::array<void*, MAX_SWAPCHAIN_BUFFERS> m_InstanceMapped{};
	std::array<uint32, MAX_SWAPCHAIN_BUFFERS> m_InstanceCapacity{};
};

END

#endif
