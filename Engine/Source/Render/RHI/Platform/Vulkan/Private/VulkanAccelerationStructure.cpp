#if !defined(__EMSCRIPTEN__)

#include "VulkanAccelerationStructure.h"
#include "VulkanBuffer.h"
#include "VulkanRHI.h"
#include "Logger.h"
#include <algorithm>
#include <cstring>

BEGIN(Engine)

namespace
{
	uint64 AlignUp(uint64 value, uint64 alignment)
	{
		if (alignment <= 1u)
			return value;
		return (value + alignment - 1u) & ~(alignment - 1u);
	}

	bool CanUseRaytracing(VulkanRHI* rhi)
	{
		return rhi && rhi->GetDevice() && rhi->GetActiveCommandBuffer() && rhi->IsFrameRecording() &&
			rhi->IsRayQuerySupported() && rhi->GetCapabilities().SupportsInlineRaytracing;
	}

	bool CreateDeviceAddressBuffer(
		VulkanRHI* rhi,
		uint64 size,
		VkBufferUsageFlags usage,
		VkMemoryPropertyFlags memProps,
		VkBuffer& outBuffer,
		VkDeviceMemory& outMemory,
		void** outMapped = nullptr)
	{
		VkDevice device = rhi->GetDevice();
		VkBufferCreateInfo bufInfo{};
		bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufInfo.size = (std::max<uint64>)(size, 256u);
		bufInfo.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		if (vkCreateBuffer(device, &bufInfo, nullptr, &outBuffer) != VK_SUCCESS)
			return false;

		VkMemoryRequirements memReqs{};
		vkGetBufferMemoryRequirements(device, outBuffer, &memReqs);

		uint32 memTypeIndex = 0;
		if (!rhi->FindMemoryType(memReqs.memoryTypeBits, memProps, memTypeIndex))
		{
			vkDestroyBuffer(device, outBuffer, nullptr);
			outBuffer = VK_NULL_HANDLE;
			return false;
		}

		VkMemoryAllocateFlagsInfo flagsInfo{};
		flagsInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
		flagsInfo.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

		VkMemoryAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		allocInfo.pNext = &flagsInfo;
		allocInfo.allocationSize = memReqs.size;
		allocInfo.memoryTypeIndex = memTypeIndex;

		if (vkAllocateMemory(device, &allocInfo, nullptr, &outMemory) != VK_SUCCESS ||
			vkBindBufferMemory(device, outBuffer, outMemory, 0) != VK_SUCCESS)
		{
			if (outMemory != VK_NULL_HANDLE)
			{
				vkFreeMemory(device, outMemory, nullptr);
				outMemory = VK_NULL_HANDLE;
			}
			vkDestroyBuffer(device, outBuffer, nullptr);
			outBuffer = VK_NULL_HANDLE;
			return false;
		}

		if (outMapped)
		{
			if (vkMapMemory(device, outMemory, 0, bufInfo.size, 0, outMapped) != VK_SUCCESS)
			{
				vkFreeMemory(device, outMemory, nullptr);
				vkDestroyBuffer(device, outBuffer, nullptr);
				outMemory = VK_NULL_HANDLE;
				outBuffer = VK_NULL_HANDLE;
				*outMapped = nullptr;
				return false;
			}
		}

		return true;
	}

	VkDeviceAddress GetBufferAddress(VkDevice device, VkBuffer buffer)
	{
		VkBufferDeviceAddressInfo info{};
		info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
		info.buffer = buffer;
		return vkGetBufferDeviceAddress(device, &info);
	}

