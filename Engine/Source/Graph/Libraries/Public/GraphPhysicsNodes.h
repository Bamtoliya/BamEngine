#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "ComponentEnable.h"
#include "RigidBodyComponent.h"
#include "PhysicsSystem.h"
#include "Ray.h"
#include <array>
#include <cstdint>

namespace Engine::GraphGameplay
{
	// ── 물리 제어 노드 (Physics) ──
	FUNCTION(GRAPH_CALLABLE("Physics.AddImpulse"), DISPLAY_NAME("NODE_PHYSICS_ADD_IMPULSE"), CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void AddImpulse(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb || rb->BodyType != ERigidBodyType::Dynamic || rb->Mass <= 0.0f) return;

		rb->LinearVelocity += glm::vec3(x, y, z) / rb->Mass;
	}

	FUNCTION(GRAPH_CALLABLE("Physics.AddForce"), DISPLAY_NAME("NODE_PHYSICS_ADD_FORCE"), CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void AddForce(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb || rb->BodyType != ERigidBodyType::Dynamic) return;

		rb->AccumulatedForce += glm::vec3(x, y, z);
	}

	FUNCTION(GRAPH_CALLABLE("Physics.SetLinearVelocity"), DISPLAY_NAME("NODE_PHYSICS_SET_LINEAR_VELOCITY"),
		CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void SetLinearVelocity(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb) return;

		rb->LinearVelocity = glm::vec3(x, y, z);
	}

	FUNCTION(GRAPH_PURE("Physics.GetLinearVelocity"), DISPLAY_NAME("NODE_PHYSICS_GET_LINEAR_VELOCITY"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::array<float, 3> GetLinearVelocity()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return { 0.0f, 0.0f, 0.0f };

		auto& reg = scene->GetRegistry();
		const auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb) return { 0.0f, 0.0f, 0.0f };

		return { rb->LinearVelocity.x, rb->LinearVelocity.y, rb->LinearVelocity.z };
	}

	// ── 물리 레이캐스트 노드 (Line Trace) ──
	inline SceneRaycastHit s_LastRaycastHit{};
	FUNCTION(GRAPH_CALLABLE("Physics.Raycast"), DISPLAY_NAME("NODE_PHYSICS_RAYCAST"), CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("originX", 0.0f), GRAPH_PIN_DEFAULT("originY", 0.0f), GRAPH_PIN_DEFAULT("originZ", 0.0f),
		GRAPH_PIN_DEFAULT("dirX", 0.0f), GRAPH_PIN_DEFAULT("dirY", -1.0f), GRAPH_PIN_DEFAULT("dirZ", 0.0f),
		GRAPH_PIN_DEFAULT("maxDistance", 1000.0f), GRAPH_PIN_NAME("originX", "PIN_ORIGIN_X"),
		GRAPH_PIN_NAME("originY", "PIN_ORIGIN_Y"), GRAPH_PIN_NAME("originZ", "PIN_ORIGIN_Z"),
		GRAPH_PIN_NAME("dirX", "PIN_DIR_X"), GRAPH_PIN_NAME("dirY", "PIN_DIR_Y"), GRAPH_PIN_NAME("dirZ", "PIN_DIR_Z"),
		GRAPH_PIN_NAME("maxDistance", "PIN_MAX_DISTANCE"))
		inline bool LineTrace(float originX, float originY, float originZ,
			float dirX, float dirY, float dirZ, float maxDistance)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		const glm::vec3 dir = glm::vec3(dirX, dirY, dirZ);
		const float dirLen = glm::length(dir);
		if (dirLen <= 0.0001f) return false;
		const Ray ray(vec3(originX, originY, originZ), dir / dirLen);
		const bool hit = PhysicsSystem::Raycast(*scene, ray, s_LastRaycastHit, maxDistance);
		return hit;
	}
	FUNCTION(GRAPH_PURE("Physics.GetLastHitLocation"), DISPLAY_NAME("NODE_PHYSICS_GET_LAST_HIT_LOCATION"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::array<float, 3> GetLastHitLocation()
	{
		return { s_LastRaycastHit.Hit.point.x, s_LastRaycastHit.Hit.point.y, s_LastRaycastHit.Hit.point.z };
	}
	FUNCTION(GRAPH_PURE("Physics.GetLastHitNormal"), DISPLAY_NAME("NODE_PHYSICS_GET_LAST_HIT_NORMAL"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::array<float, 3> GetLastHitNormal()
	{
		return { s_LastRaycastHit.Hit.normal.x, s_LastRaycastHit.Hit.normal.y, s_LastRaycastHit.Hit.normal.z };
	}
	FUNCTION(GRAPH_PURE("Physics.GetLastHitDistance"), DISPLAY_NAME("NODE_PHYSICS_GET_LAST_HIT_DISTANCE"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline float GetLastHitDistance()
	{
		return s_LastRaycastHit.Hit.distance;
	}
}
