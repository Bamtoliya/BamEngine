#pragma once

#include "BoundingBox.h"
#include "BoundingSphere.h"
#include "Capsule.h"
#include "CollisionCallbackComponent.h"
#include "HitResult.h"
#include "PhysicsSettings.h"
#include "PhysicsSystem.h"
#include "PhysicsTypes.h"
#include "Ray.h"
#include "TriggerEvent.h"
#include "Types.h"

#include <entt/entity/registry.hpp>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace Engine
{
	struct CharacterControllerComponent;

	enum class EJoltConstraintType : uint8
	{
		Distance = 0,
		Fixed,
		Hinge,
		Slider,
		SixDOF,
		SwingTwist
	};

	struct JoltConstraintDesc
	{
		EJoltConstraintType Type = EJoltConstraintType::Distance;
		entt::entity EntityA = entt::null;
		entt::entity EntityB = entt::null;
		vec3 AnchorA = vec3(0.0f);
		vec3 AnchorB = vec3(0.0f);
		vec3 Axis = vec3(0.0f, 1.0f, 0.0f);
		vec3 NormalAxis = vec3(1.0f, 0.0f, 0.0f);
		f32 MinLimit = 0.0f;
		f32 MaxLimit = 1.0f;
		vec3 LinearLimitMin = vec3(0.0f);
		vec3 LinearLimitMax = vec3(0.0f);
		vec3 AngularLimitMin = vec3(-0.785398f);
		vec3 AngularLimitMax = vec3(0.785398f);
		f32 SwingNormalHalfConeAngle = 0.785398f;
		f32 SwingPlaneHalfConeAngle = 0.785398f;
		f32 TwistMinAngle = -0.785398f;
		f32 TwistMaxAngle = 0.785398f;
		bool EnableCollision = false;
	};

	struct JoltHeightFieldDesc
	{
		vec3 Origin = vec3(0.0f);
		vec3 Scale = vec3(1.0f);
		uint32 SampleCount = 0u;
		const f32* HeightSamples = nullptr;
		f32 Friction = 0.5f;
		f32 Restitution = 0.0f;
		uint32 CollisionLayer = 1u;
		uint32 CollisionMask = 0xFFFFFFFFu;
	};

	struct JoltConvexHullDesc
	{
		const vec3* Points = nullptr;
		uint32 PointCount = 0u;
		vec3 Position = vec3(0.0f);
		quat Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
		ERigidBodyType BodyType = ERigidBodyType::Dynamic;
		f32 Mass = 1.0f;
		f32 Friction = 0.5f;
		f32 Restitution = 0.0f;
		uint32 CollisionLayer = 1u;
		uint32 CollisionMask = 0xFFFFFFFFu;
		bool UseCCD = false;
	};

	struct JoltMeshColliderDesc
	{
		const vec3* Vertices = nullptr;
		uint32 VertexCount = 0u;
		const uint32* Indices = nullptr;
		uint32 IndexCount = 0u;
		vec3 Position = vec3(0.0f);
		quat Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
		f32 Friction = 0.5f;
		f32 Restitution = 0.0f;
		uint32 CollisionLayer = 1u;
		uint32 CollisionMask = 0xFFFFFFFFu;
	};

	struct JoltCharacterStepResult
	{
		vec3 Position = vec3(0.0f);
		vec3 Velocity = vec3(0.0f);
		vec3 GroundNormal = vec3(0.0f, 1.0f, 0.0f);
		entt::entity GroundEntity = entt::null;
		bool IsGrounded = false;
		bool IsOnSteepSlope = false;
	};

	// 씬 단위 Jolt Physics 3D 월드 어댑터 (PIMPL — Jolt 헤더를 내부 구현 파일에 완전히 격리).
	class JoltPhysicsWorld final
	{
	public:
		JoltPhysicsWorld();
		~JoltPhysicsWorld();

		JoltPhysicsWorld(const JoltPhysicsWorld&) = delete;
		JoltPhysicsWorld& operator=(const JoltPhysicsWorld&) = delete;
		JoltPhysicsWorld(JoltPhysicsWorld&&) noexcept;
		JoltPhysicsWorld& operator=(JoltPhysicsWorld&&) noexcept;

		// ECS 레지스트리 -> Jolt 바디/조인트 동기화 (시뮬레이션용, Force/Torque/Velocity/Sleep 반영)
		void SyncFromRegistry(entt::registry& world, const PhysicsSettings& settings, f32 dt);
		// 읽기 전용 질의(Raycast/Sweep/Overlap)용 최신 콜라이더/트랜스폼 동기화
		void SyncCollidersForQuery(const entt::registry& world);

		// Jolt 시뮬레이션 1 스텝 실행 후 결과를 ECS로 기록
		void Step(entt::registry& world, const PhysicsSettings& settings, f32 dt);

		// 외부(예: TerrainHooks) 보정 후 Jolt 바디 상태 동기화
		void PushBodyState(entt::entity entity, const vec3& position, const quat& rotation, const vec3& linearVelocity, const vec3& angularVelocity);

		// 지형 HeightField / ConvexHull / TriangleMesh 직접 등록·해제
		bool RegisterHeightField(entt::entity entity, const JoltHeightFieldDesc& desc);
		void UnregisterHeightField(entt::entity entity);
		bool RegisterConvexHullBody(entt::entity entity, const JoltConvexHullDesc& desc);
		bool RegisterMeshBody(entt::entity entity, const JoltMeshColliderDesc& desc);
		bool HasRegisteredHeightField() const;

		// 제약 조건(6-DOF / Hinge / Slider / Fixed / Distance / SwingTwist) 생성·제거 및 PD 모터 제어
		uint64 CreateConstraint(const JoltConstraintDesc& desc);
		void DestroyConstraint(uint64 constraintHandle);
		bool ConfigureConstraintMotor(uint64 constraintHandle, const PhysicsJointMotorSettings& settings);
		bool SetConstraintMotorTarget(uint64 constraintHandle, const PhysicsJointMotorTarget& target);
		bool GetConstraintState(uint64 constraintHandle, PhysicsJointState3D& outState) const;

		// JPH::CharacterVirtual 어댑터 스텝
		bool StepCharacterVirtual(
			entt::entity entity,
			const CharacterControllerComponent& kcc,
			const vec3& currentPosition,
			const vec3& desiredVelocity,
			const vec3& gravity,
			f32 dt,
			JoltCharacterStepResult& outResult);
		void RemoveCharacterVirtual(entt::entity entity);

		// JPH::SoftBody 실험 어댑터
		uint64 CreateSoftBodySphere(const PhysicsSoftBodySphereDesc& desc);
		void DestroySoftBody(uint64 softBodyHandle);
		bool DriveSoftBody(uint64 softBodyHandle, const vec3& targetCenter, const vec3& targetVelocity, f32 followStiffness, f32 followDamping, f32 gravityFactor, f32 dt);
		bool TeleportSoftBody(uint64 softBodyHandle, const vec3& position, const vec3& velocity);
		bool ReadSoftBodyVertices(uint64 softBodyHandle, vec3& outCenter, std::vector<vec3>& outLocalPositions, std::vector<vec3>& outRestPositions) const;

		// 마지막 스텝에서 수집된 충돌 및 트리거 접촉
		const std::vector<CollisionEvent>& GetFrameContacts() const;
		void CollectActiveTriggerPairs(const entt::registry& world, std::vector<std::pair<entt::entity, entt::entity>>& outPairs) const;

		// 3D 질의 (Jolt NarrowPhaseQuery + BVH)
		bool Raycast(const Ray& ray, SceneRaycastHit& outHit, const RaycastQuery& query) const;
		void RaycastAll(const Ray& ray, const RaycastQuery& query, std::vector<SceneRaycastHit>& outHits) const;

		bool SweepSphere(const BoundingSphere& sphere, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query) const;
		bool SweepBox(const BoundingBox& box, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query) const;
		bool SweepCapsule(const Capsule& capsule, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query) const;

		void SweepSphereAll(const BoundingSphere& sphere, const vec3& direction, const SweepQuery& query, std::vector<SceneSweepHit>& outHits) const;
		void SweepBoxAll(const BoundingBox& box, const vec3& direction, const SweepQuery& query, std::vector<SceneSweepHit>& outHits) const;
		void SweepCapsuleAll(const Capsule& capsule, const vec3& direction, const SweepQuery& query, std::vector<SceneSweepHit>& outHits) const;

		void OverlapSphereAll(const BoundingSphere& sphere, const OverlapQuery& query, std::vector<SceneOverlapHit>& outHits) const;
		void OverlapBoxAll(const BoundingBox& box, const OverlapQuery& query, std::vector<SceneOverlapHit>& outHits) const;
		void OverlapCapsuleAll(const Capsule& capsule, const OverlapQuery& query, std::vector<SceneOverlapHit>& outHits) const;

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
