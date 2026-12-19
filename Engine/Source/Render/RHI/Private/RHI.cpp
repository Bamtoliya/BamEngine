#pragma once

#include "RHI.h"
#include "RHITexture.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include <cassert>
#include <limits>

void RHI::Free()
{
	for (auto& buffer : m_VertexBuffers) { Safe_Release(buffer); }
	for (auto& texture : m_CurrentTextures)
	{ Safe_Release(texture); }
	for (auto& buffer : m_StorageBuffers)
	{ 
		Safe_Release(buffer); 
	}

	for (auto& cache : m_ConstantBuffers)
	{
		if (!cache.isDynamic && cache.buffer)
		{
			Safe_Release(cache.buffer);
			cache.buffer = nullptr;
		}
	}

	for (auto& buffer : m_DynamicConstantBuffers)
	{ 
		Safe_Release(buffer);
	}
	for (auto& pages : m_DynamicInstancePages)
	{
		for (auto& buffer : pages)
			Safe_Release(buffer);
		pages.clear();
	}

	for (auto& renderTarget : m_CurrentRenderTargets) { Safe_Release(renderTarget); }

	Safe_Release(m_IndexBuffer);
	Safe_Release(m_CurrentShader);
	m_CurrentPipeline = nullptr;
	Safe_Release(m_BackBuffer);
}

#pragma region Bind Resources
#pragma region Texture
EResult RHI::BindTexture(RHITexture* texture, uint32 slot)
{
	if (slot >= MAX_TEXTURE_SLOTS) return EResult::Fail;
	if (!texture)
	{
		Safe_Release(m_CurrentTextures[slot]);
		m_CurrentTextures[slot] = nullptr;
		m_BoundBindlessTextureIndices[slot] = INVALID_BINDLESS_INDEX;
		return EResult::Success;
	}

	if (m_CurrentTextures[slot] == texture) return EResult::Success;
	if (m_CurrentTextures[slot]) Safe_Release(m_CurrentTextures[slot]);
	m_CurrentTextures[slot] = texture;
	Safe_AddRef(m_CurrentTextures[slot]);
	m_BoundBindlessTextureIndices[slot] = PeekBindlessIndex(texture);
	return EResult::Success;
}
#pragma endregion

#pragma region Buffer
EResult RHI::BindVertexBuffers(uint32 firstSlot, RHIBuffer** vertexBuffers, uint32 count)
{
	if (!vertexBuffers || count == 0) return EResult::Fail;
	for (uint32 i = 0; i < count; ++i)
	{
		if (firstSlot + i >= MAX_BUFFER_SLOTS) break;
		Safe_Release(m_VertexBuffers[firstSlot + i]);
		m_VertexBuffers[firstSlot + i] = vertexBuffers[i];
		Safe_AddRef(m_VertexBuffers[firstSlot + i]);
		m_DynamicVertexBindings[firstSlot + i] = {};
	}
	m_NumVertexBuffersBound = std::max(m_NumVertexBuffersBound, firstSlot + count);
	return EResult::Success;
}

EResult RHI::BindIndexBuffer(RHIBuffer* indexBuffer)
{
	if (!indexBuffer) return EResult::Fail;
	Safe_Release(m_IndexBuffer);
	m_IndexBuffer = indexBuffer;
	Safe_AddRef(m_IndexBuffer);
	return EResult::Success;
}

EResult RHI::BindConstantBuffer(RHIBuffer* buffer, uint32 slot)
{
	if (slot >= MAX_CONSTANT_BUFFER_SLOTS) return EResult::Fail;

	ConstantBufferBinding& state = m_ConstantBuffers[slot];

	if (!state.isDynamic && state.buffer != buffer)
	{
		Safe_Release(state.buffer);
	}

	state.buffer = buffer;
	state.isDynamic = false;
	state.offset = 0;

	if (state.buffer)
		Safe_AddRef(state.buffer);

	return EResult::Success;
}

