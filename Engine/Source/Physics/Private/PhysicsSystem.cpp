#include "PhysicsSystem.h"
#include "ComponentEnable.h"
#include "Config.h"
#include "TimeManager.h"
#include "Logger.h"
#include "PhysicsComponent.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "HierarchyComponent.h"
#include "FlagComponent.h"
#include "Collision.h"
#include "Entity.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"
#include "ColliderComponent.h"
#include "PhysicsMaterial.h"
#include "PhysicsDomainHooks.h"
#include "TriggerCallbackComponent.h"
#include "CharacterControllerComponent.h"
#include "EventBindingSystem.h"
#include "NativeScriptSystem.h"

#if defined(BAMENGINE_HAS_JOLT)
#include "JoltPhysicsWorld.h"
#endif

#if defined(BAMENGINE_HAS_BOX2D)
#include "Box2DPhysicsWorld.h"
#endif

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>

namespace
{
	using namespace Engine;

	using PhysicsTriggerPair = std::pair<entt::entity, entt::entity>;
	using PhysicsCollisionPair = std::pair<entt::entity, entt::entity>;
	using PhysicsShape2D = std::variant<Rect, Circle, Capsule>;

	struct PhysicsTriggerState
	{
		std::set<PhysicsTriggerPair> Previous;
		std::vector<TriggerEvent> Events;
	};

	struct PhysicsTriggerState3D
	{
		std::set<PhysicsTriggerPair> Previous;
		std::vector<TriggerEvent> Events;
	};

	struct PhysicsCollisionState2D
	{
		std::set<PhysicsCollisionPair> Previous;
		std::vector<CollisionEvent> Events;
	};

	struct PhysicsCollisionState3D
	{
		std::set<PhysicsCollisionPair> Previous;
		std::vector<CollisionEvent> Events;
	};

#if defined(BAMENGINE_HAS_JOLT)
	struct ScenePhysicsWorld3D
	{
		std::unique_ptr<JoltPhysicsWorld> World;
	};

	JoltPhysicsWorld& GetOrCreateWorld3D(entt::registry& world)
	{
		auto* holder = world.ctx().find<ScenePhysicsWorld3D>();
		if (!holder)
		{
			holder = &world.ctx().emplace<ScenePhysicsWorld3D>();
			holder->World = std::make_unique<JoltPhysicsWorld>();
		}
		else if (!holder->World)
		{
			holder->World = std::make_unique<JoltPhysicsWorld>();
		}
		return *holder->World;
	}

	JoltPhysicsWorld& GetOrCreateWorld3D(const Scene& scene)
	{
		return GetOrCreateWorld3D(const_cast<entt::registry&>(scene.GetRegistry()));
	}
#endif

#if defined(BAMENGINE_HAS_BOX2D)
	struct ScenePhysicsWorld2D
	{
		std::unique_ptr<Box2DPhysicsWorld> World;
	};

	Box2DPhysicsWorld& GetOrCreateWorld2D(entt::registry& world)
	{
		auto* holder = world.ctx().find<ScenePhysicsWorld2D>();
		if (!holder)
		{
			holder = &world.ctx().emplace<ScenePhysicsWorld2D>();
			holder->World = std::make_unique<Box2DPhysicsWorld>();
		}
		else if (!holder->World)
		{
			holder->World = std::make_unique<Box2DPhysicsWorld>();
		}
		return *holder->World;
	}

	Box2DPhysicsWorld& GetOrCreateWorld2D(const Scene& scene)
	{
		return GetOrCreateWorld2D(const_cast<entt::registry&>(scene.GetRegistry()));
	}
#endif

	PhysicsSettings s_PhysicsSettings;
	std::optional<PhysicsSettings> s_PreviousPhysics;
	f32 s_PreviousStep = 0.f;
	std::vector<PhysicsSystem::GlobalTriggerCallback> s_GlobalTriggerCallbacks;
	PhysicsSystem::ExternalTriggerDispatchCallback s_ExternalTriggerDispatcher = nullptr;
	std::vector<PhysicsSystem::GlobalCollisionCallback> s_GlobalCollisionCallbacks;

	mat3 GetPhysicsMatrix2D(const mat4& world)
	{
		return mat3(
			vec3(world[0].x, world[0].y, 0.f),
			vec3(world[1].x, world[1].y, 0.f),
			vec3(world[3].x, world[3].y, 1.f));
	}

	bool TryBuildPhysicsShape2D(const entt::registry& world, entt::entity entity, PhysicsShape2D& result)
	{
		const auto* activeCollider = TryGetEnabledComponent<Collider2DComponent>(world, entity);
		if (!activeCollider || !activeCollider->GetSettings().Enabled)
			return false;
		const auto& collider = *activeCollider;

		const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
		if (hierarchy && hierarchy->parent != entt::null)
			return false;

		const auto* flag = world.try_get<FlagComponent>(entity);
		if (flag && (!flag->IsActive() || HasFlag(flag->flags, EEntityFlag::Paused) || HasFlag(flag->flags, EEntityFlag::Dead)))
			return false;

		const auto& worldTransform = world.get<WorldTransformComponent>(entity);
		const glm::dmat4 matrix(worldTransform.worldMatrix);
		const glm::dvec2 axisX(matrix[0]);
		const glm::dvec2 axisY(matrix[1]);
		const double scaleX = glm::length(axisX);
		const double scaleY = glm::length(axisY);
		const double limit = std::numeric_limits<f32>::max();
		constexpr double tolerance = 1.0e-6;

		if (!std::isfinite(scaleX) || !std::isfinite(scaleY) || scaleX <= 0.0 || scaleY <= 0.0 ||
			std::abs(matrix[0].z) > scaleX * tolerance ||
			std::abs(matrix[1].z) > scaleY * tolerance)
			return false;

		const glm::dvec2 offset(collider.GetOffset());
		const glm::dvec2 worldCenter(matrix * glm::dvec4(offset, 0.0, 1.0));
		if (!std::isfinite(worldCenter.x) || !std::isfinite(worldCenter.y) ||
			std::abs(worldCenter.x) > limit || std::abs(worldCenter.y) > limit)
			return false;

		if (const auto* box = std::get_if<Box2DShape>(&collider.GetShape()))
		{
			if (!box->HasValidParameters())
				return false;
			const vec2 halfSize = box->Size * 0.5f;
			const vec2 minimum = collider.GetOffset() - halfSize;
			const Rect bounds(minimum.x, minimum.y, box->Size.x, box->Size.y);
			if (halfSize.x <= 0.f || halfSize.y <= 0.f || !IsFinite(minimum) ||
				!std::isfinite(bounds.Right()) || !std::isfinite(bounds.Bottom()))
				return false;
			result = bounds;
			return true;
		}

		if (std::abs(scaleX - scaleY) > tolerance * glm::max(scaleX, scaleY) ||
			std::abs(glm::dot(axisX / scaleX, axisY / scaleY)) > tolerance)
			return false;

		const auto* circle = std::get_if<Circle2DShape>(&collider.GetShape());
		const auto* capsule = std::get_if<Capsule2DShape>(&collider.GetShape());
		if (circle && !circle->HasValidParameters())
			return false;
		if (!circle && (!capsule || !capsule->HasValidParameters()))
			return false;

		const double localRadius = circle ? circle->Radius : capsule->Radius;
		const double scaledRadius = localRadius * ((scaleX + scaleY) * 0.5);
		if (!std::isfinite(scaledRadius) || scaledRadius <= 0.0 || scaledRadius > limit)
			return false;

		const f32 radius = static_cast<f32>(scaledRadius);
		if (circle)
		{
			result = Circle(vec2(worldCenter), radius);
			return true;
		}

		const double halfSegment = static_cast<double>(capsule->Height) * 0.5 - capsule->Radius;
		const glm::dvec2 segmentOffset = axisY * halfSegment;
		const glm::dvec2 first = worldCenter - segmentOffset;
		const glm::dvec2 second = worldCenter + segmentOffset;
		if (!std::isfinite(first.x) || !std::isfinite(first.y) || !std::isfinite(second.x) || !std::isfinite(second.y))
			return false;

		result = Capsule(vec3(vec2(first), 0.f), vec3(vec2(second), 0.f), radius);
		return true;
	}

	bool IntersectsPhysicsShapes2D(const entt::registry& world, entt::entity entityA, entt::entity entityB,
		const PhysicsShape2D& shapeA, const PhysicsShape2D& shapeB, HitResult& hit)
	{
		const mat4& worldA = world.get<WorldTransformComponent>(entityA).worldMatrix;
		const mat4& worldB = world.get<WorldTransformComponent>(entityB).worldMatrix;

		return std::visit([&](const auto& a, const auto& b)
		{
			using ShapeA = std::decay_t<decltype(a)>;
			using ShapeB = std::decay_t<decltype(b)>;

			if constexpr (std::is_same_v<ShapeA, Rect> && std::is_same_v<ShapeB, Rect>)
				return Collision::Intersects(a, GetPhysicsMatrix2D(worldA), b, GetPhysicsMatrix2D(worldB), hit);
			else if constexpr (std::is_same_v<ShapeA, Rect>)
				return Collision::Intersects(a, GetPhysicsMatrix2D(worldA), b, hit);
			else if constexpr (std::is_same_v<ShapeB, Rect>)
				return Collision::Intersects(a, b, GetPhysicsMatrix2D(worldB), hit);
			else if constexpr (std::is_same_v<ShapeA, Capsule> && std::is_same_v<ShapeB, Capsule>)
				return Collision::Intersects2D(a, b, hit);
			else
				return Collision::Intersects(a, b, hit);
		}, shapeA, shapeB);
	}

