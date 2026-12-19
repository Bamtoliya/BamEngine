#include "PipelineManager.h"
#include "EngineServiceSlot.h"

namespace { Engine::EngineServiceSlot<PipelineManager> s_PipelineManagerSlot; }

PipelineManager* PipelineManager::CreateInstance(void* arg)
{
	auto* instance = new PipelineManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void PipelineManager::BindActiveInstance(PipelineManager* instance) noexcept { s_PipelineManagerSlot.Bind(instance); }
void PipelineManager::UnbindActiveInstance(PipelineManager* instance) noexcept { s_PipelineManagerSlot.Unbind(instance); }
PipelineManager* PipelineManager::Create(void* arg) { return s_PipelineManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
PipelineManager& PipelineManager::Get() { return s_PipelineManagerSlot.GetRequired(); }
int32_t PipelineManager::Destroy() { return s_PipelineManagerSlot.DestroyActive(); }
bool PipelineManager::IsCreated() noexcept { return s_PipelineManagerSlot.IsBound(); }

#pragma region Constructor&Destructor

EResult PipelineManager::Initialize(void* arg)
{
	if (!arg) return EResult::Fail;
	CAST_DESC
	m_RHI = desc->rhi;
	Safe_AddRef(m_RHI);
	m_PrewarmManager = std::make_unique<PSOPrewarmManager>();
	return EResult::Success;
}
void PipelineManager::Free()
{
	if (m_PrewarmManager)
	{
		m_PrewarmManager->WaitForPrewarm();
		m_PrewarmManager.reset();
	}
	ClearPipelineCache();
	Safe_Release(m_DefaultPipeline);
	Safe_Release(m_RHI);
	Base::Free();
}
#pragma endregion

#pragma region Pipeline Management
RHIPipeline* PipelineManager::GetOrCreatePipeline(const RHIPipelineDesc& desc)
{
	if (!m_RHI) return nullptr;

	bool newlyCreated = false;
	RHIPipeline* result = nullptr;
	{
		std::lock_guard lock(m_PipelineMutex);
		if (m_LastPipelineDesc && m_LastPipeline && *m_LastPipelineDesc == desc)
			return m_LastPipeline;

		auto it = m_Pipelines.find(desc);
		if (it == m_Pipelines.end())
		{
			RHIPipeline* pipeline = m_RHI->CreatePipeline(desc);
			if (!pipeline) return nullptr;

			const auto [entry, inserted] = m_Pipelines.emplace(desc, pipeline);
			if (!inserted) Safe_Release(pipeline);
			else newlyCreated = true;
			it = entry;
		}

		m_LastPipelineDesc = &it->first;
		m_LastPipeline = it->second;
		result = m_LastPipeline;
	}

	if (newlyCreated && m_PrewarmManager)
		static_cast<void>(m_PrewarmManager->RecordPipeline(desc));

	return result;
}

void PipelineManager::RebuildPipelinesWithShader(RHIShader* shader)
{
	if (!shader) return;
	std::lock_guard lock(m_PipelineMutex);
	for (auto& [desc, pipeline] : m_Pipelines)
	{
		if (desc.vertexShader == shader || desc.pixelShader == shader ||
			desc.computeShader == shader || desc.geometryShader == shader ||
			desc.hullShader == shader || desc.domainShader == shader)
		{
			if (pipeline)
			{
				pipeline->Rebuild();
			}
		}
	}
}

void PipelineManager::ClearPipelineCache()
{
	std::lock_guard lock(m_PipelineMutex);
	m_LastPipelineDesc = nullptr;
	m_LastPipeline = nullptr;
	RELEASE_MAP(m_Pipelines);
}

EResult PipelineManager::FlushPSOManifest(const std::filesystem::path& manifestPath) const
{
	if (!m_PrewarmManager)
		return EResult::Fail;
	return m_PrewarmManager->SaveManifest(manifestPath);
}

EResult PipelineManager::PrewarmFromManifest(
	const std::filesystem::path& manifestPath,
	bool asyncViaJobSystem,
	PSOPrewarmManager::PipelineDescResolver descResolver)
{
	if (!m_PrewarmManager)
		return EResult::Fail;

	const EResult loadRes = m_PrewarmManager->LoadManifest(manifestPath, true);
	if (loadRes != EResult::Success)
		return loadRes;

	return m_PrewarmManager->PrewarmManifest(this, m_RHI, asyncViaJobSystem, std::move(descResolver));
}
#pragma endregion