EResult RHI::BindConstantBuffer(const void* data, uint32 size, uint32 slot)
{
	if (slot >= MAX_CONSTANT_BUFFER_SLOTS || !data || size == 0) return EResult::Fail;

	uint32 alignedSize = (size + (m_ConstantBufferAlignment - 1)) & ~(m_ConstantBufferAlignment - 1);

	if (m_DynamicBufferCursor + alignedSize > DYNAMIC_CONSTANT_BUFFER_SIZE) return EResult::Fail;

	RHIBuffer* ringBuffer = m_DynamicConstantBuffers[m_CurrentBackBufferIndex];
	if (!ringBuffer) return EResult::Fail;

	void* mappedPtr = ringBuffer->GetMappedPointer();
	if (!mappedPtr) return EResult::Fail;

	memcpy(static_cast<uint8*>(mappedPtr) + m_DynamicBufferCursor, data, size);

	ConstantBufferBinding& state = m_ConstantBuffers[slot];

	if (!state.isDynamic && state.buffer)
	{
		Safe_Release(state.buffer);
	}

	state.buffer = ringBuffer;
	state.offset = m_DynamicBufferCursor;
	state.isDynamic = true;

	m_DynamicBufferCursor += alignedSize;

	return EResult::Success;
}

EResult RHI::BindConstantRangeBuffer(void* arg, uint32 slot, uint32 offset, uint32 size)
{
	return EResult();
}

EResult RHI::BindStorageBuffer(RHIBuffer* buffer, uint32 slot)
{
	if (slot >= MAX_STORAGE_BUFFERS) return EResult::Fail;

	if (m_StorageBuffers[slot] == buffer)
		return EResult::Success;

	Safe_Release(m_StorageBuffers[slot]);
	m_StorageBuffers[slot] = buffer;
	Safe_AddRef(m_StorageBuffers[slot]);
	m_BoundBindlessStorageBufferIndices[slot] = INVALID_BINDLESS_INDEX;

	return EResult::Success;
}

EResult RHI::BindInstanceBuffer(RHIBuffer* buffer, uint32 offset)
{
	return EResult::NotImplemented;
}
EResult RHI::CopyToDynamicRingBuffer(const void* data, uint32 size, RHIBuffer*& outBuffer, uint32& outOffset)
{
	if (!data || size == 0) return EResult::InvalidArgument;
	const uint64 alignmentMask = m_ConstantBufferAlignment - 1u;
	const uint64 alignedSize = (static_cast<uint64>(size) + alignmentMask) & ~alignmentMask;
	if (alignedSize > (std::numeric_limits<uint32>::max)())
		return EResult::InvalidArgument;

	auto& pages = m_DynamicInstancePages[m_CurrentBackBufferIndex];
	auto pageIndex = m_DynamicInstancePageIndex;
	uint32 cursor = m_DynamicInstanceBufferCursor;
	while (pageIndex < pages.size() && alignedSize > pages[pageIndex]->GetSize() - cursor)
	{
		++pageIndex;
		cursor = 0;
	}
	if (pageIndex == pages.size())
	{
		const uint32 capacity = (std::max)(DYNAMIC_INSTANCE_PAGE_SIZE, static_cast<uint32>(alignedSize));
		pages.push_back(nullptr);
		pages.back() = CreateBuffer(nullptr, capacity, 80, ERHIBufferType::Upload);
		if (!pages.back())
		{
			pages.pop_back();
			ENGINE_LOG_ERROR("Dynamic instance upload page allocation failed. Capacity: {}", capacity);
			return EResult::OutOfMemory;
		}
	}
	RHIBuffer* ringBuffer = pages[pageIndex];
	void* mappedPtr = ringBuffer->GetMappedPointer();
	if (!mappedPtr) return EResult::Fail;

	assert(cursor <= ringBuffer->GetSize() && alignedSize <= ringBuffer->GetSize() - cursor);
	memcpy(static_cast<uint8*>(mappedPtr) + cursor, data, size);
	outBuffer = ringBuffer;
	outOffset = cursor;
	m_DynamicInstancePageIndex = pageIndex;
	m_DynamicInstanceBufferCursor = cursor + static_cast<uint32>(alignedSize);
	return EResult::Success;
}

EResult RHI::BindInstanceBuffer(const void* data, uint32 instanceCount, uint32 stride)
{
	if (!data || instanceCount == 0 || stride == 0 || instanceCount > (std::numeric_limits<uint32>::max)() / stride)
		return EResult::InvalidArgument;
	RHIBuffer* ringBuffer = nullptr;
	uint32 offset = 0;
	if (const EResult result = CopyToDynamicRingBuffer(data, instanceCount * stride, ringBuffer, offset); IsFailure(result))
		return result;
	return BindInstanceBuffer(ringBuffer, offset);
}

