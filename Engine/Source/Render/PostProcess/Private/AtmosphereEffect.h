#pragma once

#include "FluidSimulationManager.h"
#include "MpmViscoelasticManager.h"
#include "ParticleFluidSimulationManager.h"
#include "PostProcessInterface.h"

BEGIN(Engine)

class RHIPipeline;

class AtmosphereEffect final : public IPostProcessEffect
{
public:
	AtmosphereEffect();

	void Initialize(const wstring& prefix) override;
	void Free() override { m_FluidManager.Shutdown(); m_ParticleFluidManager.Shutdown(); m_MpmManager.Shutdown(); m_Pipeline = nullptr; }
	EResult SubmitPass(f32 dt, RenderPassID passID, const wstring& sourceRT) override;
	bool WritesHdr() const override { return true; }
	// 물속 매질은 효과가 꺼져 있어도 그린다. 반투명 깊이는 켜졌거나 직전 프레임이 물속/유체 볼륨이 있을 때 준비한다.
	bool UsesTranslucentDepth() const override { return IsEnabled() || m_UnderwaterLastFrame || m_FluidLastFrame || m_ParticleFluidLastFrame || m_MpmLastFrame; }
	bool SubmitsWhenDisabled() const override { return true; }
	void SetSceneInputs(const PostProcessSceneInputs* inputs) override { m_Inputs = inputs; }

	const std::unordered_map<string, MaterialParameter>& GetParameters() const override { return m_Parameters; }
	void SetFloat(const string& name, f32 value) override;
	void SetFloat3(const string& name, const vec3& value) override;
	void ResetParameter(const string& name) override;
	void ResetAllParameters() override;

private:
	f32 ReadFloat(const char* name) const;

	std::unordered_map<string, MaterialParameter> m_Parameters;
	const PostProcessSceneInputs* m_Inputs = nullptr;
	RHIPipeline* m_Pipeline = nullptr;
	FluidSimulationManager m_FluidManager;
	ParticleFluidSimulationManager m_ParticleFluidManager;
	MpmViscoelasticManager m_MpmManager;
	bool m_UnderwaterLastFrame = false;
	bool m_FluidLastFrame = false;
	bool m_ParticleFluidLastFrame = false;
	bool m_MpmLastFrame = false;
};

END
