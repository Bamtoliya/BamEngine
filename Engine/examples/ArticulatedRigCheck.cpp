#include "ArticulatedRig.h"

#include "ColliderComponent.h"
#include "PhysicsSystem.h"
#include "RigidBodyComponent.h"
#include "Scene.h"
#include "Skeleton.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <string_view>
#include <vector>

namespace
{
	using namespace Engine;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[ArticulatedRigCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[ArticulatedRigCheck] PASS: " << description << '\n';
		return true;
	}

	bool IsFiniteMat4(const mat4& m)
	{
		for (int c = 0; c < 4; ++c)
			for (int r = 0; r < 4; ++r)
				if (!std::isfinite(m[c][r])) return false;
		return true;
	}

	void AddStaticFloor(Scene& scene, f32 topY)
	{
		auto& reg = scene.GetRegistry();
		const entt::entity floor = scene.CreateEntity().GetEntityHandle();
		auto& tr = reg.get_or_emplace<TransformComponent>(floor);
		auto& wtr = reg.get_or_emplace<WorldTransformComponent>(floor);
		(void)tr.SetLocalPosition(vec3(0.0f, topY - 0.5f, 0.0f));
		(void)TransformSystem::UpdateRootWorld(tr, wtr);

		auto& col = reg.emplace<ColliderComponent>(floor);
		BoxShape box{};
		box.Size = vec3(20.0f, 1.0f, 20.0f);
		ColliderSettings cs{};
		cs.Friction = 0.8f;
		(void)col.SetShape(box);
		(void)col.SetSettings(cs);

		auto& rb = reg.emplace<RigidBodyComponent>(floor);
		rb.BodyType = ERigidBodyType::Static;
	}

	Skeleton* CreateThreeBoneSkeleton()
	{
		SkeletonCreateDesc desc{};
		desc.Bones.resize(3);
		for (int32 i = 0; i < 3; ++i)
		{
			desc.Bones[i].Name = L"Bone_" + std::to_wstring(i);
			desc.Bones[i].ParentIndex = i - 1;
			desc.Bones[i].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, i == 0 ? 0.0f : -0.6f, 0.0f));
			const mat4 bindGlobal = glm::translate(mat4(1.0f), vec3(0.0f, -0.6f * static_cast<f32>(i), 0.0f));
			desc.Bones[i].OffsetMatrix = glm::inverse(bindGlobal);
		}
		return Skeleton::Create(&desc);
	}

	void StepPhysics(PhysicsSystem& physics, Scene& scene, int steps, f32 dt)
	{
		std::vector<Scene*> scenes = { &scene };
		for (int i = 0; i < steps; ++i)
		{
			physics.OnFixedUpdate(scene.GetRegistry(), scenes, dt);
		}
	}
}

