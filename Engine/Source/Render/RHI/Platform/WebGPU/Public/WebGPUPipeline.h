#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHIPipeline.h"
#include "WebGPUShader.h"
#include <array>
#include <vector>
#include <webgpu/webgpu.h>

BEGIN(Engine)

struct WebGPUPipelineBinding
{
	uint32 binding = 0;
	EWebGPUBindingKind kind = EWebGPUBindingKind::UniformBuffer;
	WGPUTextureFormat storageFormat = WGPUTextureFormat_Undefined;
	WGPUStorageTextureAccess storageAccess = WGPUStorageTextureAccess_WriteOnly;
	WGPUShaderStage visibility = WGPUShaderStage_None;
};

class ENGINE_API WebGPUPipeline final : public RHIPipeline
{
public:
	static constexpr uint32 MAX_BIND_GROUPS = 4u;

private:
	WebGPUPipeline(RHI* rhi, const DESC& desc) : RHIPipeline(rhi, desc) {}
	virtual ~WebGPUPipeline() = default;
	EResult Initialize(const DESC& desc);
	EResult InitializeCompute(const DESC& desc);
	EResult InitializeGraphics(const DESC& desc);
	bool BuildDynamicLayout(const WebGPUShader* vs, const WebGPUShader* ps, const WebGPUShader* cs);
	void ReleaseLayout();

public:
	static WebGPUPipeline* Create(RHI* rhi, const DESC& desc);
	virtual void Free() override;

public:
	WGPURenderPipeline GetRenderPipeline() const { return m_RenderPipeline; }
	WGPUComputePipeline GetComputePipeline() const { return m_ComputePipeline; }
	bool UsesLegacySingleGroupLayout() const { return m_UsesLegacyLayout; }
	uint32 GetBindGroupCount() const { return m_BindGroupCount; }
	WGPUBindGroupLayout GetBindGroupLayout(uint32 group) const { return group < MAX_BIND_GROUPS ? m_BindGroupLayouts[group] : nullptr; }
	const std::vector<WebGPUPipelineBinding>& GetGroupBindings(uint32 group) const { return m_GroupBindings[group]; }

	virtual void* GetNativeHandle() const override
	{
		return (m_Desc.pipelineType == EPipelineType::Compute)
			? static_cast<void*>(m_ComputePipeline)
			: static_cast<void*>(m_RenderPipeline);
	}
	virtual void SetNativeHandle(void* nativeHandle) override
	{
		if (m_Desc.pipelineType == EPipelineType::Compute)
			m_ComputePipeline = static_cast<WGPUComputePipeline>(nativeHandle);
		else
			m_RenderPipeline = static_cast<WGPURenderPipeline>(nativeHandle);
	}

private:
	WGPURenderPipeline m_RenderPipeline = nullptr;
	WGPUComputePipeline m_ComputePipeline = nullptr;
	WGPUPipelineLayout m_PipelineLayout = nullptr;
	std::array<WGPUBindGroupLayout, MAX_BIND_GROUPS> m_BindGroupLayouts = {};
	std::array<std::vector<WebGPUPipelineBinding>, MAX_BIND_GROUPS> m_GroupBindings;
	uint32 m_BindGroupCount = 0;
	bool m_UsesLegacyLayout = false;
};

END

#endif
