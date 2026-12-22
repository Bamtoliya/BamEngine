#include "NavigationSystem.h"
#include "NavigationQuery.h"
#include "NavAgentComponent.h"
#include "AIPerceptionComponent.h"
#include "NavGrid.h"
#include "ComponentEnable.h"
#include "CharacterControllerComponent.h"
#include "Scene.h"
#include "SceneDomainHooks.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "TransformSystem.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "TagComponent.h"
#include "PhysicsSystem.h"
#include "RigidBody2DComponent.h"
#include "PickingManager.h"
#include "SystemManager.h"
#include "RuntimeSystemRegistry.h"
#include "Functions.h"
#include "Logger.h"
#include "Unicode.h"

#include <glm/gtx/norm.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

BEGIN(Engine)

namespace
{
	// 코어 RuntimeSystemManifest에 직접 결합하지 않고 Navigation 슬롯에 자가 등록한다.
	// AIDecisionSystem(Priority 0)보다 먼저 실행되도록 Priority -10을 사용한다.
	const ScopedRuntimeSystemRegistrar s_NavigationSystemRegistrar([]()
	{
		RuntimeSystemRegistration reg;
		reg.Name = "NavigationSystem";
		reg.Owner = "com.bam.navigation";
		reg.Slot = ERuntimeSystemSlot::Navigation;
		reg.Priority = -10;
		reg.TargetMask = static_cast<uint8>(ERuntimeSystemTarget::All);
		reg.TypeIndex = std::type_index(typeid(NavigationSystem));
		reg.Factory = [](SystemManager& manager) -> bool
		{
			return manager.AddSystem<NavigationSystem>();
		};
		return reg;
	}());

	std::mutex s_SceneNavMutex;
	NavigationSystem::ExternalControllerCheckFn s_ExternalControllerCheck = nullptr;

	vec3 GetEntityWorldPosition(const entt::registry& world, entt::entity entity)
	{
		if (const auto* wt = world.try_get<WorldTransformComponent>(entity))
		{
			return vec3(wt->worldMatrix[3]);
		}
		if (const auto* t = world.try_get<TransformComponent>(entity))
		{
			return t->position;
		}
		return vec3(0.0f);
	}

	bool SetTraversalPosition(entt::registry& world, entt::entity entity, const vec3& position)
	{
		auto& transform = world.get<TransformComponent>(entity);
		auto candidate = transform;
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
		if (auto* worldTransform = world.try_get<WorldTransformComponent>(entity))
		{
			if (!TransformSystem::UpdateWorld(candidate, parentWorld, *worldTransform))
			{
				return false;
			}
		}
		transform = candidate;
		return true;
	}