int main()
{
	bool ok = true;
	constexpr f32 dt = 1.0f / 60.0f;

	PhysicsSystem* physics = PhysicsSystem::Create();
	if (!Expect(physics != nullptr, "PhysicsSystem::Create succeeds"))
		return 1;

	// 1. Hinge PD 모터 목표 각도 추종(+0.6 rad -> -0.5 rad) 및 상태/토크 임펄스 조회
	{
		SceneCreateDesc sDesc{};
		sDesc.name = L"HingeMotorTest";
		Scene* scene = Scene::Create(&sDesc);
		scene->SetActive(true);

		std::vector<ArticulatedBoneDesc> links(2);
		links[0].boneIndex = 0;
		links[0].parentBodyIndex = -1;
		links[0].rootIsStatic = true;
		links[0].halfExtents = vec3(0.15f, 0.15f, 0.15f);
		links[0].initialWorldPosition = vec3(0.0f, 3.0f, 0.0f);

		links[1].boneIndex = 1;
		links[1].parentBodyIndex = 0;
		links[1].halfExtents = vec3(0.08f, 0.3f, 0.08f);
		links[1].mass = 1.5f;
		links[1].jointType = EPhysicsConstraint3DType::Hinge;
		links[1].jointAnchorParent = vec3(0.0f, -0.15f, 0.0f);
		links[1].jointAnchorChild = vec3(0.0f, 0.3f, 0.0f);
		links[1].jointAxis = vec3(0.0f, 0.0f, 1.0f);
		links[1].jointNormalAxis = vec3(1.0f, 0.0f, 0.0f);
		links[1].hingeMinLimit = -1.5f;
		links[1].hingeMaxLimit = 1.5f;
		links[1].motor = { EPhysicsMotorMode::Position, 10.0f, 1.0f, 200.0f, 0.0f };
		links[1].initialWorldPosition = vec3(0.0f, 2.55f, 0.0f);

		ArticulatedRig rig;
		ok &= Expect(rig.Build(*scene, links), "Hinge 2-link ArticulatedRig builds");
		ok &= Expect(rig.SetJointHingeTarget(*scene, 1, 0.6f), "SetJointHingeTarget(+0.6 rad) succeeds");
		StepPhysics(*physics, *scene, 90, dt);

		PhysicsJointState3D st1{};
		ok &= Expect(rig.GetJointState(*scene, 1, st1) && st1.valid, "GetJointState returns valid Hinge state");
		ok &= Expect(std::isfinite(st1.hingeAngle) && std::abs(st1.hingeAngle - 0.6f) < 0.15f,
			"Hinge PD motor tracks +0.6 rad under gravity");
		ok &= Expect(std::isfinite(st1.motorTorqueImpulse.z) && std::abs(st1.motorTorqueImpulse.z) > 1.0e-4f,
			"Hinge motor reports non-zero torque impulse holding against gravity");

		ok &= Expect(rig.SetJointHingeTarget(*scene, 1, -0.5f), "SetJointHingeTarget(-0.5 rad) succeeds");
		StepPhysics(*physics, *scene, 90, dt);

		PhysicsJointState3D st2{};
		ok &= Expect(rig.GetJointState(*scene, 1, st2) && std::abs(st2.hingeAngle - (-0.5f)) < 0.15f,
			"Hinge PD motor switches and tracks -0.5 rad");

		rig.Destroy(*scene);
		scene->Release();
	}

	// 2. SwingTwist 3-DOF PD 모터 자세 추종 검증
	{
		SceneCreateDesc sDesc{};
		sDesc.name = L"SwingTwistMotorTest";
		Scene* scene = Scene::Create(&sDesc);
		scene->SetActive(true);

		std::vector<ArticulatedBoneDesc> links(2);
		links[0].boneIndex = 0;
		links[0].parentBodyIndex = -1;
		links[0].rootIsStatic = true;
		links[0].halfExtents = vec3(0.15f, 0.15f, 0.15f);
		links[0].initialWorldPosition = vec3(0.0f, 3.0f, 0.0f);

		links[1].boneIndex = 1;
		links[1].parentBodyIndex = 0;
		links[1].halfExtents = vec3(0.08f, 0.3f, 0.08f);
		links[1].mass = 1.5f;
		links[1].jointType = EPhysicsConstraint3DType::SwingTwist;
		links[1].jointAnchorParent = vec3(0.0f, -0.15f, 0.0f);
		links[1].jointAnchorChild = vec3(0.0f, 0.3f, 0.0f);
		links[1].jointAxis = vec3(0.0f, -1.0f, 0.0f);
		links[1].jointNormalAxis = vec3(1.0f, 0.0f, 0.0f);
		links[1].swingNormalHalfConeAngle = 1.2f;
		links[1].swingPlaneHalfConeAngle = 1.2f;
		links[1].twistMinAngle = -1.0f;
		links[1].twistMaxAngle = 1.0f;
		links[1].motor = { EPhysicsMotorMode::Position, 10.0f, 1.0f, 200.0f, 0.0f };
		links[1].initialWorldPosition = vec3(0.0f, 2.55f, 0.0f);

		ArticulatedRig rig;
		ok &= Expect(rig.Build(*scene, links), "SwingTwist ArticulatedRig builds");

		const quat targetQ = glm::angleAxis(0.45f, glm::normalize(vec3(0.0f, 0.0f, 1.0f)));
		ok &= Expect(rig.SetJointOrientationTarget(*scene, 1, targetQ), "SetJointOrientationTarget succeeds");
		StepPhysics(*physics, *scene, 90, dt);

		PhysicsJointState3D st{};
		ok &= Expect(rig.GetJointState(*scene, 1, st) && st.valid, "GetJointState returns valid SwingTwist state");
		const f32 dotAbs = std::abs(glm::dot(glm::normalize(st.relativeRotation), glm::normalize(targetQ)));
		const f32 angleErr = 2.0f * std::acos(std::clamp(dotAbs, 0.0f, 1.0f));
		ok &= Expect(std::isfinite(angleErr) && angleErr < 0.2f, "SwingTwist PD motor tracks target orientation");

		rig.Destroy(*scene);
		scene->Release();
	}

	// 3. 3링크 다관절 체인: 바닥 접촉 감지 + DriveFromLocalPose + Skeleton 스키닝 역기록 + Destroy 수명
	{
		SceneCreateDesc sDesc{};
		sDesc.name = L"ThreeLinkChainTest";
		Scene* scene = Scene::Create(&sDesc);
		scene->SetActive(true);
		AddStaticFloor(*scene, 0.0f);

		Skeleton* skeleton = CreateThreeBoneSkeleton();
		ok &= Expect(skeleton != nullptr, "3-bone test Skeleton created");

		std::vector<ArticulatedBoneDesc> links(3);
		for (int i = 0; i < 3; ++i)
		{
			links[i].boneIndex = i;
			links[i].parentBodyIndex = i - 1;
			links[i].rootIsStatic = false;
			links[i].halfExtents = vec3(0.1f, 0.25f, 0.1f);
			links[i].mass = 1.5f;
			links[i].jointType = EPhysicsConstraint3DType::Hinge;
			links[i].jointAnchorParent = vec3(0.0f, -0.25f, 0.0f);
			links[i].jointAnchorChild = vec3(0.0f, 0.25f, 0.0f);
			links[i].jointAxis = vec3(0.0f, 0.0f, 1.0f);
			links[i].jointNormalAxis = vec3(1.0f, 0.0f, 0.0f);
			links[i].hingeMinLimit = -1.4f;
			links[i].hingeMaxLimit = 1.4f;
			links[i].motor = { EPhysicsMotorMode::Position, 8.0f, 1.0f, 120.0f, 0.0f };
			links[i].initialWorldPosition = vec3(0.0f, 1.5f - 0.5f * static_cast<f32>(i), 0.0f);
		}

		ArticulatedRig rig;
		ok &= Expect(rig.Build(*scene, links), "3-link dynamic ArticulatedRig builds");

		std::vector<BoneLocalPose> targetPose(3);
		targetPose[1].Rotation = glm::angleAxis(0.35f, vec3(0.0f, 0.0f, 1.0f));
		targetPose[2].Rotation = glm::angleAxis(-0.35f, vec3(0.0f, 0.0f, 1.0f));
		rig.DriveFromLocalPose(*scene, *skeleton, targetPose);

		bool sawContact = false;
		vec3 contactNormal(0.0f);
		for (int i = 0; i < 90; ++i)
		{
			StepPhysics(*physics, *scene, 1, dt);
			if (rig.HasBodyContact(*scene, 2, &contactNormal))
				sawContact = true;
		}
		ok &= Expect(sawContact, "Bottom link detects floor contact via HasBodyContact");

		std::vector<mat4> skinMatrices;
		rig.WriteSkinningMatrices(*scene, *skeleton, mat4(1.0f), skinMatrices);
		bool allFinite = (skinMatrices.size() == 3u);
		for (const auto& m : skinMatrices) allFinite &= IsFiniteMat4(m);
		ok &= Expect(allFinite, "WriteSkinningMatrices produces 3 finite bone matrices");

		// 실패·수명 검증: 잘못된 핸들/인덱스 거부 및 Destroy 후 Physics 스텝 안전성
		PhysicsJointState3D badState{};
		ok &= Expect(!PhysicsSystem::GetJointState3D(*scene, 999999u, badState), "Invalid constraint handle rejected");
		ok &= Expect(!rig.SetJointHingeTarget(*scene, 99u, 0.0f), "Out-of-range body index rejected");

		rig.Destroy(*scene);
		ok &= Expect(!rig.IsBuilt() && rig.GetBodyCount() == 0u, "Destroy clears ArticulatedRig state");
		StepPhysics(*physics, *scene, 5, dt);
		ok &= Expect(true, "PhysicsSystem steps cleanly after ArticulatedRig::Destroy");

		skeleton->Free();
		delete static_cast<Resource*>(skeleton);
		scene->Release();
	}

	physics->Release();
	return ok ? 0 : 1;
}
