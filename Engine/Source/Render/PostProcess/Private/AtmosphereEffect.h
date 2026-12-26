#pragma once

#include "FluidSimulationManager.h"
#include "PostProcessInterface.h"

BEGIN(Engine)

class RHI;
class RHIPipeline;
class RHITexture;

class AtmosphereEffect final : public IPostProcessEffect
{
public:
	AtmosphereEffect();
	~AtmosphereEffect() override;

	void Initialize(const wstring& prefix) override;
	void Free() override;
	void ResetHistory() override;
	EResult SubmitPass(f32 dt, RenderPassID passID, const wstring& sourceRT) override;
	bool WritesHdr() const override { return true; }
	// 물속 매질은 효과가 꺼져 있어도 그린다. 반투명 깊이는 켜졌거나 직전 프레임이 물속/유체 연기 볼륨이 있을 때 준비한다.
	bool UsesTranslucentDepth() const override { return IsEnabled() || m_UnderwaterLastFrame || m_FluidLastFrame; }
	bool SubmitsWhenDisabled() const override { return true; }
	void SetSceneInputs(const PostProcessSceneInputs* inputs) override { m_Inputs = inputs; }

	const std::unordered_map<string, MaterialParameter>& GetParameters() const override { return m_Parameters; }
	void SetFloat(const string& name, f32 value) override;
	void SetFloat3(const string& name, const vec3& value) override;
	void ResetParameter(const string& name) override;
	void ResetAllParameters() override;

private:
	f32 ReadFloat(const char* name) const;
	bool EnsureGodRaysPipeline(const RHI* rhi);
	bool EnsureGodRaysTargets(RHI* rhi, uint32 halfWidth, uint32 halfHeight);
	void ReleaseGodRaysTargets();

	std::unordered_map<string, MaterialParameter> m_Parameters;
	const PostProcessSceneInputs* m_Inputs = nullptr;
	RHIPipeline* m_Pipeline = nullptr;
	RHIPipeline* m_GodRaysPipeline = nullptr;
	RHITexture* m_GodRaysHistory[2] = { nullptr, nullptr };
	uint32 m_GodRaysWidth = 0u;
	uint32 m_GodRaysHeight = 0u;
	uint32 m_GodRaysWriteIndex = 0u;
	uint32 m_GodRaysFrameIndex = 0u;
	mat4 m_PrevGodRaysViewProj{ 1.0f };
	vec3 m_PrevGodRaysCameraPos{ 0.0f };
	bool m_GodRaysHistoryValid = false;
	bool m_GodRaysPipelineUnavailable = false;
	FluidSimulationManager m_FluidManager;
	bool m_UnderwaterLastFrame = false;
	bool m_FluidLastFrame = false;
};

END
