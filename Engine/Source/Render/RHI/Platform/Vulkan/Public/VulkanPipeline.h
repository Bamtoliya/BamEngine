#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHIPipeline.h"
#include "VulkanTypes.h"

BEGIN(Engine)

class VulkanPipeline final : public RHIPipeline
{
private:
	VulkanPipeline(RHI* rhi, const DESC& desc) : RHIPipeline(rhi, desc) {}
	virtual ~VulkanPipeline() = default;
	EResult Initialize(const DESC& desc);

public:
	static VulkanPipeline* Create(RHI* rhi, const DESC& desc);
	virtual void Free() override;
	virtual EResult Rebuild() override;

public:
	VkPipeline GetVkPipeline() const { return m_Pipeline; }
	VkPipelineLayout GetVkPipelineLayout() const { return m_PipelineLayout; }
	bool UsesRaytracingLayout() const { return m_UsesRaytracingLayout; }
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Pipeline); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Pipeline = FromNativeVkHandle<VkPipeline>(nativeHandle); }

private:
	EResult CreateGraphicsPipeline();
	EResult CreateComputePipeline();
	void DestroyPipeline();

private:
	VkPipeline m_Pipeline = VK_NULL_HANDLE;
	VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
	bool m_UsesRaytracingLayout = false;
};

END

#endif