	void FollowPathWithCharacterController(NavAgentComponent& agent, CharacterControllerComponent& controller,
		const vec3& position, const NavMeshPathTraversal* traversal, const NavMesh* mesh,
		const entt::registry& world, entt::entity entity, f32 dt)
	{
		agent.velocity = controller.Velocity;
		if (!std::isfinite(dt) || dt <= 0.0f || !std::isfinite(agent.moveSpeed) || agent.moveSpeed <= 0.0f)
			return;

		const vec3 target = agent.path[agent.currentWaypointIndex];
		const vec3 delta = target - position;
		const vec3 horizontal(delta.x, 0.0f, delta.z);
		const f32 distance = glm::length(horizontal);
		const bool onLink = traversal && traversal->endWaypointIndex == agent.currentWaypointIndex;
		const bool enteringLink = traversal && traversal->endWaypointIndex - agent.currentWaypointIndex == 1;
		const bool last = agent.currentWaypointIndex + 1 == agent.path.size();
		const f32 arrivalDistance = last ? agent.stoppingDistance : glm::max(0.15f, agent.agentRadius * 0.5f);
		const f32 groundTolerance = glm::max(0.25f, controller.StepOffset + controller.SkinWidth);
		const bool atHeight = !mesh || std::abs(delta.y) <= groundTolerance;

		const auto advance = [&]()
		{
			agent.traversalElapsed = 0.0f;
			agent.traversalWasAirborne = false;
			agent.stalledTime = 0.0f;
			agent.bestWaypointDistance = -1.0f;
			++agent.currentWaypointIndex;
			if (last && !agent.pathPending)
			{
				agent.reachedDestination = true;
				agent.hasDestination = false;
			}
		};
		const auto fail = [&]()
		{
			if (agent.autoRepath && (onLink || enteringLink))
			{
				agent.excludedMovementLinks.push_back(traversal->link);
				agent.ClearPath();
				agent.pathPending = true;
			}
			else
			{
				agent.FailMovement();
			}
		};

		if (onLink)
		{
			const auto& link = traversal->link;
			if (agent.traversalElapsed == 0.0f && link.movement == ENavMeshMovement::Jump)
				controller.Jump();
			agent.traversalElapsed += dt;
			agent.traversalWasAirborne |= !controller.IsGrounded;
			if (agent.traversalWasAirborne && controller.IsGrounded)
			{
				if (atHeight && distance <= glm::max(0.25f, agent.agentRadius))
					advance();
				else
					fail();
				return;
			}
			if (agent.traversalElapsed >= glm::max(2.0f, link.duration * 2.0f))
			{
				fail();
				return;
			}
		}
		else
		{
			const f32 threshold = enteringLink ? 0.1f : arrivalDistance;
			if (distance <= threshold && atHeight && (controller.IsGrounded || (!enteringLink && !last)))
			{
				if (enteringLink && agent.avoidAgents)
				{
					for (auto other : world.view<const NavAgentComponent, const CharacterControllerComponent>())
					{
						if (other == entity || !IsComponentEnabled<NavAgentComponent, CharacterControllerComponent>(world, other))
							continue;
						const auto* flag = world.try_get<FlagComponent>(other);
						if (flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead) ||
							HasFlag(flag->effectiveFlags, EEntityFlag::Paused)))
							continue;
						const auto& occupant = world.get<NavAgentComponent>(other);
						if (!occupant.HasActivePath())
							continue;
						const auto active = std::lower_bound(occupant.pathTraversals.begin(), occupant.pathTraversals.end(),
							occupant.currentWaypointIndex, [](const NavMeshPathTraversal& entry, size_t index)
							{
								return entry.endWaypointIndex < index;
							});
						if (active == occupant.pathTraversals.end() || active->endWaypointIndex != occupant.currentWaypointIndex)
							continue;
						const auto& link = traversal->link;
						const auto& occupied = active->link;
						const bool sameDirection = link.start == occupied.start && link.end == occupied.end;
						const bool reverseDirection = link.start == occupied.end && link.end == occupied.start;
						if (sameDirection || reverseDirection)
						{
							controller.Move(vec3(0.0f));
							return;
						}
					}
				}
				advance();
				return;
			}

			const f32 remaining = mesh ? glm::length(delta) : distance;
			if (agent.bestWaypointDistance < 0.0f || remaining < agent.bestWaypointDistance - 0.02f)
			{
				agent.bestWaypointDistance = remaining;
				agent.stalledTime = 0.0f;
			}
			else if ((agent.stalledTime += dt) >= 1.0f)
			{
				fail();
				return;
			}
		}

		if (distance <= 1e-4f)
			return;

		vec3 direction = horizontal / distance;
		if (agent.avoidAgents && mesh && !onLink && !enteringLink && controller.IsGrounded)
		{
			const vec3 right(direction.z, 0.0f, -direction.x);
			f32 strongest = 0.0f;
			f32 steer = 0.0f;
			entt::entity threat = entt::null;
			// shortcut: scan other agents directly, use a spatial query when crowd size warrants it.
			for (auto other : world.view<const NavAgentComponent, const CharacterControllerComponent, const WorldTransformComponent>())
			{
				if (other == entity || !IsComponentEnabled<NavAgentComponent, CharacterControllerComponent>(world, other) ||
					!world.get<CharacterControllerComponent>(other).IsGrounded)
					continue;
				const auto* flag = world.try_get<FlagComponent>(other);
				if (flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead)))
					continue;
				const vec3 offset = GetEntityWorldPosition(world, other) - position;
				const f32 ahead = glm::dot(offset, direction);
				const f32 lateral = glm::dot(offset, right);
				const f32 clearance = controller.Radius + world.get<CharacterControllerComponent>(other).Radius + 0.15f;
				const f32 lookAhead = clearance + 1.0f;
				if (std::abs(offset.y) > groundTolerance || ahead < -clearance * 0.5f ||
					ahead >= lookAhead || std::abs(lateral) >= clearance)
					continue;
				const f32 weight = (1.0f - glm::max(0.0f, ahead) / lookAhead) *
					(1.0f - std::abs(lateral) / clearance);
				if (weight > strongest)
				{
					strongest = weight;
					steer = lateral > 0.05f ? -weight : weight;
					threat = other;
				}
			}
			if (strongest > 0.0f)
			{
				const vec3 candidate = glm::normalize(direction + right * steer * 2.0f);
				const auto staysOnMesh = [&](const vec3& probe)
				{
					vec3 snapped(0.0f);
					return mesh->FindClosestPolygon(probe, &snapped) >= 0 &&
						glm::length(vec2(probe.x - snapped.x, probe.z - snapped.z)) <= 0.05f &&
						std::abs(probe.y - snapped.y) <= groundTolerance;
				};
				if (staysOnMesh(position + candidate * glm::min(0.5f, distance)))
					direction = candidate;
				else
				{
					const auto& other = world.get<NavAgentComponent>(threat);
					const vec3 otherGoal = other.targetPosition - GetEntityWorldPosition(world, threat);
					const vec3 otherHeading(otherGoal.x, 0.0f, otherGoal.z);
					const bool headOn = other.avoidAgents && other.HasActivePath() && glm::length(otherHeading) > 1e-4f &&
						glm::dot(glm::normalize(otherHeading), direction) < -0.5f;
					// shortcut: yield by entity order, extend to passing-bay search for longer single-lane corridors.
					if (headOn && entt::to_integral(entity) > entt::to_integral(threat) &&
						staysOnMesh(position - direction * 0.5f))
					{
						if (glm::dot(controller.Velocity, direction) < -0.1f)
							agent.stalledTime = 0.0f;
						controller.MoveAtSpeed(-direction, agent.moveSpeed * 0.65f);
						return;
					}
				}
			}
		}
		controller.MoveAtSpeed(direction, glm::min(agent.moveSpeed, distance * 8.0f));
	}
}