	bool FillTriangleGeometry(
		const RHIRaytracingGeometryDesc& desc,
		VkAccelerationStructureGeometryKHR& outGeometry,
		uint32& outPrimitiveCount)
	{
		auto* position = static_cast<VulkanBuffer*>(desc.positionBuffer);
		auto* index = static_cast<VulkanBuffer*>(desc.indexBuffer);
		if (!position || position->GetVkBuffer() == VK_NULL_HANDLE || desc.vertexCount == 0 || desc.vertexStride < sizeof(float) * 3)
			return false;
		if (static_cast<uint64>(desc.vertexCount - 1) * desc.vertexStride + sizeof(float) * 3 > position->GetSize())
			return false;

		const VkDeviceAddress posAddr = position->GetDeviceAddress();
		if (posAddr == 0)
			return false;

		if (index)
		{
			if (index->GetVkBuffer() == VK_NULL_HANDLE || (desc.indexStride != 2 && desc.indexStride != 4) ||
				desc.indexCount == 0 || (desc.indexCount % 3) != 0 ||
				static_cast<uint64>(desc.indexCount) * desc.indexStride > index->GetSize())
				return false;
			if (index->GetDeviceAddress() == 0)
				return false;
			outPrimitiveCount = desc.indexCount / 3u;
		}
		else
		{
			if ((desc.vertexCount % 3) != 0)
				return false;
			outPrimitiveCount = desc.vertexCount / 3u;
		}

		outGeometry = {};
		outGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		outGeometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
		outGeometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
		outGeometry.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
		outGeometry.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
		outGeometry.geometry.triangles.vertexData.deviceAddress = posAddr;
		outGeometry.geometry.triangles.vertexStride = desc.vertexStride;
		outGeometry.geometry.triangles.maxVertex = desc.vertexCount - 1u;
		if (index)
		{
			outGeometry.geometry.triangles.indexType = (desc.indexStride == 2u) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
			outGeometry.geometry.triangles.indexData.deviceAddress = index->GetDeviceAddress();
		}
		else
		{
			outGeometry.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
		}
		return true;
	}

	void RecordPreBuildBarrier(VkCommandBuffer cmd)
	{
		VkMemoryBarrier2 barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
			VK_PIPELINE_STAGE_2_TRANSFER_BIT |
			VK_PIPELINE_STAGE_2_HOST_BIT |
			VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT |
			VK_ACCESS_2_TRANSFER_WRITE_BIT |
			VK_ACCESS_2_HOST_WRITE_BIT |
			VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
			VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
			VK_ACCESS_2_SHADER_READ_BIT;

		VkDependencyInfo dep{};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(cmd, &dep);
	}

	void RecordPostTlasBuildBarrier(VkCommandBuffer cmd)
	{
		VkMemoryBarrier2 barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;

		VkDependencyInfo dep{};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(cmd, &dep);
	}
}

