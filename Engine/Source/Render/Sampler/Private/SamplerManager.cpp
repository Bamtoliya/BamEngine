#pragma once

#include "SamplerManager.h"
#include "EngineServiceSlot.h"

namespace { Engine::EngineServiceSlot<SamplerManager> s_SamplerManagerSlot; }

SamplerManager* SamplerManager::CreateInstance(void* arg)
{
	auto* instance = new SamplerManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
SamplerManager* SamplerManager::CreateInstance(RHI* rhi, void* arg)
{
	auto* instance = new SamplerManager(rhi);
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}
void SamplerManager::BindActiveInstance(SamplerManager* instance) noexcept { s_SamplerManagerSlot.Bind(instance); }
void SamplerManager::UnbindActiveInstance(SamplerManager* instance) noexcept { s_SamplerManagerSlot.Unbind(instance); }
SamplerManager* SamplerManager::Create(void* arg) { return s_SamplerManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
SamplerManager& SamplerManager::Get() { return s_SamplerManagerSlot.GetRequired(); }
int32_t SamplerManager::Destroy() { return s_SamplerManagerSlot.DestroyActive(); }
bool SamplerManager::IsCreated() noexcept { return s_SamplerManagerSlot.IsBound(); }

#pragma region Constructor&Destructor
EResult SamplerManager::Initialize(void* arg)
{
	SamplerDesc defaultDesc;
	defaultDesc.MinFilter = ESamplerFilter::Linear;
	defaultDesc.MagFilter = ESamplerFilter::Linear;
	defaultDesc.MipFilter = ESamplerFilter::Linear;
	defaultDesc.AddressU = ESamplerAddressMode::Wrap;
	defaultDesc.AddressV = ESamplerAddressMode::Wrap;
	defaultDesc.AddressW = ESamplerAddressMode::Wrap;

	m_DefaultSampler = GetOrCreateSampler(defaultDesc);
	Safe_AddRef(m_DefaultSampler);
	if (!m_DefaultSampler) return EResult::Fail;

	// 자주 쓰이는 프리셋 추가
	SamplerDesc linearClampDesc;
	linearClampDesc.MinFilter = ESamplerFilter::Linear;
	linearClampDesc.MagFilter = ESamplerFilter::Linear;
	linearClampDesc.AddressU = ESamplerAddressMode::Clamp;
	linearClampDesc.AddressV = ESamplerAddressMode::Clamp;
	linearClampDesc.AddressW = ESamplerAddressMode::Clamp;
	GetOrCreateSampler(linearClampDesc);

	SamplerDesc pointWrapDesc;
	pointWrapDesc.MinFilter = ESamplerFilter::Point;
	pointWrapDesc.MagFilter = ESamplerFilter::Point;
	pointWrapDesc.AddressU = ESamplerAddressMode::Wrap;
	pointWrapDesc.AddressV = ESamplerAddressMode::Wrap;
	pointWrapDesc.AddressW = ESamplerAddressMode::Wrap;
	GetOrCreateSampler(pointWrapDesc);

	return EResult::Success;
}
SamplerManager* SamplerManager::Create(RHI* rhi, void* arg)
{
	return s_SamplerManagerSlot.CreateOrGetActive([rhi, arg]() { return CreateInstance(rhi, arg); });
}
void SamplerManager::Free()
{
	for (auto& pair : m_Samplers)
	{
		Safe_Release(pair.second);
	}
	m_Samplers.clear();
	Safe_Release(m_DefaultSampler);
	Safe_Release(m_RHI);
	Base::Free();
}
#pragma endregion

#pragma region Sampler Management
RHISampler* SamplerManager::GetOrCreateSampler(const SamplerDesc& desc)
{
	auto it = m_Samplers.find(desc);
	if(it != m_Samplers.end())
	{
		return it->second;
	}

	RHISampler* sampler = m_RHI->CreateSampler(desc);
	if (sampler)
	{
		m_Samplers[desc] = sampler;
		return sampler;
	} 

	ENGINE_LOG_ERROR("Failed to create sampler with the given description.");
	return nullptr;
}
#pragma endregion