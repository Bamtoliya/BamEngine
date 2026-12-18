#pragma once

#include "PostProcessInterface.h"
#include "MaterialInterface.h"

BEGIN(Engine)

class RHIPipeline;

class ENGINE_API PostProcessMaterialEffect : public IPostProcessEffect
{
public:
	PostProcessMaterialEffect(const wstring& name, const ResourceHandle<MaterialInterface>& material,
		const string& displayNameKey = "", bool writesHdr = false)
		: IPostProcessEffect(name, displayNameKey), m_Material(material), m_WritesHdr(writesHdr) {
	}
	virtual ~PostProcessMaterialEffect() = default;

public:
	virtual void Initialize(const wstring& prefix) override;
	virtual void Free() override;
	virtual EResult SubmitPass(f32 dt, RenderPassID passID, const wstring& sourceRT) override;
	// 셰이더 그래프 후처리 머티리얼(도메인 PostProcess) 또는 HDR 지정 효과는 톤매핑 전 선형 HDR(RGBA16F)로 출력한다.
	virtual bool WritesHdr() const override { return m_WritesHdr || IsGraphMaterial(); }
	virtual void SetSceneInputs(const PostProcessSceneInputs* inputs) override;
	// 도메인이 PostProcess인 셰이더 그래프 머티리얼. 재질 상수·텍스처를 MaterialInterface::Bind로 묶고 장면 입력을 받는다.
	bool IsGraphMaterial() const { return m_Material && m_Material->GetDomain() == EMaterialDomain::PostProcess; }

public:
	ResourceHandle<MaterialInterface> GetMaterial() const { return m_Material; }
	void SetMaterial(const ResourceHandle<MaterialInterface>& material) { m_Material = material; }
	void UpdateParameterBuffer();

public:
	virtual const std::unordered_map<string, MaterialParameter>& GetParameters() const override
	{
		static const std::unordered_map<string, MaterialParameter> s_Empty;
		return m_Material ? m_Material->GetParameters() : s_Empty;
	}
	virtual void SetFloat(const string& name, f32 value) override { if (m_Material) m_Material->SetFloat(name, value); }
	virtual void SetFloat2(const string& name, const vec2& value) override { if (m_Material) m_Material->SetFloat2(name, value); }
	virtual void SetFloat3(const string& name, const vec3& value) override { if (m_Material) m_Material->SetFloat3(name, value); }
	virtual void SetFloat4(const string& name, const vec4& value) override { if (m_Material) m_Material->SetFloat4(name, value); }
	virtual void SetInt(const string& name, int32 value) override { if (m_Material) m_Material->SetInt(name, value); }
	virtual void SetBool(const string& name, bool value) override { if (m_Material) m_Material->SetBool(name, value); }
	virtual void ResetParameter(const string& name) override { if (m_Material) m_Material->ResetParameter(name); }
	virtual void ResetAllParameters() override { if (m_Material) m_Material->ResetAllParameters(); }

private:
	ResourceHandle<MaterialInterface> m_Material;
	RHIPipeline* m_Pipeline = nullptr;
	Shader* m_PipelinePixelShader = nullptr; // 에디터가 그래프를 다시 컴파일하면 바뀐다. 바뀌면 파이프라인을 다시 만든다
	PostProcessSceneInputs m_SceneInputs{};
	bool m_HasSceneInputs = false;
	bool m_WritesHdr = false;
	std::vector<uint8> m_ParamBuffer;
};

END