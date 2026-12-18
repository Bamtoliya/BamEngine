#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHISampler.h"
#include "VulkanTypes.h"

BEGIN(Engine)

class VulkanSampler final : public RHISampler
{
private:
	VulkanSampler(RHI* rhi, const DESC& desc) : RHISampler(rhi, desc) {}
	virtual ~VulkanSampler() = default;
	EResult Initialize(const DESC& desc);

public:
	static VulkanSampler* Create(RHI* rhi, const DESC& desc);
	virtual void Free() override;

public:
	VkSampler GetVkSampler() const { return m_Sampler; }
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_Sampler); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_Sampler = FromNativeVkHandle<VkSampler>(nativeHandle); }

private:
	VkSampler m_Sampler = VK_NULL_HANDLE;
};

END

#endif
