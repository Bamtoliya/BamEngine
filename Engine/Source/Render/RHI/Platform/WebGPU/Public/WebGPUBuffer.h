#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHIBuffer.h"
#include <webgpu/webgpu.h>

BEGIN(Engine)

class ENGINE_API WebGPUBuffer final : public RHIBuffer
{
private:
	WebGPUBuffer(RHI* rhi, const RHIBufferDesc& desc) : RHIBuffer(rhi, desc) {}
	virtual ~WebGPUBuffer() = default;
	EResult Initialize(const RHIBufferDesc& desc);

public:
	static WebGPUBuffer* Create(RHI* rhi, const RHIBufferDesc& desc);
	virtual void Free() override;

public:
	virtual void SetData(const void* data, uint32 size) override;
	virtual EResult UpdateData(const void* data, uint32 size) override;
	virtual EResult QueryUploadComplete(bool& complete) override;
	virtual void* GetNativeHandle() const override { return m_Buffer; }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Buffer = static_cast<WGPUBuffer>(nativeHandle); }

	WGPUBuffer GetWGPUBuffer() const { return m_Buffer; }
	uint64 GetAlignedSize() const { return m_AlignedSize; }

protected:
	virtual EResult UploadRangeInternal(const void* data, uint32 size, uint32 offset) override;

private:
	EResult WriteBufferData(const void* data, uint32 size, uint32 offset);

private:
	WGPUBuffer m_Buffer = nullptr;
	uint64 m_AlignedSize = 0;
};

END

#endif