EResult NavigationSystem::Initialize(void* arg)
{
	return EResult::Success;
}

void NavigationSystem::SetExternalControllerCheck(ExternalControllerCheckFn fn)
{
	s_ExternalControllerCheck = fn;
}

bool NavigationSystem::IsExternallyControlled(const entt::registry& world, entt::entity entity)
{
	return s_ExternalControllerCheck && s_ExternalControllerCheck(world, entity);
}

NavigationSystem* NavigationSystem::Create(void* arg)
{
	NavigationSystem* instance = new NavigationSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void NavigationSystem::Free()
{
	ClearNavGrids();
	ClearNavMeshes();
	ISystem::Free();
}

ComponentAccessDesc NavigationSystem::GetAccessDesc() const
{
	return ComponentAccessDesc{}
		.Read<FlagComponent>()
		.Read<HierarchyComponent>()
		.Read<WorldTransformComponent>()
		.Read<NavMeshLinkComponent>()
		.Read<TagComponent>()
		.Write<NavAgentComponent>()
		.Write<TransformComponent>()
		.AllowParallel(false);
}

void NavigationSystem::OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt)
{
	if (!SystemManager::IsGameplayUpdateAllowed())
	{
		return;
	}

	if (activeScenes.empty())
	{
		ProcessRegistry(registry, dt, nullptr);
	}
	else
	{
		for (Scene* scene : activeScenes)
		{
			if (scene && scene->IsActive() && !scene->IsPaused())
			{
				ProcessScene(*scene, dt);
			}
		}
	}
}

void NavigationSystem::SetSceneNavGrid(const Scene* scene, std::shared_ptr<NavGrid> grid)
{
	if (scene)
	{
		std::lock_guard<std::mutex> lock(s_SceneNavMutex);
		s_SceneNavGrids[scene] = std::move(grid);
	}
}

std::shared_ptr<NavGrid> NavigationSystem::GetSceneNavGrid(const Scene* scene)
{
	if (!scene)
	{
		return nullptr;
	}
	std::lock_guard<std::mutex> lock(s_SceneNavMutex);
	const auto it = s_SceneNavGrids.find(scene);
	if (it != s_SceneNavGrids.end())
	{
		return it->second;
	}
	return nullptr;
}

void NavigationSystem::RemoveSceneNavGrid(const Scene* scene)
{
	if (scene)
	{
		std::lock_guard<std::mutex> lock(s_SceneNavMutex);
		s_SceneNavGrids.erase(scene);
	}
}

void NavigationSystem::ClearNavGrids()
{
	std::lock_guard<std::mutex> lock(s_SceneNavMutex);
	s_SceneNavGrids.clear();
}

