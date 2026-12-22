#include "AvatarPresetOverride.h"
#include "Skeleton.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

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
			std::cerr << "[AvatarPresetOverrideCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[AvatarPresetOverrideCheck] PASS: " << description << '\n';
		return true;
	}
}

int main()
{
	bool allOk = true;
	AvatarPresetOverrideLayer layer;
	layer.RegisterDefaultVrmExpressions();

	// 1. 표정 프리셋 페이드인 및 Override 합성 검증.
	{
		allOk &= Expect(!layer.ActivateExpression("NonExistent"), "Unknown expression preset rejected");
		allOk &= Expect(layer.ActivateExpression("Joy"), "Joy expression preset activated");
		layer.Update(0.06f); // fadeIn=0.12s -> ~0.5
		allOk &= Expect(std::abs(layer.GetExpressionWeight() - 0.5f) < 0.05f, "Expression fades in smoothly to ~0.5");

		std::unordered_map<std::string, f32> blends = { { "mouthSmileLeft", 0.2f } };
		layer.ApplyToBlendshapes(blends);
		allOk &= Expect(blends["mouthSmileLeft"] > 0.55f && blends["mouthSmileLeft"] < 0.65f,
			"Joy preset overrides mouthSmileLeft halfway during fade-in");

		layer.Update(0.20f); // 도달 1.0
		allOk &= Expect(std::abs(layer.GetExpressionWeight() - 1.0f) < 1e-4f, "Expression reaches full weight 1.0");
	}

	// 2. 페이드아웃 완료 시 자동 해제 검증.
	{
		layer.ClearExpression();
		layer.Update(0.25f);
		allOk &= Expect(layer.GetExpressionWeight() == 0.0f && layer.GetActiveExpressionName().empty(),
			"Expression clears cleanly after fade-out completes");
	}

	// 3. 포즈 프리셋 slerp 오버라이드 검증.
	{
		SkeletonCreateDesc desc{};
		Bone b{};
		b.Name = L"RightUpperArm";
		b.ParentIndex = -1;
		b.LocalTransform = mat4(1.0f);
		desc.Bones.push_back(b);
		Skeleton* skel = Skeleton::Create(&desc);

		AvatarPosePreset wave{};
		wave.name = "Wave";
		wave.fadeInSeconds = 0.1f;
		wave.boneRotations["RightUpperArm"] = glm::normalize(glm::angleAxis(glm::radians(90.0f), vec3(0.0f, 0.0f, 1.0f)));
		layer.RegisterPosePreset(wave);

		std::vector<BoneLocalPose> pose(1u);
		pose[0].Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);

		allOk &= Expect(layer.ActivatePose("Wave"), "Wave pose preset activated");
		layer.Update(0.15f);
		layer.ApplyToLocalPose(*skel, pose);
		const f32 dotAbs = std::abs(glm::dot(glm::normalize(pose[0].Rotation), wave.boneRotations["RightUpperArm"]));
		allOk &= Expect(dotAbs > 0.999f, "Wave pose preset aligns RightUpperArm rotation at weight 1.0");
		skel->Free();
	}

	return allOk ? 0 : 1;
}
