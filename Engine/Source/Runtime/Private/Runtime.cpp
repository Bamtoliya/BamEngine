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

	const auto createSingleton = []<typename T, typename... Args>(T*& target, Args&&... args)
	{
		target = T::Create(std::forward<Args>(args)...);
		return target != nullptr;
	};

	const auto createOwnedService = []<typename T, typename... Args>(T*& target, Args&&... args)
	{
		target = T::CreateInstance(std::forward<Args>(args)...);
		if (!target)
			return false;
		T::BindActiveInstance(target);
		return true;
	};

	if (!createSingleton(m_ReflectionRegistry)) return fail("ReflectionRegistry");
	if (!createOwnedService(m_ModuleManager)) return fail("ModuleManager");
	if (!createOwnedService(m_TimeManager)) return fail("TimeManager");
	if (!createOwnedService(m_InputManager)) return fail("InputManager");
	if (!createOwnedService(m_AudioManager)) return fail("AudioManager");
	if (!createSingleton(m_ResourceManager)) return fail("ResourceManager");
	if (!createOwnedService(m_ResourceStreamer)) return fail("ResourceStreamer");
	if (!createOwnedService(m_SceneManager)) return fail("SceneManager");
	if (!createOwnedService(m_SystemManager)) return fail("SystemManager");
	if (!createSingleton(m_LocalizationManager)) return fail("LocalizationManager");
	if (!createOwnedService(m_RenderTargetManager)) return fail("RenderTargetManager");
	if (!createOwnedService(m_RenderPassManager)) return fail("RenderPassManager");

	if (!createOwnedService(m_Renderer, &rendererDesc)) return fail("Renderer");

	PipelineManagerDesc pipelineDesc = {};
	pipelineDesc.rhi = m_Renderer->GetRHI();
	if (!createOwnedService(m_PipelineManager, &pipelineDesc)) return fail("PipelineManager");

	if (!createOwnedService(m_SamplerManager, m_Renderer->GetRHI())) return fail("SamplerManager");

	LightManagerDesc lightDesc = {};
	lightDesc.RHI = m_Renderer->GetRHI();
	if (!createOwnedService(m_LightManager, &lightDesc)) return fail("LightManager");

	RaytracingSceneManagerDesc raytracingDesc = {};
	raytracingDesc.RHI = m_Renderer->GetRHI();
	if (!createOwnedService(m_RaytracingSceneManager, &raytracingDesc)) return fail("RaytracingSceneManager");

#if BAM_EDITOR
	if (!createOwnedService(m_PickingManager)) return fail("PickingManager");
#endif

	if (RuntimeSettingsManager::IsCreated())
	{
		m_RuntimeSettingsManager = &RuntimeSettingsManager::Get();
		m_OwnsRuntimeSettings = false;
	}
	else if (createOwnedService(m_RuntimeSettingsManager))
	{
		m_OwnsRuntimeSettings = true;
	}
	if (m_RuntimeSettingsManager)
		m_RuntimeSettingsManager->BindRuntime(m_TimeManager, m_LocalizationManager, m_AudioManager, m_Renderer->GetRHI());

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
	m_Context.RuntimeSettings = m_RuntimeSettingsManager;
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

namespace
{
	template<typename T>
	void ReleaseOwnedService(T*& ptr)
	{
		if (!ptr)
			return;
		T* raw = ptr;
		ptr = nullptr;
		if (raw->Release() == 0)
			T::UnbindActiveInstance(raw);
	}
}

void Runtime::Free()
{
	UnregisterRuntimeConsoleBindings(this);
	if (m_RuntimeSettingsManager)
		m_RuntimeSettingsManager->UnbindRuntime();
	if (m_OwnsRuntimeSettings)
	{
		ReleaseOwnedService(m_RuntimeSettingsManager);
		m_OwnsRuntimeSettings = false;
	}
	else
	{
		m_RuntimeSettingsManager = nullptr;
		RuntimeSettingsManager::Destroy();
	}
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
	ReleaseOwnedService(m_TimeManager);
	ReleaseOwnedService(m_InputManager);
	Safe_Destroy(m_LocalizationManager);

	// GPU 리소스를 해제하는 동안 Renderer와 RHI가 살아 있어야 한다.
	if (m_ResourceManager)
		IBLManager::Get().Free();
	Safe_Destroy(m_ResourceManager);
	ReleaseOwnedService(m_AudioManager);
	ReleaseRenderingServices();
	Safe_Destroy(m_ReflectionRegistry);
}

