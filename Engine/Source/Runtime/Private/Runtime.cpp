#pragma once
#include "Runtime.h"
#include "JobSystem.h"
#include "Core/Path/Private/RuntimePathScope.h"
#include "Runtime/Private/RuntimeFeatureBindings.h"
#include "Runtime/Private/ConsoleBindings.h"
#include "ConsoleRegistry.h"
#include "Renderer.h"
#include "TimeManager.h"
#include "InputManager.h"
#include "ResourceManager.h"
#include "ResourceStreamer.h"
#include "SystemManager.h"
#include "SceneManager.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "PipelineManager.h"
#include "SamplerManager.h"
#include "LightManager.h"
#include "RaytracingSceneManager.h"
#include "LocalizationManager.h"
#include "ReflectionRegistry.h"
#include "PickingManager.h"
#include "AudioManager.h"
#include "ModuleManager.h"
#include "IBLManager.h"
#include "Logger.h"
#include "RuntimeSettingsManager.h"
#if BAM_EDITOR
#include <chrono>
#endif

IMPLEMENT_SINGLETON(Runtime)

#pragma region Constructor&Destructor
EResult Runtime::Initialize(void* arg)
{
#if defined(_DEBUG)
	_CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif

	if (!arg)
		return EResult::InvalidArgument;

	const auto* runtimeDesc = static_cast<const RUNTIMEDESC*>(arg);
	if (!runtimeDesc->RendererDesc.rhiDesc)
		return EResult::InvalidArgument;

	RuntimePathScope paths;
	ConfigurePaths(*runtimeDesc);
	JobSystem::Get().Initialize();

	RendererDesc rendererDesc = runtimeDesc->RendererDesc;

	// Client settings and the Editor hub can create these services before Runtime.
	const bool hadReflection = ReflectionRegistry::IsCreated();
	const bool hadLocalization = LocalizationManager::IsCreated();
	const auto fail = [this, hadReflection, hadLocalization](const char* stage)
		{
			BAM_LOG(Error, "Engine","Runtime", "{} creation failed", stage);
			if (hadReflection) m_ReflectionRegistry = nullptr;
			if (hadLocalization) m_LocalizationManager = nullptr;
			ReleaseServices();
			return EResult::Fail;
		};

	const auto create = []<typename T, typename... Args>(T * &target, Args&&... args)
	{
		target = T::Create(std::forward<Args>(args)...);
		return target != nullptr;
	};

	if (!create(m_ReflectionRegistry)) return fail("ReflectionRegistry");
	if (!create(m_ModuleManager)) return fail("ModuleManager");
	if (!create(m_TimeManager)) return fail("TimeManager");
	if (!create(m_InputManager)) return fail("InputManager");
	if (!create(m_AudioManager)) return fail("AudioManager");
	if (!create(m_ResourceManager)) return fail("ResourceManager");
	if (!create(m_ResourceStreamer)) return fail("ResourceStreamer");
	if (!create(m_SceneManager)) return fail("SceneManager");
	if (!create(m_SystemManager)) return fail("SystemManager");
	if (!create(m_LocalizationManager)) return fail("LocalizationManager");
	if (!create(m_RenderTargetManager)) return fail("RenderTargetManager");
	if (!create(m_RenderPassManager)) return fail("RenderPassManager");

	if (!create(m_Renderer, &rendererDesc)) return fail("Renderer");

	PipelineManagerDesc pipelineDesc = {};
	pipelineDesc.rhi = m_Renderer->GetRHI();
	if (!create(m_PipelineManager, &pipelineDesc)) return fail("PipelineManager");

	if (!create(m_SamplerManager, m_Renderer->GetRHI())) return fail("SamplerManager");

	LightManagerDesc lightDesc = {};
	lightDesc.RHI = m_Renderer->GetRHI();
	if (!create(m_LightManager, &lightDesc)) return fail("LightManager");

	RaytracingSceneManagerDesc raytracingDesc = {};
	raytracingDesc.RHI = m_Renderer->GetRHI();
	if (!create(m_RaytracingSceneManager, &raytracingDesc)) return fail("RaytracingSceneManager");

#if BAM_EDITOR
	if (!create(m_PickingManager)) return fail("PickingManager");
#endif

	if (!RuntimeSettingsManager::IsCreated())
		RuntimeSettingsManager::Create();
	if (RuntimeSettingsManager::IsCreated())
		RuntimeSettingsManager::Get().BindRuntime(m_TimeManager, m_LocalizationManager, m_AudioManager, m_Renderer->GetRHI());

	SyncContext();
	RegisterDefaultRuntimeFeatureHooks(m_LifecycleHooks);
	RegisterRuntimeConsoleBindings(this, m_LifecycleHooks);
	{
		const auto autoExecPath = ResolveProjectRelativePath("Config/AutoExec.cfg");
		const auto execResult = ConsoleRegistry::Get().ExecuteFile(autoExecPath, true);
		if (!execResult.Succeeded())
		{
			BAM_LOG(Warn, "Engine", "Console", "AutoExec.cfg completed with errors ({})", autoExecPath.string());
		}
	}
	paths.Commit();
	return EResult::Success;
}

