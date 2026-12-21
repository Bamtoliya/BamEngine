#include "AnimationEvaluator.h"
#include "HumanoidBoneMap.h"
#include "LipSyncAnalyzer.h"
#include "Skeleton.h"
#include "SpringBone.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace
{
	using namespace Engine;
	using namespace Engine::Avatar;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[AvatarSystemsCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[AvatarSystemsCheck] PASS: " << description << '\n';
		return true;
	}

	Skeleton* CreateMixamoTestSkeleton()
	{
		SkeletonCreateDesc desc{};
		const std::vector<std::pair<std::wstring, int32>> specs = {
			{ L"mixamorig:Hips", -1 },
			{ L"mixamorig:Spine", 0 },
			{ L"mixamorig:Head", 1 },
			{ L"Hair_Root", 2 },
			{ L"Hair_Mid", 3 },
			{ L"mixamorig:LeftArm", 1 }
		};
		desc.Bones.resize(specs.size());
		for (std::size_t i = 0; i < specs.size(); ++i)
		{
			desc.Bones[i].Name = specs[i].first;
			desc.Bones[i].ParentIndex = specs[i].second;
			vec3 offset(0.0f, 0.25f, 0.0f);
			if (i == 0) offset = vec3(0.0f, 1.0f, 0.0f);
			else if (i == 3) offset = vec3(0.0f, 0.0f, -0.15f);
			else if (i == 4) offset = vec3(0.0f, -0.2f, 0.0f);
			else if (i == 5) offset = vec3(-0.2f, 0.0f, 0.0f);
			desc.Bones[i].LocalTransform = glm::translate(mat4(1.0f), offset);
		}
		return Skeleton::Create(&desc);
	}
}

