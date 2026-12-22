#include "AnimationEvaluator.h"
#include "AnimatorComponent.h"
#include "AvatarControllerComponent.h"
#include "AvatarSystem.h"
#include "HumanoidBoneMap.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "SpringBone.h"
#include "SpringBoneAutoBuilder.h"
#include "Unicode.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	using namespace Engine;
	using namespace Engine::Avatar;

	bool Expect(bool cond, std::string_view desc)
	{
		if (!cond)
		{
			std::cerr << "[SpringBoneAutoCheck] FAIL: " << desc << '\n';
			return false;
		}
		std::cout << "[SpringBoneAutoCheck] PASS: " << desc << '\n';
		return true;
	}

	Skeleton* CreateVRoidTestSkeleton()
	{
		SkeletonCreateDesc desc{};
		desc.Key = L"SpringBoneAutoCheck_Skeleton";
		struct BoneSpec { std::wstring name; int32 parent; vec3 offset; };
		const std::vector<BoneSpec> specs = {
			{ L"J_Bip_C_Hips", -1, vec3(0.0f, 0.90f, 0.0f) },
			{ L"J_Bip_C_Spine", 0, vec3(0.0f, 0.12f, 0.0f) },
			{ L"J_Bip_C_Chest", 1, vec3(0.0f, 0.14f, 0.0f) },
			{ L"J_Bip_C_UpperChest", 2, vec3(0.0f, 0.14f, 0.0f) },
			{ L"J_Bip_C_Neck", 3, vec3(0.0f, 0.12f, 0.0f) },
			{ L"J_Bip_C_Head", 4, vec3(0.0f, 0.10f, 0.0f) },
			{ L"J_Bip_L_UpperArm", 3, vec3(-0.14f, 0.08f, 0.0f) },
			{ L"J_Bip_L_LowerArm", 6, vec3(-0.24f, 0.0f, 0.0f) },
			{ L"J_Sec_Hair1_01", 5, vec3(0.0f, 0.05f, -0.11f) },
			{ L"J_Sec_Hair1_02", 8, vec3(0.0f, -0.10f, -0.02f) },
			{ L"J_Sec_Hair1_03", 9, vec3(0.0f, -0.10f, -0.01f) },
			{ L"J_Sec_Skirt_F_01", 0, vec3(0.0f, -0.05f, 0.10f) },
			{ L"J_Sec_Skirt_F_02", 11, vec3(0.0f, -0.18f, 0.03f) },
			{ L"J_Sec_Bust1_L", 3, vec3(-0.05f, 0.04f, 0.06f) },
		};
		desc.Bones.resize(specs.size());
		for (std::size_t i = 0; i < specs.size(); ++i)
		{
			desc.Bones[i].Name = specs[i].name;
			desc.Bones[i].ParentIndex = specs[i].parent;
			desc.Bones[i].LocalTransform = glm::translate(mat4(1.0f), specs[i].offset);
			desc.Bones[i].OffsetMatrix = mat4(1.0f);
		}
		return Skeleton::Create(&desc);
	}

	bool WriteMinimalGlbWithJson(const std::filesystem::path& path, const std::string& json)
	{
		std::string padded = json;
		while ((padded.size() % 4u) != 0u) padded.push_back(' ');

		const uint32 jsonLen = static_cast<uint32>(padded.size());
		const uint32 totalLen = 12u + 8u + jsonLen;
		const uint32 header[3] = { 0x46546C67u, 2u, totalLen };
		const uint32 chunkHeader[2] = { jsonLen, 0x4E4F534Au };

		std::ofstream out(path, std::ios::binary);
		if (!out.is_open()) return false;
		out.write(reinterpret_cast<const char*>(header), sizeof(header));
		out.write(reinterpret_cast<const char*>(chunkHeader), sizeof(chunkHeader));
		out.write(padded.data(), static_cast<std::streamsize>(padded.size()));
		return out.good();
	}
}

