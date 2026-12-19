#if defined(__EMSCRIPTEN__)

#include "WebGPUBuffer.h"
#include "WebGPURHI.h"
#include <algorithm>
#include <vector>

BEGIN(Engine)

namespace
{
	uint64 AlignBufferSize(uint32 size, ERHIBufferType type)
	{
		const uint64 minSize = (type == ERHIBufferType::Constant) ? 16ull : 4ull;
		const uint64 raw = std::max<uint64>(size, minSize);
		const uint64 align = (type == ERHIBufferType::Constant) ? 16ull : 4ull;
		return (raw + (align - 1ull)) & ~(align - 1ull);
	}

	WGPUBufferUsage ToWGPUBufferUsage(ERHIBufferType type)
	{
		WGPUBufferUsage usage = WGPUBufferUsage_CopyDst;
		switch (type)
		{
		case ERHIBufferType::Vertex:
			usage |= WGPUBufferUsage_Vertex;
			break;
		case ERHIBufferType::Index:
			usage |= WGPUBufferUsage_Index;
			break;
		case ERHIBufferType::Constant:
			usage |= WGPUBufferUsage_Uniform;
			break;
		case ERHIBufferType::Structured:
		case ERHIBufferType::Storage:
			usage |= WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc;
			break;
		case ERHIBufferType::IndirectArgs:
			usage |= WGPUBufferUsage_Indirect | WGPUBufferUsage_Storage;
			break;
		case ERHIBufferType::Readback:
			usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
			break;
		case ERHIBufferType::Upload:
			usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
			break;
		default:
			break;
		}
		return usage;
	}
}

WebGPUBuffer* WebGPUBuffer::Create(RHI* rhi, const RHIBufferDesc& desc)
{
	auto* instance = new WebGPUBuffer(rhi, desc);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult WebGPUBuffer::Initialize(const RHIBufferDesc& desc)
{
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice()) return EResult::Fail;

	m_AlignedSize = AlignBufferSize(desc.size, desc.bufferType);

	WGPUBufferDescriptor bufferDesc = WGPU_BUFFER_DESCRIPTOR_INIT;
	bufferDesc.usage = ToWGPUBufferUsage(desc.bufferType);
	bufferDesc.size = m_AlignedSize;
	bufferDesc.mappedAtCreation = false;

	m_Buffer = wgpuDeviceCreateBuffer(webgpuRHI->GetDevice(), &bufferDesc);
	if (!m_Buffer) return EResult::Fail;

	if (desc.initialData && desc.size > 0)
	{
		if (IsFailure(WriteBufferData(desc.initialData, desc.size, 0))) return EResult::Fail;
	}

	return EResult::Success;
}

void WebGPUBuffer::Free()
{
	if (m_Buffer)
	{
		wgpuBufferDestroy(m_Buffer);
		wgpuBufferRelease(m_Buffer);
		m_Buffer = nullptr;
	}
	m_AlignedSize = 0;
	RHIResource::Free();
}

void WebGPUBuffer::SetData(const void* data, uint32 size)
{
	(void)WriteBufferData(data, size, 0);
}

EResult WebGPUBuffer::UpdateData(const void* data, uint32 size)
{
	return WriteBufferData(data, size, 0);
}

EResult WebGPUBuffer::QueryUploadComplete(bool& complete)
{
	complete = true;
	return EResult::Success;
}

EResult WebGPUBuffer::UploadRangeInternal(const void* data, uint32 size, uint32 offset)
{
	return WriteBufferData(data, size, offset);
}

EResult WebGPUBuffer::WriteBufferData(const void* data, uint32 size, uint32 offset)
{
	if (!data || size == 0 || !m_Buffer) return EResult::InvalidArgument;
	if (offset > m_AlignedSize || size > m_AlignedSize - offset) return EResult::InvalidArgument;

	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetQueue()) return EResult::Fail;

	if ((size % 4u) == 0u)
	{
		wgpuQueueWriteBuffer(webgpuRHI->GetQueue(), m_Buffer, offset, data, size);
		return EResult::Success;
	}

	const uint32 alignedWriteSize = (size + 3u) & ~3u;
	if (alignedWriteSize > m_AlignedSize - offset) return EResult::InvalidArgument;

	std::vector<uint8> padded(alignedWriteSize, 0u);
	std::copy_n(static_cast<const uint8*>(data), size, padded.data());
	wgpuQueueWriteBuffer(webgpuRHI->GetQueue(), m_Buffer, offset, padded.data(), alignedWriteSize);
	return EResult::Success;
}

END

#endif
