#include "AnimatorComponent.h"
#include "AvatarControllerComponent.h"
#include "AvatarSystem.h"
#include "BlendshapePresetMap.h"
#include "Mesh.h"
#include "MorphTarget.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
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
			std::cerr << "[BlendshapePresetCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[BlendshapePresetCheck] PASS: " << description << '\n';
		return true;
	}

	vec3 ReadPos(const Mesh& m, uint32 idx)
	{
		VertexPosition vp{};
		std::memcpy(&vp, m.GetRawStreamData(EMeshStream::Position).data() + static_cast<std::size_t>(idx) * sizeof(VertexPosition), sizeof(VertexPosition));
		return vp.position;
	}
}

int main()
{
	bool ok = true;

	// 1. VRoid Fcl_* 표준 표정 목록 자동 매핑 검증
	{
		const std::vector<std::string> vroidTargets = {
			"Fcl_EYE_Close_L", "Fcl_EYE_Close_R", "Fcl_EYE_Close",
			"Fcl_MTH_A", "Fcl_MTH_I", "Fcl_MTH_U", "Fcl_MTH_E", "Fcl_MTH_O",
			"Fcl_MTH_Fun", "Fcl_BRW_Angry", "Fcl_BRW_Surprised", "Fcl_BRW_Sorrow"
		};
		const auto map = BlendshapePresetMap::BuildAutoAliases(vroidTargets);

		ok &= Expect(map.contains("eyeBlinkLeft") && map.at("eyeBlinkLeft") == "Fcl_EYE_Close_L",
			"ARKit eyeBlinkLeft auto-maps to VRoid Fcl_EYE_Close_L");
		ok &= Expect(map.contains("eyeBlinkRight") && map.at("eyeBlinkRight") == "Fcl_EYE_Close_R",
			"ARKit eyeBlinkRight auto-maps to VRoid Fcl_EYE_Close_R");
		ok &= Expect(map.contains("jawOpen") && map.at("jawOpen") == "Fcl_MTH_A",
			"ARKit jawOpen auto-maps to VRoid Fcl_MTH_A");
		ok &= Expect(map.contains("mouthSmileLeft") && map.at("mouthSmileLeft") == "Fcl_MTH_Fun",
			"ARKit mouthSmileLeft auto-maps to VRoid Fcl_MTH_Fun");
		ok &= Expect(map.contains("ou") && map.at("ou") == "Fcl_MTH_U" &&
			map.contains("ee") && map.at("ee") == "Fcl_MTH_E",
			"LipSync 5-vowel keys map cleanly to VRoid Fcl_MTH_*");
	}

	// 2. 공용 눈감기 폴백 (Fcl_EYE_Close만 있는 모델) & VRM 1.0 표준 이름 검증
	{
		const std::vector<std::string> sharedBlinkOnly = { "Fcl_EYE_Close" };
		const auto map = BlendshapePresetMap::BuildAutoAliases(sharedBlinkOnly);
		ok &= Expect(map.contains("eyeBlinkLeft") && map.at("eyeBlinkLeft") == "Fcl_EYE_Close" &&
			map.contains("eyeBlinkRight") && map.at("eyeBlinkRight") == "Fcl_EYE_Close",
			"Left/Right blink fall back to shared Fcl_EYE_Close when split targets are absent");

		const std::vector<std::string> vrm1Targets = { "blinkLeft", "blinkRight", "aa", "happy", "angry", "sad" };
		const auto map1 = BlendshapePresetMap::BuildAutoAliases(vrm1Targets);
		ok &= Expect(map1.at("eyeBlinkLeft") == "blinkLeft" && map1.at("jawOpen") == "aa" && map1.at("mouthSmileLeft") == "happy",
			"ARKit keys auto-map to VRM 1.0 standard expression names");
	}

	// 3. ECS AvatarSystem E2E: 수동 별칭 0개로 ARKit 프레임 -> VRoid Fcl_* 메시 정점 변형
	{
		const bool createdRM = (ResourceManager::Create() != nullptr);
		auto& rm = ResourceManager::Get();

		SkeletonCreateDesc skelDesc{};
		skelDesc.Key = L"BlendshapePresetCheck_Skel";
		skelDesc.Bones.resize(1);
		skelDesc.Bones[0].Name = L"Head";
		skelDesc.Bones[0].ParentIndex = -1;
		auto skelHandle = rm.AddResource<Skeleton>(skelDesc.Key, Skeleton::Create(&skelDesc));

		std::vector<VertexPosition> pos = { VertexPosition(vec3(0.0f)), VertexPosition(vec3(1.0f, 0.0f, 0.0f)), VertexPosition(vec3(0.0f, 1.0f, 0.0f)) };
		std::vector<VertexMaterial> mat(3, VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)));
		std::vector<uint32> idx = { 0u, 1u, 2u };
		MeshCreateDesc meshDesc{};
		meshDesc.Key = L"BlendshapePresetCheck_VRoidFace";
		meshDesc.Streams[static_cast<uint32>(EMeshStream::Position)] = { pos.data(), 3u, static_cast<uint32>(sizeof(VertexPosition)) };
		meshDesc.Streams[static_cast<uint32>(EMeshStream::Material)] = { mat.data(), 3u, static_cast<uint32>(sizeof(VertexMaterial)) };
		meshDesc.IndexData = idx.data(); meshDesc.IndexCount = 3u; meshDesc.IndexStride = sizeof(uint32);
		meshDesc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal;
		meshDesc.MorphTargets = {
			{ "Fcl_EYE_Close_L", { { 1u, vec3(0.0f, -0.3f, 0.0f), vec3(0.0f), vec3(0.0f) } } },
			{ "Fcl_MTH_A", { { 2u, vec3(0.0f, -0.5f, 0.0f), vec3(0.0f), vec3(0.0f) } } }
		};
		auto meshHandle = rm.AddResource<Mesh>(meshDesc.Key, Mesh::Create(&meshDesc));

		SceneCreateDesc sceneDesc{};
		sceneDesc.name = L"BlendshapePresetEcsScene";
		Scene* scene = Scene::Create(&sceneDesc);
		scene->SetActive(true);
		auto& reg = scene->GetRegistry();

		const entt::entity e = scene->CreateEntity().GetEntityHandle();
		reg.emplace<WorldTransformComponent>(e);
		reg.emplace<AnimatorComponent>(e);
		auto& skinned = reg.emplace<SkinnedMeshRendererComponent>(e);
		skinned.meshHandle = meshHandle;
		skinned.skeletonHandle = skelHandle;

		auto& avatar = reg.emplace<AvatarControllerComponent>(e);
		avatar.autoMapBlendshapes = true;
		avatar.smoothingAlpha = 1.0f;

		AvatarSystem* system = AvatarSystem::Create();
		std::vector<Scene*> scenes = { scene };
		system->OnLateUpdate(reg, scenes, 1.0f / 60.0f);

		ok &= Expect(avatar.runtimeMappedBlendshapes >= 2u,
			"AvatarSystem auto-maps VRoid blendshape aliases without manual entries");

		AvatarTrackingFrame arkitFrame{};
		arkitFrame.valid = true;
		arkitFrame.blendshapes["eyeBlinkLeft"] = 1.0f;
		arkitFrame.blendshapes["jawOpen"] = 0.8f;
		ok &= Expect(system->FeedTrackingFrame(*scene, e, arkitFrame), "FeedTrackingFrame accepts ARKit frame");

		system->OnLateUpdate(reg, scenes, 1.0f / 60.0f);

		ok &= Expect(skinned.GetMorphWeight("Fcl_EYE_Close_L") > 0.9f &&
			std::abs(skinned.GetMorphWeight("Fcl_MTH_A") - 0.8f) < 1.0e-3f,
			"ARKit eyeBlinkLeft/jawOpen automatically drive VRoid Fcl_EYE_Close_L/Fcl_MTH_A");

		Mesh* base = meshHandle.Get();
		Mesh* morphed = skinned.morphRuntime.Resolve(base, skinned.morphWeights);
		ok &= Expect(morphed != base &&
			std::abs(ReadPos(*morphed, 1u).y - (-0.3f)) < 1.0e-4f &&
			std::abs(ReadPos(*morphed, 2u).y - 0.6f) < 1.0e-4f,
			"VRoid face mesh vertices deform accurately from raw ARKit input");

		system->Release();
		scene->Release();
		if (createdRM) ResourceManager::Destroy();
	}

	return ok ? 0 : 1;
}
