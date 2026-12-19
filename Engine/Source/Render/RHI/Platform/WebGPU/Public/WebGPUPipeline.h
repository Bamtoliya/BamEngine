#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHIPipeline.h"
#include <webgpu/webgpu.h>

BEGIN(Engine)

class ENGINE_API WebGPUPipeline final : public RHIPipeline
{
private:
	WebGPUPipeline(RHI* rhi, const DESC& desc) : RHIPipeline(rhi, desc) {}
	virtual ~WebGPUPipeline() = default;
	EResult Initialize(const DESC& desc);

public:
	static WebGPUPipeline* Create(RHI* rhi, const DESC& desc);
	virtual void Free() override;

public:
	WGPURenderPipeline GetRenderPipeline() const { return m_RenderPipeline; }
	virtual void* GetNativeHandle() const override { return m_RenderPipeline; }
	virtual void SetNativeHandle(void* nativeHandle) override { m_RenderPipeline = static_cast<WGPURenderPipeline>(nativeHandle); }

private:
	WGPURenderPipeline m_RenderPipeline = nullptr;
};

END

#endif
