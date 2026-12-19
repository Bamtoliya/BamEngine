#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHIShader.h"
#include <string>
#include <vector>
#include <webgpu/webgpu.h>

BEGIN(Engine)

enum class EWebGPUBindingKind : uint8
{
	UniformBuffer = 0,
	ReadOnlyStorageBuffer,
	StorageBuffer,
	Texture2D,
	Texture2DUnfilterable,
	Texture2DUint,
	Texture2DSint,
	Texture3D,
	TextureCube,
	Texture2DArray,
	TextureDepth2D,
	TextureDepthCube,
	Sampler,
	NonFilteringSampler,
	ComparisonSampler,
	StorageTexture2D,
	StorageTexture3D
};

struct WebGPUBindingInfo
{
	uint32 group = 0;
	uint32 binding = 0;
	EWebGPUBindingKind kind = EWebGPUBindingKind::UniformBuffer;
	WGPUTextureFormat storageFormat = WGPUTextureFormat_Undefined;
	WGPUStorageTextureAccess storageAccess = WGPUStorageTextureAccess_WriteOnly;
	std::string name;
};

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
	const std::vector<WebGPUBindingInfo>& GetBindings() const { return m_Bindings; }
	bool UsesLegacySingleGroupLayout() const { return m_UsesLegacySingleGroup; }

	virtual void UpdateBytecode(const std::vector<uint8>& bytecode) override;
	virtual void* GetNativeHandle() const override { return m_ShaderModule; }
	virtual void SetNativeHandle(void* nativeHandle) override { m_ShaderModule = static_cast<WGPUShaderModule>(nativeHandle); }

private:
	EResult CreateModuleFromSource(const char* wgslCode, std::size_t length);
	void ParseWGSLBindings(const std::string& source);

private:
	WGPUShaderModule m_ShaderModule = nullptr;
	std::vector<WebGPUBindingInfo> m_Bindings;
	bool m_UsesLegacySingleGroup = false;
};

END

#endif