VulkanAccelerationStructure* VulkanAccelerationStructure::CreateBottomLevel(VulkanRHI* rhi, const RHIRaytracingGeometryDesc& desc)
{
	if (!CanUseRaytracing(rhi))
		return nullptr;

	VkAccelerationStructureGeometryKHR geometry{};
	uint32 primitiveCount = 0;
	if (!FillTriangleGeometry(desc, geometry, primitiveCount))
		return nullptr;

	const auto& rtFn = rhi->GetRaytracingFunctions();
	VkDevice device = rhi->GetDevice();

	VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
	buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
	buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	buildInfo.flags = desc.allowUpdate
		? (VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR)
		: VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
	buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	buildInfo.geometryCount = 1u;
	buildInfo.pGeometries = &geometry;

	VkAccelerationStructureBuildSizesInfoKHR sizeInfo{};
	sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	rtFn.GetBuildSizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &primitiveCount, &sizeInfo);
	if (sizeInfo.accelerationStructureSize == 0)
		return nullptr;

	const uint64 scratchAlign = (std::max<uint64>)(rhi->GetMinAccelerationStructureScratchAlignment(), 256u);
	const uint64 rawScratch = desc.allowUpdate
		? (std::max)(sizeInfo.buildScratchSize, sizeInfo.updateScratchSize)
		: sizeInfo.buildScratchSize;
	const uint64 scratchAllocSize = AlignUp(rawScratch, scratchAlign) + scratchAlign;
	const uint64 resultSize = AlignUp(sizeInfo.accelerationStructureSize, 256u);

	VkBuffer resultBuf = VK_NULL_HANDLE;
	VkDeviceMemory resultMem = VK_NULL_HANDLE;
	if (!CreateDeviceAddressBuffer(rhi, resultSize,
		VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, resultBuf, resultMem))
	{
		ENGINE_LOG_ERROR("VulkanAccelerationStructure: failed to allocate BLAS result buffer ({} bytes).", resultSize);
		return nullptr;
	}

	VkBuffer scratchBuf = VK_NULL_HANDLE;
	VkDeviceMemory scratchMem = VK_NULL_HANDLE;
	if (!CreateDeviceAddressBuffer(rhi, scratchAllocSize,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, scratchBuf, scratchMem))
	{
		vkFreeMemory(device, resultMem, nullptr);
		vkDestroyBuffer(device, resultBuf, nullptr);
		ENGINE_LOG_ERROR("VulkanAccelerationStructure: failed to allocate BLAS scratch buffer ({} bytes).", scratchAllocSize);
		return nullptr;
	}

	VkAccelerationStructureCreateInfoKHR asCreateInfo{};
	asCreateInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
	asCreateInfo.buffer = resultBuf;
	asCreateInfo.offset = 0;
	asCreateInfo.size = sizeInfo.accelerationStructureSize;
	asCreateInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

	VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
	if (rtFn.CreateAS(device, &asCreateInfo, nullptr, &handle) != VK_SUCCESS)
	{
		vkFreeMemory(device, scratchMem, nullptr);
		vkDestroyBuffer(device, scratchBuf, nullptr);
		vkFreeMemory(device, resultMem, nullptr);
		vkDestroyBuffer(device, resultBuf, nullptr);
		return nullptr;
	}

	rhi->SuspendDynamicRenderingForComputeOrRT();
	VkCommandBuffer cmd = rhi->GetActiveCommandBuffer();
	RecordPreBuildBarrier(cmd);

	buildInfo.dstAccelerationStructure = handle;
	buildInfo.scratchData.deviceAddress = AlignUp(GetBufferAddress(device, scratchBuf), scratchAlign);

	VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
	rangeInfo.primitiveCount = primitiveCount;
	const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;
	rtFn.CmdBuildAS(cmd, 1u, &buildInfo, &pRangeInfo);

	VkAccelerationStructureDeviceAddressInfoKHR addrInfo{};
	addrInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
	addrInfo.accelerationStructure = handle;

	auto* instance = new VulkanAccelerationStructure(rhi, ERHIAccelerationStructureType::BottomLevel);
	instance->m_Handle = handle;
	instance->m_DeviceAddress = rtFn.GetASDeviceAddress(device, &addrInfo);
	instance->m_ResultBuffer = resultBuf;
	instance->m_ResultMemory = resultMem;
	instance->m_ResultSizeInBytes = resultSize;

	if (desc.allowUpdate)
	{
		instance->m_ScratchBuffer = scratchBuf;
		instance->m_ScratchMemory = scratchMem;
		instance->m_ScratchSizeInBytes = scratchAllocSize;
		instance->m_AllowUpdate = true;
		instance->m_VertexCount = desc.vertexCount;
		instance->m_IndexCount = desc.indexBuffer ? desc.indexCount : 0u;
	}
	else
	{
		rhi->DeferDestroyBuffer(scratchBuf, scratchMem);
	}
	return instance;
}

EResult VulkanAccelerationStructure::UpdateBottomLevel(
	VulkanRHI* rhi,
	RHIAccelerationStructure* bottomLevel,
	const RHIRaytracingGeometryDesc& desc)
{
	if (!CanUseRaytracing(rhi))
		return EResult::NotImplemented;

	auto* blas = static_cast<VulkanAccelerationStructure*>(bottomLevel);
	if (!blas || blas->GetType() != ERHIAccelerationStructureType::BottomLevel ||
		blas->m_Handle == VK_NULL_HANDLE || blas->m_ScratchBuffer == VK_NULL_HANDLE || !blas->m_AllowUpdate)
	{
		return EResult::InvalidArgument;
	}

	const uint32 indexCount = desc.indexBuffer ? desc.indexCount : 0u;
	if (desc.vertexCount != blas->m_VertexCount || indexCount != blas->m_IndexCount)
		return EResult::InvalidArgument;

	VkAccelerationStructureGeometryKHR geometry{};
	uint32 primitiveCount = 0;
	if (!FillTriangleGeometry(desc, geometry, primitiveCount))
		return EResult::InvalidArgument;

	const auto& rtFn = rhi->GetRaytracingFunctions();
	VkDevice device = rhi->GetDevice();
	const uint64 scratchAlign = (std::max<uint64>)(rhi->GetMinAccelerationStructureScratchAlignment(), 256u);

	rhi->SuspendDynamicRenderingForComputeOrRT();
	VkCommandBuffer cmd = rhi->GetActiveCommandBuffer();
	RecordPreBuildBarrier(cmd);

	VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
	buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
	buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR |
		VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
	buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
	buildInfo.srcAccelerationStructure = blas->m_Handle;
	buildInfo.dstAccelerationStructure = blas->m_Handle;
	buildInfo.geometryCount = 1u;
	buildInfo.pGeometries = &geometry;
	buildInfo.scratchData.deviceAddress = AlignUp(GetBufferAddress(device, blas->m_ScratchBuffer), scratchAlign);

	VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
	rangeInfo.primitiveCount = primitiveCount;
	const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;
	rtFn.CmdBuildAS(cmd, 1u, &buildInfo, &pRangeInfo);
	return EResult::Success;
}