void Runtime::ReleaseWorldServices()
{
	// 씬 참조, 비동기 파일 작업, 파이프라인된 Render Thread 작업을 먼저 정리한다.
	if (m_Renderer)
	{
		m_Renderer->FlushRenderThread();
		m_Renderer->ClearAllRenderQueues();
	}
	ReleaseOwnedService(m_ResourceStreamer);
#if BAM_EDITOR
	ReleaseOwnedService(m_PickingManager);
#endif

	// 모듈 코드는 씬 정리까지, SystemManager는 모듈 언로드까지 필요하다.
	ReleaseOwnedService(m_SceneManager);
	ReleaseOwnedService(m_ModuleManager);
	ReleaseOwnedService(m_SystemManager);
}

void Runtime::ReleaseRenderingServices()
{
	// 가속 구조 관리자는 메시 정점·인덱스 버퍼 참조를 보유하므로 RHI보다 먼저 해제한다.
	ReleaseOwnedService(m_RaytracingSceneManager);
	ReleaseOwnedService(m_LightManager);
	ReleaseOwnedService(m_SamplerManager);
	ReleaseOwnedService(m_PipelineManager);
	ReleaseOwnedService(m_RenderTargetManager);
	ReleaseOwnedService(m_RenderPassManager);
	ReleaseOwnedService(m_Renderer);
}
#pragma endregion

#pragma region Loop
void Runtime::FixedUpdate(f32 dt)
{
	m_SystemManager->FixedUpdate(m_GlobalRegistry, m_SceneManager->GetActiveScenes(), dt);
	if (m_InputManager) m_InputManager->ConsumeFixedStepActions();
}
void Runtime::Update(f32 dt, bool updateInput, uint8 phaseMask)
{
	if (updateInput && m_InputManager) m_InputManager->Update(dt);
	auto& systems = *m_SystemManager;
#if BAM_EDITOR
	const bool measure = systems.IsUpdateTimingRequested();
	using Clock = std::chrono::steady_clock;
	const auto audioStart = measure ? Clock::now() : Clock::time_point{};
#endif
	if (m_AudioManager) m_AudioManager->Update(dt);
#if BAM_EDITOR
	const auto scenesStart = measure ? Clock::now() : Clock::time_point{};
#endif
	if (m_SceneManager) m_SceneManager->StepAdditiveSceneStreaming();
	const auto& activeScenes = m_SceneManager->GetActiveScenes();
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
	const auto activeScenes = m_SceneManager->GetActiveScenes();

	for (Scene* scene : activeScenes)
	{
		if (scene)
			scene->UpdateHierarchyFlags();
	}

	m_SystemManager->LateUpdate(m_GlobalRegistry, activeScenes, dt);
}
void Runtime::SetRenderThreadEnabled(bool enabled)
{
	if (m_Renderer)
		m_Renderer->SetRenderThreadEnabled(enabled);
}

bool Runtime::IsRenderThreadEnabled() const noexcept
{
	return m_Renderer ? m_Renderer->IsRenderThreadEnabled() : false;
}

void Runtime::FlushRenderThread()
{
	if (m_Renderer)
		m_Renderer->FlushRenderThread();
}