void Runtime::SyncContext()
{
	m_Context.GlobalRegistry = &m_GlobalRegistry;
	m_Context.Reflection = m_ReflectionRegistry;
	m_Context.Modules = m_ModuleManager;
	m_Context.Time = m_TimeManager;
	m_Context.Input = m_InputManager;
	m_Context.Audio = m_AudioManager;
	m_Context.Resources = m_ResourceManager;
	m_Context.Streamer = m_ResourceStreamer;
	m_Context.Scenes = m_SceneManager;
	m_Context.Systems = m_SystemManager;
	m_Context.Localization = m_LocalizationManager;
	m_Context.RenderTargets = m_RenderTargetManager;
	m_Context.RenderPasses = m_RenderPassManager;
	m_Context.RendererService = m_Renderer;
	m_Context.Pipelines = m_PipelineManager;
	m_Context.Samplers = m_SamplerManager;
	m_Context.Lights = m_LightManager;
	m_Context.Raytracing = m_RaytracingSceneManager;
#if BAM_EDITOR
	m_Context.Picking = m_PickingManager;
#else
	m_Context.Picking = nullptr;
#endif
	m_Context.ProjectRoot = &m_ProjectRoot;
	m_Context.AssetRoot = &m_AssetRoot;
	m_Context.EngineResourceRoot = &m_EngineResourceRoot;
	m_Context.Initialized = true;
}

void Runtime::ConfigurePaths(const RUNTIMEDESC& desc)
{
	m_ProjectRoot = desc.ProjectRoot.empty()
		? PlatformPath::GetExecutableDirectory() : PlatformPath::Normalize(desc.ProjectRoot);
	m_AssetRoot = desc.AssetRoot.empty() ? "Resources" : PlatformPath::Normalize(desc.AssetRoot);
	m_EngineResourceRoot = desc.EngineResourceRoot.empty()
		? "Engine/Resources" : PlatformPath::Normalize(desc.EngineResourceRoot);

	RuntimePathScope::SetStartupRoot(m_ProjectRoot);
	PlatformPath::SetProjectRoot(m_ProjectRoot);
	PlatformPath::SetProjectAssetRoot(m_AssetRoot.is_absolute() ? m_AssetRoot : m_ProjectRoot / m_AssetRoot);
	PlatformPath::SetEngineResourceRoot(
		m_EngineResourceRoot.is_absolute() ? m_EngineResourceRoot : m_ProjectRoot / m_EngineResourceRoot);
}

void Runtime::Free()
{
	UnregisterRuntimeConsoleBindings(this);
	if (RuntimeSettingsManager::IsCreated())
		RuntimeSettingsManager::Get().UnbindRuntime();
	RuntimeSettingsManager::Destroy();
	ReleaseServices();
	m_LifecycleHooks.RunShutdown();
	m_LifecycleHooks.Clear();
	JobSystem::Get().Shutdown();
	RuntimePathScope::SetStartupRoot({});
}

void Runtime::ReleaseServices()
{
	m_Context = {};
	ReleaseWorldServices();
	Safe_Destroy(m_TimeManager);
	Safe_Destroy(m_InputManager);
	Safe_Destroy(m_LocalizationManager);

	// GPU 리소스를 해제하는 동안 Renderer와 RHI가 살아 있어야 한다.
	if (m_ResourceManager)
		IBLManager::Get().Free();
	Safe_Destroy(m_ResourceManager);
	Safe_Destroy(m_AudioManager);
	ReleaseRenderingServices();
	Safe_Destroy(m_ReflectionRegistry);
}

void Runtime::ReleaseWorldServices()
{
	// 씬 참조와 비동기 파일 작업을 먼저 정리한다.
	if (m_Renderer)
		m_Renderer->ClearAllRenderQueues();
	Safe_Destroy(m_ResourceStreamer);
#if BAM_EDITOR
	Safe_Destroy(m_PickingManager);
#endif

	// 모듈 코드는 씬 정리까지, SystemManager는 모듈 언로드까지 필요하다.
	Safe_Destroy(m_SceneManager);
	Safe_Destroy(m_ModuleManager);
	Safe_Destroy(m_SystemManager);
}

