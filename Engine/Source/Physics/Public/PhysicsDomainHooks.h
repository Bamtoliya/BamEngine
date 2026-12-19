#pragma once

#include "BoundingBox.h"
#include "Engine_API.h"
#include "HitResult.h"
#include "Macro.h"
#include "PhysicsSystem.h"
#include "Ray.h"
#include "ResourceHandle.h"
#include "Types.h"
#include <entt/entity/registry.hpp>
#include <functional>
#include <optional>
#include <vector>

BEGIN(Engine)

class Mesh;
struct CharacterControllerComponent;

// 지형은 콜라이더가 아니라 높이맵이므로, 도형을 중심 + 반축 + 반지름으로 표현해 표면 평면과의 겹침을 구한다.
struct TerrainProbeShape
{
	vec3 center{ 0.0f };
	vec3 axes[3]{ vec3(0.0f), vec3(0.0f), vec3(0.0f) };
	f32 radius = 0.0f;

	f32 Extent(const vec3& n) const
	{
		return std::abs(glm::dot(axes[0], n)) + std::abs(glm::dot(axes[1], n)) + std::abs(glm::dot(axes[2], n)) + radius;
	}

	BoundingBox Bounds() const
	{
		const vec3 extent = glm::abs(axes[0]) + glm::abs(axes[1]) + glm::abs(axes[2]) + vec3(radius);
		return BoundingBox(center - extent, center + extent);
	}
};

struct PhysicsWaterSample
{
	f32 Height = 0.0f;
	vec3 Normal{ 0.0f, 1.0f, 0.0f };
	vec3 Velocity{ 0.0f };
	vec2 RestOffset{ 0.0f };
};

struct PhysicsAnimatorHooks
{
	void (*UpdateCharacterAnimator)(
		entt::registry& world,
		entt::entity entity,
		const CharacterControllerComponent& kcc,
		bool justJumped) = nullptr;
};

struct PhysicsRenderHooks
{
	bool (*SampleSceneWindDirection)(const entt::registry& world, vec2& outDirection) = nullptr;
	bool (*RaycastMeshHandle)(
		const ResourceHandle<Mesh>& meshHandle,
		const Ray& ray,
		const mat4& worldMatrix,
		HitResult& outHit,
		f32 maxDistance) = nullptr;
};

struct PhysicsTerrainHooks
{
	bool (*IsTerrainEntity)(const entt::registry& world, entt::entity entity) = nullptr;
	bool (*RaycastTerrain)(
		const entt::registry& world,
		const Ray& ray,
		f32 maxDistance,
		entt::entity ignoreEntity,
		SceneRaycastHit& outHit) = nullptr;
	void (*RaycastTerrainAll)(
		const entt::registry& world,
		const Ray& ray,
		f32 maxDistance,
		entt::entity ignoreEntity,
		std::vector<SceneRaycastHit>& outHits) = nullptr;
	void (*ForEachTerrainSweepHit)(
		const entt::registry& world,
		const TerrainProbeShape& shape,
		const vec3& dir,
		f32 maxDist,
		entt::entity ignoreEntity,
		const std::function<void(entt::entity, const HitResult&)>& onHit) = nullptr;
	void (*AppendTerrainOverlaps)(
		const entt::registry& world,
		const TerrainProbeShape& shape,
		entt::entity ignoreEntity,
		std::vector<SceneOverlapHit>& outResults) = nullptr;
	void (*ForEachTerrainContact)(
		const entt::registry& world,
		const BoundingBox& proxyWorldAABB,
		const TerrainProbeShape& probe,
		bool collectAllContacts,
		const std::function<void(entt::entity, const HitResult&, const std::vector<HitResult>&)>& onContact) = nullptr;
	bool (*SampleWaterAt)(
		const entt::registry& world,
		f32 worldX,
		f32 worldZ,
		f32 time,
		PhysicsWaterSample& outSample) = nullptr;
};

struct PhysicsTilemapHooks
{
	std::optional<f32> (*FindOneWayTileLanding)(
		entt::registry& world,
		entt::entity entity,
		const vec2& boundsMin,
		const vec2& boundsMax,
		const vec2& displacement) = nullptr;
};

class ENGINE_API PhysicsDomainHooks final
{
public:
	static void SetAnimatorHooks(const PhysicsAnimatorHooks& hooks) noexcept;
	[[nodiscard]] static const PhysicsAnimatorHooks& GetAnimatorHooks() noexcept;

	static void SetRenderHooks(const PhysicsRenderHooks& hooks) noexcept;
	[[nodiscard]] static const PhysicsRenderHooks& GetRenderHooks() noexcept;

	static void SetTerrainHooks(const PhysicsTerrainHooks& hooks) noexcept;
	[[nodiscard]] static const PhysicsTerrainHooks& GetTerrainHooks() noexcept;

	static void SetTilemapHooks(const PhysicsTilemapHooks& hooks) noexcept;
	[[nodiscard]] static const PhysicsTilemapHooks& GetTilemapHooks() noexcept;
};

END