	void ComputePhysicsShapeWorldAABB2D(const entt::registry& world, entt::entity entity,
		const PhysicsShape2D& shape, vec2& outMin, vec2& outMax)
	{
		if (const auto* r = std::get_if<Rect>(&shape))
		{
			const mat4& worldMatrix = world.get<WorldTransformComponent>(entity).worldMatrix;
			outMin = vec2(std::numeric_limits<f32>::max());
			outMax = vec2(-std::numeric_limits<f32>::max());
			for (int index = 0; index < 4; ++index)
			{
				const f32 x = (index & 1) ? r->Right() : r->left;
				const f32 y = (index & 2) ? r->Bottom() : r->top;
				const vec2 pt(worldMatrix * vec4(x, y, 0.0f, 1.0f));
				outMin = glm::min(outMin, pt);
				outMax = glm::max(outMax, pt);
			}
		}
		else if (const auto* c = std::get_if<Circle>(&shape))
		{
			outMin = c->center - vec2(c->radius);
			outMax = c->center + vec2(c->radius);
		}
		else if (const auto* cap = std::get_if<Capsule>(&shape))
		{
			outMin = glm::min(vec2(cap->pointA), vec2(cap->pointB)) - vec2(cap->radius);
			outMax = glm::max(vec2(cap->pointA), vec2(cap->pointB)) + vec2(cap->radius);
		}
	}

	bool ComputeColliderWorldAABB3D(const ColliderComponent& col, const mat4& worldMatrix, BoundingBox& outAABB)
	{
		const vec3 worldCenter = vec3(worldMatrix * vec4(col.GetOffset(), 1.0f));
		const vec3 col0 = vec3(worldMatrix[0]);
		const vec3 col1 = vec3(worldMatrix[1]);
		const vec3 col2 = vec3(worldMatrix[2]);

		if (const auto* box = std::get_if<BoxShape>(&col.GetShape()))
		{
			if (!box->HasValidParameters()) return false;
			const vec3 halfSize = box->Size * 0.5f;
			const vec3 extent = glm::abs(col0) * halfSize.x + glm::abs(col1) * halfSize.y + glm::abs(col2) * halfSize.z;
			outAABB = BoundingBox(worldCenter - extent, worldCenter + extent);
			return true;
		}
		if (const auto* sphere = std::get_if<SphereShape>(&col.GetShape()))
		{
			if (!sphere->HasValidParameters()) return false;
			const f32 maxScale = glm::max(glm::length(col0), glm::max(glm::length(col1), glm::length(col2)));
			const vec3 extent(sphere->Radius * maxScale);
			outAABB = BoundingBox(worldCenter - extent, worldCenter + extent);
			return true;
		}
		if (const auto* cap = std::get_if<CapsuleShape>(&col.GetShape()))
		{
			if (!cap->HasValidParameters()) return false;
			const f32 halfSegment = std::max(0.0f, (cap->Height * 0.5f) - cap->Radius);
			const f32 scaleXZ = glm::max(glm::length(col0), glm::length(col2));
			const vec3 extent = glm::abs(col1) * halfSegment + vec3(cap->Radius * scaleXZ);
			outAABB = BoundingBox(worldCenter - extent, worldCenter + extent);
			return true;
		}
		return false;
	}

	bool TryMakeTerrainProbe(const ColliderComponent& col, const mat4& worldMatrix, TerrainProbeShape& out)
	{
		const mat4 colliderWorld = worldMatrix * glm::translate(mat4(1.0f), col.GetOffset());
		out = {};
		out.center = vec3(colliderWorld[3]);
		if (const auto* box = std::get_if<BoxShape>(&col.GetShape()))
		{
			if (!box->HasValidParameters()) return false;
			for (int i = 0; i < 3; ++i)
				out.axes[i] = vec3(colliderWorld[i]) * (box->Size[i] * 0.5f);
			return true;
		}
		if (const auto* sphere = std::get_if<SphereShape>(&col.GetShape()))
		{
			if (!sphere->HasValidParameters()) return false;
			out.radius = sphere->Radius * glm::max(glm::length(vec3(colliderWorld[0])),
				glm::max(glm::length(vec3(colliderWorld[1])), glm::length(vec3(colliderWorld[2]))));
			return true;
		}
		if (const auto* cap = std::get_if<CapsuleShape>(&col.GetShape()))
		{
			if (!cap->HasValidParameters()) return false;
			out.axes[0] = vec3(colliderWorld[1]) * std::max(0.0f, (cap->Height * 0.5f) - cap->Radius);
			out.radius = cap->Radius * glm::max(glm::length(vec3(colliderWorld[0])), glm::length(vec3(colliderWorld[2])));
			return true;
		}
		return false;
	}

	TerrainProbeShape MakeTerrainProbe(const BoundingSphere& sphere)
	{
		TerrainProbeShape probe;
		probe.center = sphere.center;
		probe.radius = sphere.radius;
		return probe;
	}

	TerrainProbeShape MakeTerrainProbe(const BoundingBox& box)
	{
		TerrainProbeShape probe;
		const vec3 half = (box.max - box.min) * 0.5f;
		probe.center = (box.min + box.max) * 0.5f;
		probe.axes[0] = vec3(half.x, 0.0f, 0.0f);
		probe.axes[1] = vec3(0.0f, half.y, 0.0f);
		probe.axes[2] = vec3(0.0f, 0.0f, half.z);
		return probe;
	}

	TerrainProbeShape MakeTerrainProbe(const Capsule& capsule)
	{
		TerrainProbeShape probe;
		probe.center = (capsule.pointA + capsule.pointB) * 0.5f;
		probe.axes[0] = (capsule.pointB - capsule.pointA) * 0.5f;
		probe.radius = capsule.radius;
		return probe;
	}

	bool PassRaycastFilter(const entt::registry& world, entt::entity entity,
		const ColliderSettings& settings, const RaycastQuery& query)
	{
		if (entity == query.ignoreEntity) return false;
		if (!settings.Enabled) return false;
		if (!query.includeTrigger && settings.IsTrigger) return false;
		if ((settings.CollisionLayer & query.layerMask) == 0u) return false;
		const auto* flag = world.try_get<FlagComponent>(entity);
		if (flag && (!flag->IsActive() || HasFlag(flag->flags, EEntityFlag::Paused) || HasFlag(flag->flags, EEntityFlag::Dead)))
			return false;
		return true;
	}

	bool TryGetWorldCapsuleFromCollider(const ColliderComponent& col, const mat4& worldMatrix, Capsule& outCapsule)
	{
		const auto* capShape = std::get_if<CapsuleShape>(&col.GetShape());
		if (!capShape || !capShape->HasValidParameters()) return false;
		const mat4 colliderWorld = worldMatrix * glm::translate(mat4(1.0f), col.GetOffset());
		const f32 halfSegment = std::max(0.0f, (capShape->Height * 0.5f) - capShape->Radius);
		const f32 scaleXZ = glm::max(glm::length(vec3(colliderWorld[0])), glm::length(vec3(colliderWorld[2])));
		const vec3 pA = vec3(colliderWorld * vec4(0.0f, -halfSegment, 0.0f, 1.0f));
		const vec3 pB = vec3(colliderWorld * vec4(0.0f, halfSegment, 0.0f, 1.0f));
		outCapsule = Capsule(pA, pB, capShape->Radius * scaleXZ);
		return true;
	}

	void FinalizeTriggerEvents(Scene& scene, PhysicsTriggerState& state, std::set<PhysicsTriggerPair> current)
	{
		state.Events.clear();
		for (const auto& pair : current)
		{
			const auto type = state.Previous.contains(pair) ? ETriggerEventType::Stay : ETriggerEventType::Enter;
			state.Events.push_back({ pair.first, pair.second, type });
		}
		for (const auto& pair : state.Previous)
		{
			if (current.contains(pair)) continue;
			if (scene.FindEntity(pair.first) || scene.FindEntity(pair.second))
				state.Events.push_back({ pair.first, pair.second, ETriggerEventType::Exit });
		}
		state.Previous = std::move(current);
	}

	void FinalizeTriggerEvents3D(Scene& scene, PhysicsTriggerState3D& state, std::set<PhysicsTriggerPair> current)
	{
		state.Events.clear();
		for (const auto& pair : current)
		{
			const auto type = state.Previous.contains(pair) ? ETriggerEventType::Stay : ETriggerEventType::Enter;
			state.Events.push_back({ pair.first, pair.second, type });
		}
		for (const auto& pair : state.Previous)
		{
			if (current.contains(pair)) continue;
			if (scene.FindEntity(pair.first) || scene.FindEntity(pair.second))
				state.Events.push_back({ pair.first, pair.second, ETriggerEventType::Exit });
		}
		state.Previous = std::move(current);
	}

	template<typename TCollisionState>
	void FinalizePhysicsCollisionEventsImpl(Scene& scene, const std::map<PhysicsCollisionPair, CollisionEvent>& frameCollisions)
	{
		auto& world = scene.GetRegistry();
		auto& state = world.ctx().emplace<TCollisionState>();
		state.Events.clear();

		std::set<PhysicsCollisionPair> currentPairs;
		for (const auto& [pair, contactEvent] : frameCollisions)
		{
			currentPairs.insert(pair);
			CollisionEvent ev = contactEvent;
			ev.type = state.Previous.contains(pair) ? ECollisionEventType::Stay : ECollisionEventType::Enter;
			state.Events.push_back(ev);
		}

		for (const auto& pair : state.Previous)
		{
			if (currentPairs.contains(pair)) continue;
			if (scene.FindEntity(pair.first) || scene.FindEntity(pair.second))
			{
				CollisionEvent exitEvent{};
				exitEvent.entityA = pair.first;
				exitEvent.entityB = pair.second;
				exitEvent.type = ECollisionEventType::Exit;
				state.Events.push_back(exitEvent);
			}
		}
		state.Previous = std::move(currentPairs);
	}

	void FinalizePhysicsCollisionEvents2D(Scene& scene, const std::map<PhysicsCollisionPair, CollisionEvent>& frameCollisions)
	{
		FinalizePhysicsCollisionEventsImpl<PhysicsCollisionState2D>(scene, frameCollisions);
	}

	void FinalizePhysicsCollisionEvents3D(Scene& scene, const std::map<PhysicsCollisionPair, CollisionEvent>& frameCollisions)
	{
		auto& world = scene.GetRegistry();
		auto& state = world.ctx().emplace<PhysicsCollisionState3D>();
		state.Events.clear();

		std::set<PhysicsCollisionPair> currentPairs;
		for (const auto& [pair, contactEvent] : frameCollisions)
		{
			currentPairs.insert(pair);
			CollisionEvent ev = contactEvent;
			ev.type = state.Previous.contains(pair) ? ECollisionEventType::Stay : ECollisionEventType::Enter;
			state.Events.push_back(ev);
		}

		for (const auto& pair : state.Previous)
		{
			if (currentPairs.contains(pair)) continue;
			if (scene.FindEntity(pair.first) || scene.FindEntity(pair.second))
			{
				CollisionEvent exitEvent{};
				exitEvent.entityA = pair.first;
				exitEvent.entityB = pair.second;
				exitEvent.type = ECollisionEventType::Exit;
				state.Events.push_back(exitEvent);
			}
		}
		state.Previous = std::move(currentPairs);
	}
}