int main()
{
	bool ok = true;

	Skeleton* skeleton = CreateMixamoTestSkeleton();
	if (!Expect(skeleton != nullptr, "Mixamo test Skeleton created"))
		return 1;

	// 1. HumanoidBoneMap 자동 매핑 및 추적 별칭 생성 검증
	{
		HumanoidBoneMap map;
		const uint32 mapped = map.AutoMapFromSkeleton(*skeleton);
		ok &= Expect(mapped >= 4u && map.HasRequiredCoreBones(),
			"HumanoidBoneMap auto-maps Mixamo Hips/Spine/Head/LeftUpperArm");
		ok &= Expect(map.GetBoneIndex(EHumanoidBone::Head) == 2u &&
			map.GetBoneIndex(EHumanoidBone::LeftUpperArm) == 5u,
			"HumanoidBoneMap resolves exact bone indices");

		const auto aliases = map.BuildTrackingBoneAliases(*skeleton);
		ok &= Expect(aliases.contains("Head") && aliases.at("Head") == "mixamorig:Head",
			"BuildTrackingBoneAliases emits VMC-to-Skeleton alias map");
	}

	// 2. AF-20 Spring Bone: 중력 처짐 + 구 충돌체 관통 방지 + 순간이동 Reset 안정성
	{
		std::vector<BoneLocalPose> pose(skeleton->GetBones().size());
		for (std::size_t i = 0; i < pose.size(); ++i)
		{
			pose[i].Position = vec3(skeleton->GetBones()[i].LocalTransform[3]);
			pose[i].Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			pose[i].Scale = vec3(1.0f);
		}

		// 머리 중심에 반지름 0.25m 구 충돌체 배치 -> Hair_Root(z=-0.15) 꼬리가 구 밖으로 밀려나야 함
		SpringBoneCollider headSphere{};
		headSphere.shape = ESpringBoneColliderShape::Sphere;
		headSphere.attachBoneIndex = 2; // Head
		headSphere.localOffset = vec3(0.0f, -0.15f, 0.0f);
		headSphere.radius = 0.25f;

		SpringBoneJointDesc hairJoint{};
		hairJoint.boneIndex = 3; // Hair_Root
		hairJoint.childBoneIndex = 4; // Hair_Mid (length 0.2)
		hairJoint.stiffness = 0.8f;
		hairJoint.dragForce = 0.35f;
		hairJoint.gravityPower = 1.0f;
		hairJoint.hitRadius = 0.04f;

		SpringBoneSolver solver;
		solver.Initialize(*skeleton, { hairJoint }, { headSphere }, mat4(1.0f), pose);

		for (int i = 0; i < 60; ++i)
		{
			// 매 프레임 기준 포즈에서 시작해 솔버가 보조 회전을 덮어쓴다.
			pose[3].Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			solver.Step(1.0f / 60.0f, *skeleton, mat4(1.0f), pose);
		}

		const vec3 tailPos = solver.GetJointTailWorldPosition(0);
		// Head world position = (0, 1.5, 0), sphere center = (0, 1.35, 0), minDist = 0.25 + 0.04 = 0.29
		const vec3 sphereCenter(0.0f, 1.35f, 0.0f);
		const f32 distFromSphere = glm::length(tailPos - sphereCenter);
		ok &= Expect(std::isfinite(tailPos.x) && std::isfinite(tailPos.y) && std::isfinite(tailPos.z),
			"SpringBone tail position remains finite after 60 steps");
		ok &= Expect(distFromSphere >= 0.28f,
			"SpringBone respects head sphere collider (no penetration)");

		// 순간이동 Reset 안정성
		const mat4 teleportWorld = glm::translate(mat4(1.0f), vec3(100.0f, 0.0f, 0.0f));
		solver.Reset(*skeleton, teleportWorld, pose);
		solver.Step(1.0f / 60.0f, *skeleton, teleportWorld, pose);
		const vec3 tailAfterTeleport = solver.GetJointTailWorldPosition(0);
		ok &= Expect(std::abs(tailAfterTeleport.x - 100.0f) < 1.0f,
			"SpringBone Reset prevents velocity explosion on sudden root teleport");
	}

	// 3. AF-59 Lip Sync: 무음 게이트, PCM 발화(jawOpen/5모음), 감쇠 및 3종 표정 합성 규칙
	{
		LipSyncAnalyzer analyzer;
		constexpr uint32 kSampleRate = 16000u;
		constexpr std::size_t kSamples = 320u; // 20ms @ 16kHz

		// 3-1. 무음 입력 -> 0 유지
		std::vector<f32> silence(kSamples, 0.0f);
		const LipSyncResult rSilent = analyzer.ProcessPcmSamples(silence, kSampleRate, 1u, 0.02f);
		ok &= Expect(rSilent.jawOpen < 1.0e-4f && rSilent.aa < 1.0e-4f,
			"LipSyncAnalyzer outputs 0 on silence (noise gate)");

		// 3-2. 600Hz 사인파 발화(모음 'aa' 대역, 중간 음량 RMS ~0.127 -> jawOpen ~0.48)
		std::vector<f32> tone(kSamples, 0.0f);
		for (std::size_t i = 0; i < kSamples; ++i)
			tone[i] = 0.18f * std::sin(2.0f * 3.14159265f * 600.0f * static_cast<f32>(i) / static_cast<f32>(kSampleRate));

		LipSyncResult rTalk{};
		for (int f = 0; f < 10; ++f)
			rTalk = analyzer.ProcessPcmSamples(tone, kSampleRate, 1u, 0.02f);
		ok &= Expect(rTalk.jawOpen > 0.35f && rTalk.jawOpen < 0.75f && rTalk.aa > 0.30f,
			"LipSyncAnalyzer detects speech envelope (jawOpen) and vowel band (aa)");

		// 3-3. 표정 합성 규칙 (Max / Override / Additive)
		std::unordered_map<std::string, f32> blendsMax = { { "jawOpen", 0.95f } };
		analyzer.ApplyToBlendshapes(blendsMax, ELipSyncBlendMode::Max);
		ok &= Expect(std::abs(blendsMax["jawOpen"] - 0.95f) < 1.0e-4f,
			"LipSync Max blend preserves larger face-tracking jawOpen");

		std::unordered_map<std::string, f32> blendsOverride = { { "jawOpen", 0.95f } };
		analyzer.ApplyToBlendshapes(blendsOverride, ELipSyncBlendMode::Override);
		ok &= Expect(std::abs(blendsOverride["jawOpen"] - rTalk.jawOpen) < 1.0e-4f,
			"LipSync Override replaces face-tracking jawOpen");

		std::unordered_map<std::string, f32> blendsAdd = { { "jawOpen", 0.30f } };
		analyzer.ApplyToBlendshapes(blendsAdd, ELipSyncBlendMode::Additive);
		ok &= Expect(std::abs(blendsAdd["jawOpen"] - std::min(1.0f, 0.30f + rTalk.jawOpen)) < 1.0e-4f,
			"LipSync Additive sums and clamps jawOpen cleanly");

		// 3-4. 무음 복귀 감쇠
		LipSyncResult rDecay{};
		for (int f = 0; f < 30; ++f)
			rDecay = analyzer.ProcessPcmSamples(silence, kSampleRate, 1u, 0.02f);
		ok &= Expect(rDecay.jawOpen < 0.05f, "LipSyncAnalyzer smoothly decays jawOpen back to 0 on silence");
	}

	skeleton->Free();
	delete static_cast<Resource*>(skeleton);
	return ok ? 0 : 1;
}
