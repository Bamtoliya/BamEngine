#pragma once

#include "Base.h"
#include "RHISampler.h"
#include <unordered_map>

BEGIN(Engine)
class ENGINE_API SamplerManager final : public Base
{
	NO_COPY(SamplerManager)
private:
	friend class Runtime;
	static SamplerManager* CreateInstance(void* arg = nullptr);
	static SamplerManager* CreateInstance(RHI* rhi, void* arg = nullptr);
	static void BindActiveInstance(SamplerManager* instance) noexcept;
	static void UnbindActiveInstance(SamplerManager* instance) noexcept;
public:
	static SamplerManager* Create(void* arg = nullptr);
	static SamplerManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
#pragma region Constructor&Destructor
private:
	SamplerManager() {}
	SamplerManager(RHI* rhi) : m_RHI(rhi) { Safe_AddRef(m_RHI); }
	virtual ~SamplerManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	static SamplerManager* Create(RHI* rhi, void* arg = nullptr);
	virtual void Free() override;
#pragma endregion

#pragma region Sampler Management
public:
	RHISampler* GetOrCreateSampler(const SamplerDesc& desc);
	RHISampler* GetDefaultSampler() const { return m_DefaultSampler; }
	void SetDefaultSampler(RHISampler* defaultSampler) { m_DefaultSampler = defaultSampler; }
#pragma endregion

#pragma region Variable
private:
	std::unordered_map<SamplerDesc, RHISampler*> m_Samplers;
	RHISampler* m_DefaultSampler = { nullptr };
	RHI* m_RHI = { nullptr };
#pragma endregion
};
END