#pragma region Settings & Lifecycle
const Engine::PhysicsSettings& Engine::PhysicsSystem::GetSettings()
{
	return s_PhysicsSettings;
}

void Engine::PhysicsSystem::SetSettings(const Engine::PhysicsSettings& settings)
{
	s_PhysicsSettings = settings;
}

bool PhysicsSystem::BeginProjectPhysics(const ProjectSettings& project)
{
	if (s_PreviousPhysics)
		return false;
	if (project.PhysicsFixedHz == 0)
		return true;
	if (project.PhysicsFixedHz < 10 || project.PhysicsFixedHz > 1000 ||
		project.PhysicsMaxSubSteps < 1 || project.PhysicsMaxSubSteps > 64 ||
		project.JoltCollisionSteps < 1 || project.JoltCollisionSteps > 4 ||
		project.JoltVelocityIterations < 1 || project.JoltVelocityIterations > 32 ||
		project.JoltPositionIterations < 1 || project.JoltPositionIterations > 32)
		return false;

	auto& time = TimeManager::Get();
	s_PreviousStep = time.GetFixedStep();
	s_PreviousPhysics = s_PhysicsSettings;
	if (!time.SetFixedStep(1.f / static_cast<f32>(project.PhysicsFixedHz)))
	{
		s_PreviousPhysics.reset();
		return false;
	}
	s_PhysicsSettings.FixedTimeStep = time.GetFixedStep();
	s_PhysicsSettings.PhysicsMaxSubSteps = project.PhysicsMaxSubSteps;
	s_PhysicsSettings.JoltCollisionSteps = project.JoltCollisionSteps;
	s_PhysicsSettings.JoltVelocityIterations = project.JoltVelocityIterations;
	s_PhysicsSettings.JoltPositionIterations = project.JoltPositionIterations;
	time.ResetFrameClock();
	BAM_LOG(Info, "Physics", "Profile", "Fixed dt={}, max steps={}, collision={}, velocity={}, position={}",
		time.GetFixedStep(), project.PhysicsMaxSubSteps, project.JoltCollisionSteps,
		project.JoltVelocityIterations, project.JoltPositionIterations);
	return true;
}

void PhysicsSystem::EndProjectPhysics()
{
	if (!s_PreviousPhysics)
		return;
	if (TimeManager::IsCreated())
	{
		auto& time = TimeManager::Get();
		time.SetFixedStep(s_PreviousStep);
		time.ResetFrameClock();
	}
	s_PhysicsSettings = *s_PreviousPhysics;
	s_PreviousPhysics.reset();
}

EResult PhysicsSystem::Initialize(void* arg)
{
	(void)arg;
	return EResult::Success;
}

