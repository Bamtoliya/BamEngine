#pragma once

#include "Base.h"
#include "EngineContext.h"
#include "RendererDesc.h"
#include "RuntimeLifecycleHooks.h"
#include "SystemPhase.h"
#include "PlatformPath.h"
#include <entt/entity/registry.hpp>
#include <utility>

BEGIN(Engine)
class AudioManager;
class InputManager;
class LightManager;
class LocalizationManager;
class ModuleManager;
class PickingManager;
class PipelineManager;
class RaytracingSceneManager;
class ReflectionRegistry;
class RenderPassManager;
class RenderTargetManager;
class Renderer;
class ResourceManager;
class ResourceStreamer;
class RuntimeSettingsManager;
class SamplerManager;
class SceneManager;
class SystemManager;
class TimeManager;

typedef struct RuntimeCreateInfo
{
	RendererDesc RendererDesc;

	// 호스트가 결정하여 엔진에 전달하는 경로들 (엔진 독립성 유지)
	std::filesystem::path ProjectRoot;
	std::filesystem::path AssetRoot = "Resources";
	std::filesystem::path EngineResourceRoot = "Engine/Resources";
} RUNTIMEDESC;

class ENGINE_API Runtime : public Base
{
	DECLARE_SINGLETON(Runtime)
#pragma region Constructor&Destructor
private:
	Runtime() {}
	virtual ~Runtime() = default;
	EResult Initialize(void* arg = nullptr);
	void ConfigurePaths(const RUNTIMEDESC& desc);
	void SyncContext();
	void ReleaseServices();
	void ReleaseWorldServices();
	void ReleaseRenderingServices();
	template<typename T, typename... Args>
	static bool CreateOwnedService(T*& target, Args&&... args)
	{
		target = T::CreateInstance(std::forward<Args>(args)...);
		if (!target)
			return false;
		T::BindActiveInstance(target);
		return true;
	}
	template<typename T>
	static void ReleaseOwnedService(T*& ptr)
	{
		if (!ptr)
			return;
		T* raw = ptr;
		ptr = nullptr;
		if (raw->Release() == 0)
			T::UnbindActiveInstance(raw);
	}
public:
	virtual void Free() override;
#pragma endregion

#pragma region Context & Lifecycle Hooks
public:
	[[nodiscard]] const EngineContext& GetContext() const noexcept { return m_Context; }
	RuntimeHookHandle RegisterPreUpdateHook(RuntimePreUpdateHook hook) { return m_LifecycleHooks.RegisterPreUpdate(std::move(hook)); }
	bool UnregisterPreUpdateHook(RuntimeHookHandle handle) { return m_LifecycleHooks.UnregisterPreUpdate(handle); }
	RuntimeHookHandle RegisterShutdownHook(RuntimeShutdownHook hook) { return m_LifecycleHooks.RegisterShutdown(std::move(hook)); }
	bool UnregisterShutdownHook(RuntimeHookHandle handle) { return m_LifecycleHooks.UnregisterShutdown(handle); }
#pragma endregion

#pragma region Loop
public:
	// 호스트가 고정 스텝의 크기와 실행 횟수를 결정합니다.
	void FixedUpdate(f32 dt);
	// 호스트에서 입력을 먼저 갱신했다면 같은 입력 샘플을 재사용합니다.
	void Update(f32 dt, bool updateInput = true, uint8 phaseMask = static_cast<uint8>(ESystemPhase::All));
	void LateUpdate(f32 dt);
	EResult Render(f32 dt);
	void SetRenderThreadEnabled(bool enabled);
	bool IsRenderThreadEnabled() const noexcept;
	void FlushRenderThread();
#pragma endregion

#pragma region Paths
public:
	const std::filesystem::path& GetProjectRoot() const { return m_ProjectRoot; }
	const std::filesystem::path& GetAssetRoot() const { return m_AssetRoot; }
	const std::filesystem::path& GetEngineResourceRoot() const { return m_EngineResourceRoot; }
	// 상대 경로를 주입받은 ProjectRoot 기준 절대 경로로 안전하게 결합
	std::filesystem::path ResolveProjectRelativePath(const std::filesystem::path& relativePath) const
	{
		if (relativePath.is_absolute()) return PlatformPath::Normalize(relativePath);
		return PlatformPath::Normalize(m_ProjectRoot / relativePath);
	}
#pragma endregion


#pragma region Variables
private:
	entt::registry m_GlobalRegistry;
	ReflectionRegistry* m_ReflectionRegistry = { nullptr };
	TimeManager* m_TimeManager = { nullptr };
	InputManager* m_InputManager = { nullptr };
	Renderer* m_Renderer = { nullptr };
	RenderPassManager* m_RenderPassManager = { nullptr };
	RenderTargetManager* m_RenderTargetManager = { nullptr };
	PipelineManager* m_PipelineManager = { nullptr };
	SamplerManager* m_SamplerManager = { nullptr };
	LightManager* m_LightManager = { nullptr };
	RaytracingSceneManager* m_RaytracingSceneManager = { nullptr };
	ResourceManager* m_ResourceManager = { nullptr };
	ResourceStreamer* m_ResourceStreamer = { nullptr };
	SceneManager* m_SceneManager = { nullptr };
	SystemManager* m_SystemManager = { nullptr };
	LocalizationManager* m_LocalizationManager = { nullptr };
	PickingManager* m_PickingManager = { nullptr };
	AudioManager* m_AudioManager = { nullptr };
	ModuleManager* m_ModuleManager = { nullptr };
	RuntimeSettingsManager* m_RuntimeSettingsManager = { nullptr };
	bool m_OwnsRuntimeSettings = false;
	uint64 m_RenderFrameCounter = 0u;
private:
	std::filesystem::path m_ProjectRoot;
	std::filesystem::path m_AssetRoot;
	std::filesystem::path m_EngineResourceRoot;
	EngineContext m_Context;
	RuntimeLifecycleHooks m_LifecycleHooks;
#pragma endregion
};

END
