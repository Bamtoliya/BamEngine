#pragma once

#include "Base.h"
#include <filesystem>
#include <functional>

BEGIN(Engine)

enum class ESceneTransitionState : uint8
{
	Idle = 0,
	FadingOut,
	Loading,
	FadingIn
};

class ENGINE_API SceneTransitionManager : public Base
{
#pragma region Constructor&Destructor
	NO_COPY(SceneTransitionManager)
private:
	friend class Runtime;
	static SceneTransitionManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(SceneTransitionManager* instance) noexcept;
	static void UnbindActiveInstance(SceneTransitionManager* instance) noexcept;
public:
	static SceneTransitionManager* Create(void* arg = nullptr);
	static SceneTransitionManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
protected:
	SceneTransitionManager() = default;
	virtual ~SceneTransitionManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Transition API
public:
	using TransitionCallback = std::function<void()>;

	EResult TransitionToScene(
		const std::filesystem::path& scenePath,
		f32 fadeOutDuration = 0.5f,
		f32 fadeInDuration = 0.5f,
		TransitionCallback onBeforeLoad = nullptr,
		TransitionCallback onAfterLoad = nullptr);

	void Update(f32 deltaTime);

	void SetFadeColor(const vec4& color) { m_FadeColor = color; }

	[[nodiscard]] f32 GetFadeAlpha() const { return m_FadeAlpha; }
	[[nodiscard]] const vec4& GetFadeColor() const { return m_FadeColor; }
	[[nodiscard]] bool IsTransitioning() const { return m_State != ESceneTransitionState::Idle; }
	[[nodiscard]] ESceneTransitionState GetState() const { return m_State; }
	[[nodiscard]] const std::filesystem::path& GetTargetScenePath() const { return m_TargetScenePath; }
	// 0~1. 전환 전·페이드 아웃 중 0, 로드 중에는 SceneManager의 단계 기반 값, 페이드 인 중 1이다. 로딩 화면은 게임이 이 값과
	// GetState를 읽어 그린다. 엔진은 문구나 진행 바를 그리지 않는다.
	[[nodiscard]] f32 GetProgress() const;
#pragma endregion

#pragma region Internal
private:
	void ExecuteLoad();
	void ResetTransitionState();
#pragma endregion

#pragma region Variable
private:
	ESceneTransitionState m_State = ESceneTransitionState::Idle;
	std::filesystem::path m_TargetScenePath;
	f32 m_FadeOutDuration = 0.0f;
	f32 m_FadeInDuration = 0.0f;
	f32 m_StateElapsed = 0.0f;
	f32 m_FadeAlpha = 0.0f;
	vec4 m_FadeColor = vec4(0.0f, 0.0f, 0.0f, 1.0f);
	TransitionCallback m_OnBeforeLoad;
	TransitionCallback m_OnAfterLoad;
	bool m_LoadStarted = false;
#pragma endregion
};

END