void RHI::ResetDynamicVertexBindings()
{
	for (uint32 slot = 0; slot < MAX_BUFFER_SLOTS; ++slot)
	{
		if (!m_DynamicVertexBindings[slot].isActive) continue;
		// Safe_Release는 참조 수가 0이 될 때만 nullptr로 만든다. 링 버퍼는 RHI가 계속 소유하므로 직접 비운다.
		Safe_Release(m_VertexBuffers[slot]);
		m_VertexBuffers[slot] = nullptr;
		m_DynamicVertexBindings[slot] = {};
	}
}
#pragma endregion

#pragma endregion

#pragma region Frame Metrics
void RHI::BeginMetricsFrame()
{
	m_CurrentFrameMetrics = {};
	m_CurrentFrameMetrics.PassMetrics.reserve(16);
	m_PassTimers.clear(); // 이전 프레임이 패스 도중 실패한 경우를 정리한다.
	m_FrameStartTime = std::chrono::high_resolution_clock::now();
}
void RHI::EndMetricsFrame(bool renderSucceeded)
{
	const auto now = std::chrono::high_resolution_clock::now();
	m_CurrentFrameMetrics.TotalCPUTimeMs = std::chrono::duration<f32, std::milli>(now - m_FrameStartTime).count();
	m_CurrentFrameMetrics.MemoryStats = QueryMemoryStats();
	m_CurrentFrameMetrics.RenderSucceeded = renderSucceeded;
	m_CurrentFrameMetrics.Available = true;
	m_LastFrameMetrics = m_CurrentFrameMetrics;
}
void RHI::RecordFoliagePassMetric(const std::wstring& passName, const RHIFoliagePassMetric& metric)
{
	auto& total = m_CurrentFrameMetrics.FoliagePassMetrics[passName];
	total.CpuBatches += metric.CpuBatches;
	total.CpuCommands += metric.CpuCommands;
	total.GpuBatches += metric.GpuBatches;
	total.CpuBuildMs += metric.CpuBuildMs;
	total.CpuQueueMs += metric.CpuQueueMs;
}
void RHI::BeginPassMetrics(const std::wstring& passName)
{
	m_PassTimers.push_back({ passName, std::chrono::high_resolution_clock::now() });
}
void RHI::EndPassMetrics()
{
	if (m_PassTimers.empty())
		return;
	const auto now = std::chrono::high_resolution_clock::now();
	const f32 passCpuMs = std::chrono::duration<f32, std::milli>(now - m_PassTimers.back().StartTime).count();
	RHIPassMetric passMetric{};
	passMetric.PassName = std::move(m_PassTimers.back().Name);
	passMetric.CPUTimeMs = passCpuMs;
	passMetric.GPUTimeMs = 0.0f; // 기본 백엔드는 0, D3D12에서 타임스탬프 결과 주입
	passMetric.Depth = static_cast<uint32>(m_PassTimers.size() - 1);
	m_CurrentFrameMetrics.PassMetrics.push_back(passMetric);
	m_PassTimers.pop_back();
}
void RHI::RecordDraw(uint32 vertexCount)
{
	++m_CurrentFrameMetrics.DrawCalls;
	m_CurrentFrameMetrics.SubmittedVertices += vertexCount;
}

void RHI::RecordIndexedDraw(uint32 indexCount)
{
	++m_CurrentFrameMetrics.IndexedDrawCalls;
	m_CurrentFrameMetrics.SubmittedIndices += indexCount;
}
#pragma endregion

#pragma region Explicit RHI 2.0
RHIQueue* RHI::GetQueue(ERHIQueueType type) const
{
	if (RHIDevice* device = GetRHIDevice())
		return device->GetQueue(type);
	return nullptr;
}

RHICommandList* RHI::CreateCommandList(ERHIQueueType type)
{
	if (RHIDevice* device = GetRHIDevice())
		return device->CreateCommandList(type);
	return nullptr;
}

RHIFence* RHI::CreateFence(uint64 initialValue)
{
	if (RHIDevice* device = GetRHIDevice())
		return device->CreateFence(initialValue);
	return nullptr;
}