EResult VulkanAccelerationStructure::EnsureInstanceCapacity(VulkanRHI* rhi, uint32 frameIndex, uint32 instanceCount)
{
	if (m_InstanceBuffers[frameIndex] != VK_NULL_HANDLE && instanceCount <= m_InstanceCapacity[frameIndex])
		return EResult::Success;

	const uint32 capacity = (std::max)({ instanceCount, m_InstanceCapacity[frameIndex] * 2u, 64u });
	const uint64 byteSize = static_cast<uint64>(capacity) * sizeof(VkAccelerationStructureInstanceKHR);

	VkBuffer newBuf = VK_NULL_HANDLE;
	VkDeviceMemory newMem = VK_NULL_HANDLE;
	void* newMapped = nullptr;
	if (!CreateDeviceAddressBuffer(rhi, byteSize,
		VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		newBuf, newMem, &newMapped))
	{
		return EResult::OutOfMemory;
	}

	if (m_InstanceBuffers[frameIndex] != VK_NULL_HANDLE)
	{
		if (m_InstanceMapped[frameIndex] && m_InstanceMemories[frameIndex] != VK_NULL_HANDLE)
			vkUnmapMemory(rhi->GetDevice(), m_InstanceMemories[frameIndex]);
		rhi->DeferDestroyBuffer(m_InstanceBuffers[frameIndex], m_InstanceMemories[frameIndex]);
	}

	m_InstanceBuffers[frameIndex] = newBuf;
	m_InstanceMemories[frameIndex] = newMem;
	m_InstanceMapped[frameIndex] = newMapped;
	m_InstanceCapacity[frameIndex] = capacity;
	return EResult::Success;
}

