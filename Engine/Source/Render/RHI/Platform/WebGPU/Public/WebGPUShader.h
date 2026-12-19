#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHIShader.h"
#include <webgpu/webgpu.h>

BEGIN(Engine)

class ENGINE_API WebGPUShader final : public RHIShader
{
	using DESC = RHIShaderDesc;

private:
	WebGPUShader(RHI* rhi) : RHIShader(rhi) {}
	virtual ~WebGPUShader() = default;
	EResult Initialize(const DESC& desc);

public:
	static WebGPUShader* Create(RHI* rhi, const DESC& desc);
	virtual void Free() override;

public:
	WGPUShaderModule GetShaderModule() const { return m_ShaderModule; }
	virtual void UpdateBytecode(const std::vector<uint8>& bytecode) override;
	virtual void* GetNativeHandle() const override { return m_ShaderModule; }
	virtual void SetNativeHandle(void* nativeHandle) override { m_ShaderModule = static_cast<WGPUShaderModule>(nativeHandle); }

private:
	EResult CreateModuleFromSource(const char* wgslCode, std::size_t length);

private:
	WGPUShaderModule m_ShaderModule = nullptr;
};

END

#endif