EResult RHI::SetBindlessRootConstants(const uint32* constants, uint32 count, uint32 offset)
{
	if (!constants || count == 0u || offset >= MAX_BINDLESS_ROOT_CONSTANTS || count > MAX_BINDLESS_ROOT_CONSTANTS - offset)
		return EResult::InvalidArgument;
	for (uint32 i = 0u; i < count; ++i)
		m_BindlessRootConstants[offset + i] = constants[i];
	return EResult::Success;
}

RHIResourceMemoryRequirements RHI::GetTextureMemoryRequirements(const RHITextureDesc& desc) const
{
	RHIResourceMemoryRequirements reqs{};
	reqs.alignment = 65536ull;
	if (desc.width == 0u || desc.height == 0u)
		return reqs;

	uint64 bpp = 4ull;
	switch (desc.format)
	{
	case ETextureFormat::R8_UNORM:
	case ETextureFormat::R8_SNORM:
	case ETextureFormat::R8_UINT:
	case ETextureFormat::R8_INT:
	case ETextureFormat::A8_UNORM:
		bpp = 1ull; break;
	case ETextureFormat::R16_UNORM:
	case ETextureFormat::R16_SNORM:
	case ETextureFormat::R16_FLOAT:
	case ETextureFormat::R16_UINT:
	case ETextureFormat::R16_INT:
	case ETextureFormat::R8G8_UNORM:
	case ETextureFormat::R8G8_SNORM:
	case ETextureFormat::R8G8_UINT:
	case ETextureFormat::R8G8_INT:
	case ETextureFormat::D16_UNORM:
		bpp = 2ull; break;
	case ETextureFormat::R16G16B16A16_UNORM:
	case ETextureFormat::R16G16B16A16_SNORM:
	case ETextureFormat::R16G16B16A16_FLOAT:
	case ETextureFormat::R16G16B16A16_UINT:
	case ETextureFormat::R16G16B16A16_INT:
	case ETextureFormat::R32G32_FLOAT:
	case ETextureFormat::R32G32_UINT:
	case ETextureFormat::R32G32_INT:
	case ETextureFormat::D32_FLOAT_S8_UINT:
		bpp = 8ull; break;
	case ETextureFormat::R32G32B32A32_FLOAT:
	case ETextureFormat::R32G32B32A32_UINT:
	case ETextureFormat::R32G32B32A32_INT:
		bpp = 16ull; break;
	default:
		bpp = 4ull; break;
	}

	const uint64 depthOrArray = (desc.dimension == ETextureDimension::Texture3D)
		? static_cast<uint64>((std::max)(1u, desc.depth))
		: static_cast<uint64>((std::max)(1u, desc.arraySize));
	uint64 bytes = static_cast<uint64>(desc.width) * static_cast<uint64>(desc.height) * depthOrArray * bpp;
	if (desc.mipLevels > 1u)
		bytes = (bytes * 4ull) / 3ull;
	reqs.sizeBytes = (bytes + reqs.alignment - 1ull) & ~(reqs.alignment - 1ull);
	return reqs;
}

RHIResourceMemoryRequirements RHI::GetBufferMemoryRequirements(uint64 sizeBytes, uint32 stride, ERHIBufferType type) const
{
	(void)stride;
	(void)type;
	RHIResourceMemoryRequirements reqs{};
	reqs.alignment = 65536ull;
	reqs.sizeBytes = (sizeBytes + reqs.alignment - 1ull) & ~(reqs.alignment - 1ull);
	return reqs;
}
#pragma endregion





EResult RHI::InitializeConstantBuffers()
{
	for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
	{
		m_DynamicConstantBuffers[i] = CreateBuffer(nullptr, DYNAMIC_CONSTANT_BUFFER_SIZE, 0, ERHIBufferType::Upload);
		if (!m_DynamicConstantBuffers[i])
			return EResult::Fail;
	}
	return EResult::Success;
}

EResult RHI::InitializeInstanceBuffers()
{
	for (uint32 i = 0; i < m_SwapChainBufferCount; ++i)
	{
		auto& pages = m_DynamicInstancePages[i];
		pages.reserve(1);
		auto* page = CreateBuffer(nullptr, DYNAMIC_INSTANCE_PAGE_SIZE, 80, ERHIBufferType::Upload);
		if (!page)
			return EResult::Fail;
		pages.push_back(page);
	}
	return EResult::Success;
}
