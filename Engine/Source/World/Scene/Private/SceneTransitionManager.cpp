#include "SceneTransitionManager.h"
#include "EngineServiceSlot.h"
#include "SceneManager.h"
#include <archive/JsonArchive.h>
#include <algorithm>

#pragma region Constructor&Destructor
namespace { Engine::EngineServiceSlot<SceneTransitionManager> s_SceneTransitionManagerSlot; }

SceneTransitionManager* SceneTransitionManager::CreateInstance(void* arg)
{
	auto* instance = new SceneTransitionManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void SceneTransitionManager::BindActiveInstance(SceneTransitionManager* instance) noexcept { s_SceneTransitionManagerSlot.Bind(instance); }
void SceneTransitionManager::UnbindActiveInstance(SceneTransitionManager* instance) noexcept { s_SceneTransitionManagerSlot.Unbind(instance); }
SceneTransitionManager* SceneTransitionManager::Create(void* arg) { return s_SceneTransitionManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
SceneTransitionManager& SceneTransitionManager::Get() { return s_SceneTransitionManagerSlot.GetRequired(); }
int32_t SceneTransitionManager::Destroy() { return s_SceneTransitionManagerSlot.DestroyActive(); }
bool SceneTransitionManager::IsCreated() noexcept { return s_SceneTransitionManagerSlot.IsBound(); }

EResult SceneTransitionManager::Initialize(void* /*arg*/)
{
	ResetTransitionState();
	return EResult::Success;
}

void SceneTransitionManager::Free()
{
	ResetTransitionState();
}
#pragma endregion

#pragma region Transition API
EResult SceneTransitionManager::TransitionToScene(
	const std::filesystem::path& scenePath,
	f32 fadeOutDuration,
	f32 fadeInDuration,
	TransitionCallback onBeforeLoad,
	TransitionCallback onAfterLoad)
{
	if (scenePath.empty())
	{
		ENGINE_LOG_WARN("SceneTransitionManager::TransitionToScene failed: scenePath is empty.");
		return EResult::InvalidArgument;
	}

	if (IsTransitioning())
	{
		ENGINE_LOG_WARN("SceneTransitionManager::TransitionToScene ignored: transition already in progress (target={}).",
			m_TargetScenePath.string());
		return EResult::Fail;
	}

	m_TargetScenePath = scenePath;
	m_FadeOutDuration = std::max(0.0f, fadeOutDuration);
	m_FadeInDuration = std::max(0.0f, fadeInDuration);
	m_StateElapsed = 0.0f;
	m_OnBeforeLoad = std::move(onBeforeLoad);
	m_OnAfterLoad = std::move(onAfterLoad);

	if (m_FadeOutDuration <= 0.0f)
	{
		m_FadeAlpha = 1.0f;
		m_State = ESceneTransitionState::Loading;
	}
	else
	{
		m_FadeAlpha = 0.0f;
		m_State = ESceneTransitionState::FadingOut;
	}

	return EResult::Success;
}

void SceneTransitionManager::Update(f32 deltaTime)
{
	if (m_State == ESceneTransitionState::Idle)
		return;

	const f32 dt = std::max(0.0f, deltaTime);

	if (m_State == ESceneTransitionState::FadingOut)
	{
		if (m_FadeOutDuration <= 0.0f)
		{
			m_FadeAlpha = 1.0f;
			m_State = ESceneTransitionState::Loading;
		}
		else
		{
			m_StateElapsed += dt;
			m_FadeAlpha = std::clamp(m_StateElapsed / m_FadeOutDuration, 0.0f, 1.0f);
			if (m_StateElapsed >= m_FadeOutDuration)
			{
				m_FadeAlpha = 1.0f;
				m_State = ESceneTransitionState::Loading;
			}
			else
			{
				return;
			}
		}
	}

	if (m_State == ESceneTransitionState::Loading)
	{
		ExecuteLoad();
		return;
	}

	if (m_State == ESceneTransitionState::FadingIn)
	{
		if (m_FadeInDuration <= 0.0f)
		{
			ResetTransitionState();
			return;
		}

		m_StateElapsed += dt;
		m_FadeAlpha = std::clamp(1.0f - (m_StateElapsed / m_FadeInDuration), 0.0f, 1.0f);
		if (m_StateElapsed >= m_FadeInDuration)
		{
			ResetTransitionState();
		}
	}
}
#pragma endregion

#pragma region Internal
f32 SceneTransitionManager::GetProgress() const
{
	switch (m_State)
	{
	case ESceneTransitionState::Loading:
		if (!m_LoadStarted || !SceneManager::IsCreated() || !SceneManager::Get().HasTransitionLoad())
			return 0.0f;
		return SceneManager::Get().GetAsyncLoadProgress();
	case ESceneTransitionState::FadingIn:
		return 1.0f;
	default:
		return 0.0f;
	}
}

void SceneTransitionManager::ExecuteLoad()
{
	if (!SceneManager::IsCreated())
	{
		ENGINE_LOG_ERROR("SceneTransitionManager::ExecuteLoad failed: SceneManager is not created (target={}).",
			m_TargetScenePath.string());
		ResetTransitionState();
		return;
	}

	auto& scenes = SceneManager::Get();
	if (!m_LoadStarted)
	{
		// 첫 프레임: 파일 읽기만 백그라운드로 시작한다. 이후 프레임은 Loading 상태를 유지하며 완료를 기다린다.
		TransitionCallback beforeCallback = std::move(m_OnBeforeLoad);
		m_OnBeforeLoad = nullptr;
		if (beforeCallback)
		{
			beforeCallback();
		}

		const EResult beginResult = scenes.BeginTransitionLoad(m_TargetScenePath.wstring());
		if (beginResult != EResult::Success)
		{
			ENGINE_LOG_ERROR("SceneTransitionManager::ExecuteLoad failed: BeginAsyncLoadScene returned {} (target={}).",
				static_cast<int32>(beginResult), m_TargetScenePath.string());
			ResetTransitionState();
			return;
		}
		m_LoadStarted = true;
		return;
	}

	// 외부 취소 직후 시작된 다른 로드를 진행하거나 완료 콜백을 잘못 호출하지 않는다.
	if (!scenes.HasTransitionLoad())
	{
		ResetTransitionState();
		return;
	}

	switch (scenes.StepAsyncLoadScene())
	{
	case EAsyncSceneLoadState::Completed:
		break;
	case EAsyncSceneLoadState::Idle:
	case EAsyncSceneLoadState::Failed:
		// Idle은 외부에서 로드가 취소된 경우다.
		ENGINE_LOG_ERROR("SceneTransitionManager::ExecuteLoad failed: async scene load did not complete (target={}).",
			m_TargetScenePath.string());
		ResetTransitionState();
		return;
	default:
		return;
	}

	m_LoadStarted = false;
	TransitionCallback afterCallback = std::move(m_OnAfterLoad);
	m_OnAfterLoad = nullptr;
	if (afterCallback)
	{
		afterCallback();
	}

	if (m_FadeInDuration <= 0.0f)
	{
		ResetTransitionState();
		return;
	}

	m_StateElapsed = 0.0f;
	m_FadeAlpha = 1.0f;
	m_State = ESceneTransitionState::FadingIn;
}

void SceneTransitionManager::ResetTransitionState()
{
	if (m_LoadStarted && SceneManager::IsCreated() && SceneManager::Get().HasTransitionLoad())
		SceneManager::Get().CancelAsyncLoadScene();
	m_LoadStarted = false;
	m_State = ESceneTransitionState::Idle;
	m_TargetScenePath.clear();
	m_FadeOutDuration = 0.0f;
	m_FadeInDuration = 0.0f;
	m_StateElapsed = 0.0f;
	m_FadeAlpha = 0.0f;
	m_OnBeforeLoad = nullptr;
	m_OnAfterLoad = nullptr;
}
#pragma endregion