void NavigationSystem::SetSceneNavMesh(const Scene* scene, std::shared_ptr<NavMesh> navMesh)
{
	if (scene)
	{
		{
			std::lock_guard<std::mutex> lock(s_SceneNavMutex);
			s_SceneNavMeshes[scene] = std::move(navMesh);
		}
		RefreshSceneMovementLinks(*scene);
	}
}

void NavigationSystem::RefreshSceneMovementLinks(const Scene& scene)
{
	auto mesh = GetSceneNavMesh(&scene);
	if (!mesh || !mesh->IsValid())
		return;

	mesh->ClearSceneMovementLinks();
	const auto& world = scene.GetRegistry();
	auto links = world.view<const NavMeshLinkComponent, const TransformComponent>();
	for (auto entity : links)
	{
		if (!IsComponentEnabled<NavMeshLinkComponent>(world, entity))
			continue;

		const auto* flag = world.try_get<FlagComponent>(entity);
		if (flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead)))
			continue;

		const auto& link = links.get<const NavMeshLinkComponent>(entity);
		mat4 transform(1.0f);
		if (!TransformSystem::TryGetWorldMatrix(world, entity, transform))
		{
			BAM_LOG(Warn, "Engine", "Navigation", "NavMesh link rejected for entity {}.", entt::to_integral(entity));
			continue;
		}
		NavMeshMovementLink movement{ vec3(transform[3]), vec3(transform * vec4(link.landingOffset, 1.0f)),
			link.movement, link.duration, link.arcHeight };
		if (!mesh->AddMovementLinkInternal(movement, 0.5f, true))
		{
			BAM_LOG(Warn, "Engine", "Navigation", "NavMesh link rejected for entity {}.", entt::to_integral(entity));
			continue;
		}
		if (link.bidirectional && link.movement == ENavMeshMovement::Jump)
		{
			std::swap(movement.start, movement.end);
			if (!mesh->AddMovementLinkInternal(movement, 0.5f, true))
				BAM_LOG(Warn, "Engine", "Navigation", "Reverse NavMesh link rejected for entity {}.", entt::to_integral(entity));
		}
	}
}

std::shared_ptr<NavMesh> NavigationSystem::GetSceneNavMesh(const Scene* scene)
{
	if (!scene)
	{
		return nullptr;
	}
	std::lock_guard<std::mutex> lock(s_SceneNavMutex);
	const auto it = s_SceneNavMeshes.find(scene);
	if (it != s_SceneNavMeshes.end())
	{
		return it->second;
	}
	return nullptr;
}

bool NavigationSystem::TrySetClickDestination(Scene& scene, const mat4& inverseViewProjection, const vec2& uv, bool held)
{
	if (!scene.IsActive() || scene.IsPaused())
		return false;

	const auto mesh = GetSceneNavMesh(&scene);
	if (!mesh || !mesh->IsValid())
		return false;

	auto& world = scene.GetRegistry();
	auto agents = world.view<NavAgentComponent, TransformComponent>();
	entt::entity agentEntity = entt::null;
	for (auto entity : agents)
	{
		const auto& agent = agents.get<NavAgentComponent>(entity);
		const auto* flag = world.try_get<FlagComponent>(entity);
		if (!agent.clickToMove || !IsComponentEnabled(world, entity, agent) ||
			(flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead) ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Paused))) ||
			(TryGetEnabledComponent<CharacterControllerComponent>(world, entity) &&
				IsExternallyControlled(world, entity)))
			continue;
		if (agentEntity != entt::null)
			return false;
		agentEntity = entity;
	}
	if (agentEntity == entt::null)
		return false;

	auto& agent = agents.get<NavAgentComponent>(agentEntity);
	if (held && agent.clickRetargetCooldown > 0.0f)
		return false;
	agent.clickRetargetCooldown = 0.1f;

	Ray ray;
	RaycastQuery query;
	query.ignoreEntity = agentEntity;
	if (!PickingManager::TryBuildRay(inverseViewProjection, uv, ray, &query.maxDistance))
		return false;

	SceneRaycastHit hit;
	vec3 snapped(0.0f);
	if (!PhysicsSystem::Raycast(scene, ray, hit, query) || hit.Hit.normal.y <= 0.0f ||
		mesh->FindClosestPolygon(hit.Hit.point, &snapped) < 0 || glm::distance(hit.Hit.point, snapped) > 0.5f)
		return false;

	if (held && (agent.hasDestination || agent.reachedDestination || agent.movementFailed) &&
		glm::distance(agent.targetPosition, snapped) < 0.25f)
		return false;

	agent.SetDestination(snapped);
	return true;
}

