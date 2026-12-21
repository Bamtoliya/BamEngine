#pragma once

#include "AnimationEvaluator.h"
#include "Engine_API.h"
#include "PhysicsSystem.h"
#include "Skeleton.h"
#include "Types.h"

#include <entt/entity/entity.hpp>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Engine
{
	class Scene;

	// Jolt 강체 기반 다관절 링크 1개의 생성 명세.
	struct ENGINE_API ArticulatedBoneDesc
	{
		int32 boneIndex = -1;
		int32 parentBodyIndex = -1;
		vec3 halfExtents = vec3(0.1f, 0.25f, 0.1f);
		f32 mass = 2.0f;
		f32 friction = 0.6f;
		f32 restitution = 0.0f;
		f32 linearDamping = 0.05f;
		f32 angularDamping = 0.05f;
		bool rootIsStatic = false;

		EPhysicsConstraint3DType jointType = EPhysicsConstraint3DType::Hinge;
		vec3 jointAnchorParent = vec3(0.0f);
		vec3 jointAnchorChild = vec3(0.0f);
		vec3 jointAxis = vec3(0.0f, 0.0f, 1.0f);
		vec3 jointNormalAxis = vec3(1.0f, 0.0f, 0.0f);
		f32 hingeMinLimit = -1.570796f;
		f32 hingeMaxLimit = 1.570796f;
		vec3 angularLimitMin = vec3(-0.785398f);
		vec3 angularLimitMax = vec3(0.785398f);
		f32 swingNormalHalfConeAngle = 0.785398f;
		f32 swingPlaneHalfConeAngle = 0.785398f;
		f32 twistMinAngle = -0.785398f;
		f32 twistMaxAngle = 0.785398f;

		PhysicsJointMotorSettings motor = { EPhysicsMotorMode::Position, 8.0f, 1.0f, 150.0f, 0.0f };
		vec3 initialWorldPosition = vec3(0.0f);
		quat initialWorldRotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
		mat4 boneToBodyLocal = mat4(1.0f);
	};

	struct ENGINE_API ArticulatedRigBodyState
	{
		entt::entity entity = entt::null;
		int32 boneIndex = -1;
		int32 parentBodyIndex = -1;
		uint64 constraintHandle = 0u;
		EPhysicsConstraint3DType jointType = EPhysicsConstraint3DType::Hinge;
		vec3 jointAxis = vec3(0.0f, 0.0f, 1.0f);
		mat4 boneToBodyLocal = mat4(1.0f);
	};

	// Jolt 다관절 강체 + PD 모터 리그와 Skeleton/Animator 포즈 사이의 양방향 브리지.
	// 기존 경량 PBD RagdollSystem과 독립적으로 동작하며 Active Ragdoll 및 RL 모션 학습 기반을 제공한다.
	class ENGINE_API ArticulatedRig
	{
	public:
		ArticulatedRig() = default;
		~ArticulatedRig() = default;

		bool Build(Scene& scene, const std::vector<ArticulatedBoneDesc>& descs);
		void Destroy(Scene& scene);

		[[nodiscard]] bool IsBuilt() const { return !m_Bodies.empty(); }
		[[nodiscard]] std::size_t GetBodyCount() const { return m_Bodies.size(); }
		[[nodiscard]] const std::vector<ArticulatedRigBodyState>& GetBodies() const { return m_Bodies; }
		[[nodiscard]] entt::entity GetBodyEntity(std::size_t bodyIndex) const;
		[[nodiscard]] uint64 GetJointHandle(std::size_t bodyIndex) const;

		bool ConfigureJointMotor(Scene& scene, std::size_t bodyIndex, const PhysicsJointMotorSettings& settings) const;
		bool SetJointTarget(Scene& scene, std::size_t bodyIndex, const PhysicsJointMotorTarget& target) const;
		bool SetJointHingeTarget(Scene& scene, std::size_t bodyIndex, f32 targetAngleRad, f32 targetAngVel = 0.0f) const;
		bool SetJointOrientationTarget(Scene& scene, std::size_t bodyIndex, const quat& targetOrientation, const vec3& targetAngVel = vec3(0.0f)) const;
		bool GetJointState(const Scene& scene, std::size_t bodyIndex, PhysicsJointState3D& outState) const;
		bool HasBodyContact(const Scene& scene, std::size_t bodyIndex, vec3* outAverageNormal = nullptr) const;

		// 기준 애니메이션 로컬 포즈(BoneLocalPose)를 각 Jolt 관절 PD 모터 목표로 변환해 구동한다.
		void DriveFromLocalPose(Scene& scene, const Skeleton& skeleton, const std::vector<BoneLocalPose>& localPose) const;

		// 현재 Jolt 강체 월드 변환을 Skeleton 스키닝 행렬(AnimatorComponent::finalBoneMatrices)로 역기록한다.
		void WriteSkinningMatrices(const Scene& scene, const Skeleton& skeleton, const mat4& animatorWorld, std::vector<mat4>& outBoneMatrices) const;

	private:
		std::vector<ArticulatedRigBodyState> m_Bodies;
	};
}
