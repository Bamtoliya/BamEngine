#pragma once

#include "HitResult.h"
#include "PhysicsSettings.h"
#include "PhysicsSystem.h"
#include "TriggerEvent.h"
#include "Types.h"

#include <entt/entity/registry.hpp>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace Engine
{
	struct Box2DContactEvent
	{
		entt::entity EntityA = entt::null;
		entt::entity EntityB = entt::null;
		vec2 ContactPoint = vec2(0.0f);
		vec2 ContactNormal = vec2(0.0f);
		bool IsBegin = true;
	};

	struct Box2DChainDesc
	{
		const vec2* Points = nullptr;
		uint32 PointCount = 0u;
		bool IsLoop = false;
		f32 Friction = 0.5f;
		f32 Restitution = 0.0f;
		uint32 CollisionLayer = 1u;
		uint32 CollisionMask = 0xFFFFFFFFu;
		bool IsOneWayPlatform = false;
		f32 OneWayTopY = 0.0f;
	};

	struct Box2DOneWayPlatformDesc
	{
		vec2 Center = vec2(0.0f);
		vec2 HalfExtents = vec2(0.5f, 0.1f);
		f32 Friction = 0.5f;
		f32 Restitution = 0.0f;
		uint32 CollisionLayer = 1u;
		uint32 CollisionMask = 0xFFFFFFFFu;
	};

	// 씬 단위 Box2D v3 2D 물리 월드 어댑터 (PIMPL — box2d 헤더를 내부 구현 파일에 완전히 격리).
	class Box2DPhysicsWorld final
	{
	public:
		Box2DPhysicsWorld();
		~Box2DPhysicsWorld();

		Box2DPhysicsWorld(const Box2DPhysicsWorld&) = delete;
		Box2DPhysicsWorld& operator=(const Box2DPhysicsWorld&) = delete;
		Box2DPhysicsWorld(Box2DPhysicsWorld&&) noexcept;
		Box2DPhysicsWorld& operator=(Box2DPhysicsWorld&&) noexcept;

		// ECS 레지스트리 -> Box2D 바디/조인트 동기화
		void SyncFromRegistry(entt::registry& world, const PhysicsSettings& settings, f32 dt);
		void SyncCollidersForQuery(const entt::registry& world);

		// Box2D v3 시뮬레이션 스텝 실행 후 결과를 ECS로 기록
		void Step(entt::registry& world, const PhysicsSettings& settings, f32 dt);

		// 외부 보정(예: Tilemap one-way) 후 Box2D 바디 상태 강제 동기화
		void PushBodyState(entt::entity entity, const vec2& position, f32 angleRadians, const vec2& linearVelocity, f32 angularVelocity);

		// Tilemap 체인 충돌체 및 One-Way Platform 직접 등록·해제
		bool RegisterChain(entt::entity entity, const Box2DChainDesc& desc);
		void UnregisterChain(entt::entity entity);
		bool RegisterOneWayPlatform(entt::entity entity, const Box2DOneWayPlatformDesc& desc);
		void UnregisterOneWayPlatform(entt::entity entity);

		// 2D 질의 (b2World_CastRay / b2World_OverlapAABB)
		bool Raycast(vec2 origin, vec2 direction, f32 maxDistance, SceneRaycastHit& outHit, const RaycastQuery& query) const;
		void OverlapAABB(vec2 minPt, vec2 maxPt, const OverlapQuery& query, std::vector<entt::entity>& outEntities) const;

		// 스텝 이벤트 조회 (b2World_GetContactEvents / b2Body_GetContactData / b2World_GetSensorEvents 기반)
		const std::vector<Box2DContactEvent>& GetFrameContactEvents() const;
		void CollectActiveContacts(std::vector<CollisionEvent>& outContacts) const;
		const std::vector<std::pair<entt::entity, entt::entity>>& GetSensorBeginEvents() const;
		const std::vector<std::pair<entt::entity, entt::entity>>& GetSensorEndEvents() const;
		void CollectActiveSensorPairs(std::vector<std::pair<entt::entity, entt::entity>>& outPairs) const;

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
