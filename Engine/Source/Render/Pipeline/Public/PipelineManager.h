#pragma once

#include "PSOPrewarmManager.h"
#include "RHIPipeline.h"
#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>

struct PipelineManagerDesc
{
	Engine::RHI* rhi = { nullptr };
};

BEGIN(Engine)
class ENGINE_API PipelineManager : public Base
{
	NO_COPY(PipelineManager)
private:
	friend class Runtime;
	static PipelineManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(PipelineManager* instance) noexcept;
	static void UnbindActiveInstance(PipelineManager* instance) noexcept;
public:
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
	[[nodiscard]] PSOPrewarmManager* GetPrewarmManager() const noexcept { return m_PrewarmManager.get(); }
	[[nodiscard]] EResult FlushPSOManifest(const std::filesystem::path& manifestPath = {}) const;
	[[nodiscard]] EResult PrewarmFromManifest(
		const std::filesystem::path& manifestPath = {},
		bool asyncViaJobSystem = true,
		PSOPrewarmManager::PipelineDescResolver descResolver = nullptr);
public:
	void SetDefaultPipeline(RHIPipeline* pipeline) { m_DefaultPipeline = pipeline; }
	RHIPipeline* GetDefaultPipeline() const { return m_DefaultPipeline; }
#pragma endregion


#pragma region Variable
private:
	mutable std::mutex m_PipelineMutex;
	std::unordered_map<RHIPipelineDesc, RHIPipeline*> m_Pipelines;
	RHIPipeline* m_DefaultPipeline = { nullptr };
	RHI* m_RHI = { nullptr };
	const RHIPipelineDesc* m_LastPipelineDesc = nullptr;
	RHIPipeline* m_LastPipeline = nullptr;
	std::unique_ptr<PSOPrewarmManager> m_PrewarmManager;
#pragma endregion


};
END