PhysicsSystem* PhysicsSystem::Create(void* arg)
{
	PhysicsSystem* instance = new PhysicsSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void PhysicsSystem::Free()
{
}
#pragma endregion

#pragma region Utilities & Access
mat3 PhysicsSystem::ComputeInverseInertiaLocal3D(f32 mass, const ColliderComponent* collider, const vec3& scale)
{
	if (!std::isfinite(mass) || mass <= 0.f)
		return mat3(0.f);

	const mat3 fallback(1.f / mass);
	if (!collider || !collider->GetSettings().Enabled || collider->GetSettings().IsTrigger || !IsFinite(scale))
		return fallback;

	const vec3 s = glm::abs(scale);
	vec3 principal(0.f);
	const auto& shape = collider->GetShape();
	if (const auto* box = std::get_if<BoxShape>(&shape); box && box->HasValidParameters())
	{
		const vec3 size = box->Size * s;
		const vec3 size2 = size * size;
		principal = mass / 12.f * vec3(size2.y + size2.z, size2.x + size2.z, size2.x + size2.y);
	}
	else if (const auto* sphere = std::get_if<SphereShape>(&shape); sphere && sphere->HasValidParameters())
	{
		const f32 r = sphere->Radius * std::max(s.x, std::max(s.y, s.z));
		principal = vec3(0.4f * mass * r * r);
	}
	else if (const auto* capsule = std::get_if<CapsuleShape>(&shape); capsule && capsule->HasValidParameters())
	{
		const f32 r = capsule->Radius * std::max(s.x, s.z);
		const f32 h = (capsule->Height - 2.f * capsule->Radius) * s.y;
		const f32 cylinderVolume = h * r * r, capsVolume = 4.f / 3.f * r * r * r;
		const f32 cylinderMass = mass * cylinderVolume / (cylinderVolume + capsVolume), capsMass = mass - cylinderMass;
		const f32 axial = cylinderMass * r * r * 0.5f + capsMass * 0.4f * r * r;
		const f32 lateral = cylinderMass * (h * h / 12.f + r * r * 0.25f) + capsMass * (0.4f * r * r + h * h * 0.25f + 0.375f * h * r);
		principal = vec3(lateral, axial, lateral);
	}

	if (!IsFinite(principal) || std::min(principal.x, std::min(principal.y, principal.z)) <= 0.f)
		return fallback;

	mat3 inertia(0.f);
	inertia[0][0] = principal.x;
	inertia[1][1] = principal.y;
	inertia[2][2] = principal.z;
	const vec3 offset = collider->GetOffset() * scale;
	inertia += mass * (glm::dot(offset, offset) * mat3(1.f) - glm::outerProduct(offset, offset));
	const mat3 inverse = glm::inverse(inertia);
	return IsFinite(inverse[0]) && IsFinite(inverse[1]) && IsFinite(inverse[2]) ? inverse : fallback;
}

quat PhysicsSystem::IntegrateRotation3D(RigidBodyComponent& body, const quat& rotation, const vec3& torque, f32 dt)
{
	const mat3 basis = glm::mat3_cast(rotation);
	const mat3 inverseInertiaWorld = basis * body.InverseInertiaLocal * glm::transpose(basis);
	const f32 damping = static_cast<f32>(std::exp(-static_cast<double>(body.AngularDamping) * dt));
	const vec3 angularVelocity = (body.AngularVelocity + inverseInertiaWorld * torque * dt) * damping;
	if (!IsFinite(angularVelocity))
	{
		body.AngularVelocity = vec3(0.f);
		return rotation;
	}

	body.AngularVelocity = angularVelocity;
	const f32 speed = glm::length(angularVelocity);
	if (speed <= 1.0e-5f)
		return rotation;
	return glm::normalize(glm::angleAxis(speed * dt, angularVelocity / speed) * rotation);
}

ComponentAccessDesc PhysicsSystem::GetAccessDesc() const
{
	return ComponentAccessDesc{}
		.Read<FlagComponent>()
		.Read<HierarchyComponent>()
		.Read<ColliderComponent>()
		.Read<Collider2DComponent>()
		.Read<JointComponent>()
		.Read<Joint2DComponent>()
		.Read<WorldTransformComponent>()
		.Write<TransformComponent>()
		.Write<RigidBodyComponent>()
		.Write<RigidBody2DComponent>()
		.Write<CharacterControllerComponent>()
		.AllowParallel(false);
}
#pragma endregion

#pragma region Simulation Loop
void PhysicsSystem::OnFixedUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;
	if (!std::isfinite(dt) || dt <= 0.f)
		return;

	for (Scene* scene : activeScenes)
	{
		if (!scene)
			continue;

		auto& world = scene->GetRegistry();
		if (!scene->IsActive() || scene->IsPaused())
		{
			if (auto* state = world.ctx().find<PhysicsTriggerState>())
				state->Events.clear();
			if (auto* state3D = world.ctx().find<PhysicsTriggerState3D>())
				state3D->Events.clear();
			if (auto* colState2D = world.ctx().find<PhysicsCollisionState2D>())
				colState2D->Events.clear();
			if (auto* colState3D = world.ctx().find<PhysicsCollisionState3D>())
				colState3D->Events.clear();
			continue;
		}

		if (!TransformSystem::UpdateHierarchy(world))
		{
			if (auto* state = world.ctx().find<PhysicsTriggerState>())
				state->Events.clear();
			if (auto* colState2D = world.ctx().find<PhysicsCollisionState2D>())
				colState2D->Events.clear();
			continue;
		}

		// ── 1. 2D 물리 시뮬레이션 (Box2D v3 백엔드) ──
#if defined(BAMENGINE_HAS_BOX2D)
		struct PreStep2DState
		{
			vec2 Position = vec2(0.0f);
			vec2 BoundsMin = vec2(0.0f);
			vec2 BoundsMax = vec2(0.0f);
		};
		std::unordered_map<uint32, PreStep2DState> preStep2D;
		const auto& tilemapHooks = PhysicsDomainHooks::GetTilemapHooks();
		if (tilemapHooks.FindOneWayTileLanding)
		{
			auto dyn2D = world.view<RigidBody2DComponent, Collider2DComponent, TransformComponent, WorldTransformComponent>();
			for (auto entity : dyn2D)
			{
				if (!IsComponentEnabled<RigidBody2DComponent>(world, entity) || !IsComponentEnabled<Collider2DComponent>(world, entity))
					continue;
				const auto& body = dyn2D.get<RigidBody2DComponent>(entity);
				const auto& col = dyn2D.get<Collider2DComponent>(entity);
				if (body.BodyType != ERigidBodyType::Dynamic || body.DropThroughOneWayPlatforms ||
					col.GetSettings().IsTrigger || (col.GetSettings().CollisionMask & 1u) == 0u)
					continue;
				PhysicsShape2D shape;
				if (!TryBuildPhysicsShape2D(world, entity, shape))
					continue;
				PreStep2DState st{};
				st.Position = vec2(dyn2D.get<TransformComponent>(entity).position);
				ComputePhysicsShapeWorldAABB2D(world, entity, shape, st.BoundsMin, st.BoundsMax);
				preStep2D[static_cast<uint32>(entity)] = st;
			}
		}

		std::map<PhysicsCollisionPair, CollisionEvent> frameCollisions2D;
		Box2DPhysicsWorld& world2D = GetOrCreateWorld2D(world);
		world2D.Step(world, s_PhysicsSettings, dt);
		{
			std::vector<CollisionEvent> contacts2D;
			world2D.CollectActiveContacts(contacts2D);
			for (auto contactEvent : contacts2D)
			{
				PhysicsCollisionPair pair{ contactEvent.entityA, contactEvent.entityB };
				if (pair.second < pair.first)
				{
					std::swap(pair.first, pair.second);
					std::swap(contactEvent.entityA, contactEvent.entityB);
					contactEvent.contactNormal = -contactEvent.contactNormal;
					contactEvent.relativeVelocity = -contactEvent.relativeVelocity;
				}
				frameCollisions2D.try_emplace(pair, contactEvent);
			}
		}

		// Tilemap One-Way Platform 착지 보정 (TilemapHooks 연동)
		if (tilemapHooks.FindOneWayTileLanding && !preStep2D.empty())
		{
			for (const auto& [key, prev] : preStep2D)
			{
				const auto entity = static_cast<entt::entity>(key);
				if (!world.valid(entity))
					continue;
				auto* tr = world.try_get<TransformComponent>(entity);
				auto* worldTr = world.try_get<WorldTransformComponent>(entity);
				auto* body = world.try_get<RigidBody2DComponent>(entity);
				if (!tr || !worldTr || !body || body->DropThroughOneWayPlatforms)
					continue;

				const vec2 displacement = vec2(tr->position) - prev.Position;
				if (displacement.y >= 0.0f || !IsFinite(displacement))
					continue;

				if (const auto landing = tilemapHooks.FindOneWayTileLanding(world, entity, prev.BoundsMin, prev.BoundsMax, displacement))
				{
					vec3 landedPos = tr->position;
					landedPos.y = prev.Position.y + *landing;
					body->LinearVelocity.y = 0.0f;
					auto cand = *tr;
					auto candWorld = *worldTr;
					if (cand.SetLocalPosition(landedPos) && TransformSystem::UpdateRootWorld(cand, candWorld))
					{
						*tr = cand;
						*worldTr = candWorld;
						world2D.PushBodyState(entity, vec2(landedPos.x, landedPos.y), glm::radians(tr->eulerRotation.z),
							body->LinearVelocity, body->AngularVelocity);
					}
				}
			}
		}
#endif

		// ── 2. 3D 물리 시뮬레이션 (Jolt Physics 백엔드) ──
		std::map<PhysicsCollisionPair, CollisionEvent> frameCollisions3D;
		const auto recordCollision3D = [&frameCollisions3D](CollisionEvent contactEvent)
		{
			PhysicsCollisionPair pair{ contactEvent.entityA, contactEvent.entityB };
			if (pair.second < pair.first)
			{
				std::swap(pair.first, pair.second);
				std::swap(contactEvent.entityA, contactEvent.entityB);
				contactEvent.contactNormal = -contactEvent.contactNormal;
				contactEvent.relativeVelocity = -contactEvent.relativeVelocity;
			}
			frameCollisions3D.try_emplace(pair, contactEvent);
		};

#if defined(BAMENGINE_HAS_JOLT)
		JoltPhysicsWorld& world3D = GetOrCreateWorld3D(world);
		world3D.Step(world, s_PhysicsSettings, dt);

		for (const auto& ev : world3D.GetFrameContacts())
			recordCollision3D(ev);

		// TerrainComponent 높이맵 지형 접촉 브릿지 (PhysicsDomainHooks::TerrainHooks 연동)
		if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.ForEachTerrainContact)
		{
			auto dynView3D = world.view<RigidBodyComponent, ColliderComponent, TransformComponent, WorldTransformComponent>();
			for (auto entity : dynView3D)
			{
				if (!IsComponentEnabled<RigidBodyComponent>(world, entity) || !IsComponentEnabled<ColliderComponent>(world, entity))
					continue;
				auto& rb = dynView3D.get<RigidBodyComponent>(entity);
				const auto& col = dynView3D.get<ColliderComponent>(entity);
				if (rb.BodyType != ERigidBodyType::Dynamic || !col.GetSettings().Enabled || col.GetSettings().IsTrigger)
					continue;

				auto& tr = dynView3D.get<TransformComponent>(entity);
				auto& worldTr = dynView3D.get<WorldTransformComponent>(entity);
				BoundingBox aabb{};
				TerrainProbeShape probe{};
				if (!ComputeColliderWorldAABB3D(col, worldTr.worldMatrix, aabb) ||
					!TryMakeTerrainProbe(col, worldTr.worldMatrix, probe))
					continue;

				bool resolvedTerrain = false;
				terrainHooks.ForEachTerrainContact(world, aabb, probe, true,
					[&](entt::entity terrainEntity, const HitResult& hit, const std::vector<HitResult>& extraContacts)
					{
						if (!hit.hasHit || !IsFinite(hit.normal))
							return;
						const f32 nLen = glm::length(hit.normal);
						if (nLen <= 1.0e-6f)
							return;
						const vec3 n = hit.normal / nLen;
						const f32 depth = std::max(0.0f, hit.denetrationDepth);

						CollisionEvent ev{};
						ev.entityA = entity;
						ev.entityB = terrainEntity;
						ev.contactPoint = hit.point;
						ev.contactNormal = n;
						ev.penetrationDepth = depth;
						ev.relativeVelocity = rb.LinearVelocity;
						recordCollision3D(ev);

						if (depth > 0.0f)
						{
							auto cand = tr;
							auto candWorld = worldTr;
							if (cand.SetLocalPosition(tr.position + n * depth) && TransformSystem::UpdateRootWorld(cand, candWorld))
							{
								tr = cand;
								worldTr = candWorld;
								resolvedTerrain = true;
							}
						}

						// 오목 골짜기(V-valley) 포함 모든 접촉 법선에 대해 파고드는 속도 성분을 반복 투영 제거
						std::vector<vec3> contactNormals;
						contactNormals.push_back(n);
						for (const auto& extra : extraContacts)
						{
							const f32 el = glm::length(extra.normal);
							if (el > 1.0e-6f)
								contactNormals.push_back(extra.normal / el);
						}

						const f32 restitution = std::clamp(col.GetSettings().Restitution, 0.0f, 1.0f);
						const f32 friction = std::max(0.0f, col.GetSettings().Friction);
						for (int pass = 0; pass < 4; ++pass)
						{
							for (const vec3& cn : contactNormals)
							{
								const f32 vn = glm::dot(rb.LinearVelocity, cn);
								if (vn < 0.0f)
								{
									const f32 bounce = (-vn > 1.0f) ? restitution : 0.0f;
									rb.LinearVelocity -= cn * ((1.0f + bounce) * vn);
									if (pass == 0 && friction > 0.0f)
									{
										const vec3 tangent = rb.LinearVelocity - cn * glm::dot(rb.LinearVelocity, cn);
										const f32 tLen = glm::length(tangent);
										if (tLen > 1.0e-5f)
										{
											const f32 drop = std::min(tLen, friction * std::abs(vn));
											rb.LinearVelocity -= (tangent / tLen) * drop;
										}
									}
									resolvedTerrain = true;
								}
							}
						}
					});

				if (resolvedTerrain)
				{
					world3D.PushBodyState(entity, tr.position, tr.rotation, rb.LinearVelocity, rb.AngularVelocity);
				}
			}
		}
#endif

		if (!TransformSystem::UpdateHierarchy(world))
		{
			if (auto* state = world.ctx().find<PhysicsTriggerState>())
				state->Events.clear();
			if (auto* colState2D = world.ctx().find<PhysicsCollisionState2D>())
				colState2D->Events.clear();
			if (auto* colState = world.ctx().find<PhysicsCollisionState3D>())
				colState->Events.clear();
			continue;
		}

		// ── 3. 2D 트리거 수집 및 디스패치 (Box2D v3 센서 + 정밀 오버랩 검증) ──
#if defined(BAMENGINE_HAS_BOX2D)
		{
			auto& state2D = world.ctx().emplace<PhysicsTriggerState>();
			std::vector<std::pair<entt::entity, entt::entity>> candidates2D;
			world2D.CollectActiveSensorPairs(candidates2D);

			std::set<PhysicsTriggerPair> current2D;
			for (const auto& [eA, eB] : candidates2D)
			{
				const Entity entityA = scene->FindEntity(eA);
				const Entity entityB = scene->FindEntity(eB);
				HitResult hit{};
				if (!entityA || !entityB || !PhysicsSystem::Overlap2D(entityA, entityB, hit))
					continue;
				PhysicsTriggerPair pair{ eA, eB };
				if (pair.second < pair.first)
					std::swap(pair.first, pair.second);
				current2D.insert(pair);
			}
			FinalizeTriggerEvents(*scene, state2D, std::move(current2D));
			DispatchTriggerEvents(*scene, state2D.Events);
		}
#endif

		// ── 4. 3D 트리거 수집 및 디스패치 (Jolt 센서 + KCC 볼륨) ──
#if defined(BAMENGINE_HAS_JOLT)
		{
			auto& state3D = world.ctx().emplace<PhysicsTriggerState3D>();
			std::vector<std::pair<entt::entity, entt::entity>> rawPairs3D;
			world3D.CollectActiveTriggerPairs(world, rawPairs3D);

			std::set<PhysicsTriggerPair> current3D;
			for (const auto& [eA, eB] : rawPairs3D)
			{
				PhysicsTriggerPair pair{ eA, eB };
				if (pair.second < pair.first)
					std::swap(pair.first, pair.second);
				current3D.insert(pair);
			}
			FinalizeTriggerEvents3D(*scene, state3D, std::move(current3D));
			DispatchTriggerEvents(*scene, state3D.Events);
		}
#endif

		// ── 5. 2D 및 3D 충돌 이벤트 확정 및 디스패치 ──
#if defined(BAMENGINE_HAS_BOX2D)
		FinalizePhysicsCollisionEvents2D(*scene, frameCollisions2D);
		if (const auto* colState2D = world.ctx().find<PhysicsCollisionState2D>())
			DispatchCollisionEvents(*scene, colState2D->Events);
#endif
		FinalizePhysicsCollisionEvents3D(*scene, frameCollisions3D);
		if (const auto* colState3D = world.ctx().find<PhysicsCollisionState3D>())
			DispatchCollisionEvents(*scene, colState3D->Events);
	}
}
#pragma endregion

