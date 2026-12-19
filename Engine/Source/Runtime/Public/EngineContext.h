#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include <entt/entity/fwd.hpp>
#include <filesystem>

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

// Runtime이 생성·소유하는 핵심 엔진 서비스와 경로에 대한 non-owning 조회 컨텍스트.
// Runtime::Initialize 성공 시 채워지고, Runtime::ReleaseServices 시작 시 초기화된다.
struct ENGINE_API EngineContext
{
	entt::registry* GlobalRegistry = nullptr;
	ReflectionRegistry* Reflection = nullptr;
	ModuleManager* Modules = nullptr;
	TimeManager* Time = nullptr;
	InputManager* Input = nullptr;
	AudioManager* Audio = nullptr;
	ResourceManager* Resources = nullptr;
	ResourceStreamer* Streamer = nullptr;
	SceneManager* Scenes = nullptr;
	SystemManager* Systems = nullptr;
	LocalizationManager* Localization = nullptr;
	RenderTargetManager* RenderTargets = nullptr;
	RenderPassManager* RenderPasses = nullptr;
	Renderer* RendererService = nullptr;
	PipelineManager* Pipelines = nullptr;
	SamplerManager* Samplers = nullptr;
	LightManager* Lights = nullptr;
	RaytracingSceneManager* Raytracing = nullptr;
	PickingManager* Picking = nullptr;
	RuntimeSettingsManager* RuntimeSettings = nullptr;

	const std::filesystem::path* ProjectRoot = nullptr;
	const std::filesystem::path* AssetRoot = nullptr;
	const std::filesystem::path* EngineResourceRoot = nullptr;

	bool Initialized = false;

	[[nodiscard]] bool IsValid() const noexcept { return Initialized; }
};

END
