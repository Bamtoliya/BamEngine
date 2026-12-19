#if defined(__EMSCRIPTEN__)

#include "WebGPUSampler.h"
#include "WebGPURHI.h"
#include <algorithm>

BEGIN(Engine)

namespace
{
	WGPUFilterMode ToWGPUFilter(ESamplerFilter filter)
	{
		return (filter == ESamplerFilter::Point) ? WGPUFilterMode_Nearest : WGPUFilterMode_Linear;
	}

	WGPUMipmapFilterMode ToWGPUMipFilter(ESamplerFilter filter)
	{
		return (filter == ESamplerFilter::Point) ? WGPUMipmapFilterMode_Nearest : WGPUMipmapFilterMode_Linear;
	}

	WGPUAddressMode ToWGPUAddressMode(ESamplerAddressMode mode)
	{
		switch (mode)
		{
		case ESamplerAddressMode::Wrap: return WGPUAddressMode_Repeat;
		case ESamplerAddressMode::Mirror: return WGPUAddressMode_MirrorRepeat;
		default: return WGPUAddressMode_ClampToEdge;
		}
	}
}

WebGPUSampler* WebGPUSampler::Create(RHI* rhi, const SamplerDesc& desc)
{
	auto* instance = new WebGPUSampler(rhi, desc);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult WebGPUSampler::Initialize(const SamplerDesc& desc)
{
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice()) return EResult::Fail;

	WGPUSamplerDescriptor samplerDesc = WGPU_SAMPLER_DESCRIPTOR_INIT;
	samplerDesc.addressModeU = ToWGPUAddressMode(desc.AddressU);
	samplerDesc.addressModeV = ToWGPUAddressMode(desc.AddressV);
	samplerDesc.addressModeW = ToWGPUAddressMode(desc.AddressW);
	samplerDesc.magFilter = ToWGPUFilter(desc.MagFilter);
	samplerDesc.minFilter = ToWGPUFilter(desc.MinFilter);
	samplerDesc.mipmapFilter = ToWGPUMipFilter(desc.MipFilter);
	samplerDesc.maxAnisotropy = static_cast<uint16>(std::clamp<uint32>(desc.MaxAnisotropy, 1u, 16u));

	m_Sampler = wgpuDeviceCreateSampler(webgpuRHI->GetDevice(), &samplerDesc);
	return m_Sampler ? EResult::Success : EResult::Fail;
}

void WebGPUSampler::Free()
{
	if (m_Sampler)
	{
		wgpuSamplerRelease(m_Sampler);
		m_Sampler = nullptr;
	}
	RHIResource::Free();
}

END

#endif