int main()
{
	bool ok = true;

	Skeleton* skeleton = CreateVRoidTestSkeleton();
	if (!Expect(skeleton != nullptr, "VRoid test skeleton created"))
		return 1;

	// 1. 스켈레톤 자동 검출: VRoid J_Sec_* 체인 + 신체 충돌체 생성 + 코어 본 제외 + 가슴 보조본 자기충돌 마스킹 검증
	HumanoidBoneMap hMap;
	const uint32 mappedHumanoid = hMap.AutoMapFromSkeleton(*skeleton);
	ok &= Expect(mappedHumanoid >= 7u && hMap.HasRequiredCoreBones(), "HumanoidBoneMap maps VRoid J_Bip_* core bones");

	std::vector<SpringBoneJointDesc> autoJoints;
	std::vector<SpringBoneCollider> autoColliders;
	SpringBoneAutoBuilder::BuildFromSkeleton(*skeleton, hMap, autoJoints, autoColliders);
	ok &= Expect(autoJoints.size() == 6u, "Auto-builder detects all 6 J_Sec_Hair + J_Sec_Skirt + J_Sec_Bust bones");
	ok &= Expect(autoColliders.size() >= 5u, "Auto-builder creates proportional Head/Neck/UpperChest/Hips/Arm colliders");

	bool excludedCoreBones = true;
	for (const auto& j : autoJoints)
		if (j.boneIndex <= 7) excludedCoreBones = false;
	ok &= Expect(excludedCoreBones, "Auto-builder excludes all humanoid core bones from spring list");

	// 충돌체 인덱스 2는 UpperChest 구 충돌체이므로 J_Sec_Bust1_L(autoJoints[5])에서는 마스킹 해제되어야 함
	ok &= Expect(autoColliders.size() >= 3u && autoColliders[2].attachBoneIndex == 3, "Collider[2] is attached to UpperChest");
	ok &= Expect((autoJoints[0].colliderMask & (1ull << 2u)) != 0ull && (autoJoints[5].colliderMask & (1ull << 2u)) == 0ull,
		"BustAccessory excludes UpperChest collider bit while Hair retains it");

	// 2. 서브스텝 드리프트 방지 + 비단위 스케일(2.0x) + 순간이동 가드 + 런타임 배율 검증
	{
		std::vector<BoneLocalPose> restPose(skeleton->GetBones().size());
		for (std::size_t i = 0; i < restPose.size(); ++i)
		{
			restPose[i].Position = vec3(skeleton->GetBones()[i].LocalTransform[3]);
			restPose[i].Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			restPose[i].Scale = vec3(1.0f);
		}

		const mat4 scaledWorld = glm::scale(mat4(1.0f), vec3(2.0f));
		SpringBoneSolver solver;
		solver.Initialize(*skeleton, autoJoints, autoColliders, scaledWorld, restPose);

		std::vector<BoneLocalPose> pose = restPose;
		for (int f = 0; f < 40; ++f)
		{
			pose = restPose;
			const f32 yaw = (f < 15) ? (0.7f * std::sin(static_cast<f32>(f) * 0.4f)) : 0.0f;
			pose[5].Rotation = glm::angleAxis(yaw, vec3(0.0f, 1.0f, 0.0f));
			solver.Step(1.0f / 30.0f, *skeleton, scaledWorld, pose); // subSteps=4
		}
		const vec3 tailAfterSwing = solver.GetJointTailWorldPosition(0);
		ok &= Expect(std::isfinite(tailAfterSwing.x) && std::isfinite(tailAfterSwing.y) && std::isfinite(tailAfterSwing.z),
			"SpringBone stays finite under 2.0x scale and multi-substep head swing");

		const mat4 teleportWorld = glm::translate(mat4(1.0f), vec3(50.0f, 0.0f, 0.0f)) * scaledWorld;
		pose = restPose;
		solver.Step(1.0f / 60.0f, *skeleton, teleportWorld, pose);
		const vec3 tailAfterTeleport = solver.GetJointTailWorldPosition(0);
		ok &= Expect(std::abs(tailAfterTeleport.x - 50.0f) < 2.0f,
			"SpringBone teleport guard snaps hair cleanly without explosion");

		solver.SetParameterScales(0.5f, 0.35f, 0.0f);
		for (int f = 0; f < 30; ++f)
		{
			pose = restPose;
			solver.Step(1.0f / 60.0f, *skeleton, mat4(1.0f), pose);
		}
		const f32 yZeroGrav = solver.GetJointTailWorldPosition(3).y; // Skirt_F_01

		solver.SetParameterScales(0.5f, 0.35f, 2.5f);
		for (int f = 0; f < 30; ++f)
		{
			pose = restPose;
			solver.Step(1.0f / 60.0f, *skeleton, mat4(1.0f), pose);
		}
		const f32 yHighGrav = solver.GetJointTailWorldPosition(3).y;
		ok &= Expect(yHighGrav < yZeroGrav - 1.0e-3f, "SetParameterScales updates gravity deflection in real time without reinit");
	}

	// 3. VRM 0.x (secondaryAnimation) 및 VRM 1.0 (VRMC_springBone + 한글 경로 + colliderGroups 마스크) 파싱 검증
	const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / L"한글_스프링본_테스트";
	std::error_code fsEc;
	std::filesystem::create_directories(tmpDir, fsEc);
	{
		const std::filesystem::path vrm0Path = tmpDir / L"테스트_vrm0.vrm";
		const std::string vrm0Json = R"({
			"asset": {"version": "2.0"},
			"nodes": [
				{"name": "J_Bip_C_Head"},
				{"name": "J_Sec_Hair1_01"},
				{"name": "J_Sec_Skirt_F_01"}
			],
			"extensions": {
				"VRM": {
					"secondaryAnimation": {
						"boneGroups": [
							{
								"comment": "Hair",
								"stiffiness": 1.75,
								"gravityPower": 0.3,
								"gravityDir": {"x": 0, "y": -1, "z": 0},
								"dragForce": 0.45,
								"hitRadius": 0.025,
								"bones": [1],
								"colliderGroups": [0]
							}
						],
						"colliderGroups": [
							{
								"node": 0,
								"colliders": [
									{"offset": {"x": 0.0, "y": 0.05, "z": -0.02}, "radius": 0.11}
								]
							}
						]
					}
				}
			}
		})";
		ok &= Expect(WriteMinimalGlbWithJson(vrm0Path, vrm0Json), "Wrote synthetic VRM 0.x GLB test file in Korean Unicode folder");

		std::vector<SpringBoneJointDesc> v0Joints;
		std::vector<SpringBoneCollider> v0Cols;
		std::string err;
		const std::string vrm0Utf8 = Unicode::WideToUtf8(vrm0Path.wstring());
		const bool loaded0 = SpringBoneAutoBuilder::LoadFromVrmFile(vrm0Utf8, *skeleton, v0Joints, v0Cols, err);
		ok &= Expect(loaded0 && v0Joints.size() == 3u && v0Cols.size() == 1u,
			"VRM 0.x parser opens UTF-8 Korean path and expands Hair1_01 subtree (3 joints) + 1 Head sphere collider");
		ok &= Expect(!v0Joints.empty() && std::abs(v0Joints[0].stiffness - 1.75f) < 1.0e-4f && v0Joints[0].colliderMask == 1ull,
			"VRM 0.x parser reads official 'stiffiness' field and per-group colliderMask");
		std::filesystem::remove(vrm0Path, fsEc);
	}

	const std::filesystem::path companionVrmPath = tmpDir / L"테스트캐릭터.vrm";
	const std::filesystem::path companionSkelPath = tmpDir / L"테스트캐릭터_Skeleton.bamskel";
	{
		const std::string vrm1Json = R"({
			"asset": {"version": "2.0"},
			"nodes": [
				{"name": "J_Bip_C_Head"},
				{"name": "J_Bip_C_Hips"},
				{"name": "J_Sec_Hair1_01"},
				{"name": "J_Sec_Hair1_02"},
				{"name": "J_Sec_Bust1_L"}
			],
			"extensions": {
				"VRMC_springBone": {
					"colliders": [
						{"node": 0, "shape": {"capsule": {"offset": [0, 0, 0], "tail": [0, 0.15, 0], "radius": 0.09}}},
						{"node": 1, "shape": {"sphere": {"offset": [0, 0, 0], "radius": 0.10}}}
					],
					"colliderGroups": [
						{"name": "HeadGroup", "colliders": [0]},
						{"name": "HipsGroup", "colliders": [1]}
					],
					"springs": [
						{
							"name": "FrontHair",
							"colliderGroups": [0],
							"joints": [
								{"node": 2, "hitRadius": 0.02, "stiffness": 1.3, "gravityPower": 0.2, "gravityDir": [0, -1, 0], "dragForce": 0.4},
								{"node": 3, "hitRadius": 0.02, "stiffness": 1.1, "gravityPower": 0.2, "gravityDir": [0, -1, 0], "dragForce": 0.4}
							]
						},
						{
							"name": "Bust",
							"colliderGroups": [],
							"joints": [
								{"node": 4, "hitRadius": 0.02, "stiffness": 2.2, "gravityPower": 0.1, "gravityDir": [0, -1, 0], "dragForce": 0.5}
							]
						}
					]
				}
			}
		})";
		ok &= Expect(WriteMinimalGlbWithJson(companionVrmPath, vrm1Json), "Wrote synthetic VRM 1.0 companion GLB test file");

		std::vector<SpringBoneJointDesc> v1Joints;
		std::vector<SpringBoneCollider> v1Cols;
		std::string err;
		const std::string vrm1Utf8 = Unicode::WideToUtf8(companionVrmPath.wstring());
		const bool loaded1 = SpringBoneAutoBuilder::LoadFromVrmFile(vrm1Utf8, *skeleton, v1Joints, v1Cols, err);
		ok &= Expect(loaded1 && v1Joints.size() == 3u && v1Cols.size() == 2u && v1Cols[0].shape == ESpringBoneColliderShape::Capsule,
			"VRM 1.0 parser reads VRMC_springBone joints and Capsule/Sphere colliders");
		ok &= Expect(v1Joints.size() == 3u && v1Joints[0].colliderMask == 1ull && v1Joints[2].colliderMask == 0ull,
			"VRM 1.0 parser maps colliderGroups selectively (HeadGroup=0x1, empty []=0x0)");

		// 단독 텍스트 JSON 메타데이터(.bamvrmspring.json) 파싱 검증
		const std::filesystem::path standaloneSpringJsonPath = tmpDir / L"테스트캐릭터.bamvrmspring.json";
		{
			std::ofstream jsonOut(standaloneSpringJsonPath, std::ios::binary);
			jsonOut << vrm1Json;
		}
		std::vector<SpringBoneJointDesc> jsonJoints;
		std::vector<SpringBoneCollider> jsonCols;
		const bool loadedJson = SpringBoneAutoBuilder::LoadFromVrmFile(
			Unicode::WideToUtf8(standaloneSpringJsonPath.wstring()), *skeleton, jsonJoints, jsonCols, err);
		ok &= Expect(loadedJson && jsonJoints.size() == 3u && jsonCols.size() == 2u,
			"Standalone .bamvrmspring.json plain JSON metadata loads cleanly");
	}

	// 4. AvatarSystem ECS 통합: VMC 비활성 상태 자동 활성화 + 동반 .vrm 자동 탐색 + 비활성화 회수 검증
	{
		const bool createdRM = (ResourceManager::Create() != nullptr);
		auto& rm = ResourceManager::Get();
		auto skelHandle = rm.AddResource<Skeleton>(L"SpringBoneAutoCheck_Skeleton", skeleton);

		SceneCreateDesc sceneDesc{};
		sceneDesc.name = L"SpringBoneAutoCheckScene";
		Scene* scene = Scene::Create(&sceneDesc);
		scene->SetActive(true);

		auto& reg = scene->GetRegistry();
		const entt::entity e = scene->CreateEntity().GetEntityHandle();
		reg.emplace<WorldTransformComponent>(e).worldMatrix = mat4(1.0f);
		auto& anim = reg.emplace<AnimatorComponent>(e);
		anim.isPlaying = false;
		auto& sr = reg.emplace<SkinnedMeshRendererComponent>(e);
		sr.skeletonHandle = skelHandle;
		auto& ctrl = reg.emplace<AvatarControllerComponent>(e);
		ctrl.enableVmcReceiver = false;
		ctrl.enableSpringBone = true;
		ctrl.springGravityScale = 1.5f;

		AvatarSystem* sys = AvatarSystem::Create();
		std::vector<Scene*> scenes = { scene };
		sys->OnLateUpdate(reg, scenes, 1.0f / 60.0f);
		sys->OnLateUpdate(reg, scenes, 1.0f / 60.0f);

		ok &= Expect(ctrl.runtimeSpringBoneJoints == 6u && ctrl.runtimeSpringBoneColliders >= 5u && !ctrl.runtimeSpringBoneFromVrm,
			"AvatarSystem auto-initializes 6 SpringBone joints from skeleton and reports telemetry");
		ok &= Expect(anim.finalBoneMatrices.size() == skeleton->GetBones().size(),
			"AvatarSystem writes updated skinning matrices when SpringBone is active even without VMC");

		// Skeleton 경로에 동반 .vrm이 존재하면 vrmSpringBonePath가 비어 있어도 자동으로 VRM 메타데이터를 읽는지 검증
		skeleton->SetPath(companionSkelPath.wstring());
		ctrl.enableSpringBone = false;
		sys->OnLateUpdate(reg, scenes, 1.0f / 60.0f);
		ok &= Expect(ctrl.runtimeSpringBoneJoints == 0u, "Disabling enableSpringBone cleanly clears SpringBoneSolver joints");

		ctrl.enableSpringBone = true;
		sys->OnLateUpdate(reg, scenes, 1.0f / 60.0f);
		ok &= Expect(ctrl.runtimeSpringBoneFromVrm && ctrl.runtimeSpringBoneJoints == 3u && ctrl.runtimeSpringBoneColliders == 2u,
			"AvatarSystem auto-discovers companion .vrm next to <Stem>_Skeleton.bamskel without manual path");

		sys->Release();
		scene->Release();
		if (createdRM) ResourceManager::Destroy();
	}

	std::filesystem::remove_all(tmpDir, fsEc);
	return ok ? 0 : 1;
}
