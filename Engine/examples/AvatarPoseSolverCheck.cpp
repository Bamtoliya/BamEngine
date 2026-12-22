#include "AnimationEvaluator.h"
#include "AvatarPoseSolver.h"
#include "Skeleton.h"
#include "SpringBone.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <iostream>
#include <string_view>
#include <vector>

namespace
{
	using namespace Engine;
	using namespace Engine::Avatar;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[AvatarPoseSolverCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[AvatarPoseSolverCheck] PASS: " << description << '\n';
		return true;
	}

	std::vector<mat4> ComputeWorlds(const Skeleton& skel, const mat4& root, const std::vector<BoneLocalPose>& pose)
	{
		const auto& bones = skel.GetBones();
		std::vector<mat4> worlds(bones.size(), root);
		for (std::size_t i = 0u; i < bones.size(); ++i)
		{
			const BoneLocalPose& l = pose[i];
			const mat4 localMat = glm::translate(mat4(1.0f), l.Position) *
				glm::mat4_cast(glm::normalize(l.Rotation)) *
				glm::scale(mat4(1.0f), l.Scale);
			const int32 p = bones[i].ParentIndex;
			worlds[i] = (p >= 0 && static_cast<std::size_t>(p) < i)
				? (worlds[static_cast<std::size_t>(p)] * localMat)
				: (root * localMat);
		}
		return worlds;
	}

	Skeleton* BuildRightArmSkeleton(std::vector<BoneLocalPose>& outRestPose)
	{
		SkeletonCreateDesc desc{};
		outRestPose.clear();

		auto addBone = [&](const wchar_t* name, int32 parent, const vec3& localPos) {
			Bone b{};
			b.Name = name;
			b.ParentIndex = parent;
			b.LocalTransform = glm::translate(mat4(1.0f), localPos);
			desc.Bones.push_back(b);

			BoneLocalPose lp{};
			lp.Position = localPos;
			lp.Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			lp.Scale = vec3(1.0f);
			outRestPose.push_back(lp);
		};

		// 0: Chest, 1: RightUpperArm, 2: RightLowerArm, 3: RightHand
		addBone(L"Chest", -1, vec3(0.0f, 1.25f, 0.0f));
		addBone(L"RightUpperArm", 0, vec3(0.18f, 0.15f, 0.0f));  // world (0.18, 1.40, 0)
		addBone(L"RightLowerArm", 1, vec3(0.28f, 0.0f, 0.0f));   // length 0.28
		addBone(L"RightHand", 2, vec3(0.26f, 0.0f, 0.0f));       // length 0.26 (total reach 0.54)
		return Skeleton::Create(&desc);
	}
}

