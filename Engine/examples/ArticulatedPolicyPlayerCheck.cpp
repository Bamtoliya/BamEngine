#include "AnimatorComponent.h"
#include "ArticulatedPolicyPlayerComponent.h"
#include "ArticulatedPolicyRunner.h"
#include "AvatarSystem.h"
#include "ResourceManager.h"
#include "RigParameterOptimizer.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	using namespace Engine;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[ArticulatedPolicyPlayerCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[ArticulatedPolicyPlayerCheck] PASS: " << description << '\n';
		return true;
	}

	bool IsFiniteMat4(const mat4& m)
	{
		for (int c = 0; c < 4; ++c)
			for (int r = 0; r < 4; ++r)
				if (!std::isfinite(m[c][r])) return false;
		return true;
	}

	bool WriteTrackingPolicyJson(const std::filesystem::path& path)
	{
		std::ostringstream ss;
		ss << "{\"format\":\"bam_rl_mlp_v1\",\"obs_dim\":21,\"hidden_dim\":2,\"act_dim\":2,\"activation\":\"tanh\",\"weights\":{\"w1\":[";
		for (int i = 0; i < 21; ++i)
		{
			if (i > 0) ss << ",";
			ss << "[" << (i == 12 ? 1.1f : 0.0f) << "," << (i == 16 ? 1.1f : 0.0f) << "]";
		}
		ss << "],\"b1\":[0.0,0.0],\"w2\":[[1.0,0.0],[0.0,1.0]],\"b2\":[0.0,0.0]}}";
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) return false;
		const std::string text = ss.str();
		out.write(text.data(), static_cast<std::streamsize>(text.size()));
		return out.good();
	}
}

int main()
{
	bool ok = true;
	const auto tmpDir = std::filesystem::temp_directory_path();
	const auto policyPath = tmpDir / "bamengine_policy_player_check.json";
	const auto overridePath = tmpDir / "bamengine_policy_player_check.bamrigopt.json";

	ok &= Expect(WriteTrackingPolicyJson(policyPath), "Temporary tracking policy JSON written");

	{
		RigOptimizationOverride ov{};
		ov.targetEnvName = "ArticulatedTrack-v0";
		ov.improved = true;
		ov.jointOverrides = {
			{ 1, 11.0f, 0.8f, 200.0f, -1.4f, 1.4f },
			{ 2, 11.0f, 0.8f, 200.0f, -1.4f, 1.4f }
		};
		std::string err;
		ok &= Expect(ov.SaveToFile(overridePath.string(), err), "Temporary .bamrigopt.json override written");
	}

	const bool createdRM = (ResourceManager::Create() != nullptr);
	auto& rm = ResourceManager::Get();

	SkeletonCreateDesc skelDesc{};
	skelDesc.Key = L"ArticulatedPolicyPlayerCheck_Skeleton";
	skelDesc.Bones.resize(3);
	for (int32 i = 0; i < 3; ++i)
	{
		skelDesc.Bones[i].Name = L"Link_" + std::to_wstring(i);
		skelDesc.Bones[i].ParentIndex = i - 1;
		skelDesc.Bones[i].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, i == 0 ? 0.0f : -0.5f, 0.0f));
		const mat4 bindGlobal = glm::translate(mat4(1.0f), vec3(0.0f, -0.5f * static_cast<f32>(i), 0.0f));
		skelDesc.Bones[i].OffsetMatrix = glm::inverse(bindGlobal);
	}
	auto skelHandle = rm.AddResource<Skeleton>(skelDesc.Key, Skeleton::Create(&skelDesc));

	SceneCreateDesc sceneDesc{};
	sceneDesc.name = L"ArticulatedPolicyPlayerScene";
	Scene* scene = Scene::Create(&sceneDesc);
	scene->SetActive(true);
	auto& reg = scene->GetRegistry();

	const entt::entity e = scene->CreateEntity().GetEntityHandle();
	reg.emplace<WorldTransformComponent>(e);
	auto& animator = reg.emplace<AnimatorComponent>(e);
	auto& skinned = reg.emplace<SkinnedMeshRendererComponent>(e);
	skinned.skeletonHandle = skelHandle;

	auto& player = reg.emplace<ArticulatedPolicyPlayerComponent>(e);
	player.policyPath = policyPath.string();
	player.rigOverridePath = overridePath.string();
	player.linkCount = 3;
	player.autoPlay = true;

	AvatarSystem* system = AvatarSystem::Create();
	std::vector<Scene*> scenes = { scene };

	// 1. 실시간 정책 추론 + A5 오버라이드 적용 + AnimatorComponent 스키닝 행렬 역기록 검증
	for (int i = 0; i < 30; ++i)
		system->OnLateUpdate(reg, scenes, 1.0f / 30.0f);

	ok &= Expect(player.runtimePolicyLoaded && player.runtimeOverrideApplied && player.runtimeBackendName == "NativeMLP",
		"AvatarSystem loads RL policy and .bamrigopt.json override cleanly");
	ok &= Expect(std::isfinite(player.runtimeLastPoseError) && player.runtimeLastPoseError < 0.6f && player.runtimePhase > 0.0f,
		"Real-time RL policy steps advance phase with bounded pose error");

	bool allFinite = (animator.finalBoneMatrices.size() == 3u);
	for (const auto& m : animator.finalBoneMatrices) allFinite &= IsFiniteMat4(m);
	ok &= Expect(allFinite, "ArticulatedPolicyPlayer writes 3 finite bone matrices to AnimatorComponent");

	// 2. 비활성화 시 러너 자동 해제 검증
	player.Enabled = false;
	system->OnLateUpdate(reg, scenes, 1.0f / 30.0f);
	ok &= Expect(!player.runtimePolicyLoaded && !player.runtimeOverrideApplied,
		"Disabling ArticulatedPolicyPlayerComponent cleanly releases runner");

	// 3. 미존재 정책 경로 안전 실패 검증
	player.Enabled = true;
	player.policyPath = "NonExistent/Path/missing.json";
	system->OnLateUpdate(reg, scenes, 1.0f / 30.0f);
	ok &= Expect(!player.runtimePolicyLoaded, "Missing policy path fails gracefully without crashing");

	system->Release();
	scene->Release();
	if (createdRM) ResourceManager::Destroy();

	std::error_code rmEc;
	std::filesystem::remove(policyPath, rmEc);
	std::filesystem::remove(overridePath, rmEc);

	return ok ? 0 : 1;
}