EResult VulkanAccelerationStructure::BuildTopLevel(
	VulkanRHI* rhi,
	RHIAccelerationStructure*& topLevel,
	const RHIRaytracingInstanceDesc* instances,
	uint32 instanceCount)
{
	if (!CanUseRaytracing(rhi))
		return EResult::NotImplemented;
	if (instanceCount > 0 && !instances)
		return EResult::InvalidArgument;
	if (topLevel && topLevel->GetType() != ERHIAccelerationStructureType::TopLevel)
		return EResult::InvalidArgument;

	auto* tlas = static_cast<VulkanAccelerationStructure*>(topLevel);
	if (!tlas)
	{
		tlas = new VulkanAccelerationStructure(rhi, ERHIAccelerationStructureType::TopLevel);
		topLevel = tlas;
	}

	const uint32 frameIndex = rhi->GetFrameResourceIndex();
	if (frameIndex >= MAX_SWAPCHAIN_BUFFERS)
		return EResult::Fail;
	if (const EResult res = tlas->EnsureInstanceCapacity(rhi, frameIndex, instanceCount); IsFailure(res))
		return res;

	auto* descs = static_cast<VkAccelerationStructureInstanceKHR*>(tlas->m_InstanceMapped[frameIndex]);
	uint32 validCount = 0;
	for (uint32 i = 0; i < instanceCount; ++i)
	{
		const RHIRaytracingInstanceDesc& src = instances[i];
		auto* blas = static_cast<VulkanAccelerationStructure*>(src.bottomLevel);
		if (!blas || blas->GetType() != ERHIAccelerationStructureType::BottomLevel || blas->m_DeviceAddress == 0)
			continue;

		VkAccelerationStructureInstanceKHR desc{};
		for (int row = 0; row < 3; ++row)
		{
			for (int col = 0; col < 4; ++col)
				desc.transform.matrix[row][col] = src.worldMatrix[col][row];
		}
		desc.instanceCustomIndex = src.instanceID & 0xFFFFFFu;
		desc.mask = src.instanceMask;
		desc.instanceShaderBindingTableRecordOffset = 0;
		desc.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
		if (src.forceNonOpaque)
			desc.flags |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
		desc.accelerationStructureReference = blas->m_DeviceAddress;
		descs[validCount++] = desc;
	}

	const auto& rtFn = rhi->GetRaytracingFunctions();
	VkDevice device = rhi->GetDevice();

	VkAccelerationStructureGeometryKHR geometry{};
	geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	geometry.geometry.instances.arrayOfPointers = VK_FALSE;
	geometry.geometry.instances.data.deviceAddress = GetBufferAddress(device, tlas->m_InstanceBuffers[frameIndex]);

	VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
	buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
	buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
	buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	buildInfo.geometryCount = 1u;
	buildInfo.pGeometries = &geometry;

	VkAccelerationStructureBuildSizesInfoKHR sizeInfo{};
	sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	rtFn.GetBuildSizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &validCount, &sizeInfo);

	const uint64 resultSize = AlignUp((std::max<uint64>)(sizeInfo.accelerationStructureSize, 256u), 256u);
	if (tlas->m_Handle == VK_NULL_HANDLE || tlas->m_ResultSizeInBytes < resultSize)
	{
		VkBuffer newResBuf = VK_NULL_HANDLE;
		VkDeviceMemory newResMem = VK_NULL_HANDLE;
		if (!CreateDeviceAddressBuffer(rhi, resultSize,
			VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, newResBuf, newResMem))
		{
			return EResult::OutOfMemory;
		}

		VkAccelerationStructureCreateInfoKHR asCreateInfo{};
		asCreateInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		asCreateInfo.buffer = newResBuf;
		asCreateInfo.offset = 0;
		asCreateInfo.size = resultSize;
		asCreateInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;

		VkAccelerationStructureKHR newHandle = VK_NULL_HANDLE;
		if (rtFn.CreateAS(device, &asCreateInfo, nullptr, &newHandle) != VK_SUCCESS)
		{
			vkFreeMemory(device, newResMem, nullptr);
			vkDestroyBuffer(device, newResBuf, nullptr);
			return EResult::Fail;
		}

		if (tlas->m_Handle != VK_NULL_HANDLE)
			rhi->DeferDestroyAccelerationStructure(tlas->m_Handle, tlas->m_ResultBuffer, tlas->m_ResultMemory);

		tlas->m_Handle = newHandle;
		tlas->m_ResultBuffer = newResBuf;
		tlas->m_ResultMemory = newResMem;
		tlas->m_ResultSizeInBytes = resultSize;

		VkAccelerationStructureDeviceAddressInfoKHR addrInfo{};
		addrInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		addrInfo.accelerationStructure = newHandle;
		tlas->m_DeviceAddress = rtFn.GetASDeviceAddress(device, &addrInfo);
	}

	const uint64 scratchAlign = (std::max<uint64>)(rhi->GetMinAccelerationStructureScratchAlignment(), 256u);
	const uint64 scratchAllocSize = AlignUp((std::max<uint64>)(sizeInfo.buildScratchSize, 256u), scratchAlign) + scratchAlign;
	if (tlas->m_ScratchBuffer == VK_NULL_HANDLE || tlas->m_ScratchSizeInBytes < scratchAllocSize)
	{
		VkBuffer newScratchBuf = VK_NULL_HANDLE;
		VkDeviceMemory newScratchMem = VK_NULL_HANDLE;
		if (!CreateDeviceAddressBuffer(rhi, scratchAllocSize,
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, newScratchBuf, newScratchMem))
		{
			return EResult::OutOfMemory;
		}
		if (tlas->m_ScratchBuffer != VK_NULL_HANDLE)
			rhi->DeferDestroyBuffer(tlas->m_ScratchBuffer, tlas->m_ScratchMemory);
		tlas->m_ScratchBuffer = newScratchBuf;
		tlas->m_ScratchMemory = newScratchMem;
		tlas->m_ScratchSizeInBytes = scratchAllocSize;
	}

	rhi->SuspendDynamicRenderingForComputeOrRT();
	VkCommandBuffer cmd = rhi->GetActiveCommandBuffer();
	RecordPreBuildBarrier(cmd);

	buildInfo.dstAccelerationStructure = tlas->m_Handle;
	buildInfo.scratchData.deviceAddress = AlignUp(GetBufferAddress(device, tlas->m_ScratchBuffer), scratchAlign);

	VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
	rangeInfo.primitiveCount = validCount;
	const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;
	rtFn.CmdBuildAS(cmd, 1u, &buildInfo, &pRangeInfo);

	RecordPostTlasBuildBarrier(cmd);
	return EResult::Success;
}

