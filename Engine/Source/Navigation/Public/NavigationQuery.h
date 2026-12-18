#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "NavMesh.h"
#include "NavGrid.h"
#include <entt/entity/entity.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>

BEGIN(Engine)

class Scene;

enum class ENavigationBackend : uint8
{
	Auto = 0,
	NavMesh3D = 1,
	NavGridXZ = 2,
	NavGridXY2D = 3
};

enum class ENavigationQueryStatus : uint8
{
	Success = 0,
	InvalidInput,
	NoNavigationData,
	IncompatibleProfile,
	StartOffNav,
	GoalOffNav,
	PathNotFound
};

enum class ENavigationMovementBackend : uint8
{
	Auto = 0,
	TransformDirect,
	ColliderSweepSlide,
	RigidBodyVelocity,
	RigidBody2DVelocity,
	CharacterController
};

struct ENGINE_API NavigationProfile
{
	f32 agentRadius = 0.4f;
	f32 agentHeight = 1.8f;
	f32 maxStepHeight = 0.5f;
	f32 maxSlopeDegrees = 45.0f;
	bool checkCompatibility = false;
	bool is2D = false;
};

struct ENGINE_API NavigationProfileOverride
{
	std::optional<f32> agentRadius;
	std::optional<f32> agentHeight;
	std::optional<f32> maxStepHeight;
	std::optional<f32> maxSlopeDegrees;
	std::optional<bool> checkCompatibility;
};

struct ENGINE_API NavigationCompatibilityResult
{
	bool compatible = true;
	ENavigationQueryStatus status = ENavigationQueryStatus::Success;
	f32 bakedRadius = 0.0f;
	f32 bakedHeight = 0.0f;
	f32 bakedStepHeight = 0.0f;
	f32 bakedMaxSlopeDegrees = 0.0f;
};

struct ENGINE_API NavigationQueryOptions
{
	ENavigationBackend backend = ENavigationBackend::Auto;
	NavigationProfile profile{};
	f32 maxSnapDistance = 1.0f;
	bool allowDiagonal = true;
	std::span<const NavMeshMovementLink> excludedLinks{};
};

struct ENGINE_API NavigationSurfacePoint
{
	ENavigationQueryStatus status = ENavigationQueryStatus::NoNavigationData;
	ENavigationBackend resolvedBackend = ENavigationBackend::Auto;
	vec3 position{ 0.0f };
	vec3 normal{ 0.0f, 1.0f, 0.0f };
	int32 polyIndex = -1;
	int32 cellX = -1;
	int32 cellZ = -1;
	f32 distance = 0.0f;

	[[nodiscard]] bool IsValid() const { return status == ENavigationQueryStatus::Success; }
};

struct ENGINE_API NavigationPathResult
{
	ENavigationQueryStatus status = ENavigationQueryStatus::NoNavigationData;
	ENavigationBackend resolvedBackend = ENavigationBackend::Auto;
	std::vector<vec3> waypoints;
	std::vector<NavMeshPathTraversal> traversals;
	NavigationCompatibilityResult compatibility;

	[[nodiscard]] bool Succeeded() const { return status == ENavigationQueryStatus::Success && !waypoints.empty(); }
};

struct ENGINE_API NavigationMoveIntent
{
	vec3 desiredDirection{ 0.0f };
	vec3 desiredVelocity{ 0.0f };
	f32 desiredSpeed = 0.0f;
	f32 remainingDistance = 0.0f;
	bool hasWaypoint = false;
	bool reachedDestination = false;
};

struct ENGINE_API NavigationSweepMoveOptions
{
	f32 skinWidth = 0.02f;
	int32 maxSlideIterations = 3;
	f32 groundSnapDistance = 0.25f;
	bool snapToNavSurface = false;
	uint32 layerMask = 0xFFFFFFFFu;
	bool includeTrigger = false;
};

struct ENGINE_API NavigationMoveResult
{
	bool moved = false;
	bool collided = false;
	bool grounded = false;
	bool blockedByExternalControl = false;
	ENavigationMovementBackend usedBackend = ENavigationMovementBackend::TransformDirect;
	vec3 finalPosition{ 0.0f };
	vec3 appliedVelocity{ 0.0f };
	vec3 lastHitNormal{ 0.0f, 1.0f, 0.0f };
};

class ENGINE_API NavigationQuery
{
public:
	static ENavigationBackend ResolveData(
		const Scene* scene,
		const entt::registry* world,
		ENavigationBackend preferred,
		std::shared_ptr<NavMesh>& outMesh,
		std::shared_ptr<NavGrid>& outGrid);

	[[nodiscard]] static NavigationProfile BuildProfileFromEntity(
		const entt::registry& world,
		entt::entity entity,
		const NavigationProfileOverride& overrides = {});

	[[nodiscard]] static NavigationCompatibilityResult CheckProfileCompatibility(
		const NavMesh& mesh,
		const NavigationProfile& profile);

	[[nodiscard]] static NavigationCompatibilityResult CheckProfileCompatibility(
		const NavGrid& grid,
		const NavigationProfile& profile);

	[[nodiscard]] static NavigationSurfacePoint ProjectPoint(
		const Scene* scene,
		const entt::registry* world,
		const vec3& worldPos,
		const NavigationQueryOptions& options = {});

	[[nodiscard]] static bool IsPointNavigable(
		const Scene* scene,
		const entt::registry* world,
		const vec3& worldPos,
		const NavigationQueryOptions& options = {});

	[[nodiscard]] static bool IsSegmentNavigable(
		const Scene* scene,
		const entt::registry* world,
		const vec3& startWorld,
		const vec3& endWorld,
		const NavigationQueryOptions& options = {});

	[[nodiscard]] static NavigationPathResult FindPath(
		const Scene* scene,
		const entt::registry* world,
		const vec3& startWorld,
		const vec3& goalWorld,
		const NavigationQueryOptions& options = {});

	[[nodiscard]] static NavigationPathResult FindPathForEntity(
		const Scene& scene,
		entt::entity entity,
		const vec3& goalWorld,
		const NavigationQueryOptions& options = {},
		const NavigationProfileOverride& profileOverride = {});

	[[nodiscard]] static NavigationMoveIntent ComputePathFollowIntent(
		const vec3& currentPos,
		std::span<const vec3> waypoints,
		size_t& inOutWaypointIndex,
		f32 moveSpeed,
		f32 stoppingDistance,
		f32 waypointRadius,
		bool is3D = true);

	static NavigationMoveResult MoveEntityWithColliderSweep(
		Scene& scene,
		entt::entity entity,
		const vec3& displacement,
		const NavigationSweepMoveOptions& options = {});

	static NavigationMoveResult ApplyMovementIntent(
		Scene& scene,
		entt::entity entity,
		const NavigationMoveIntent& intent,
		f32 dt,
		ENavigationMovementBackend backend = ENavigationMovementBackend::Auto,
		const NavigationSweepMoveOptions& sweepOptions = {});
};

END