#pragma region Overlap2D & Overlap3D
bool PhysicsSystem::Overlap2D(const Entity& entityA, const Entity& entityB, HitResult& outHitResult)
{
	outHitResult.Reset();

	Scene* scene = entityA.GetScene();
	if (!scene || scene != entityB.GetScene() || !scene->IsActive() || scene->IsPaused())
		return false;

	const auto handleA = entityA.GetEntityHandle();
	const auto handleB = entityB.GetEntityHandle();
	if (handleA == handleB || !scene->IsValidEntity(entityA) || !scene->IsValidEntity(entityB))
		return false;

	const auto& world = scene->GetRegistry();
	if (!world.all_of<Collider2DComponent, TransformComponent, WorldTransformComponent>(handleA) ||
		!world.all_of<Collider2DComponent, TransformComponent, WorldTransformComponent>(handleB))
		return false;

	const auto& settingsA = world.get<Collider2DComponent>(handleA).GetSettings();
	const auto& settingsB = world.get<Collider2DComponent>(handleB).GetSettings();
	if ((settingsA.CollisionLayer & settingsB.CollisionMask) == 0u ||
		(settingsB.CollisionLayer & settingsA.CollisionMask) == 0u)
		return false;

	PhysicsShape2D shapeA, shapeB;
	if (!TryBuildPhysicsShape2D(world, handleA, shapeA) ||
		!TryBuildPhysicsShape2D(world, handleB, shapeB))
		return false;

	return IntersectsPhysicsShapes2D(world, handleA, handleB, shapeA, shapeB, outHitResult);
}

bool PhysicsSystem::Overlap3D(const Scene& scene, entt::entity entityA, entt::entity entityB, HitResult& outHitResult)
{
	outHitResult.Reset();
	const auto& world = scene.GetRegistry();
	if (!world.all_of<WorldTransformComponent>(entityA) || !world.all_of<WorldTransformComponent>(entityB))
		return false;

	const auto& trA = world.get<WorldTransformComponent>(entityA);
	const auto& trB = world.get<WorldTransformComponent>(entityB);
	const auto* kccA = TryGetEnabledComponent<CharacterControllerComponent>(world, entityA);
	const auto* kccB = TryGetEnabledComponent<CharacterControllerComponent>(world, entityB);
	const auto* colA = TryGetEnabledComponent<ColliderComponent>(world, entityA);
	const auto* colB = TryGetEnabledComponent<ColliderComponent>(world, entityB);

	if (kccA && kccB)
	{
		return Collision::Intersects3D(kccA->GetWorldCapsule(vec3(trA.worldMatrix[3])),
			kccB->GetWorldCapsule(vec3(trB.worldMatrix[3])), outHitResult);
	}
	if (kccA && colB)
	{
		const Capsule capA = kccA->GetWorldCapsule(vec3(trA.worldMatrix[3]));
		const mat4 worldB = trB.worldMatrix * glm::translate(mat4(1.0f), colB->GetOffset());
		if (const auto* sphere = std::get_if<SphereShape>(&colB->GetShape()))
		{
			const f32 scale = glm::max(glm::max(glm::length(vec3(worldB[0])), glm::length(vec3(worldB[1]))), glm::length(vec3(worldB[2])));
			return Collision::Intersects(capA, BoundingSphere(vec3(worldB[3]), sphere->Radius * scale), outHitResult);
		}
		if (const auto* box = std::get_if<BoxShape>(&colB->GetShape()))
			return Collision::Intersects(capA, BoundingBox(-box->Size * 0.5f, box->Size * 0.5f), worldB, outHitResult);
		if (std::holds_alternative<CapsuleShape>(colB->GetShape()))
		{
			Capsule capB;
			if (TryGetWorldCapsuleFromCollider(*colB, trB.worldMatrix, capB))
				return Collision::Intersects3D(capA, capB, outHitResult);
		}
		return false;
	}
	if (colA && kccB)
	{
		const bool hit = Overlap3D(scene, entityB, entityA, outHitResult);
		if (hit) outHitResult.normal = -outHitResult.normal;
		return hit;
	}

	if (colA && colB)
	{
		const mat4 worldA = trA.worldMatrix * glm::translate(mat4(1.0f), colA->GetOffset());
		const mat4 worldB = trB.worldMatrix * glm::translate(mat4(1.0f), colB->GetOffset());
		const auto* sphereA = std::get_if<SphereShape>(&colA->GetShape());
		const auto* sphereB = std::get_if<SphereShape>(&colB->GetShape());
		const auto* boxA = std::get_if<BoxShape>(&colA->GetShape());
		const auto* boxB = std::get_if<BoxShape>(&colB->GetShape());
		const auto* capA = std::get_if<CapsuleShape>(&colA->GetShape());
		const auto* capB = std::get_if<CapsuleShape>(&colB->GetShape());

		if (sphereA && sphereB)
		{
			const f32 scaleA = glm::max(glm::max(glm::length(vec3(worldA[0])), glm::length(vec3(worldA[1]))), glm::length(vec3(worldA[2])));
			const f32 scaleB = glm::max(glm::max(glm::length(vec3(worldB[0])), glm::length(vec3(worldB[1]))), glm::length(vec3(worldB[2])));
			return Collision::Intersects(BoundingSphere(vec3(worldA[3]), sphereA->Radius * scaleA),
				BoundingSphere(vec3(worldB[3]), sphereB->Radius * scaleB), outHitResult);
		}
		if (boxA && boxB)
		{
			return Collision::Intersects(BoundingBox(-boxA->Size * 0.5f, boxA->Size * 0.5f), worldA,
				BoundingBox(-boxB->Size * 0.5f, boxB->Size * 0.5f), worldB, outHitResult);
		}
		if (boxA && sphereB)
		{
			const f32 scaleB = glm::max(glm::max(glm::length(vec3(worldB[0])), glm::length(vec3(worldB[1]))), glm::length(vec3(worldB[2])));
			const f32 sx = glm::length(vec3(worldA[0]));
			const f32 sy = glm::length(vec3(worldA[1]));
			const f32 sz = glm::length(vec3(worldA[2]));
			if (sx <= 1.0e-6f || sy <= 1.0e-6f || sz <= 1.0e-6f)
				return false;
			const vec3 axisX = vec3(worldA[0]) / sx;
			const vec3 axisY = vec3(worldA[1]) / sy;
			const vec3 axisZ = vec3(worldA[2]) / sz;
			const vec3 boxCenter = vec3(worldA[3]);
			const vec3 halfExtents = (boxA->Size * 0.5f) * vec3(sx, sy, sz);
			const vec3 rel = vec3(worldB[3]) - boxCenter;
			const vec3 localSphereCenter(glm::dot(rel, axisX), glm::dot(rel, axisY), glm::dot(rel, axisZ));
			HitResult localHit{};
			if (!Collision::Intersects(BoundingBox(-halfExtents, halfExtents), BoundingSphere(localSphereCenter, sphereB->Radius * scaleB), localHit))
				return false;
			outHitResult.point = boxCenter + axisX * localHit.point.x + axisY * localHit.point.y + axisZ * localHit.point.z;
			outHitResult.normal = glm::normalize(axisX * localHit.normal.x + axisY * localHit.normal.y + axisZ * localHit.normal.z);
			outHitResult.denetrationDepth = localHit.denetrationDepth;
			outHitResult.hasHit = true;
			return true;
		}
		if (sphereA && boxB)
		{
			const bool hit = Overlap3D(scene, entityB, entityA, outHitResult);
			if (hit) outHitResult.normal = -outHitResult.normal;
			return hit;
		}
		if (capA && capB)
		{
			Capsule cA, cB;
			if (TryGetWorldCapsuleFromCollider(*colA, trA.worldMatrix, cA) && TryGetWorldCapsuleFromCollider(*colB, trB.worldMatrix, cB))
				return Collision::Intersects3D(cA, cB, outHitResult);
		}
		if (capA && sphereB)
		{
			Capsule cA;
			if (TryGetWorldCapsuleFromCollider(*colA, trA.worldMatrix, cA))
			{
				const f32 scaleB = glm::max(glm::max(glm::length(vec3(worldB[0])), glm::length(vec3(worldB[1]))), glm::length(vec3(worldB[2])));
				return Collision::Intersects(cA, BoundingSphere(vec3(worldB[3]), sphereB->Radius * scaleB), outHitResult);
			}
		}
		if (sphereA && capB)
		{
			const bool hit = Overlap3D(scene, entityB, entityA, outHitResult);
			if (hit) outHitResult.normal = -outHitResult.normal;
			return hit;
		}
		if (capA && boxB)
		{
			Capsule cA;
			if (TryGetWorldCapsuleFromCollider(*colA, trA.worldMatrix, cA))
				return Collision::Intersects(cA, BoundingBox(-boxB->Size * 0.5f, boxB->Size * 0.5f), worldB, outHitResult);
		}
		if (boxA && capB)
		{
			const bool hit = Overlap3D(scene, entityB, entityA, outHitResult);
			if (hit) outHitResult.normal = -outHitResult.normal;
			return hit;
		}
	}
	return false;
}
#pragma endregion

#pragma region Trigger & Collision Events
std::span<const TriggerEvent> PhysicsSystem::GetTriggerEvents2D(const Scene& scene)
{
	const auto* state = scene.GetRegistry().ctx().find<PhysicsTriggerState>();
	if (!state) return {};
	return { state->Events.data(), state->Events.size() };
}

void PhysicsSystem::ResetTriggerState2D(Scene& scene)
{
	scene.GetRegistry().ctx().erase<PhysicsTriggerState>();
}

std::span<const TriggerEvent> PhysicsSystem::GetTriggerEvents3D(const Scene& scene)
{
	const auto* state = scene.GetRegistry().ctx().find<PhysicsTriggerState3D>();
	if (!state) return {};
	return { state->Events.data(), state->Events.size() };
}