VulkanAccelerationStructure* VulkanAccelerationStructure::CreateEmptyTopLevelImmediate(VulkanRHI* rhi)
{
	if (!rhi || !rhi->GetDevice() || !rhi->IsRayQuerySupported())
		return nullptr;

	const auto& rtFn = rhi->GetRaytracingFunctions();
	VkDevice device = rhi->GetDevice();

	VkAccelerationStructureGeometryKHR geometry{};
	geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	geometry.geometry.instances.arrayOfPointers = VK_FALSE;
	geometry.geometry.instances.data.deviceAddress = 0;

	VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
	buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
	buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
	buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	buildInfo.geometryCount = 1u;
	buildInfo.pGeometries = &geometry;

	const uint32 zeroCount = 0u;
	VkAccelerationStructureBuildSizesInfoKHR sizeInfo{};
	sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	rtFn.GetBuildSizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &zeroCount, &sizeInfo);

	const uint64 resultSize = AlignUp((std::max<uint64>)(sizeInfo.accelerationStructureSize, 256u), 256u);
	const uint64 scratchAlign = (std::max<uint64>)(rhi->GetMinAccelerationStructureScratchAlignment(), 256u);
	const uint64 scratchAllocSize = AlignUp((std::max<uint64>)(sizeInfo.buildScratchSize, 256u), scratchAlign) + scratchAlign;

	VkBuffer resultBuf = VK_NULL_HANDLE;
	VkDeviceMemory resultMem = VK_NULL_HANDLE;
	VkBuffer scratchBuf = VK_NULL_HANDLE;
	VkDeviceMemory scratchMem = VK_NULL_HANDLE;
	VkBuffer dummyInstBuf = VK_NULL_HANDLE;
	VkDeviceMemory dummyInstMem = VK_NULL_HANDLE;
	if (!CreateDeviceAddressBuffer(rhi, resultSize,
		VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, resultBuf, resultMem))
	{
		return nullptr;
	}
	if (!CreateDeviceAddressBuffer(rhi, scratchAllocSize,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, scratchBuf, scratchMem))
	{
		vkFreeMemory(device, resultMem, nullptr);
		vkDestroyBuffer(device, resultBuf, nullptr);
		return nullptr;
	}
	if (!CreateDeviceAddressBuffer(rhi, sizeof(VkAccelerationStructureInstanceKHR),
		VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, dummyInstBuf, dummyInstMem))
	{
		vkFreeMemory(device, scratchMem, nullptr);
		vkDestroyBuffer(device, scratchBuf, nullptr);
		vkFreeMemory(device, resultMem, nullptr);
		vkDestroyBuffer(device, resultBuf, nullptr);
		return nullptr;
	}
	geometry.geometry.instances.data.deviceAddress = GetBufferAddress(device, dummyInstBuf);

	VkAccelerationStructureCreateInfoKHR asCreateInfo{};
	asCreateInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
	asCreateInfo.buffer = resultBuf;
	asCreateInfo.offset = 0;
	asCreateInfo.size = resultSize;
	asCreateInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;

	VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
	if (rtFn.CreateAS(device, &asCreateInfo, nullptr, &handle) != VK_SUCCESS)
	{
		vkFreeMemory(device, dummyInstMem, nullptr);
		vkDestroyBuffer(device, dummyInstBuf, nullptr);
		vkFreeMemory(device, scratchMem, nullptr);
		vkDestroyBuffer(device, scratchBuf, nullptr);
		vkFreeMemory(device, resultMem, nullptr);
		vkDestroyBuffer(device, resultBuf, nullptr);
		return nullptr;
	}

	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo cmdAlloc{};
	cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cmdAlloc.commandPool = rhi->GetImmediateCommandPool();
	cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdAlloc.commandBufferCount = 1u;
	if (vkAllocateCommandBuffers(device, &cmdAlloc, &cmd) != VK_SUCCESS)
	{
		rtFn.DestroyAS(device, handle, nullptr);
		vkFreeMemory(device, dummyInstMem, nullptr);
		vkDestroyBuffer(device, dummyInstBuf, nullptr);
		vkFreeMemory(device, scratchMem, nullptr);
		vkDestroyBuffer(device, scratchBuf, nullptr);
		vkFreeMemory(device, resultMem, nullptr);
		vkDestroyBuffer(device, resultBuf, nullptr);
		return nullptr;
	}

	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(cmd, &beginInfo);

	buildInfo.dstAccelerationStructure = handle;
	buildInfo.scratchData.deviceAddress = AlignUp(GetBufferAddress(device, scratchBuf), scratchAlign);
	VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
	rangeInfo.primitiveCount = 0u;
	const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;
	rtFn.CmdBuildAS(cmd, 1u, &buildInfo, &pRangeInfo);
	RecordPostTlasBuildBarrier(cmd);
	vkEndCommandBuffer(cmd);

	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1u;
	submitInfo.pCommandBuffers = &cmd;
	const bool ok = (vkQueueSubmit(rhi->GetGraphicsQueue(), 1u, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS) &&
		(vkQueueWaitIdle(rhi->GetGraphicsQueue()) == VK_SUCCESS);

	vkFreeCommandBuffers(device, rhi->GetImmediateCommandPool(), 1u, &cmd);
	vkFreeMemory(device, dummyInstMem, nullptr);
	vkDestroyBuffer(device, dummyInstBuf, nullptr);
	vkFreeMemory(device, scratchMem, nullptr);
	vkDestroyBuffer(device, scratchBuf, nullptr);

	if (!ok)
	{
		rtFn.DestroyAS(device, handle, nullptr);
		vkFreeMemory(device, resultMem, nullptr);
		vkDestroyBuffer(device, resultBuf, nullptr);
		return nullptr;
	}

	VkAccelerationStructureDeviceAddressInfoKHR addrInfo{};
	addrInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
	addrInfo.accelerationStructure = handle;

	auto* instance = new VulkanAccelerationStructure(rhi, ERHIAccelerationStructureType::TopLevel);
	instance->m_Handle = handle;
	instance->m_DeviceAddress = rtFn.GetASDeviceAddress(device, &addrInfo);
	instance->m_ResultBuffer = resultBuf;
	instance->m_ResultMemory = resultMem;
	instance->m_ResultSizeInBytes = resultSize;
	return instance;
}

