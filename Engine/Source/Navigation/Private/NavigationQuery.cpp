#include "NavigationQuery.h"
#include "NavigationSystem.h"
#include "NavAgentComponent.h"
#include "CharacterControllerComponent.h"
#include "ColliderComponent.h"
#include "Collider2DComponent.h"
#include "ComponentEnable.h"
#include "HierarchyComponent.h"
#include "PhysicsSystem.h"
#include "RigidBodyComponent.h"
#include "RigidBody2DComponent.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <glm/gtx/norm.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <variant>

BEGIN(Engine)

namespace NavQueryDetail
{
	bool IsFiniteVec3(const vec3& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	mat4 GetEntityWorldMatrixOrIdentity(const entt::registry& world, entt::entity entity)
	{
		if (const auto* wt = world.try_get<WorldTransformComponent>(entity))
		{
			return wt->worldMatrix;
		}
		mat4 worldMatrix(1.0f);
		if (TransformSystem::TryGetWorldMatrix(world, entity, worldMatrix))
		{
			return worldMatrix;
		}
		if (const auto* t = world.try_get<TransformComponent>(entity))
		{
			return t->GetLocalMatrix();
		}
		return mat4(1.0f);
	}

	vec3 GetEntityWorldPosition(const entt::registry& world, entt::entity entity)
	{
		if (const auto* wt = world.try_get<WorldTransformComponent>(entity))
		{
			return vec3(wt->worldMatrix[3]);
		}
		mat4 worldMatrix(1.0f);
		if (TransformSystem::TryGetWorldMatrix(world, entity, worldMatrix))
		{
			return vec3(worldMatrix[3]);
		}
		if (const auto* t = world.try_get<TransformComponent>(entity))
		{
			return t->position;
		}
		return vec3(0.0f);
	}

	bool SetEntityWorldPosition(entt::registry& world, entt::entity entity, const vec3& position, const vec2* facingXZ = nullptr)
	{
		auto* transformPtr = world.try_get<TransformComponent>(entity);
		if (!transformPtr || !IsFiniteVec3(position))
		{
			return false;
		}

		auto candidate = *transformPtr;
		vec3 localPosition = position;
		mat4 parentWorld(1.0f);
		const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
		if (hierarchy && hierarchy->parent != entt::null)
		{
			mat4 desiredWorld(1.0f);
			glm::dmat4 local(1.0);
			if (!TransformSystem::TryGetWorldMatrix(world, hierarchy->parent, parentWorld) ||
				!TransformSystem::TryComposeWorld(candidate, parentWorld, desiredWorld))
			{
				return false;
			}
			desiredWorld[3] = vec4(position, 1.0f);
			if (!TransformSystem::TryGetLocalMatrix(parentWorld, candidate.absolute, desiredWorld, local))
			{
				return false;
			}
			localPosition = vec3(local[3]);
		}

		if (!candidate.SetLocalPosition(localPosition))
		{
			return false;
		}

		if (facingXZ && glm::length2(*facingXZ) > 1e-4f)
		{
			const f32 yawRad = std::atan2(facingXZ->x, facingXZ->y);
			(void)candidate.SetEulerRotation(vec3(0.0f, glm::degrees(yawRad), 0.0f));
		}

		if (auto* worldTransform = world.try_get<WorldTransformComponent>(entity))
		{
			if (!TransformSystem::UpdateWorld(candidate, parentWorld, *worldTransform))
			{
				return false;
			}
		}

		*transformPtr = candidate;
		return true;
	}

	void ClampProfile(NavigationProfile& profile)
	{
		profile.agentRadius = (std::isfinite(profile.agentRadius) && profile.agentRadius > 0.0f) ? profile.agentRadius : 0.4f;
		profile.agentHeight = (std::isfinite(profile.agentHeight) && profile.agentHeight > 0.0f) ? profile.agentHeight : 1.8f;
		profile.maxStepHeight = (std::isfinite(profile.maxStepHeight) && profile.maxStepHeight >= 0.0f) ? profile.maxStepHeight : 0.5f;
		profile.maxSlopeDegrees = (std::isfinite(profile.maxSlopeDegrees) && profile.maxSlopeDegrees >= 0.0f)
			? std::clamp(profile.maxSlopeDegrees, 0.0f, 89.9f)
			: 45.0f;
	}

	bool FindNearestWalkableGridCell(const NavGrid& grid, const vec3& worldPos, f32 maxDistance,
		vec3& outWorld, int32& outCellX, int32& outCellZ, f32& outDistance)
	{
		const f32 cellSize = grid.GetCellSize();
		if (!(cellSize > 0.0f) || grid.GetWidth() <= 0 || grid.GetHeight() <= 0)
		{
			return false;
		}

		int32 baseX = 0;
		int32 baseZ = 0;
		if (grid.WorldToCell(worldPos, baseX, baseZ) && grid.IsWalkable(baseX, baseZ))
		{
			outWorld = grid.CellToWorld(baseX, baseZ);
			outCellX = baseX;
			outCellZ = baseZ;
			outDistance = grid.Is2DXY()
				? glm::distance(vec2(worldPos.x, worldPos.y), vec2(outWorld.x, outWorld.y))
				: glm::distance(vec2(worldPos.x, worldPos.z), vec2(outWorld.x, outWorld.z));
			return outDistance <= maxDistance;
		}

		const vec3& origin = grid.GetOrigin();
		const int32 approxX = static_cast<int32>(std::floor((worldPos.x - origin.x) / cellSize));
		const int32 approxZ = grid.Is2DXY()
			? static_cast<int32>(std::floor((worldPos.y - origin.y) / cellSize))
			: static_cast<int32>(std::floor((worldPos.z - origin.z) / cellSize));
		const int32 searchRadius = std::max(1, static_cast<int32>(std::ceil(maxDistance / cellSize)) + 1);

		const int32 minX = std::max(0, approxX - searchRadius);
		const int32 maxX = std::min(grid.GetWidth() - 1, approxX + searchRadius);
		const int32 minZ = std::max(0, approxZ - searchRadius);
		const int32 maxZ = std::min(grid.GetHeight() - 1, approxZ + searchRadius);

		f32 bestDistSq = maxDistance * maxDistance;
		bool found = false;
		for (int32 z = minZ; z <= maxZ; ++z)
		{
			for (int32 x = minX; x <= maxX; ++x)
			{
				if (!grid.IsWalkable(x, z))
				{
					continue;
				}
				const vec3 cellWorld = grid.CellToWorld(x, z);
				const vec2 diff = grid.Is2DXY()
					? vec2(cellWorld.x - worldPos.x, cellWorld.y - worldPos.y)
					: vec2(cellWorld.x - worldPos.x, cellWorld.z - worldPos.z);
				const f32 distSq = glm::dot(diff, diff);
				if (distSq <= bestDistSq)
				{
					bestDistSq = distSq;
					outWorld = cellWorld;
					outCellX = x;
					outCellZ = z;
					found = true;
				}
			}
		}

		if (found)
		{
			outDistance = std::sqrt(bestDistSq);
			return true;
		}
		return false;
	}

	bool BuildWorldSweepShape(const ColliderComponent& collider, const mat4& worldMatrix, const vec3& currentWorldOrigin,
		EColliderShapeType& outType, BoundingBox& outBox, BoundingSphere& outSphere, Capsule& outCapsule)
	{
		const vec3 col0(worldMatrix[0]);
		const vec3 col1(worldMatrix[1]);
		const vec3 col2(worldMatrix[2]);
		const f32 sx = glm::length(col0);
		const f32 sy = glm::length(col1);
		const f32 sz = glm::length(col2);

		const mat3 rotScale(col0, col1, col2);
		const vec3 worldOffset = rotScale * collider.GetOffset();
		const vec3 center = currentWorldOrigin + worldOffset;

		return std::visit([&](const auto& shape) -> bool
		{
			using ShapeT = std::decay_t<decltype(shape)>;
			if constexpr (std::is_same_v<ShapeT, BoxShape>)
			{
				const vec3 h = shape.Size * 0.5f;
				const vec3 ax = col0 * h.x;
				const vec3 ay = col1 * h.y;
				const vec3 az = col2 * h.z;
				const vec3 halfExtents(
					std::abs(ax.x) + std::abs(ay.x) + std::abs(az.x),
					std::abs(ax.y) + std::abs(ay.y) + std::abs(az.y),
					std::abs(ax.z) + std::abs(ay.z) + std::abs(az.z));
				outType = EColliderShapeType::Box;
				outBox = BoundingBox(center - halfExtents, center + halfExtents);
				return true;
			}
			else if constexpr (std::is_same_v<ShapeT, SphereShape>)
			{
				const f32 maxScale = std::max({ sx, sy, sz, 1e-4f });
				outType = EColliderShapeType::Sphere;
				outSphere = BoundingSphere(center, shape.Radius * maxScale);
				return true;
			}
			else if constexpr (std::is_same_v<ShapeT, CapsuleShape>)
			{
				const f32 radiusScale = std::max({ sx, sz, 1e-4f });
				const f32 worldRadius = shape.Radius * radiusScale;
				const f32 halfSegment = std::max(0.0f, shape.Height * 0.5f - shape.Radius);
				const vec3 upAxis = (sy > 1e-5f) ? (col1 / sy) : vec3(0.0f, 1.0f, 0.0f);
				const vec3 segmentOffset = upAxis * (halfSegment * sy);
				outType = EColliderShapeType::Capsule;
				outCapsule = Capsule(center - segmentOffset, center + segmentOffset, worldRadius);
				return true;
			}
			else
			{
				return false;
			}
		}, collider.GetShape());
	}
}

ENavigationBackend NavigationQuery::ResolveData(
	const Scene* scene,
	const entt::registry* world,
	ENavigationBackend preferred,
	std::shared_ptr<NavMesh>& outMesh,
	std::shared_ptr<NavGrid>& outGrid)
{
	outMesh.reset();
	outGrid.reset();

	std::shared_ptr<NavMesh> mesh;
	std::shared_ptr<NavGrid> grid;

	if (scene)
	{
		mesh = NavigationSystem::GetSceneNavMesh(scene);
		grid = NavigationSystem::GetSceneNavGrid(scene);
	}
	if (world)
	{
		if (!mesh)
		{
			if (const auto* ctxMesh = world->ctx().find<std::shared_ptr<NavMesh>>())
			{
				mesh = *ctxMesh;
			}
		}
		if (!grid)
		{
			if (const auto* ctxGrid = world->ctx().find<std::shared_ptr<NavGrid>>())
			{
				grid = *ctxGrid;
			}
		}
	}

	const bool meshValid = (mesh && mesh->IsValid());
	const bool gridValid = (grid && grid->GetWidth() > 0 && grid->GetHeight() > 0);

	if (preferred == ENavigationBackend::NavMesh3D)
	{
		if (meshValid)
		{
			outMesh = std::move(mesh);
			return ENavigationBackend::NavMesh3D;
		}
		return ENavigationBackend::Auto;
	}

	if (preferred == ENavigationBackend::NavGridXZ)
	{
		if (gridValid && !grid->Is2DXY())
		{
			outGrid = std::move(grid);
			return ENavigationBackend::NavGridXZ;
		}
		return ENavigationBackend::Auto;
	}

	if (preferred == ENavigationBackend::NavGridXY2D)
	{
		if (gridValid && grid->Is2DXY())
		{
			outGrid = std::move(grid);
			return ENavigationBackend::NavGridXY2D;
		}
		return ENavigationBackend::Auto;
	}

	if (meshValid)
	{
		outMesh = std::move(mesh);
		return ENavigationBackend::NavMesh3D;
	}
	if (gridValid)
	{
		const ENavigationBackend resolved = grid->Is2DXY() ? ENavigationBackend::NavGridXY2D : ENavigationBackend::NavGridXZ;
		outGrid = std::move(grid);
		return resolved;
	}
	return ENavigationBackend::Auto;
}

NavigationProfile NavigationQuery::BuildProfileFromEntity(
	const entt::registry& world,
	entt::entity entity,
	const NavigationProfileOverride& overrides)
{
	NavigationProfile profile;
	if (!world.valid(entity))
	{
		return profile;
	}

	const mat4 worldMatrix = NavQueryDetail::GetEntityWorldMatrixOrIdentity(world, entity);
	const vec3 col0(worldMatrix[0]);
	const vec3 col1(worldMatrix[1]);
	const vec3 col2(worldMatrix[2]);
	const f32 sx = glm::length(col0);
	const f32 sy = glm::length(col1);
	const f32 sz = glm::length(col2);

	if (const auto* collider = TryGetEnabledComponent<ColliderComponent>(world, entity))
	{
		std::visit([&](const auto& shape)
		{
			using ShapeT = std::decay_t<decltype(shape)>;
			if constexpr (std::is_same_v<ShapeT, BoxShape>)
			{
				const vec3 h = shape.Size * 0.5f;
				const vec3 ax = col0 * h.x;
				const vec3 ay = col1 * h.y;
				const vec3 az = col2 * h.z;
				const f32 extX = std::abs(ax.x) + std::abs(ay.x) + std::abs(az.x);
				const f32 extY = std::abs(ax.y) + std::abs(ay.y) + std::abs(az.y);
				const f32 extZ = std::abs(ax.z) + std::abs(ay.z) + std::abs(az.z);
				profile.agentRadius = std::max(extX, extZ);
				profile.agentHeight = 2.0f * extY;
			}
			else if constexpr (std::is_same_v<ShapeT, SphereShape>)
			{
				const f32 maxScale = std::max({ sx, sy, sz });
				profile.agentRadius = shape.Radius * maxScale;
				profile.agentHeight = 2.0f * profile.agentRadius;
			}
			else if constexpr (std::is_same_v<ShapeT, CapsuleShape>)
			{
				const f32 horizRadius = shape.Radius * std::max(sx, sz);
				const f32 halfSegment = std::max(0.0f, shape.Height * 0.5f - shape.Radius);
				const vec3 upVec = col1 * halfSegment;
				profile.agentRadius = horizRadius + std::max(std::abs(upVec.x), std::abs(upVec.z));
				profile.agentHeight = 2.0f * (std::abs(upVec.y) + horizRadius);
			}
		}, collider->GetShape());
	}
	else if (const auto* collider2D = TryGetEnabledComponent<Collider2DComponent>(world, entity))
	{
		profile.is2D = true;
		std::visit([&](const auto& shape)
		{
			using ShapeT = std::decay_t<decltype(shape)>;
			if constexpr (std::is_same_v<ShapeT, Box2DShape>)
			{
				profile.agentRadius = 0.5f * std::max(shape.Size.x * sx, shape.Size.y * sy);
				profile.agentHeight = shape.Size.y * sy;
			}
			else if constexpr (std::is_same_v<ShapeT, Circle2DShape>)
			{
				profile.agentRadius = shape.Radius * std::max(sx, sy);
				profile.agentHeight = 2.0f * profile.agentRadius;
			}
			else if constexpr (std::is_same_v<ShapeT, Capsule2DShape>)
			{
				profile.agentRadius = shape.Radius * sx;
				profile.agentHeight = shape.Height * sy;
			}
		}, collider2D->GetShape());
	}
	else if (const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(world, entity))
	{
		profile.agentRadius = kcc->Radius;
		profile.agentHeight = kcc->Height;
		profile.maxStepHeight = kcc->StepOffset;
		profile.maxSlopeDegrees = kcc->SlopeLimitDegrees;
	}
	else if (const auto* agent = TryGetEnabledComponent<NavAgentComponent>(world, entity))
	{
		profile.agentRadius = agent->agentRadius;
	}

	if (overrides.agentRadius.has_value())
	{
		profile.agentRadius = *overrides.agentRadius;
	}
	if (overrides.agentHeight.has_value())
	{
		profile.agentHeight = *overrides.agentHeight;
	}
	if (overrides.maxStepHeight.has_value())
	{
		profile.maxStepHeight = *overrides.maxStepHeight;
	}
	if (overrides.maxSlopeDegrees.has_value())
	{
		profile.maxSlopeDegrees = *overrides.maxSlopeDegrees;
	}
	if (overrides.checkCompatibility.has_value())
	{
		profile.checkCompatibility = *overrides.checkCompatibility;
	}

	NavQueryDetail::ClampProfile(profile);
	return profile;
}

NavigationCompatibilityResult NavigationQuery::CheckProfileCompatibility(
	const NavMesh& mesh,
	const NavigationProfile& profile)
{
	NavigationCompatibilityResult result;
	const auto& settings = mesh.GetData().settings;
	result.bakedRadius = settings.agentRadius;
	result.bakedHeight = settings.agentHeight;
	result.bakedStepHeight = settings.maxStepHeight;
	result.bakedMaxSlopeDegrees = settings.maxSlopeDegrees;

	constexpr f32 kTolerance = 1e-3f;
	if (profile.agentRadius > settings.agentRadius + kTolerance ||
		profile.agentHeight > settings.agentHeight + kTolerance ||
		(profile.maxSlopeDegrees > 0.0f && profile.maxSlopeDegrees + kTolerance < settings.maxSlopeDegrees))
	{
		result.compatible = false;
		result.status = ENavigationQueryStatus::IncompatibleProfile;
	}
	return result;
}

NavigationCompatibilityResult NavigationQuery::CheckProfileCompatibility(
	const NavGrid& grid,
	const NavigationProfile& profile)
{
	NavigationCompatibilityResult result;
	result.bakedRadius = grid.GetBakedAgentRadius();
	result.bakedHeight = grid.GetBakedAgentHeight();
	result.bakedStepHeight = grid.GetMaxStepHeight();
	result.bakedMaxSlopeDegrees = grid.GetBakedMaxSlopeDegrees();

	constexpr f32 kTolerance = 1e-3f;
	if (grid.Is2DXY())
	{
		if (profile.agentRadius > result.bakedRadius + kTolerance)
		{
			result.compatible = false;
			result.status = ENavigationQueryStatus::IncompatibleProfile;
		}
		return result;
	}

	if (profile.agentRadius > result.bakedRadius + kTolerance ||
		profile.agentHeight > result.bakedHeight + kTolerance ||
		(profile.maxSlopeDegrees > 0.0f && profile.maxSlopeDegrees + kTolerance < result.bakedMaxSlopeDegrees))
	{
		result.compatible = false;
		result.status = ENavigationQueryStatus::IncompatibleProfile;
	}
	return result;
}

NavigationSurfacePoint NavigationQuery::ProjectPoint(
	const Scene* scene,
	const entt::registry* world,
	const vec3& worldPos,
	const NavigationQueryOptions& options)
{
	NavigationSurfacePoint result;
	if (!NavQueryDetail::IsFiniteVec3(worldPos) || !std::isfinite(options.maxSnapDistance) || options.maxSnapDistance < 0.0f)
	{
		result.status = ENavigationQueryStatus::InvalidInput;
		return result;
	}

	std::shared_ptr<NavMesh> mesh;
	std::shared_ptr<NavGrid> grid;
	const ENavigationBackend backend = ResolveData(scene, world, options.backend, mesh, grid);
	result.resolvedBackend = backend;

	if (backend == ENavigationBackend::NavMesh3D && mesh)
	{
		if (options.profile.checkCompatibility)
		{
			const auto compat = CheckProfileCompatibility(*mesh, options.profile);
			if (!compat.compatible)
			{
				result.status = ENavigationQueryStatus::IncompatibleProfile;
				return result;
			}
		}

		vec3 snapped(0.0f);
		const int32 polyIndex = mesh->FindClosestPolygon(worldPos, &snapped);
		if (polyIndex < 0)
		{
			result.status = ENavigationQueryStatus::StartOffNav;
			return result;
		}
		const f32 dist = glm::distance(worldPos, snapped);
		if (dist > options.maxSnapDistance)
		{
			result.status = ENavigationQueryStatus::StartOffNav;
			result.distance = dist;
			return result;
		}

		result.status = ENavigationQueryStatus::Success;
		result.position = snapped;
		result.normal = mesh->GetData().polygons[static_cast<size_t>(polyIndex)].normal;
		result.polyIndex = polyIndex;
		result.distance = dist;
		return result;
	}

	if ((backend == ENavigationBackend::NavGridXZ || backend == ENavigationBackend::NavGridXY2D) && grid)
	{
		if (options.profile.checkCompatibility)
		{
			const auto compat = CheckProfileCompatibility(*grid, options.profile);
			if (!compat.compatible)
			{
				result.status = ENavigationQueryStatus::IncompatibleProfile;
				return result;
			}
		}

		vec3 snapped(0.0f);
		int32 cellX = -1;
		int32 cellZ = -1;
		f32 dist = 0.0f;
		if (!NavQueryDetail::FindNearestWalkableGridCell(*grid, worldPos, options.maxSnapDistance, snapped, cellX, cellZ, dist))
		{
			result.status = ENavigationQueryStatus::StartOffNav;
			return result;
		}

		result.status = ENavigationQueryStatus::Success;
		result.position = snapped;
		result.normal = grid->Is2DXY() ? vec3(0.0f, 0.0f, -1.0f) : vec3(0.0f, 1.0f, 0.0f);
		result.cellX = cellX;
		result.cellZ = cellZ;
		result.distance = dist;
		return result;
	}

	result.status = ENavigationQueryStatus::NoNavigationData;
	return result;
}

bool NavigationQuery::IsPointNavigable(
	const Scene* scene,
	const entt::registry* world,
	const vec3& worldPos,
	const NavigationQueryOptions& options)
{
	return ProjectPoint(scene, world, worldPos, options).IsValid();
}

bool NavigationQuery::IsSegmentNavigable(
	const Scene* scene,
	const entt::registry* world,
	const vec3& startWorld,
	const vec3& endWorld,
	const NavigationQueryOptions& options)
{
	if (!NavQueryDetail::IsFiniteVec3(startWorld) || !NavQueryDetail::IsFiniteVec3(endWorld))
	{
		return false;
	}

	std::shared_ptr<NavMesh> mesh;
	std::shared_ptr<NavGrid> grid;
	const ENavigationBackend backend = ResolveData(scene, world, options.backend, mesh, grid);

	if (backend == ENavigationBackend::NavMesh3D && mesh)
	{
		if (options.profile.checkCompatibility && !CheckProfileCompatibility(*mesh, options.profile).compatible)
		{
			return false;
		}
		const f32 totalLen = glm::distance(startWorld, endWorld);
		const f32 step = std::max(0.25f, options.profile.agentRadius * 0.5f);
		const int32 samples = std::max(1, static_cast<int32>(std::ceil(totalLen / step)));
		for (int32 i = 0; i <= samples; ++i)
		{
			const f32 t = static_cast<f32>(i) / static_cast<f32>(samples);
			const vec3 samplePos = glm::mix(startWorld, endWorld, t);
			vec3 snapped(0.0f);
			if (mesh->FindClosestPolygon(samplePos, &snapped) < 0 ||
				glm::distance(samplePos, snapped) > options.maxSnapDistance)
			{
				return false;
			}
		}
		return true;
	}

	if ((backend == ENavigationBackend::NavGridXZ || backend == ENavigationBackend::NavGridXY2D) && grid)
	{
		if (options.profile.checkCompatibility && !CheckProfileCompatibility(*grid, options.profile).compatible)
		{
			return false;
		}
		return grid->IsLineWalkable(startWorld, endWorld);
	}

	return false;
}

NavigationPathResult NavigationQuery::FindPath(
	const Scene* scene,
	const entt::registry* world,
	const vec3& startWorld,
	const vec3& goalWorld,
	const NavigationQueryOptions& options)
{
	NavigationPathResult result;
	if (!NavQueryDetail::IsFiniteVec3(startWorld) || !NavQueryDetail::IsFiniteVec3(goalWorld))
	{
		result.status = ENavigationQueryStatus::InvalidInput;
		return result;
	}

	std::shared_ptr<NavMesh> mesh;
	std::shared_ptr<NavGrid> grid;
	const ENavigationBackend backend = ResolveData(scene, world, options.backend, mesh, grid);
	result.resolvedBackend = backend;

	if (backend == ENavigationBackend::NavMesh3D && mesh)
	{
		result.compatibility = CheckProfileCompatibility(*mesh, options.profile);
		if (options.profile.checkCompatibility && !result.compatibility.compatible)
		{
			result.status = ENavigationQueryStatus::IncompatibleProfile;
			return result;
		}

		if (mesh->FindPath(startWorld, goalWorld, result.waypoints, result.traversals, options.excludedLinks))
		{
			result.status = ENavigationQueryStatus::Success;
		}
		else
		{
			result.status = ENavigationQueryStatus::PathNotFound;
		}
		return result;
	}

	if ((backend == ENavigationBackend::NavGridXZ || backend == ENavigationBackend::NavGridXY2D) && grid)
	{
		result.compatibility = CheckProfileCompatibility(*grid, options.profile);
		if (options.profile.checkCompatibility && !result.compatibility.compatible)
		{
			result.status = ENavigationQueryStatus::IncompatibleProfile;
			return result;
		}

		if (grid->FindPath(startWorld, goalWorld, result.waypoints, options.allowDiagonal))
		{
			result.status = ENavigationQueryStatus::Success;
		}
		else
		{
			result.status = ENavigationQueryStatus::PathNotFound;
		}
		return result;
	}

	result.status = ENavigationQueryStatus::NoNavigationData;
	return result;
}

NavigationPathResult NavigationQuery::FindPathForEntity(
	const Scene& scene,
	entt::entity entity,
	const vec3& goalWorld,
	const NavigationQueryOptions& options,
	const NavigationProfileOverride& profileOverride)
{
	NavigationPathResult result;
	const auto& world = scene.GetRegistry();
	if (!world.valid(entity) || !world.any_of<TransformComponent, WorldTransformComponent>(entity))
	{
		result.status = ENavigationQueryStatus::InvalidInput;
		return result;
	}

	NavigationQueryOptions resolvedOptions = options;
	NavigationProfileOverride effectiveOverride = profileOverride;
	if (!effectiveOverride.checkCompatibility.has_value())
	{
		effectiveOverride.checkCompatibility = options.profile.checkCompatibility;
	}
	resolvedOptions.profile = BuildProfileFromEntity(world, entity, effectiveOverride);

	const vec3 startPos = NavQueryDetail::GetEntityWorldPosition(world, entity);
	return FindPath(&scene, &world, startPos, goalWorld, resolvedOptions);
}

NavigationMoveIntent NavigationQuery::ComputePathFollowIntent(
	const vec3& currentPos,
	std::span<const vec3> waypoints,
	size_t& inOutWaypointIndex,
	f32 moveSpeed,
	f32 stoppingDistance,
	f32 waypointRadius,
	bool is3D)
{
	NavigationMoveIntent intent;
	if (!NavQueryDetail::IsFiniteVec3(currentPos) || !std::isfinite(moveSpeed) || moveSpeed <= 0.0f ||
		inOutWaypointIndex >= waypoints.size())
	{
		return intent;
	}

	while (inOutWaypointIndex < waypoints.size())
	{
		const vec3& target = waypoints[inOutWaypointIndex];
		const vec3 delta = target - currentPos;
		const vec3 planarDelta = is3D ? vec3(delta.x, 0.0f, delta.z) : vec3(delta.x, delta.y, 0.0f);
		const f32 dist = glm::length(planarDelta);
		const bool isLast = (inOutWaypointIndex + 1 == waypoints.size());
		const f32 threshold = isLast
			? std::max(0.01f, stoppingDistance)
			: std::max(0.15f, waypointRadius * 0.5f);

		if (dist <= threshold)
		{
			++inOutWaypointIndex;
			if (isLast)
			{
				intent.reachedDestination = true;
				return intent;
			}
			continue;
		}

		intent.hasWaypoint = true;
		intent.remainingDistance = dist;
		intent.desiredDirection = planarDelta / dist;
		intent.desiredSpeed = std::min(moveSpeed, dist * 8.0f);
		intent.desiredVelocity = intent.desiredDirection * intent.desiredSpeed;
		return intent;
	}

	intent.reachedDestination = true;
	return intent;
}

NavigationMoveResult NavigationQuery::MoveEntityWithColliderSweep(
	Scene& scene,
	entt::entity entity,
	const vec3& displacement,
	const NavigationSweepMoveOptions& options)
{
	NavigationMoveResult result;
	auto& world = scene.GetRegistry();
	if (!world.valid(entity) || !world.all_of<TransformComponent>(entity) || !NavQueryDetail::IsFiniteVec3(displacement))
	{
		return result;
	}

	vec3 currentPos = NavQueryDetail::GetEntityWorldPosition(world, entity);
	result.finalPosition = currentPos;

	const auto* collider = TryGetEnabledComponent<ColliderComponent>(world, entity);
	const mat4 worldMatrix = NavQueryDetail::GetEntityWorldMatrixOrIdentity(world, entity);

	EColliderShapeType shapeType = EColliderShapeType::Box;
	BoundingBox probeBox;
	BoundingSphere probeSphere;
	Capsule probeCapsule;
	const bool canSweep = collider && NavQueryDetail::BuildWorldSweepShape(*collider, worldMatrix, currentPos,
		shapeType, probeBox, probeSphere, probeCapsule);

	if (!canSweep)
	{
		result.usedBackend = ENavigationMovementBackend::TransformDirect;
		const vec3 nextPos = currentPos + displacement;
		const vec2 facing(displacement.x, displacement.z);
		if (NavQueryDetail::SetEntityWorldPosition(world, entity, nextPos, glm::length2(facing) > 1e-6f ? &facing : nullptr))
		{
			result.moved = glm::length2(displacement) > 1e-8f;
			result.finalPosition = nextPos;
		}
		return result;
	}

	result.usedBackend = ENavigationMovementBackend::ColliderSweepSlide;
	vec3 remaining = displacement;
	const int32 iterations = std::clamp(options.maxSlideIterations, 1, 6);
	const f32 skin = std::max(0.0f, options.skinWidth);

	for (int32 iter = 0; iter < iterations; ++iter)
	{
		const f32 lenSq = glm::dot(remaining, remaining);
		if (lenSq <= 1e-8f)
		{
			break;
		}
		const f32 dist = std::sqrt(lenSq);
		const vec3 dir = remaining / dist;

		SweepQuery query;
		query.maxDistance = dist + skin;
		query.layerMask = options.layerMask;
		query.includeTrigger = options.includeTrigger;
		query.ignoreEntity = entity;

		SceneSweepHit hit;
		bool hasHit = false;
		if (shapeType == EColliderShapeType::Box)
		{
			hasHit = PhysicsSystem::Sweep(scene, probeBox, dir, hit, query);
		}
		else if (shapeType == EColliderShapeType::Sphere)
		{
			hasHit = PhysicsSystem::Sweep(scene, probeSphere, dir, hit, query);
		}
		else if (shapeType == EColliderShapeType::Capsule)
		{
			hasHit = PhysicsSystem::Sweep(scene, probeCapsule, dir, hit, query);
		}

		if (!hasHit || !hit.Hit.hasHit)
		{
			currentPos += remaining;
			probeBox.min += remaining;
			probeBox.max += remaining;
			probeSphere.center += remaining;
			probeCapsule.pointA += remaining;
			probeCapsule.pointB += remaining;
			result.moved = true;
			break;
		}

		result.collided = true;
		result.lastHitNormal = hit.Hit.normal;
		if (hit.Hit.normal.y > 0.5f)
		{
			result.grounded = true;
		}

		const f32 safeDist = std::clamp(hit.Hit.distance - skin, 0.0f, dist);
		if (safeDist > 1e-5f)
		{
			const vec3 step = dir * safeDist;
			currentPos += step;
			probeBox.min += step;
			probeBox.max += step;
			probeSphere.center += step;
			probeCapsule.pointA += step;
			probeCapsule.pointB += step;
			result.moved = true;
		}

		vec3 leftover = dir * std::max(0.0f, dist - safeDist);
		const f32 intoNormal = glm::dot(leftover, hit.Hit.normal);
		if (intoNormal < 0.0f)
		{
			leftover -= hit.Hit.normal * intoNormal;
		}
		remaining = leftover;
	}

	if (options.snapToNavSurface)
	{
		NavigationQueryOptions snapOpts;
		snapOpts.maxSnapDistance = std::max(0.05f, options.groundSnapDistance);
		const NavigationSurfacePoint snapped = ProjectPoint(&scene, &world, currentPos, snapOpts);
		if (snapped.IsValid())
		{
			currentPos.y = snapped.position.y;
			result.grounded = true;
		}
	}

	const vec2 facing(displacement.x, displacement.z);
	if (NavQueryDetail::SetEntityWorldPosition(world, entity, currentPos, glm::length2(facing) > 1e-6f ? &facing : nullptr))
	{
		result.finalPosition = currentPos;
	}
	return result;
}

NavigationMoveResult NavigationQuery::ApplyMovementIntent(
	Scene& scene,
	entt::entity entity,
	const NavigationMoveIntent& intent,
	f32 dt,
	ENavigationMovementBackend backend,
	const NavigationSweepMoveOptions& sweepOptions)
{
	NavigationMoveResult result;
	auto& world = scene.GetRegistry();
	if (!world.valid(entity) || !world.all_of<TransformComponent>(entity))
	{
		return result;
	}

	result.finalPosition = NavQueryDetail::GetEntityWorldPosition(world, entity);

	if (NavigationSystem::IsExternallyControlled(world, entity))
	{
		result.blockedByExternalControl = true;
		return result;
	}

	ENavigationMovementBackend resolved = backend;
	if (resolved == ENavigationMovementBackend::Auto)
	{
		if (TryGetEnabledComponent<CharacterControllerComponent>(world, entity))
		{
			resolved = ENavigationMovementBackend::CharacterController;
		}
		else if (const auto* rb = world.try_get<RigidBodyComponent>(entity); rb && rb->BodyType == ERigidBodyType::Dynamic)
		{
			resolved = ENavigationMovementBackend::RigidBodyVelocity;
		}
		else if (const auto* rb2d = world.try_get<RigidBody2DComponent>(entity); rb2d && rb2d->BodyType == ERigidBodyType::Dynamic)
		{
			resolved = ENavigationMovementBackend::RigidBody2DVelocity;
		}
		else if (TryGetEnabledComponent<ColliderComponent>(world, entity))
		{
			resolved = ENavigationMovementBackend::ColliderSweepSlide;
		}
		else
		{
			resolved = ENavigationMovementBackend::TransformDirect;
		}
	}

	result.usedBackend = resolved;

	if (resolved == ENavigationMovementBackend::CharacterController)
	{
		if (auto* controller = TryGetEnabledComponent<CharacterControllerComponent>(world, entity))
		{
			if (intent.hasWaypoint && intent.desiredSpeed > 0.0f)
			{
				controller->MoveAtSpeed(intent.desiredDirection, intent.desiredSpeed);
				result.moved = true;
				result.appliedVelocity = intent.desiredVelocity;
			}
			else
			{
				controller->Move(vec3(0.0f));
			}
			result.grounded = controller->IsGrounded;
		}
		return result;
	}

	if (resolved == ENavigationMovementBackend::RigidBodyVelocity)
	{
		if (auto* rb = world.try_get<RigidBodyComponent>(entity); rb && rb->BodyType == ERigidBodyType::Dynamic)
		{
			if (intent.hasWaypoint && intent.desiredSpeed > 0.0f)
			{
				rb->LinearVelocity.x = intent.desiredVelocity.x;
				rb->LinearVelocity.z = intent.desiredVelocity.z;
				rb->WakeUp();
				result.moved = true;
				result.appliedVelocity = rb->LinearVelocity;
			}
			else
			{
				rb->LinearVelocity.x = 0.0f;
				rb->LinearVelocity.z = 0.0f;
				result.appliedVelocity = rb->LinearVelocity;
			}
		}
		return result;
	}

	if (resolved == ENavigationMovementBackend::RigidBody2DVelocity)
	{
		if (auto* rb2d = world.try_get<RigidBody2DComponent>(entity); rb2d && rb2d->BodyType == ERigidBodyType::Dynamic)
		{
			if (intent.hasWaypoint && intent.desiredSpeed > 0.0f)
			{
				rb2d->LinearVelocity = vec2(intent.desiredVelocity.x, intent.desiredVelocity.y);
				result.moved = true;
				result.appliedVelocity = vec3(rb2d->LinearVelocity.x, rb2d->LinearVelocity.y, 0.0f);
			}
			else
			{
				rb2d->LinearVelocity = vec2(0.0f);
				result.appliedVelocity = vec3(0.0f);
			}
		}
		return result;
	}

	if (!std::isfinite(dt) || dt <= 0.0f || !intent.hasWaypoint || intent.desiredSpeed <= 0.0f)
	{
		return result;
	}

	const vec3 displacement = intent.desiredVelocity * dt;
	if (resolved == ENavigationMovementBackend::ColliderSweepSlide)
	{
		const vec3 startPos = result.finalPosition;
		result = MoveEntityWithColliderSweep(scene, entity, displacement, sweepOptions);
		if (result.moved)
		{
			result.appliedVelocity = (result.finalPosition - startPos) / dt;
		}
		return result;
	}

	const vec3 nextPos = result.finalPosition + displacement;
	const bool isPureXY = std::abs(displacement.z) <= 1e-6f && std::abs(displacement.y) > 1e-6f;
	const vec2 facing(displacement.x, displacement.z);
	if (NavQueryDetail::SetEntityWorldPosition(world, entity, nextPos, (!isPureXY && glm::length2(facing) > 1e-6f) ? &facing : nullptr))
	{
		result.moved = true;
		result.finalPosition = nextPos;
		result.appliedVelocity = intent.desiredVelocity;
	}
	return result;
}

END