void PhysicsSystem::ResetTriggerState3D(Scene& scene)
{
	scene.GetRegistry().ctx().erase<PhysicsTriggerState3D>();
}

void PhysicsSystem::RegisterGlobalTriggerCallback(GlobalTriggerCallback callback)
{
	s_GlobalTriggerCallbacks.push_back(std::move(callback));
}

void PhysicsSystem::ClearGlobalTriggerCallbacks()
{
	s_GlobalTriggerCallbacks.clear();
}

void PhysicsSystem::SetExternalTriggerDispatcher(ExternalTriggerDispatchCallback callback)
{
	s_ExternalTriggerDispatcher = callback;
}

void PhysicsSystem::DispatchTriggerEvents(Scene& scene, const std::vector<TriggerEvent>& events)
{
	auto& world = scene.GetRegistry();
	for (const auto& event : events)
	{
		const auto invoke = [&](entt::entity self, entt::entity other)
		{
			if (!world.valid(self)) return;
			if (auto* cb = TryGetEnabledComponent<TriggerCallbackComponent>(world, self))
			{
				if (event.type == ETriggerEventType::Enter && cb->OnEnter) cb->OnEnter(self, other, event.type);
				else if (event.type == ETriggerEventType::Stay && cb->OnStay) cb->OnStay(self, other, event.type);
				else if (event.type == ETriggerEventType::Exit && cb->OnExit) cb->OnExit(self, other, event.type);
			}
			NativeScriptSystem::DispatchTrigger(scene, self, other, event.type);
			if (s_ExternalTriggerDispatcher && world.valid(self))
				s_ExternalTriggerDispatcher(scene, self, other, event.type);
			EventBindingSystem::Dispatch(scene, self, other,
				event.type == ETriggerEventType::Enter ? EventBindingSystem::TriggerEnter :
				event.type == ETriggerEventType::Stay ? EventBindingSystem::TriggerStay : EventBindingSystem::TriggerExit);
		};
		invoke(event.entityA, event.entityB);
		invoke(event.entityB, event.entityA);
		for (const auto& callback : s_GlobalTriggerCallbacks)
		{
			if (callback) callback(event);
		}
	}
}

std::span<const CollisionEvent> PhysicsSystem::GetCollisionEvents2D(const Scene& scene)
{
	const auto* state = scene.GetRegistry().ctx().find<PhysicsCollisionState2D>();
	if (!state) return {};
	return { state->Events.data(), state->Events.size() };
}

std::span<const CollisionEvent> PhysicsSystem::GetCollisionEvents3D(const Scene& scene)
{
	const auto* state = scene.GetRegistry().ctx().find<PhysicsCollisionState3D>();
	if (!state) return {};
	return { state->Events.data(), state->Events.size() };
}

void PhysicsSystem::ResetCollisionState2D(Scene& scene)
{
	scene.GetRegistry().ctx().erase<PhysicsCollisionState2D>();
}

void PhysicsSystem::ResetCollisionState3D(Scene& scene)
{
	scene.GetRegistry().ctx().erase<PhysicsCollisionState3D>();
}

void PhysicsSystem::RegisterGlobalCollisionCallback(GlobalCollisionCallback callback)
{
	s_GlobalCollisionCallbacks.push_back(std::move(callback));
}

void PhysicsSystem::ClearGlobalCollisionCallbacks()
{
	s_GlobalCollisionCallbacks.clear();
}

void PhysicsSystem::DispatchCollisionEvents(Scene& scene, const std::vector<CollisionEvent>& events)
{
	auto& world = scene.GetRegistry();
	for (const auto& event : events)
	{
		const auto invoke = [&](entt::entity self, entt::entity other)
		{
			if (!world.valid(self)) return;
			if (auto* cb = TryGetEnabledComponent<CollisionCallbackComponent>(world, self))
			{
				if (event.type == ECollisionEventType::Enter && cb->OnCollisionEnter)
					cb->OnCollisionEnter(self, other, event);
				else if (event.type == ECollisionEventType::Stay && cb->OnCollisionStay)
					cb->OnCollisionStay(self, other, event);
				else if (event.type == ECollisionEventType::Exit && cb->OnCollisionExit)
					cb->OnCollisionExit(self, other, event);
			}
			if (!world.valid(self)) return;
			EventBindingSystem::Dispatch(scene, self, other,
				event.type == ECollisionEventType::Enter ? EventBindingSystem::CollisionEnter :
				event.type == ECollisionEventType::Stay ? EventBindingSystem::CollisionStay : EventBindingSystem::CollisionExit,
				glm::length(event.relativeVelocity));
		};
		invoke(event.entityA, event.entityB);
		invoke(event.entityB, event.entityA);
		for (const auto& callback : s_GlobalCollisionCallbacks)
		{
			if (callback) callback(event);
		}
	}
}
#pragma endregion

#pragma region 3D Queries (Jolt BVH + Mesh/Terrain Hooks)
bool PhysicsSystem::Raycast(const Scene& scene, const Ray& ray, SceneRaycastHit& outHit, const RaycastQuery& query)
{
	outHit = {};
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return false;
	const f32 dirLenSq = glm::dot(ray.direction, ray.direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return false;

	f32 closestDistance = query.maxDistance;
	bool hasHit = false;
	SceneRaycastHit bestHit{};

	const auto& world = scene.GetRegistry();
#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(world);
	SceneRaycastHit joltHit{};
	if (world3D.Raycast(ray, joltHit, query) && joltHit.Hit.hasHit && joltHit.Hit.distance < closestDistance)
	{
		closestDistance = joltHit.Hit.distance;
		bestHit = joltHit;
		hasHit = true;
	}
#endif

	// MeshShape 콜라이더 (RenderHooks::RaycastMeshHandle)
	if (const auto& renderHooks = PhysicsDomainHooks::GetRenderHooks(); renderHooks.RaycastMeshHandle)
	{
		auto view = world.view<const ColliderComponent, const WorldTransformComponent>();
		for (auto entity : view)
		{
			if (!IsComponentEnabled<ColliderComponent>(world, entity)) continue;
			const auto& collider = view.get<const ColliderComponent>(entity);
			const auto* meshShape = std::get_if<MeshShape>(&collider.GetShape());
			if (!meshShape || !meshShape->HasMesh()) continue;
			if (!PassRaycastFilter(world, entity, collider.GetSettings(), query)) continue;

			const mat4 colliderWorld = view.get<const WorldTransformComponent>(entity).worldMatrix *
				glm::translate(mat4(1.0f), collider.GetOffset());
			HitResult tempHit{};
			if (renderHooks.RaycastMeshHandle(meshShape->MeshHandle, ray, colliderWorld, tempHit, closestDistance) &&
				tempHit.hasHit && tempHit.distance < closestDistance)
			{
				closestDistance = tempHit.distance;
				bestHit = { entity, tempHit };
				hasHit = true;
			}
		}
	}

	// TerrainComponent 지형
	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.RaycastTerrain)
	{
		SceneRaycastHit terrainHit{};
		if (terrainHooks.RaycastTerrain(world, ray, closestDistance, query.ignoreEntity, terrainHit) &&
			terrainHit.Hit.hasHit && terrainHit.Hit.distance < closestDistance)
		{
			closestDistance = terrainHit.Hit.distance;
			bestHit = terrainHit;
			hasHit = true;
		}
	}

	if (hasHit)
	{
		outHit = bestHit;
		return true;
	}
	return false;
}

std::vector<SceneRaycastHit> PhysicsSystem::RaycastAll(const Scene& scene, const Ray& ray, const RaycastQuery& query)
{
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return {};
	const f32 dirLenSq = glm::dot(ray.direction, ray.direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return {};

	std::vector<SceneRaycastHit> results;
	const auto& world = scene.GetRegistry();

#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(world);
	world3D.RaycastAll(ray, query, results);
#endif

	if (const auto& renderHooks = PhysicsDomainHooks::GetRenderHooks(); renderHooks.RaycastMeshHandle)
	{
		auto view = world.view<const ColliderComponent, const WorldTransformComponent>();
		for (auto entity : view)
		{
			if (!IsComponentEnabled<ColliderComponent>(world, entity)) continue;
			const auto& collider = view.get<const ColliderComponent>(entity);
			const auto* meshShape = std::get_if<MeshShape>(&collider.GetShape());
			if (!meshShape || !meshShape->HasMesh()) continue;
			if (!PassRaycastFilter(world, entity, collider.GetSettings(), query)) continue;

			const mat4 colliderWorld = view.get<const WorldTransformComponent>(entity).worldMatrix *
				glm::translate(mat4(1.0f), collider.GetOffset());
			HitResult tempHit{};
			if (renderHooks.RaycastMeshHandle(meshShape->MeshHandle, ray, colliderWorld, tempHit, query.maxDistance) &&
				tempHit.hasHit && tempHit.distance <= query.maxDistance)
			{
				results.push_back({ entity, tempHit });
			}
		}
	}

	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.RaycastTerrainAll)
		terrainHooks.RaycastTerrainAll(world, ray, query.maxDistance, query.ignoreEntity, results);

	std::sort(results.begin(), results.end(), [](const SceneRaycastHit& a, const SceneRaycastHit& b)
	{
		return a.Hit.distance < b.Hit.distance;
	});
	return results;
}

bool PhysicsSystem::Sweep(const Scene& scene, const BoundingSphere& sphere, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query)
{
	outHit = {};
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return false;
	const f32 dirLenSq = glm::dot(direction, direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return false;
	const vec3 dir = glm::normalize(direction);

	f32 closestDistance = query.maxDistance;
	bool hasHit = false;
	SceneSweepHit bestHit{};

#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	SceneSweepHit joltHit{};
	if (world3D.SweepSphere(sphere, dir, joltHit, query) && joltHit.Hit.hasHit && joltHit.Hit.distance < closestDistance)
	{
		closestDistance = joltHit.Hit.distance;
		bestHit = joltHit;
		hasHit = true;
	}
#endif

	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.ForEachTerrainSweepHit)
	{
		terrainHooks.ForEachTerrainSweepHit(scene.GetRegistry(), MakeTerrainProbe(sphere), dir, closestDistance, query.ignoreEntity,
			[&](entt::entity entity, const HitResult& hit)
			{
				if (!hasHit || hit.distance < closestDistance)
				{
					closestDistance = hit.distance;
					bestHit = { entity, hit };
					hasHit = true;
				}
			});
	}

	if (hasHit)
	{
		outHit = bestHit;
		return true;
	}
	return false;
}