void Runtime::ReleaseRenderingServices()
{
	// 가속 구조 관리자는 메시 정점·인덱스 버퍼 참조를 보유하므로 RHI보다 먼저 해제한다.
	Safe_Destroy(m_RaytracingSceneManager);
	Safe_Destroy(m_LightManager);
	Safe_Destroy(m_SamplerManager);
	Safe_Destroy(m_PipelineManager);
	Safe_Destroy(m_RenderTargetManager);
	Safe_Destroy(m_RenderPassManager);
	Safe_Destroy(m_Renderer);
}
#pragma endregion

#pragma region Loop
void Runtime::FixedUpdate(f32 dt)
{
	SystemManager::Get().FixedUpdate(m_GlobalRegistry, SceneManager::Get().GetActiveScenes(), dt);
	if (m_InputManager) m_InputManager->ConsumeFixedStepActions();
}
void Runtime::Update(f32 dt, bool updateInput, uint8 phaseMask)
{
	if (updateInput) InputManager::Get().Update(dt);
	auto& systems = SystemManager::Get();
#if BAM_EDITOR
	const bool measure = systems.IsUpdateTimingRequested();
	using Clock = std::chrono::steady_clock;
	const auto audioStart = measure ? Clock::now() : Clock::time_point{};
#endif
	AudioManager::Get().Update(dt);
#if BAM_EDITOR
	const auto scenesStart = measure ? Clock::now() : Clock::time_point{};
#endif
	const auto& activeScenes = SceneManager::Get().GetActiveScenes();
#if BAM_EDITOR
	if (measure)
	{
		using Milliseconds = std::chrono::duration<double, std::milli>;
		BAM_LOG(Info, "Engine", "UpdateTiming", "First PIE update: FMOD update={:.2f} ms, active scenes={:.2f} ms",
			Milliseconds(scenesStart - audioStart).count(), Milliseconds(Clock::now() - scenesStart).count());
	}
#endif
	f32 scaledDt = dt;
	m_LifecycleHooks.RunPreUpdate(activeScenes, dt, phaseMask, scaledDt);
	systems.Update(m_GlobalRegistry, activeScenes, scaledDt, phaseMask);
}
void Runtime::LateUpdate(f32 dt)
{
	const auto activeScenes = SceneManager::Get().GetActiveScenes();

	for (Scene* scene : activeScenes)
	{
		if (scene)
			scene->UpdateHierarchyFlags();
	}

	SystemManager::Get().LateUpdate(m_GlobalRegistry, activeScenes, dt);
}
EResult Runtime::Render(f32 dt)
{
	if (m_ResourceManager)
		m_ResourceManager->FlushDeferredDeletes();

	auto& renderer = Renderer::Get();
	auto* rhi = renderer.GetRHI();

	if (!rhi)
		return EResult::Fail;

	rhi->BeginMetricsFrame();
#if BAM_EDITOR
	auto& picking = PickingManager::Get();
	picking.BeginFrame();
#endif

	// 실패로 일찍 반환할 때도 이번 렌더 시도의 통계를 확정합니다.
	const auto finish = [&rhi](EResult result)
		{
#if BAM_EDITOR
			PickingManager::Get().EndFrame(result == EResult::Success);
#endif
			rhi->EndMetricsFrame(result == EResult::Success);
			
			return result;
		};

	const EResult beginResult = renderer.BeginFrame();
	if (IsFailure(beginResult))
	{
		ENGINE_LOG_ERROR("Renderer BeginFrame failed");
		renderer.ClearFrameQueues();
		return finish(beginResult);
	}

	// 업로드를 이번 프레임 명령에 기록하고, 이어지는 제출에서 다음 요청을 모은다.
	if (m_ResourceStreamer) m_ResourceStreamer->Update();

	SystemManager::Get().Submit(m_GlobalRegistry, SceneManager::Get().GetActiveScenes(), dt);

	const EResult renderResult = renderer.Render(dt);
	const EResult endResult = renderer.EndFrame();

	if (IsFailure(renderResult))
		ENGINE_LOG_ERROR("Renderer Render failed");

	if (IsFailure(endResult))
	{
		ENGINE_LOG_ERROR("Renderer EndFrame failed");
		return finish(endResult);
	}

	if (renderResult != EResult::Success)
		return finish(renderResult);

	m_LightManager->Update(dt);

	return finish(EResult::Success);
}
#pragma endregion
