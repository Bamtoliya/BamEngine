#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHISampler.h"
#include <webgpu/webgpu.h>

BEGIN(Engine)

class ENGINE_API WebGPUSampler final : public RHISampler
{
private:
	WebGPUSampler(RHI* rhi, const SamplerDesc& desc) : RHISampler(rhi, desc) {}
	virtual ~WebGPUSampler() = default;
	EResult Initialize(const SamplerDesc& desc);

public:
	static WebGPUSampler* Create(RHI* rhi, const SamplerDesc& desc);
	virtual void Free() override;

public:
	WGPUSampler GetWGPUSampler() const { return m_Sampler; }
	virtual void* GetNativeHandle() const override { return m_Sampler; }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Sampler = static_cast<WGPUSampler>(nativeHandle); }

private:
	WGPUSampler m_Sampler = nullptr;
};

END

#endif
