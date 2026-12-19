#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHIPipeline.h"
#include "VulkanShader.h"
#include "VulkanTypes.h"
#include <array>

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
	VkDescriptorSetLayout GetSet1Layout() const { return m_Set1Layout; }
	VkDescriptorSetLayout GetSet3Layout() const { return m_Set3Layout; }
	uint32 GetSet3StorageBufferMask() const { return m_Set3StorageBufferMask; }
	bool UsesRaytracingLayout() const { return m_UsesRaytracingLayout; }
	EVulkanImageDim GetSet1ImageDim(uint32 slot) const { return (slot < VulkanShader::SET1_SRV_SLOTS) ? m_Set1ImageDims[slot] : EVulkanImageDim::Unknown; }
	EVulkanImageDim GetSet3ImageDim(uint32 slot) const { return (slot < VulkanShader::SET3_SRV_SLOTS) ? m_Set3ImageDims[slot] : EVulkanImageDim::Unknown; }
	uint8 GetSet1ArrayCount(uint32 slot) const { return (slot < VulkanShader::SET1_SRV_SLOTS) ? m_Set1ArrayCounts[slot] : 1u; }
	uint8 GetSet3ArrayCount(uint32 slot) const { return (slot < VulkanShader::SET3_SRV_SLOTS) ? m_Set3ArrayCounts[slot] : 1u; }
	const std::array<EVulkanImageDim, VulkanShader::SET1_SRV_SLOTS>& GetSet1ImageDims() const { return m_Set1ImageDims; }
	const std::array<EVulkanImageDim, VulkanShader::SET3_SRV_SLOTS>& GetSet3ImageDims() const { return m_Set3ImageDims; }
	const std::array<uint8, VulkanShader::SET1_SRV_SLOTS>& GetSet1ArrayCounts() const { return m_Set1ArrayCounts; }
	const std::array<uint8, VulkanShader::SET3_SRV_SLOTS>& GetSet3ArrayCounts() const { return m_Set3ArrayCounts; }
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Pipeline); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Pipeline = FromNativeVkHandle<VkPipeline>(nativeHandle); }

private:
	EResult CreateGraphicsPipeline();
	EResult CreateComputePipeline();
	void DestroyPipeline();

private:
	VkPipeline m_Pipeline = VK_NULL_HANDLE;
	VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_Set1Layout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_Set3Layout = VK_NULL_HANDLE;
	uint32 m_Set3StorageBufferMask = 0u;
	bool m_UsesRaytracingLayout = false;
	std::array<EVulkanImageDim, VulkanShader::SET1_SRV_SLOTS> m_Set1ImageDims{};
	std::array<EVulkanImageDim, VulkanShader::SET3_SRV_SLOTS> m_Set3ImageDims{};
	std::array<uint8, VulkanShader::SET1_SRV_SLOTS> m_Set1ArrayCounts{};
	std::array<uint8, VulkanShader::SET3_SRV_SLOTS> m_Set3ArrayCounts{};
};

END

#endif