void NavigationSystem::RemoveSceneNavMesh(const Scene* scene)
{
	if (scene)
	{
		std::lock_guard<std::mutex> lock(s_SceneNavMutex);
		s_SceneNavMeshes.erase(scene);
	}
}

void NavigationSystem::ClearNavMeshes()
{
	std::lock_guard<std::mutex> lock(s_SceneNavMutex);
	s_SceneNavMeshes.clear();
}

void NavigationSystem::ProcessScene(Scene& scene, f32 dt)
{
	ProcessRegistry(scene.GetRegistry(), dt, &scene);
}

void NavigationSystem::ProcessRegistry(entt::registry& world, f32 dt, const Scene* scene)
{
	// ─────────────────────────────────────────────────────────────
	// 1. 에이전트 경로 탐색 및 이동 추종 (NavAgentComponent)
	// ─────────────────────────────────────────────────────────────
	std::shared_ptr<NavMesh> defaultNavMesh;
	std::shared_ptr<NavGrid> defaultNavGrid;
	const ENavigationBackend resolvedBackend = NavigationQuery::ResolveData(scene, &world, ENavigationBackend::Auto, defaultNavMesh, defaultNavGrid);
	if (resolvedBackend == ENavigationBackend::NavMesh3D && !defaultNavGrid)
	{
		std::shared_ptr<NavMesh> unusedMesh;
		if (NavigationQuery::ResolveData(scene, &world, ENavigationBackend::NavGridXZ, unusedMesh, defaultNavGrid) == ENavigationBackend::Auto)
		{
			(void)NavigationQuery::ResolveData(scene, &world, ENavigationBackend::NavGridXY2D, unusedMesh, defaultNavGrid);
		}
	}
	const bool useNavMesh = (defaultNavMesh && defaultNavMesh->IsValid());

	auto agentView = world.view<NavAgentComponent, TransformComponent>();
	for (auto entity : agentView)
	{
		if (!IsComponentEnabled<NavAgentComponent>(world, entity))
		{
			continue;
		}

		if (const auto* flag = world.try_get<FlagComponent>(entity))
		{
			if (!flag->IsActiveInHierarchy() ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Dead) ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Paused))
			{
				continue;
			}
		}

		auto& agent = agentView.get<NavAgentComponent>(entity);
		if (agent.clickRetargetCooldown > 0.0f && std::isfinite(dt) && dt > 0.0f)
			agent.clickRetargetCooldown = glm::max(0.0f, agent.clickRetargetCooldown - dt);
		auto& transform = agentView.get<TransformComponent>(entity);
		auto* controller = TryGetEnabledComponent<CharacterControllerComponent>(world, entity);
		const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
		if (controller && (!scene || !world.all_of<WorldTransformComponent>(entity) ||
			IsExternallyControlled(world, entity) ||
			(hierarchy && hierarchy->parent != entt::null)))
			continue;

		// 경로 재계산 요청 처리 (NavMesh 우선, 미등록 시 NavGrid 폴백)
		if (agent.hasDestination && agent.traversalElapsed == 0.0f &&
			(agent.pathPending || (agent.autoRepath && agent.path.empty())))
		{
			const bool avoidingFailedLinks = !agent.excludedMovementLinks.empty();
			if (avoidingFailedLinks && controller && !controller->IsGrounded)
				continue;
			if (avoidingFailedLinks && !useNavMesh)
			{
				agent.FailMovement();
				continue;
			}

			if (useNavMesh || defaultNavGrid)
			{
				const vec3 currentPos = GetEntityWorldPosition(world, entity);
				if (avoidingFailedLinks)
				{
					vec3 nearest(0.0f);
					if (defaultNavMesh->FindClosestPolygon(currentPos, &nearest) < 0 ||
						glm::distance(currentPos, nearest) > glm::max(0.5f, agent.agentRadius))
					{
						agent.FailMovement();
						continue;
					}
				}

				agent.ClearPath();
				const bool pathFound = useNavMesh
					? defaultNavMesh->FindPath(currentPos, agent.targetPosition, agent.path,
						agent.pathTraversals, agent.excludedMovementLinks)
					: defaultNavGrid->FindPath(currentPos, agent.targetPosition, agent.path);
				if (pathFound)
				{
					agent.pathPending = false;
					agent.currentWaypointIndex = 0;
					agent.reachedDestination = false;
				}
				else
				{
					agent.FailMovement();
					continue;
				}
			}
		}

		// 경로 추종 이동
		if (agent.HasActivePath())
		{
			const vec3 currentPos = GetEntityWorldPosition(world, entity);
			const vec3 targetWaypoint = agent.path[agent.currentWaypointIndex];

			const auto traversal = std::lower_bound(agent.pathTraversals.begin(), agent.pathTraversals.end(),
				agent.currentWaypointIndex, [](const NavMeshPathTraversal& entry, size_t waypointIndex)
				{
					return entry.endWaypointIndex < waypointIndex;
				});
			if (controller)
			{
				FollowPathWithCharacterController(agent, *controller, currentPos,
					traversal != agent.pathTraversals.end() ? &*traversal : nullptr,
					useNavMesh ? defaultNavMesh.get() : nullptr, world, entity, dt);
				// KCC 이동도 KCC 없는 경로처럼 진행 방향(+Z 전방)을 바라본다.
				if (const vec2 facing(controller->MoveInput.x, controller->MoveInput.z); glm::length2(facing) > 1e-4f)
					(void)transform.SetEulerRotation(vec3(0.0f, glm::degrees(std::atan2(facing.x, facing.y)), 0.0f));
				continue;
			}
			if (traversal != agent.pathTraversals.end() &&
				traversal->endWaypointIndex - agent.currentWaypointIndex <= 1)
			{
				agent.velocity = vec3(0.0f);
				if (!std::isfinite(dt) || dt <= 0.0f || !std::isfinite(agent.moveSpeed) || agent.moveSpeed <= 0.0f)
				{
					continue;
				}

				const auto& link = traversal->link;
				const bool onLink = traversal->endWaypointIndex == agent.currentWaypointIndex;
				f32 elapsed = agent.traversalElapsed;
				bool reachedWaypoint = false;
				vec3 nextPosition = link.start;
				if (onLink)
				{
					elapsed = glm::min(elapsed + dt, link.duration);
					const f32 t = elapsed / link.duration;
					nextPosition = glm::mix(link.start, link.end, t);
					if (link.movement == ENavMeshMovement::Jump)
					{
						nextPosition.y += (4.0f * t * (1.0f - t)) * link.arcHeight;
					}
					else
					{
						nextPosition.y = glm::mix(link.start.y, link.end.y, t * t);
					}
					reachedWaypoint = elapsed == link.duration;
				}
				else
				{
					const f32 distance = glm::distance(currentPos, link.start);
					const f32 step = agent.moveSpeed * dt;
					reachedWaypoint = distance <= step;
					if (!reachedWaypoint)
					{
						nextPosition = glm::mix(currentPos, link.start, step / distance);
					}
				}

				if (SetTraversalPosition(world, entity, nextPosition))
				{
					agent.velocity = (nextPosition - currentPos) / dt;
					agent.traversalElapsed = reachedWaypoint ? 0.0f : elapsed;
					if (reachedWaypoint && onLink && !agent.pathPending &&
						traversal->endWaypointIndex + 1 == agent.path.size())
					{
						agent.reachedDestination = true;
						agent.hasDestination = false;
						agent.velocity = vec3(0.0f);
					}
					else if (reachedWaypoint)
					{
						++agent.currentWaypointIndex;
					}
				}
				continue;
			}

			const bool is2DXY = (!useNavMesh && defaultNavGrid && defaultNavGrid->Is2DXY());
			const vec2 currentPlanar = is2DXY ? vec2(currentPos.x, currentPos.y) : vec2(currentPos.x, currentPos.z);
			const vec2 targetPlanar = is2DXY ? vec2(targetWaypoint.x, targetWaypoint.y) : vec2(targetWaypoint.x, targetWaypoint.z);
			const vec2 diff = targetPlanar - currentPlanar;
			const f32 dist = glm::length(diff);

			const bool isLast = (agent.currentWaypointIndex + 1 >= agent.path.size());
			const f32 arrivalThreshold = isLast ? agent.stoppingDistance : glm::max(0.15f, agent.agentRadius * 0.5f);

			if (dist <= arrivalThreshold)
			{
				if (isLast)
				{
					agent.reachedDestination = true;
					agent.hasDestination = false;
					agent.velocity = vec3(0.0f);
					if (is2DXY)
					{
						if (auto* rb2d = world.try_get<RigidBody2DComponent>(entity); rb2d && rb2d->BodyType == ERigidBodyType::Dynamic)
						{
							rb2d->LinearVelocity = vec2(0.0f);
						}
					}
				}
				else
				{
					agent.currentWaypointIndex++;
				}
			}
			else
			{
				const vec2 moveDir = dist > 1e-4f ? (diff / dist) : vec2(0.0f);
				if (is2DXY)
				{
					if (auto* rb2d = world.try_get<RigidBody2DComponent>(entity); rb2d && rb2d->BodyType == ERigidBodyType::Dynamic)
					{
						const f32 desiredSpeed = std::min(agent.moveSpeed, dist * 8.0f);
						rb2d->LinearVelocity = moveDir * desiredSpeed;
						agent.velocity = vec3(rb2d->LinearVelocity.x, rb2d->LinearVelocity.y, 0.0f);
						continue;
					}
				}

				f32 moveStep = agent.moveSpeed * dt;
				if (moveStep > dist)
				{
					moveStep = dist;
				}

				const vec2 newPlanar = currentPlanar + moveDir * moveStep;
				if (is2DXY)
				{
					agent.velocity = vec3(moveDir.x * agent.moveSpeed, moveDir.y * agent.moveSpeed, 0.0f);
					(void)transform.SetLocalPosition(vec3(newPlanar.x, newPlanar.y, transform.position.z));
				}
				else
				{
					const f32 t = dist > 1e-4f ? (moveStep / dist) : 1.0f;
					const f32 newY = useNavMesh ? glm::mix(currentPos.y, targetWaypoint.y, t) : transform.position.y;
					const f32 velY = (useNavMesh && dt > 1e-5f) ? ((newY - currentPos.y) / dt) : 0.0f;
					agent.velocity = vec3(moveDir.x * agent.moveSpeed, velY, moveDir.y * agent.moveSpeed);

					(void)transform.SetLocalPosition(vec3(newPlanar.x, newY, newPlanar.y));

					// 진행 방향을 향하도록 Yaw 회전 갱신 (+Z 전방 기준)
					if (glm::length2(moveDir) > 1e-4f)
					{
						const f32 yawRad = std::atan2(moveDir.x, moveDir.y);
						(void)transform.SetEulerRotation(vec3(0.0f, glm::degrees(yawRad), 0.0f));
					}
				}

				// 최상위 엔티티인 경우 월드 변환 행렬 동기화
				const auto* hier = world.try_get<HierarchyComponent>(entity);
				if (!hier || hier->parent == entt::null)
				{
					if (auto* wt = world.try_get<WorldTransformComponent>(entity))
					{
						TransformSystem::UpdateRootWorld(transform, *wt);
					}
				}
			}
		}
	}

	// ─────────────────────────────────────────────────────────────
	// 2. AI 인지 시스템 (AIPerceptionComponent)
	// ─────────────────────────────────────────────────────────────
	auto perceptionView = world.view<AIPerceptionComponent, TransformComponent>();
	for (auto aiEntity : perceptionView)
	{
		if (!IsComponentEnabled<AIPerceptionComponent>(world, aiEntity))
		{
			continue;
		}

		if (const auto* flag = world.try_get<FlagComponent>(aiEntity))
		{
			if (!flag->IsActiveInHierarchy() ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Dead) ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Paused))
			{
				continue;
			}
		}

		auto& perception = perceptionView.get<AIPerceptionComponent>(aiEntity);
		const auto& aiTransform = perceptionView.get<TransformComponent>(aiEntity);

		vec3 aiPos = aiTransform.position;
		vec3 forward = aiTransform.GetLocalForward();
		if (const auto* wt = world.try_get<WorldTransformComponent>(aiEntity))
		{
			aiPos = vec3(wt->worldMatrix[3]);
			const vec3 fwd = vec3(wt->worldMatrix[2]);
			if (glm::length2(fwd) > 1e-6f)
			{
				forward = glm::normalize(fwd);
			}
		}

		entt::entity bestTarget = entt::null;
		vec3 bestTargetPos(0.0f);
		bool bestHasLOS = false;
		f32 closestDistSq = std::numeric_limits<f32>::max();

		const std::wstring targetTagW = Engine::Unicode::Utf8ToWide(perception.targetTag);

		auto candidateView = world.view<TransformComponent>();
		for (auto candEntity : candidateView)
		{
			if (candEntity == aiEntity || !world.valid(candEntity))
			{
				continue;
			}

			if (const auto* cFlag = world.try_get<FlagComponent>(candEntity))
			{
				if (!cFlag->IsActiveInHierarchy() || HasFlag(cFlag->effectiveFlags, EEntityFlag::Dead))
				{
					continue;
				}
			}

			// 태그 매칭 검사
			if (!perception.targetTag.empty())
			{
				const auto* tagComp = world.try_get<TagComponent>(candEntity);
				if (!tagComp || !tagComp->HasTag(targetTagW))
				{
					continue;
				}
			}

			const vec3 candPos = GetEntityWorldPosition(world, candEntity);
			const vec3 toTarget = candPos - aiPos;
			const f32 distSq = glm::dot(toTarget, toTarget);
			const f32 maxPerceptionRange = glm::max(perception.sightRange, perception.hearingRange);

			if (distSq > maxPerceptionRange * maxPerceptionRange)
			{
				continue;
			}

			const f32 dist = glm::sqrt(distSq);
			bool canSense = false;
			bool hasLOS = false;

			// 시야각 및 시야 범위 검사
			if (dist <= perception.sightRange)
			{
				const vec3 toTargetDir = dist > 1e-4f ? (toTarget / dist) : forward;
				const f32 dotVal = glm::clamp(glm::dot(forward, toTargetDir), -1.0f, 1.0f);
				const f32 angleDeg = glm::degrees(std::acos(dotVal));

				if (angleDeg <= perception.sightHalfAngleDegrees)
				{
					bool blocked = false;
					if (perception.requireLineOfSight && scene != nullptr)
					{
						const Ray ray(aiPos + vec3(0.0f, 0.5f, 0.0f), toTargetDir);
						SceneRaycastHit hit;
						RaycastQuery query;
						query.maxDistance = dist;
						query.ignoreEntity = aiEntity;
						query.includeTrigger = false;

						if (PhysicsSystem::Raycast(*scene, ray, hit, query))
						{
							if (hit.Entity != candEntity && hit.Hit.distance < dist - 0.05f)
							{
								blocked = true;
							}
						}
					}

					if (!blocked)
					{
						canSense = true;
						hasLOS = true;
					}
				}
			}

			// 청각 범위 검사 (시각 미감지 시 보완)
			if (!canSense && dist <= perception.hearingRange)
			{
				canSense = true;
				hasLOS = false;
			}

			if (canSense)
			{
				if (bestTarget == entt::null || (hasLOS && !bestHasLOS) || (hasLOS == bestHasLOS && distSq < closestDistSq))
				{
					bestTarget = candEntity;
					bestTargetPos = candPos;
					bestHasLOS = hasLOS;
					closestDistSq = distSq;
				}
			}
		}

		if (bestTarget != entt::null)
		{
			perception.detectedTarget = bestTarget;
			perception.lastKnownTargetPos = bestTargetPos;
			perception.hasLineOfSight = bestHasLOS;
			perception.timeSinceLastSeen = 0.0f;
		}
		else
		{
			perception.hasLineOfSight = false;
			if (perception.detectedTarget != entt::null)
			{
				perception.timeSinceLastSeen += dt;
				if (perception.timeSinceLastSeen > perception.targetMemoryDuration || !world.valid(perception.detectedTarget))
				{
					perception.ClearTarget();
				}
			}
		}
	}
}

