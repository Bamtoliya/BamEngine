#if !defined(__EMSCRIPTEN__)

#include "VulkanBuffer.h"
#include "VulkanRHI.h"
#include "Logger.h"
#include <cstring>

BEGIN(Engine)

namespace
{
	VkBufferUsageFlags ToVkBufferUsageFlags(ERHIBufferType type, bool enableDeviceAddress)
	{
		const VkBufferUsageFlags rtBuildFlags = enableDeviceAddress
			? (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR)
			: 0u;
		switch (type)
		{
		case ERHIBufferType::Vertex:
			return VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | rtBuildFlags;
		case ERHIBufferType::Index:
			return VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | rtBuildFlags;
		case ERHIBufferType::Constant:
			return VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		case ERHIBufferType::Structured:
		case ERHIBufferType::Storage:
			return VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | rtBuildFlags;
		case ERHIBufferType::IndirectArgs:
			return VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		case ERHIBufferType::Readback:
			return VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		case ERHIBufferType::Upload:
			// RHI 동적 링 버퍼(CBV/인스턴스 SSBO/동적 VB)와 Bindless 업로드 버퍼가 Upload 타입으로 생성된다.
			return VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
				VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
				VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
				rtBuildFlags;
		default: return VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
		}
	}
}

EResult VulkanBuffer::Initialize(const DESC& desc)
{
	if (!m_RHI || desc.size == 0)
		return EResult::InvalidArgument;

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return EResult::Fail;

	const bool enableDeviceAddress = vkRHI->IsRayQuerySupported();
	VkBufferCreateInfo bufferInfo{};
	bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufferInfo.size = desc.size;
	bufferInfo.usage = ToVkBufferUsageFlags(desc.bufferType, enableDeviceAddress);
	bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	if (vkCreateBuffer(device, &bufferInfo, nullptr, &m_Buffer) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanBuffer: vkCreateBuffer failed (size={}).", desc.size);
		return EResult::Fail;
	}

	VkMemoryRequirements memReqs{};
	vkGetBufferMemoryRequirements(device, m_Buffer, &memReqs);

	// 4a 최소 구현: HOST_VISIBLE | HOST_COHERENT 메모리로 초기 업로드와 매핑을 단순하게 지원한다.
	uint32 memoryTypeIndex = 0;
	if (!vkRHI->FindMemoryType(memReqs.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		memoryTypeIndex))
	{
		ENGINE_LOG_ERROR("VulkanBuffer: failed to find host-visible coherent memory type.");
		return EResult::OutOfMemory;
	}

	VkMemoryAllocateFlagsInfo allocFlagsInfo{};
	allocFlagsInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
	allocFlagsInfo.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

	VkMemoryAllocateInfo allocInfo{};
	allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	if ((bufferInfo.usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0u)
		allocInfo.pNext = &allocFlagsInfo;
	allocInfo.allocationSize = memReqs.size;
	allocInfo.memoryTypeIndex = memoryTypeIndex;

	if (vkAllocateMemory(device, &allocInfo, nullptr, &m_Memory) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanBuffer: vkAllocateMemory failed (bytes={}).", memReqs.size);
		return EResult::OutOfMemory;
	}

	if (vkBindBufferMemory(device, m_Buffer, m_Memory, 0) != VK_SUCCESS)
		return EResult::Fail;

	if ((bufferInfo.usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0u)
	{
		VkBufferDeviceAddressInfo addrInfo{};
		addrInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
		addrInfo.buffer = m_Buffer;
		m_DeviceAddress = vkGetBufferDeviceAddress(device, &addrInfo);
	}

	if (vkMapMemory(device, m_Memory, 0, desc.size, 0, &m_MappedData) != VK_SUCCESS)
		return EResult::Fail;

	if (desc.initialData)
		std::memcpy(m_MappedData, desc.initialData, desc.size);

	return EResult::Success;
}

VulkanBuffer* VulkanBuffer::Create(RHI* rhi, const DESC& desc)
{
	auto* instance = new VulkanBuffer(rhi, desc);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult VulkanBuffer::InitializeAliased(const DESC& desc, VkDeviceMemory memory, uint64 memoryOffset, RHITransientHeap* heapOwner)
{
	if (!m_RHI || desc.size == 0 || memory == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return EResult::Fail;

	m_OwnsMemory = false;
	const bool enableDeviceAddress = vkRHI->IsRayQuerySupported();
	VkBufferCreateInfo bufferInfo{};
	bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufferInfo.size = desc.size;
	bufferInfo.usage = ToVkBufferUsageFlags(desc.bufferType, enableDeviceAddress);
	bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	if (vkCreateBuffer(device, &bufferInfo, nullptr, &m_Buffer) != VK_SUCCESS)
		return EResult::Fail;

	if (vkBindBufferMemory(device, m_Buffer, memory, memoryOffset) != VK_SUCCESS)
		return EResult::Fail;

	m_Memory = memory;
	if (heapOwner)
	{
		m_AliasedHeapOwner = heapOwner;
		Safe_AddRef(m_AliasedHeapOwner);
	}
	return EResult::Success;
}

VulkanBuffer* VulkanBuffer::CreateAliased(RHI* rhi, const DESC& desc, VkDeviceMemory memory, uint64 memoryOffset, RHITransientHeap* heapOwner)
{
	auto* instance = new VulkanBuffer(rhi, desc);
	if (IsFailure(instance->InitializeAliased(desc, memory, memoryOffset, heapOwner)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void VulkanBuffer::Free()
{
	if (m_RHI)
	{
		auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
		vkRHI->InvalidateBufferBinding(this);
		if (m_BindlessIndex != RHI::INVALID_BINDLESS_INDEX)
		{
			vkRHI->ReleaseBindlessBuffer(m_BindlessIndex);
			m_BindlessIndex = RHI::INVALID_BINDLESS_INDEX;
		}
		if (VkDevice device = vkRHI->GetDevice())
		{
			if (m_MappedData && m_OwnsMemory && m_Memory != VK_NULL_HANDLE)
			{
				vkUnmapMemory(device, m_Memory);
				m_MappedData = nullptr;
			}
		}
		VkDeviceMemory memToDestroy = m_OwnsMemory ? m_Memory : VK_NULL_HANDLE;
		if (m_Buffer != VK_NULL_HANDLE || memToDestroy != VK_NULL_HANDLE)
		{
			vkRHI->DeferDestroyBuffer(m_Buffer, memToDestroy);
			m_Buffer = VK_NULL_HANDLE;
			m_Memory = VK_NULL_HANDLE;
		}
	}
	Safe_Release(m_AliasedHeapOwner);
	RHIResource::Free();
}

void VulkanBuffer::SetData(const void* data, uint32 size)
{
	if (!data || size == 0 || !m_MappedData)
		return;
	const uint32 copySize = (size < m_Size) ? size : m_Size;
	std::memcpy(m_MappedData, data, copySize);
}

EResult VulkanBuffer::UpdateData(const void* data, uint32 size)
{
	if (!data || size == 0 || size > m_Size || !m_MappedData)
		return EResult::InvalidArgument;
	std::memcpy(m_MappedData, data, size);
	return EResult::Success;
}

END

#endif