void VulkanAccelerationStructure::Free()
{
	if (m_RHI)
	{
		auto* rhi = static_cast<VulkanRHI*>(m_RHI);
		VkDevice device = rhi->GetDevice();
		for (uint32 i = 0; i < MAX_SWAPCHAIN_BUFFERS; ++i)
		{
			if (m_InstanceBuffers[i] == VK_NULL_HANDLE)
				continue;
			if (device && m_InstanceMapped[i] && m_InstanceMemories[i] != VK_NULL_HANDLE)
				vkUnmapMemory(device, m_InstanceMemories[i]);
			rhi->DeferDestroyBuffer(m_InstanceBuffers[i], m_InstanceMemories[i]);
			m_InstanceBuffers[i] = VK_NULL_HANDLE;
			m_InstanceMemories[i] = VK_NULL_HANDLE;
			m_InstanceMapped[i] = nullptr;
			m_InstanceCapacity[i] = 0;
		}
		if (m_ScratchBuffer != VK_NULL_HANDLE)
		{
			rhi->DeferDestroyBuffer(m_ScratchBuffer, m_ScratchMemory);
			m_ScratchBuffer = VK_NULL_HANDLE;
			m_ScratchMemory = VK_NULL_HANDLE;
		}
		if (m_Handle != VK_NULL_HANDLE || m_ResultBuffer != VK_NULL_HANDLE)
		{
			rhi->DeferDestroyAccelerationStructure(m_Handle, m_ResultBuffer, m_ResultMemory);
			m_Handle = VK_NULL_HANDLE;
			m_ResultBuffer = VK_NULL_HANDLE;
			m_ResultMemory = VK_NULL_HANDLE;
		}
	}
	m_DeviceAddress = 0;
	RHIAccelerationStructure::Free();
}

END

#endif