EResult Runtime::Render(f32 dt)
{
	if (!m_Renderer)
		return EResult::Fail;

	auto& renderer = *m_Renderer;
	auto* rhi = renderer.GetRHI();
	if (!rhi)
		return EResult::Fail;

	const uint64 frameIndex = ++m_RenderFrameCounter;
	const f64 totalTime = m_TimeManager ? m_TimeManager->GetTotalTime() : 0.0;
	const auto& activeScenes = m_SceneManager->GetActiveScenes();
	const auto beginFrameHooks = [this, rhi]()
	{
		rhi->BeginMetricsFrame();
#if BAM_EDITOR
		if (m_PickingManager) m_PickingManager->BeginFrame();
#endif
	};
	const auto finishFrameHooks = [this, rhi](EResult result)
	{
#if BAM_EDITOR
		if (m_PickingManager) m_PickingManager->EndFrame(result == EResult::Success);
#endif
		rhi->EndMetricsFrame(result == EResult::Success);
		return result;
	};

	// ── 비동기 1프레임 파이프라이닝 경로 (Game Thread 추출 <-> Render Thread 실행) ──
	if (renderer.IsRenderThreadEnabled())
	{
		m_SystemManager->Submit(m_GlobalRegistry, activeScenes, dt);

		auto& snapshots = renderer.GetSnapshotBuffers();
		RenderSceneSnapshot& writeSnap = snapshots.BeginExtract(frameIndex, dt, totalTime);
		renderer.CaptureFrameSnapshot(writeSnap, frameIndex, dt, totalTime, activeScenes);
		const RenderSceneSnapshot* publishedSnap = snapshots.EndExtract();

		renderer.EnqueueRenderThreadFrame(
			publishedSnap,
			[this, &renderer, beginFrameHooks, finishFrameHooks](const RenderSceneSnapshot&) -> EResult
			{
				auto& snapshotBuffers = renderer.GetSnapshotBuffers();
				const RenderSceneSnapshot* activeSnap = snapshotBuffers.AcquireForRender();
				if (!activeSnap)
					return EResult::Fail;

				struct ScopedSnapshotRelease
				{
					DoubleBufferedRenderSnapshot& Buffers;
					const RenderSceneSnapshot* Snapshot;
					~ScopedSnapshotRelease() { Buffers.ReleaseFromRender(Snapshot); }
				} releaseGuard{ snapshotBuffers, activeSnap };

				if (m_ResourceManager)
					m_ResourceManager->FlushDeferredDeletes();

				beginFrameHooks();

				const EResult beginResult = renderer.BeginFrame();
				if (IsFailure(beginResult))
				{
					ENGINE_LOG_ERROR("Renderer BeginFrame failed (RenderThread)");
					renderer.ClearFrameQueues();
					return finishFrameHooks(beginResult);
				}

				if (m_ResourceStreamer)
					m_ResourceStreamer->Update();

				const EResult renderResult = renderer.RenderSnapshot(*activeSnap);
				const EResult endResult = renderer.EndFrame();

				if (IsFailure(renderResult))
					ENGINE_LOG_ERROR("Renderer RenderSnapshot failed (RenderThread)");

				if (IsFailure(endResult))
				{
					ENGINE_LOG_ERROR("Renderer EndFrame failed (RenderThread)");
					return finishFrameHooks(endResult);
				}

				if (renderResult != EResult::Success)
					return finishFrameHooks(renderResult);

				if (m_LightManager)
					m_LightManager->Update(activeSnap->DeltaTime);

				return finishFrameHooks(EResult::Success);
			});

		return renderer.GetLastAsyncFrameResult();
	}

	// ── 단일 스레드 동기 폴백 경로 (헤드리스 체크·에디터 호환·Emscripten) ──
	if (m_ResourceManager)
		m_ResourceManager->FlushDeferredDeletes();

	beginFrameHooks();

	const EResult beginResult = renderer.BeginFrame();
	if (IsFailure(beginResult))
	{
		ENGINE_LOG_ERROR("Renderer BeginFrame failed");
		renderer.ClearAllRenderQueues();
		return finishFrameHooks(beginResult);
	}

	// 업로드를 이번 프레임 명령에 기록하고, 이어지는 제출에서 다음 요청을 모은다.
	if (m_ResourceStreamer) m_ResourceStreamer->Update();

	m_SystemManager->Submit(m_GlobalRegistry, activeScenes, dt);

	auto& snapshots = renderer.GetSnapshotBuffers();
	RenderSceneSnapshot& writeSnap = snapshots.BeginExtract(frameIndex, dt, totalTime);
	renderer.CaptureFrameSnapshot(writeSnap, frameIndex, dt, totalTime, activeScenes);
	(void)snapshots.EndExtract();
	const RenderSceneSnapshot* activeSnap = snapshots.AcquireForRender();

	const EResult renderResult = activeSnap ? renderer.RenderSnapshot(*activeSnap) : EResult::Fail;
	const EResult endResult = renderer.EndFrame();
	snapshots.ReleaseFromRender(activeSnap);

	if (IsFailure(renderResult))
		ENGINE_LOG_ERROR("Renderer Render failed");

	if (IsFailure(endResult))
	{
		ENGINE_LOG_ERROR("Renderer EndFrame failed");
		return finishFrameHooks(endResult);
	}

	if (renderResult != EResult::Success)
		return finishFrameHooks(renderResult);

	m_LightManager->Update(dt);

	return finishFrameHooks(EResult::Success);
}
#pragma endregion