int main()
{
	bool allOk = true;
	const mat4 rootWorld(1.0f);

	std::vector<BoneLocalPose> restPose;
	Skeleton* skelPtr = BuildRightArmSkeleton(restPose);
	const Skeleton& skel = *skelPtr;

	ArmIKChainDesc chain{};
	chain.upperArmIndex = 1;
	chain.lowerArmIndex = 2;
	chain.handIndex = 3;
	chain.poleHintLocal = vec3(0.0f, -0.3f, -1.0f);
	chain.weight = 1.0f;
	chain.handRadius = 0.045f;
	chain.elbowRadius = 0.04f;

	AvatarPoseSolver solver;

	// 1. 얼굴 앞 도달 가능한 목표 좌표로 2-Bone IK가 정확히 수렴하는지 검증.
	{
		std::vector<BoneLocalPose> pose = restPose;
		ArmIKTarget target{};
		target.hasPosition = true;
		target.handWorldPos = vec3(0.12f, 1.50f, 0.26f); // 어깨 (0.18, 1.40, 0)에서 거리 ~0.284 (도달 가능)
		target.weight = 1.0f;

		const bool applied = solver.SolveArmIK(skel, rootWorld, chain, target, {}, pose);
		const auto worlds = ComputeWorlds(skel, rootWorld, pose);
		const vec3 handPos = vec3(worlds[3][3]);
		const f32 err = glm::length(handPos - target.handWorldPos);
		allOk &= Expect(applied && std::isfinite(err) && err < 0.015f,
			"2-Bone Arm IK converges accurately to reachable face-front target");
	}

	// 2. 팔 길이보다 먼 목표 좌표에서 NaN 없이 최대 도달 거리로 클램프되는지 검증.
	{
		std::vector<BoneLocalPose> pose = restPose;
		ArmIKTarget target{};
		target.hasPosition = true;
		target.handWorldPos = vec3(0.18f, 1.40f, 1.50f); // 거리 1.50 > 최대 도달 0.54
		target.weight = 1.0f;

		const bool applied = solver.SolveArmIK(skel, rootWorld, chain, target, {}, pose);
		const auto worlds = ComputeWorlds(skel, rootWorld, pose);
		const vec3 shoulderPos = vec3(worlds[1][3]);
		const vec3 handPos = vec3(worlds[3][3]);
		const f32 reach = glm::length(handPos - shoulderPos);
		allOk &= Expect(applied && std::isfinite(reach) && reach > 0.52f && reach <= 0.541f && handPos.z > 0.45f,
			"Out-of-reach IK target clamps cleanly to full arm extension without NaN");
	}

	// 3. 몸통 캡슐 내부로 들어온 목표 좌표가 캡슐 반지름 + 손 반지름 바깥으로 밀려나는지 검증.
	{
		SpringBoneCollider torso{};
		torso.shape = ESpringBoneColliderShape::Capsule;
		torso.attachBoneIndex = 0; // Chest at (0, 1.25, 0)
		torso.localOffset = vec3(0.0f, -0.20f, 0.0f);
		torso.localTail = vec3(0.0f, 0.25f, 0.0f);
		torso.radius = 0.14f;

		std::vector<BoneLocalPose> pose = restPose;
		ArmIKTarget target{};
		target.hasPosition = true;
		target.handWorldPos = vec3(0.02f, 1.30f, 0.02f); // 몸통 캡슐 중심 내부
		target.weight = 1.0f;

		const bool applied = solver.SolveArmIK(skel, rootWorld, chain, target, { torso }, pose);
		const auto worlds = ComputeWorlds(skel, rootWorld, pose);
		const vec3 handPos = vec3(worlds[3][3]);
		const f32 radialDist = glm::length(vec2(handPos.x, handPos.z));
		allOk &= Expect(applied && radialDist >= (torso.radius + chain.handRadius - 0.02f),
			"Torso capsule collision pushes inside-torso IK hand target outside chest clearance");
	}

	// 4. IK 목표 없는 FK 침투 포즈에서 ApplyBodyCollisionAvoidance가 팔을 몸통 바깥으로 밀어내는지 검증.
	{
		SpringBoneCollider torso{};
		torso.shape = ESpringBoneColliderShape::Capsule;
		torso.attachBoneIndex = 0;
		torso.localOffset = vec3(0.0f, -0.25f, 0.0f);
		torso.localTail = vec3(0.0f, 0.25f, 0.0f);
		torso.radius = 0.16f;

		std::vector<BoneLocalPose> pose = restPose;
		// UpperArm(+X)을 -Y 안쪽(몸통 방향)으로 과도하게 회전시켜 침투 상태 생성.
		pose[1].Rotation = glm::angleAxis(glm::radians(-115.0f), vec3(0.0f, 0.0f, 1.0f));
		const auto beforeWorlds = ComputeWorlds(skel, rootWorld, pose);
		const vec3 beforeElbow = vec3(beforeWorlds[2][3]);

		const bool pushed = solver.ApplyBodyCollisionAvoidance(skel, rootWorld, chain, { torso }, pose);
		const auto afterWorlds = ComputeWorlds(skel, rootWorld, pose);
		const vec3 afterElbow = vec3(afterWorlds[2][3]);
		allOk &= Expect(pushed && afterElbow.x > beforeElbow.x,
			"FK ApplyBodyCollisionAvoidance pushes inward-penetrating elbow outward from torso");
	}

	// 5. 손목 회전 보존 옵션 동작 검증.
	{
		std::vector<BoneLocalPose> pose = restPose;
		ArmIKTarget target{};
		target.hasPosition = true;
		target.handWorldPos = vec3(0.30f, 1.35f, 0.25f);
		target.hasRotation = true;
		target.handWorldRot = glm::normalize(glm::angleAxis(glm::radians(45.0f), vec3(0.0f, 1.0f, 0.0f)));
		target.weight = 1.0f;

		const bool applied = solver.SolveArmIK(skel, rootWorld, chain, target, {}, pose);
		const auto worlds = ComputeWorlds(skel, rootWorld, pose);
		const mat3 rotMat(worlds[3]);
		const quat actualRot = glm::normalize(glm::quat_cast(rotMat));
		const f32 dotAbs = std::abs(glm::dot(actualRot, target.handWorldRot));
		allOk &= Expect(applied && dotAbs > 0.999f,
			"Preserve hand world rotation aligns wrist orientation accurately after IK");
	}

	skelPtr->Free();
	return allOk ? 0 : 1;
}