bool PhysicsSystem::Sweep(const Scene& scene, const BoundingBox& box, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query)
{
	outHit = {};
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return false;
	const f32 dirLenSq = glm::dot(direction, direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return false;
	const vec3 dir = glm::normalize(direction);

	f32 closestDistance = query.maxDistance;
	bool hasHit = false;
	SceneSweepHit bestHit{};

#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	SceneSweepHit joltHit{};
	if (world3D.SweepBox(box, dir, joltHit, query) && joltHit.Hit.hasHit && joltHit.Hit.distance < closestDistance)
	{
		closestDistance = joltHit.Hit.distance;
		bestHit = joltHit;
		hasHit = true;
	}
#endif

	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.ForEachTerrainSweepHit)
	{
		terrainHooks.ForEachTerrainSweepHit(scene.GetRegistry(), MakeTerrainProbe(box), dir, closestDistance, query.ignoreEntity,
			[&](entt::entity entity, const HitResult& hit)
			{
				if (!hasHit || hit.distance < closestDistance)
				{
					closestDistance = hit.distance;
					bestHit = { entity, hit };
					hasHit = true;
				}
			});
	}

	if (hasHit)
	{
		outHit = bestHit;
		return true;
	}
	return false;
}

bool PhysicsSystem::Sweep(const Scene& scene, const Capsule& capsule, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query)
{
	outHit = {};
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return false;
	const f32 dirLenSq = glm::dot(direction, direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return false;
	const vec3 dir = glm::normalize(direction);

	f32 closestDistance = query.maxDistance;
	bool hasHit = false;
	SceneSweepHit bestHit{};

#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	SceneSweepHit joltHit{};
	if (world3D.SweepCapsule(capsule, dir, joltHit, query) && joltHit.Hit.hasHit && joltHit.Hit.distance < closestDistance)
	{
		closestDistance = joltHit.Hit.distance;
		bestHit = joltHit;
		hasHit = true;
	}
#endif

	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.ForEachTerrainSweepHit)
	{
		terrainHooks.ForEachTerrainSweepHit(scene.GetRegistry(), MakeTerrainProbe(capsule), dir, closestDistance, query.ignoreEntity,
			[&](entt::entity entity, const HitResult& hit)
			{
				if (!hasHit || hit.distance < closestDistance)
				{
					closestDistance = hit.distance;
					bestHit = { entity, hit };
					hasHit = true;
				}
			});
	}

	if (hasHit)
	{
		outHit = bestHit;
		return true;
	}
	return false;
}

std::vector<SceneSweepHit> PhysicsSystem::SweepAll(const Scene& scene, const BoundingSphere& sphere, const vec3& direction, const SweepQuery& query)
{
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return {};
	const f32 dirLenSq = glm::dot(direction, direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return {};
	const vec3 dir = glm::normalize(direction);

	std::vector<SceneSweepHit> results;
#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	world3D.SweepSphereAll(sphere, dir, query, results);
#endif
	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.ForEachTerrainSweepHit)
	{
		terrainHooks.ForEachTerrainSweepHit(scene.GetRegistry(), MakeTerrainProbe(sphere), dir, query.maxDistance, query.ignoreEntity,
			[&](entt::entity entity, const HitResult& hit) { results.push_back({ entity, hit }); });
	}
	std::sort(results.begin(), results.end(), [](const SceneSweepHit& a, const SceneSweepHit& b)
	{
		return a.Hit.distance < b.Hit.distance;
	});
	return results;
}

std::vector<SceneSweepHit> PhysicsSystem::SweepAll(const Scene& scene, const BoundingBox& box, const vec3& direction, const SweepQuery& query)
{
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return {};
	const f32 dirLenSq = glm::dot(direction, direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return {};
	const vec3 dir = glm::normalize(direction);

	std::vector<SceneSweepHit> results;
#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	world3D.SweepBoxAll(box, dir, query, results);
#endif
	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.ForEachTerrainSweepHit)
	{
		terrainHooks.ForEachTerrainSweepHit(scene.GetRegistry(), MakeTerrainProbe(box), dir, query.maxDistance, query.ignoreEntity,
			[&](entt::entity entity, const HitResult& hit) { results.push_back({ entity, hit }); });
	}
	std::sort(results.begin(), results.end(), [](const SceneSweepHit& a, const SceneSweepHit& b)
	{
		return a.Hit.distance < b.Hit.distance;
	});
	return results;
}

std::vector<SceneSweepHit> PhysicsSystem::SweepAll(const Scene& scene, const Capsule& capsule, const vec3& direction, const SweepQuery& query)
{
	if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance)) return {};
	const f32 dirLenSq = glm::dot(direction, direction);
	if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-6f) return {};
	const vec3 dir = glm::normalize(direction);

	std::vector<SceneSweepHit> results;
#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	world3D.SweepCapsuleAll(capsule, dir, query, results);
#endif
	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.ForEachTerrainSweepHit)
	{
		terrainHooks.ForEachTerrainSweepHit(scene.GetRegistry(), MakeTerrainProbe(capsule), dir, query.maxDistance, query.ignoreEntity,
			[&](entt::entity entity, const HitResult& hit) { results.push_back({ entity, hit }); });
	}
	std::sort(results.begin(), results.end(), [](const SceneSweepHit& a, const SceneSweepHit& b)
	{
		return a.Hit.distance < b.Hit.distance;
	});
	return results;
}

std::vector<SceneOverlapHit> PhysicsSystem::OverlapAll(const Scene& scene, const BoundingSphere& sphere, const OverlapQuery& query)
{
	std::vector<SceneOverlapHit> results;
#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	world3D.OverlapSphereAll(sphere, query, results);
#endif
	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.AppendTerrainOverlaps)
		terrainHooks.AppendTerrainOverlaps(scene.GetRegistry(), MakeTerrainProbe(sphere), query.ignoreEntity, results);
	return results;
}

std::vector<SceneOverlapHit> PhysicsSystem::OverlapAll(const Scene& scene, const BoundingBox& box, const OverlapQuery& query)
{
	std::vector<SceneOverlapHit> results;
#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	world3D.OverlapBoxAll(box, query, results);
#endif
	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.AppendTerrainOverlaps)
		terrainHooks.AppendTerrainOverlaps(scene.GetRegistry(), MakeTerrainProbe(box), query.ignoreEntity, results);
	return results;
}

std::vector<SceneOverlapHit> PhysicsSystem::OverlapAll(const Scene& scene, const Capsule& capsule, const OverlapQuery& query)
{
	std::vector<SceneOverlapHit> results;
#if defined(BAMENGINE_HAS_JOLT)
	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(scene);
	world3D.SyncCollidersForQuery(scene.GetRegistry());
	world3D.OverlapCapsuleAll(capsule, query, results);
#endif
	if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks(); terrainHooks.AppendTerrainOverlaps)
		terrainHooks.AppendTerrainOverlaps(scene.GetRegistry(), MakeTerrainProbe(capsule), query.ignoreEntity, results);
	return results;
}
#pragma endregion

#pragma region 2D Queries & Box2D v3 / Jolt Feature Adapters
bool PhysicsSystem::Raycast2D(const Scene& scene, vec2 origin, vec2 direction, f32 maxDistance, SceneRaycastHit& outHit, const RaycastQuery& query)
{
	outHit = {};
#if defined(BAMENGINE_HAS_BOX2D)
	Box2DPhysicsWorld& world2D = GetOrCreateWorld2D(scene);
	world2D.SyncCollidersForQuery(scene.GetRegistry());
	return world2D.Raycast(origin, direction, maxDistance, outHit, query);
#else
	(void)scene; (void)origin; (void)direction; (void)maxDistance; (void)query;
	return false;
#endif
}

std::vector<entt::entity> PhysicsSystem::OverlapAABB2D(const Scene& scene, vec2 minPt, vec2 maxPt, const OverlapQuery& query)
{
	std::vector<entt::entity> results;
#if defined(BAMENGINE_HAS_BOX2D)
	Box2DPhysicsWorld& world2D = GetOrCreateWorld2D(scene);
	world2D.SyncCollidersForQuery(scene.GetRegistry());
	world2D.OverlapAABB(minPt, maxPt, query, results);
#else
	(void)scene; (void)minPt; (void)maxPt; (void)query;
#endif
	return results;
}

bool PhysicsSystem::RegisterChain2D(Scene& scene, entt::entity entity, const std::vector<vec2>& points, bool isLoop, f32 friction, f32 restitution)
{
#if defined(BAMENGINE_HAS_BOX2D)
	if (points.size() < 2u)
		return false;
	Box2DChainDesc desc{};
	desc.Points = points.data();
	desc.PointCount = static_cast<uint32>(points.size());
	desc.IsLoop = isLoop;
	desc.Friction = friction;
	desc.Restitution = restitution;
	return GetOrCreateWorld2D(scene.GetRegistry()).RegisterChain(entity, desc);
#else
	(void)scene; (void)entity; (void)points; (void)isLoop; (void)friction; (void)restitution;
	return false;
#endif
}

void PhysicsSystem::UnregisterChain2D(Scene& scene, entt::entity entity)
{
#if defined(BAMENGINE_HAS_BOX2D)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld2D>(); holder && holder->World)
		holder->World->UnregisterChain(entity);
#else
	(void)scene; (void)entity;
#endif
}

bool PhysicsSystem::RegisterOneWayPlatform2D(Scene& scene, entt::entity entity, vec2 center, vec2 halfExtents, f32 friction, f32 restitution)
{
#if defined(BAMENGINE_HAS_BOX2D)
	Box2DOneWayPlatformDesc desc{};
	desc.Center = center;
	desc.HalfExtents = halfExtents;
	desc.Friction = friction;
	desc.Restitution = restitution;
	return GetOrCreateWorld2D(scene.GetRegistry()).RegisterOneWayPlatform(entity, desc);
#else
	(void)scene; (void)entity; (void)center; (void)halfExtents; (void)friction; (void)restitution;
	return false;
#endif
}

