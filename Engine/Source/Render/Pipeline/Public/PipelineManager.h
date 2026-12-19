#pragma once

#include "RHIPipeline.h"
#include <unordered_map>

struct PipelineManagerDesc
{
	Engine::RHI* rhi = { nullptr };
};

BEGIN(Engine)
class ENGINE_API PipelineManager : public Base
{
	NO_COPY(PipelineManager)
public:
	static PipelineManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(PipelineManager* instance) noexcept;
	static void UnbindActiveInstance(PipelineManager* instance) noexcept;
	static PipelineManager* Create(void* arg = nullptr);
	static PipelineManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
private:
	using DESC = PipelineManagerDesc;
#pragma region Constructor&Destructor
private:
	PipelineManager() {}
	virtual ~PipelineManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Pipeline Management
public:
	RHIPipeline* GetOrCreatePipeline(const RHIPipelineDesc& desc);
	void RebuildPipelinesWithShader(RHIShader* shader);
	void ClearPipelineCache();
public:
	void SetDefaultPipeline(RHIPipeline* pipeline) { m_DefaultPipeline = pipeline; }
	RHIPipeline* GetDefaultPipeline() const { return m_DefaultPipeline; }
#pragma endregion


#pragma region Variable
private:
	std::unordered_map<RHIPipelineDesc, RHIPipeline*> m_Pipelines;
	RHIPipeline* m_DefaultPipeline = { nullptr };
	RHI* m_RHI = { nullptr };
	const RHIPipelineDesc* m_LastPipelineDesc = nullptr;
	RHIPipeline* m_LastPipeline = nullptr;
#pragma endregion


};
END