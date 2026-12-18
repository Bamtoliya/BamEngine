#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHIShader.h"
#include "VulkanTypes.h"

BEGIN(Engine)

class VulkanShader final : public RHIShader
{
	using DESC = RHIShaderDesc;

private:
	VulkanShader(RHI* rhi) : RHIShader(rhi) {}
	virtual ~VulkanShader() = default;
	EResult Initialize(const DESC& desc);

public:
	static VulkanShader* Create(RHI* rhi, const DESC& desc);
	virtual void Free() override;

public:
	VkShaderModule GetShaderModule() const { return m_ShaderModule; }
	bool UsesAccelerationStructure() const { return m_UsesAccelerationStructure; }
	virtual void UpdateBytecode(const std::vector<uint8>& bytecode) override;
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_ShaderModule); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_ShaderModule = FromNativeVkHandle<VkShaderModule>(nativeHandle); }

private:
	EResult CreateModuleFromBytecode(const std::vector<uint8>& bytecode);
	void DestroyModule();

private:
	VkShaderModule m_ShaderModule = VK_NULL_HANDLE;
	bool m_UsesAccelerationStructure = false;
};

END

#endif