void PhysicsSystem::UnregisterOneWayPlatform2D(Scene& scene, entt::entity entity)
{
#if defined(BAMENGINE_HAS_BOX2D)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld2D>(); holder && holder->World)
		holder->World->UnregisterOneWayPlatform(entity);
#else
	(void)scene; (void)entity;
#endif
}

bool PhysicsSystem::RegisterHeightField3D(Scene& scene, entt::entity entity, const vec3& origin, const vec3& scale,
	uint32 sampleCount, const f32* heightSamples, f32 friction, f32 restitution)
{
#if defined(BAMENGINE_HAS_JOLT)
	JoltHeightFieldDesc desc{};
	desc.Origin = origin;
	desc.Scale = scale;
	desc.SampleCount = sampleCount;
	desc.HeightSamples = heightSamples;
	desc.Friction = friction;
	desc.Restitution = restitution;
	return GetOrCreateWorld3D(scene.GetRegistry()).RegisterHeightField(entity, desc);
#else
	(void)scene; (void)entity; (void)origin; (void)scale; (void)sampleCount; (void)heightSamples; (void)friction; (void)restitution;
	return false;
#endif
}

void PhysicsSystem::UnregisterHeightField3D(Scene& scene, entt::entity entity)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		holder->World->UnregisterHeightField(entity);
#else
	(void)scene; (void)entity;
#endif
}

bool PhysicsSystem::HasRegisteredHeightField3D(const Scene& scene)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (const auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		return holder->World->HasRegisteredHeightField();
#else
	(void)scene;
#endif
	return false;
}

uint64 PhysicsSystem::CreateConstraint3D(Scene& scene, const PhysicsConstraint3DDesc& desc)
{
#if defined(BAMENGINE_HAS_JOLT)
	auto& world = scene.GetRegistry();
	auto& world3D = GetOrCreateWorld3D(world);
	world3D.SyncCollidersForQuery(world);

	JoltConstraintDesc jDesc{};
	jDesc.Type = static_cast<EJoltConstraintType>(desc.type);
	jDesc.EntityA = desc.entityA;
	jDesc.EntityB = desc.entityB;
	jDesc.AnchorA = desc.anchorA;
	jDesc.AnchorB = desc.anchorB;
	jDesc.Axis = desc.axis;
	jDesc.NormalAxis = desc.normalAxis;
	jDesc.MinLimit = desc.minLimit;
	jDesc.MaxLimit = desc.maxLimit;
	jDesc.LinearLimitMin = desc.linearLimitMin;
	jDesc.LinearLimitMax = desc.linearLimitMax;
	jDesc.AngularLimitMin = desc.angularLimitMin;
	jDesc.AngularLimitMax = desc.angularLimitMax;
	jDesc.SwingNormalHalfConeAngle = desc.swingNormalHalfConeAngle;
	jDesc.SwingPlaneHalfConeAngle = desc.swingPlaneHalfConeAngle;
	jDesc.TwistMinAngle = desc.twistMinAngle;
	jDesc.TwistMaxAngle = desc.twistMaxAngle;
	jDesc.EnableCollision = desc.enableCollision;
	return world3D.CreateConstraint(jDesc);
#else
	(void)scene; (void)desc;
	return 0u;
#endif
}

void PhysicsSystem::DestroyConstraint3D(Scene& scene, uint64 constraintHandle)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		holder->World->DestroyConstraint(constraintHandle);
#else
	(void)scene; (void)constraintHandle;
#endif
}

bool PhysicsSystem::ConfigureJointMotor3D(Scene& scene, uint64 constraintHandle, const PhysicsJointMotorSettings& settings)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		return holder->World->ConfigureConstraintMotor(constraintHandle, settings);
#else
	(void)scene; (void)constraintHandle; (void)settings;
#endif
	return false;
}

bool PhysicsSystem::SetJointMotorTarget3D(Scene& scene, uint64 constraintHandle, const PhysicsJointMotorTarget& target)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		return holder->World->SetConstraintMotorTarget(constraintHandle, target);
#else
	(void)scene; (void)constraintHandle; (void)target;
#endif
	return false;
}

bool PhysicsSystem::GetJointState3D(const Scene& scene, uint64 constraintHandle, PhysicsJointState3D& outState)
{
	outState = {};
#if defined(BAMENGINE_HAS_JOLT)
	if (const auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		return holder->World->GetConstraintState(constraintHandle, outState);
#else
	(void)scene; (void)constraintHandle;
#endif
	return false;
}

bool PhysicsSystem::HasEntityContact3D(const Scene& scene, entt::entity entity, vec3* outAverageNormal)
{
	if (outAverageNormal) *outAverageNormal = vec3(0.0f);
	if (entity == entt::null) return false;

	const auto events = GetCollisionEvents3D(scene);
	vec3 normalSum(0.0f);
	uint32 contactCount = 0u;
	for (const auto& ev : events)
	{
		if (ev.type == ECollisionEventType::Exit)
			continue;
		if (ev.entityA == entity)
		{
			normalSum += ev.contactNormal;
			++contactCount;
		}
		else if (ev.entityB == entity)
		{
			normalSum -= ev.contactNormal;
			++contactCount;
		}
	}
	if (contactCount == 0u) return false;
	if (outAverageNormal)
	{
		const f32 len = glm::length(normalSum);
		*outAverageNormal = (len > 1.0e-5f) ? (normalSum / len) : vec3(0.0f, 1.0f, 0.0f);
	}
	return true;
}

bool PhysicsSystem::StepCharacterVirtual3D(Scene& scene, entt::entity entity, const vec3& desiredVelocity, f32 dt, CharacterVirtualStepResult& outResult)
{
	outResult = {};
#if defined(BAMENGINE_HAS_JOLT)
	auto& world = scene.GetRegistry();
	if (!world.valid(entity) || !world.all_of<CharacterControllerComponent, TransformComponent, WorldTransformComponent>(entity))
		return false;

	auto& kcc = world.get<CharacterControllerComponent>(entity);
	auto& tr = world.get<TransformComponent>(entity);
	auto& worldTr = world.get<WorldTransformComponent>(entity);

	JoltPhysicsWorld& world3D = GetOrCreateWorld3D(world);
	world3D.SyncCollidersForQuery(world);

	JoltCharacterStepResult stepRes{};
	const vec3 gravity(0.0f, kcc.Gravity, 0.0f);
	if (!world3D.StepCharacterVirtual(entity, kcc, tr.position, desiredVelocity, gravity, dt, stepRes))
		return false;

	auto cand = tr;
	auto candWorld = worldTr;
	if (cand.SetLocalPosition(stepRes.Position) && TransformSystem::UpdateRootWorld(cand, candWorld))
	{
		tr = cand;
		worldTr = candWorld;
	}
	kcc.Velocity = stepRes.Velocity;
	kcc.IsGrounded = stepRes.IsGrounded;
	kcc.GroundNormal = stepRes.GroundNormal;
	kcc.GroundAngle = glm::degrees(std::acos(glm::clamp(stepRes.GroundNormal.y, -1.0f, 1.0f)));
	kcc.GroundEntity = stepRes.GroundEntity;

	outResult.position = stepRes.Position;
	outResult.velocity = stepRes.Velocity;
	outResult.groundNormal = stepRes.GroundNormal;
	outResult.groundEntity = stepRes.GroundEntity;
	outResult.isGrounded = stepRes.IsGrounded;
	outResult.isOnSteepSlope = stepRes.IsOnSteepSlope;
	return true;
#else
	(void)scene; (void)entity; (void)desiredVelocity; (void)dt;
	return false;
#endif
}

uint64 PhysicsSystem::CreateSoftBodySphere3D(Scene& scene, const PhysicsSoftBodySphereDesc& desc)
{
#if defined(BAMENGINE_HAS_JOLT)
	auto& world = scene.GetRegistry();
	auto& world3D = GetOrCreateWorld3D(world);
	world3D.SyncCollidersForQuery(world);
	return world3D.CreateSoftBodySphere(desc);
#else
	(void)scene; (void)desc;
	return 0u;
#endif
}

void PhysicsSystem::DestroySoftBody3D(Scene& scene, uint64 softBodyHandle)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		holder->World->DestroySoftBody(softBodyHandle);
#else
	(void)scene; (void)softBodyHandle;
#endif
}

bool PhysicsSystem::DriveSoftBody3D(Scene& scene, uint64 softBodyHandle, const vec3& targetCenter, const vec3& targetVelocity, f32 followStiffness, f32 followDamping, f32 gravityFactor, f32 dt)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		return holder->World->DriveSoftBody(softBodyHandle, targetCenter, targetVelocity, followStiffness, followDamping, gravityFactor, dt);
#else
	(void)scene; (void)softBodyHandle; (void)targetCenter; (void)targetVelocity; (void)followStiffness; (void)followDamping; (void)gravityFactor; (void)dt;
#endif
	return false;
}

bool PhysicsSystem::TeleportSoftBody3D(Scene& scene, uint64 softBodyHandle, const vec3& position, const vec3& velocity)
{
#if defined(BAMENGINE_HAS_JOLT)
	if (auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		return holder->World->TeleportSoftBody(softBodyHandle, position, velocity);
#else
	(void)scene; (void)softBodyHandle; (void)position; (void)velocity;
#endif
	return false;
}

bool PhysicsSystem::ReadSoftBodyVertices3D(const Scene& scene, uint64 softBodyHandle, vec3& outCenter, std::vector<vec3>& outLocalPositions, std::vector<vec3>& outRestPositions)
{
	outLocalPositions.clear();
	outRestPositions.clear();
#if defined(BAMENGINE_HAS_JOLT)
	if (const auto* holder = scene.GetRegistry().ctx().find<ScenePhysicsWorld3D>(); holder && holder->World)
		return holder->World->ReadSoftBodyVertices(softBodyHandle, outCenter, outLocalPositions, outRestPositions);
#else
	(void)scene; (void)softBodyHandle; (void)outCenter;
#endif
	return false;
}
#pragma endregion
