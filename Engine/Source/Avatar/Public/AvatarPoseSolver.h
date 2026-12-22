#pragma once

#include "AnimationEvaluator.h"
#include "Engine_API.h"
#include "Skeleton.h"
#include "SpringBone.h"
#include "Types.h"

#include <cstdint>
#include <vector>

namespace Engine::Avatar
{
	// 단일 팔(UpperArm -> LowerArm -> Hand) 2-Bone IK 및 관절 제한 명세.
	struct ENGINE_API ArmIKChainDesc
	{
		int32 upperArmIndex = -1;
		int32 lowerArmIndex = -1;
		int32 handIndex = -1;
		vec3 poleHintLocal = vec3(0.0f, -0.25f, -1.0f); // 루트/상체 기준 팔꿈치 기본 폴 방향
		f32 weight = 1.0f;
		f32 minElbowBendRad = 0.0f;      // 0 = 완전 펴짐
		f32 maxElbowBendRad = 2.55f;     // 약 146도 최대 굽힘
		f32 maxShoulderSwingRad = 2.35f; // 약 135도 어깨 스윙 한계
		f32 handRadius = 0.045f;
		f32 elbowRadius = 0.04f;
	};

	struct ENGINE_API ArmIKTarget
	{
		vec3 handWorldPos = vec3(0.0f);
		quat handWorldRot = quat(1.0f, 0.0f, 0.0f, 0.0f);
		vec3 poleWorldPos = vec3(0.0f);
		bool hasPosition = false;
		bool hasRotation = false;
		bool hasPole = false;
		f32 weight = 1.0f;
	};

	struct ENGINE_API AvatarPoseSolverConfig
	{
		bool enabled = true;
		uint32 collisionIterations = 3u;
		bool preserveHandRotation = true;
	};

	// 아바타 추적·포즈 보정을 위한 2-Bone Arm IK + 관절 한계 + 몸통 캡슐/구 충돌 회피 솔버.
	// SpringBoneCollider 명세를 그대로 재사용한다.
	class ENGINE_API AvatarPoseSolver
	{
	public:
		AvatarPoseSolver() = default;

		void SetConfig(const AvatarPoseSolverConfig& config) { m_Config = config; }
		[[nodiscard]] const AvatarPoseSolverConfig& GetConfig() const { return m_Config; }

		// 해석적 2-Bone IK(코사인 법칙) + 팔꿈치/어깨 제한 + 충돌체 투영을 수행해 inOutLocalPose를 갱신한다.
		// 반환값은 실제 적용된 경우 true (비활성, 유효하지 않은 본 인덱스, weight <= 0 등에서는 false).
		bool SolveArmIK(
			const Skeleton& skeleton,
			const mat4& rootWorldMatrix,
			const ArmIKChainDesc& chain,
			const ArmIKTarget& target,
			const std::vector<SpringBoneCollider>& bodyColliders,
			std::vector<BoneLocalPose>& inOutLocalPose) const;

		// IK 목표가 없는 FK 추적 프레임에서 손/팔꿈치가 몸통 충돌체 안으로 들어간 경우 바깥쪽으로 밀어낸다.
		bool ApplyBodyCollisionAvoidance(
			const Skeleton& skeleton,
			const mat4& rootWorldMatrix,
			const ArmIKChainDesc& chain,
			const std::vector<SpringBoneCollider>& bodyColliders,
			std::vector<BoneLocalPose>& inOutLocalPose) const;

		// 단일 월드 좌표를 SpringBoneCollider 목록(구/캡슐) 바깥으로 투영한다.
		static bool ResolvePointOutOfColliders(
			vec3& inOutWorldPos,
			f32 radius,
			const std::vector<SpringBoneCollider>& colliders,
			const std::vector<mat4>& boneWorlds,
			const mat4& rootWorld,
			uint32 iterations = 3u);

	private:
		AvatarPoseSolverConfig m_Config{};
	};
}
