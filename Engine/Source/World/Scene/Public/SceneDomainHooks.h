#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Scene.h"
#include "Types.h"
#include <cstddef>
#include <entt/entity/registry.hpp>
#include <span>
#include <typeindex>
#include <vector>

BEGIN(Engine)

struct LegacySkyCloudRecord
{
	entt::entity Entity = entt::null;
	bool Enabled = false;
	f32 Coverage = 0.45f;
	f32 Density = 0.8f;
	f32 Speed = 0.03f;
	f32 Altitude = 2500.0f;
};

struct SceneNavigationHooks
{
	void (*OnSceneDestroyed)(const Scene* scene) = nullptr;
	void (*RestoreSceneNavigation)(Scene& scene) = nullptr;
};

struct SceneRenderArchiveHooks
{
	bool (*IsSkyAtmosphereType)(const std::type_index& type) = nullptr;
	void (*MigrateLegacySkyClouds)(entt::registry& world, const std::vector<LegacySkyCloudRecord>& clouds, const entt::registry* targetWorld) = nullptr;
	bool (*HasDefaultBRDFLUT)() = nullptr;
};

struct SceneUIHierarchyHooks
{
	bool (*IsUIEntity)(const entt::registry& world, entt::entity entity) = nullptr;
	bool (*CanLinkUIHierarchy)(const entt::registry& world, entt::entity child, entt::entity parent) = nullptr;
	EntityReparentResult (*ReparentUIEntities)(
		Scene& scene,
		entt::registry& world,
		std::span<const entt::entity> roots,
		entt::entity target,
		std::size_t parentDepth,
		std::size_t maxDepth) = nullptr;
};

// World 모듈이 상위 도메인(Navigation/Render/UI/Animation/Timeline) 헤더를 직접 포함하지 않고
// 역의존성 훅으로 위임할 수 있게 하는 정적 서비스 바인딩 레지스트리.
class ENGINE_API SceneDomainHooks final
{
public:
	using SceneOpenedCallback = void (*)(Scene& scene);

	static void SetNavigationHooks(const SceneNavigationHooks& hooks) noexcept;
	[[nodiscard]] static const SceneNavigationHooks& GetNavigationHooks() noexcept;

	static void SetRenderArchiveHooks(const SceneRenderArchiveHooks& hooks) noexcept;
	[[nodiscard]] static const SceneRenderArchiveHooks& GetRenderArchiveHooks() noexcept;

	static void SetUIHierarchyHooks(const SceneUIHierarchyHooks& hooks) noexcept;
	[[nodiscard]] static const SceneUIHierarchyHooks& GetUIHierarchyHooks() noexcept;

	static void RegisterSceneOpenedHook(const void* owner, SceneOpenedCallback callback);
	static void UnregisterSceneOpenedHook(const void* owner);
	static void InvokeSceneOpenedHooks(Scene& scene);
};

END
