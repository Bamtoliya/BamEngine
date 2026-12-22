#pragma once

#include "AnimationEvaluator.h"
#include "Engine_API.h"
#include "Skeleton.h"
#include "Types.h"

#include <cstdint>
#include <vector>

namespace Engine::Avatar
{
	enum class ESpringBoneColliderShape : uint8
	{
		Sphere = 0,
		Capsule
	};

	// VRM 1.0 VRMC_springBone 규격 호환 충돌체 (머리·어깨·몸통 구/캡슐).
	struct ENGINE_API SpringBoneCollider
	{
		ESpringBoneColliderShape shape = ESpringBoneColliderShape::Sphere;
		int32 attachBoneIndex = -1; // -1이면 아바타 루트 월드 공간 기준
		vec3 localOffset = vec3(0.0f);
		vec3 localTail = vec3(0.0f, 0.2f, 0.0f); // Capsule 전용 끝점
		f32 radius = 0.1f;
	};

	// VRM 1.0 VRMC_springBone 규격 호환 보조 관절 1개 명세.
	struct ENGINE_API SpringBoneJointDesc
	{
		int32 boneIndex = -1;
		int32 childBoneIndex = -1;            // >= 0이면 자식 본 기준 길이/방향 사용
		vec3 tailLocalOffset = vec3(0.0f, -0.15f, 0.0f); // 말단 본(자식 없음)일 때의 가상 끝점
		f32 stiffness = 1.0f;                 // 원위치 복원 강성 (0..4)
		f32 dragForce = 0.4f;                 // 감쇠 (0..1)
		f32 gravityPower = 0.5f;              // 중력 가중치
		vec3 gravityDir = vec3(0.0f, -1.0f, 0.0f);
		f32 hitRadius = 0.03f;                // 충돌 반지름
		uint64 colliderMask = ~0ull;          // 관절별 활성 충돌체 비트마스크 (64개 이상 인덱스는 기본 허용)
	};

	// AF-20 Spring Bone: 고정 서브스텝 기반 머리카락·치마·장신구 보조 물리 솔버.
	// 다중 아바타가 각자 독립 상태를 유지하며 Reset()으로 순간이동 폭주를 방지한다.
	class ENGINE_API SpringBoneSolver
	{
	public:
		SpringBoneSolver() = default;

		void Initialize(const Skeleton& skeleton, const std::vector<SpringBoneJointDesc>& joints, const std::vector<SpringBoneCollider>& colliders, const mat4& worldMatrix, const std::vector<BoneLocalPose>& initialPose);

		void Reset(const Skeleton& skeleton, const mat4& worldMatrix, const std::vector<BoneLocalPose>& pose);
		void Clear();

		// 런타임 배율(강성·감쇠·중력)을 솔버 재초기화 없이 즉시 갱신한다.
		void SetParameterScales(f32 stiffnessScale, f32 dragScale, f32 gravityScale);

		// 고정 서브스텝으로 보조 물리를 진행하고 결과를 inOutLocalPose에 반영한다.
		void Step(f32 dt, const Skeleton& skeleton, const mat4& worldMatrix, std::vector<BoneLocalPose>& inOutLocalPose);

		[[nodiscard]] std::size_t GetJointCount() const { return m_Joints.size(); }
		[[nodiscard]] std::size_t GetColliderCount() const { return m_Colliders.size(); }
		[[nodiscard]] vec3 GetJointTailWorldPosition(std::size_t jointIdx) const;

	private:
		struct RuntimeJoint
		{
			SpringBoneJointDesc desc{};
			vec3 boneAxisLocal = vec3(0.0f, -1.0f, 0.0f);
			f32 boneLength = 0.15f;
			vec3 currentTailWorld = vec3(0.0f);
			vec3 prevTailWorld = vec3(0.0f);
			bool initialized = false;
		};

		void ComputeBoneWorlds(const Skeleton& skeleton, const mat4& worldMatrix, const std::vector<BoneLocalPose>& pose, std::vector<mat4>& outWorld) const;
		void ResolveCollisions(vec3& tailPos, f32 hitRadius, uint64 colliderMask, const std::vector<mat4>& boneWorlds, const mat4& rootWorld) const;

	private:
		std::vector<RuntimeJoint> m_Joints;
		std::vector<SpringBoneCollider> m_Colliders;
		f32 m_FixedSubstep = 1.0f / 120.0f;
		f32 m_StiffnessScale = 1.0f;
		f32 m_DragScale = 1.0f;
		f32 m_GravityScale = 1.0f;
	};
}