namespace
{
	void RegisterNavigationSceneHooks()
	{
		SceneNavigationHooks hooks{};
		hooks.OnSceneDestroyed = [](const Scene* scene)
		{
			NavigationSystem::RemoveSceneNavGrid(scene);
			NavigationSystem::RemoveSceneNavMesh(scene);
		};
		hooks.RestoreSceneNavigation = [](Scene& scene)
		{
			if (!scene.GetNavGridPath().empty())
			{
				auto grid = std::make_shared<NavGrid>();
				if (grid->LoadFromFile(NavGrid::ResolveDataPath(scene.GetNavGridPath())))
					NavigationSystem::SetSceneNavGrid(&scene, std::move(grid));
			}
			if (!scene.GetNavMeshPath().empty())
			{
				auto mesh = std::make_shared<NavMesh>();
				if (mesh->LoadFromFile(NavMesh::ResolveDataPath(scene.GetNavMeshPath())))
				{
					scene.UpdateHierarchyFlags();
					NavigationSystem::SetSceneNavMesh(&scene, std::move(mesh));
				}
			}
		};
		SceneDomainHooks::SetNavigationHooks(hooks);
	}

	struct NavigationSceneHooksAutoRegister
	{
		NavigationSceneHooksAutoRegister() { RegisterNavigationSceneHooks(); }
	};
	NavigationSceneHooksAutoRegister g_NavigationSceneHooksAutoRegister;
}

END
