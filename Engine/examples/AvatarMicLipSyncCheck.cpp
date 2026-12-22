#include "AnimatorComponent.h"
#include "Avatar2DComponent.h"
#include "Avatar2DDeformer.h"
#include "AvatarControllerComponent.h"
#include "AvatarSystem.h"
#include "Mesh.h"
#include "MicrophoneAudioCapture.h"
#include "MorphTarget.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <filesystem>
#include <iostream>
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
			std::cerr << "[AvatarMicLipSyncCheck] FAIL: " << desc << '\n';
			return false;
		}
		std::cout << "[AvatarMicLipSyncCheck] PASS: " << desc << '\n';
		return true;
	}

	std::vector<f32> MakeSinePcm(uint32 sampleRate, f32 freqHz, f32 amplitude, std::size_t samples)
	{
		std::vector<f32> buf(samples, 0.0f);
		constexpr f32 kTwoPi = 6.283185307f;
		for (std::size_t i = 0; i < samples; ++i)
		{
			const f32 t = static_cast<f32>(i) / static_cast<f32>(sampleRate);
			buf[i] = amplitude * std::sin(kTwoPi * freqHz * t);
		}
		return buf;
	}

	Avatar2DModelAsset BuildMouthTest2DAsset()
	{
		Avatar2DModelAsset asset{};
		asset.format = "bam_avatar2d_v1";
		asset.name = "MicLipSync2D";
		asset.parameters = {
			{ "ParamMouthOpenY", 0.0f, 1.0f, 0.0f }
		};

		Avatar2DPartDesc mouth{};
		mouth.id = "Mouth";
		mouth.texturePath = "mouth_dummy.png";
		mouth.drawOrder = 10;
		mouth.opacity = 1.0f;
		mouth.visible = true;
		mouth.baseVertices = { vec2(-0.2f, -0.3f), vec2(0.2f, -0.3f), vec2(0.2f, -0.1f), vec2(-0.2f, -0.1f) };
		mouth.uvs = { vec2(0.0f, 1.0f), vec2(1.0f, 1.0f), vec2(1.0f, 0.0f), vec2(0.0f, 0.0f) };
		mouth.indices = { 0u, 1u, 2u, 0u, 2u, 3u };
		mouth.paramKeyforms["ParamMouthOpenY"] = {
			{ 0.0f, { vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f) } },
			{ 1.0f, { vec2(0.0f, -0.25f), vec2(0.0f, -0.25f), vec2(0.0f, 0.05f), vec2(0.0f, 0.05f) } }
		};
		asset.parts.push_back(std::move(mouth));
		asset.trackingBindings = {
			{ "jawOpen", "ParamMouthOpenY", 1.0f, 0.0f, false }
		};
		return asset;
	}
}

int main()
{
	bool ok = true;

	// 1. AudioManager 미생성(무음 CI) 환경에서 MicrophoneAudioCapture 안전 폴백 검증
	{
		const auto devices = MicrophoneAudioCapture::EnumerateDevices();
		MicrophoneAudioCapture cap;
		ok &= Expect(devices.empty() && !cap.Start(-1) && !cap.IsCapturing(),
			"MicrophoneAudioCapture degrades gracefully without AudioManager / hardware microphone");
	}

	const bool createdRM = (ResourceManager::Create() != nullptr);
	auto& rm = ResourceManager::Get();

	SkeletonCreateDesc skelDesc{};
	skelDesc.Key = L"AvatarMicLipSyncCheck_Skeleton";
	skelDesc.Bones.resize(2);
	skelDesc.Bones[0].Name = L"J_Bip_C_Hips";
	skelDesc.Bones[0].ParentIndex = -1;
	skelDesc.Bones[0].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 1.0f, 0.0f));
	skelDesc.Bones[1].Name = L"J_Bip_C_Head";
	skelDesc.Bones[1].ParentIndex = 0;
	skelDesc.Bones[1].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 0.5f, 0.0f));
	auto skelHandle = rm.AddResource<Skeleton>(skelDesc.Key, Skeleton::Create(&skelDesc));

	// VRoid 표준 5모음 모프 타깃(Fcl_MTH_A/I/U/E/O)을 가진 얼굴 서브메시 생성
	std::vector<VertexPosition> positions = {
		VertexPosition(vec3(0.0f, 0.0f, 0.0f)),
		VertexPosition(vec3(1.0f, 0.0f, 0.0f)),
		VertexPosition(vec3(0.0f, 1.0f, 0.0f))
	};
	std::vector<VertexMaterial> materials(3, VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)));
	std::vector<uint32> indices = { 0u, 1u, 2u };
	MeshCreateDesc meshDesc{};
	meshDesc.Key = L"AvatarMicLipSyncCheck_VRoidFace";
	meshDesc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), 3u, static_cast<uint32>(sizeof(VertexPosition)) };
	meshDesc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), 3u, static_cast<uint32>(sizeof(VertexMaterial)) };
	meshDesc.IndexData = indices.data();
	meshDesc.IndexCount = 3u;
	meshDesc.IndexStride = sizeof(uint32);
	meshDesc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal;
	meshDesc.MorphTargets = {
		{ "Fcl_MTH_A", { { 0u, vec3(0.0f, -0.20f, 0.0f), vec3(0.0f), vec3(0.0f) } } },
		{ "Fcl_MTH_I", { { 1u, vec3(0.10f, 0.0f, 0.0f), vec3(0.0f), vec3(0.0f) } } },
		{ "Fcl_MTH_U", { { 2u, vec3(0.0f, -0.15f, 0.10f), vec3(0.0f), vec3(0.0f) } } },
		{ "Fcl_MTH_E", { { 1u, vec3(0.08f, -0.05f, 0.0f), vec3(0.0f), vec3(0.0f) } } },
		{ "Fcl_MTH_O", { { 2u, vec3(0.0f, -0.22f, 0.05f), vec3(0.0f), vec3(0.0f) } } }
	};
	auto meshHandle = rm.AddResource<Mesh>(meshDesc.Key, Mesh::Create(&meshDesc));

	const std::filesystem::path tmp2DPath = std::filesystem::temp_directory_path() / "bam_mic_lipsync_check.bamavatar2d";
	{
		std::string saveErr;
		ok &= Expect(BuildMouthTest2DAsset().SaveToFile(tmp2DPath.string(), saveErr), "Wrote temporary 2D avatar asset for mic lip-sync test");
	}

	SceneCreateDesc sDesc{};
	sDesc.name = L"AvatarMicLipSyncScene";
	Scene* scene = Scene::Create(&sDesc);
	scene->SetActive(true);
	auto& reg = scene->GetRegistry();

	// 엔티티 1: 3D VRoid 아바타 (enableMicLipSync = true, deviceId = -1)
	const entt::entity e3d = scene->CreateEntity().GetEntityHandle();
	reg.emplace<WorldTransformComponent>(e3d);
	reg.emplace<AnimatorComponent>(e3d);
	auto& skinned = reg.emplace<SkinnedMeshRendererComponent>(e3d);
	skinned.skeletonHandle = skelHandle;
	skinned.meshHandle = meshHandle;
	auto& ctrl3d = reg.emplace<AvatarControllerComponent>(e3d);
	ctrl3d.enableSpringBone = false;
	ctrl3d.autoMapBlendshapes = true;
	ctrl3d.enableMicLipSync = true;
	ctrl3d.micDeviceId = -1;
	ctrl3d.micGain = 1.6f;
	ctrl3d.micNoiseGate = 0.02f;

	// 엔티티 2: 2D 아바타 (동일 공유 마이크 버스 deviceId = -1)
	const entt::entity e2d = scene->CreateEntity().GetEntityHandle();
	reg.emplace<WorldTransformComponent>(e2d);
	auto& av2d = reg.emplace<Avatar2DComponent>(e2d);
	av2d.assetPath = tmp2DPath.string();
	av2d.enableMicLipSync = true;
	av2d.micDeviceId = -1;
	av2d.micGain = 1.6f;
	av2d.micNoiseGate = 0.02f;

	AvatarSystem* sys = AvatarSystem::Create();
	std::vector<Scene*> scenes = { scene };

	// 초기 1프레임 구동 후 기준 2D 입 정점 Y 확인 (-0.30f)
	sys->OnLateUpdate(reg, scenes, 1.0f / 60.0f);
	const auto restParts2D = sys->FindEvaluatedParts2D(*scene, e2d);
	ok &= Expect(restParts2D.size() == 1u && std::abs(restParts2D[0].deformedVertices[0].y - (-0.30f)) < 1.0e-4f,
		"2D avatar mouth vertices start at closed rest position (-0.30)");

	// 2. 노이즈 게이트 미만 미세 배경 소음(진폭 0.005 -> RMS ~0.0035 < 0.02): 입이 열리지 않아야 함
	const auto quietWave = MakeSinePcm(48000u, 500.0f, 0.005f, 800u);
	for (int f = 0; f < 4; ++f)
	{
		sys->FeedSharedMicrophonePcm(-1, quietWave, 48000u, 1u);
		sys->OnLateUpdate(reg, scenes, 1.0f / 60.0f);
	}
	ok &= Expect(ctrl3d.runtimeMicJawOpen == 0.0f && av2d.runtimeMicJawOpen == 0.0f && skinned.GetMorphWeight("Fcl_MTH_A") == 0.0f,
		"Noise gate rejects sub-threshold background noise on both 3D and 2D avatars");

	// 3. 저주파 모음(~280 Hz, 진폭 0.35): 3D VRoid는 Fcl_MTH_U/O가 열리고 Fcl_MTH_A는 jawOpen에 덮이지 않아야 하며, 2D 입 정점도 동시에 열려야 함
	const auto lowVowelWave = MakeSinePcm(48000u, 280.0f, 0.35f, 960u);
	for (int f = 0; f < 8; ++f)
	{
		sys->FeedSharedMicrophonePcm(-1, lowVowelWave, 48000u, 1u);
		sys->OnLateUpdate(reg, scenes, 1.0f / 30.0f);
	}
	const auto openParts2D = sys->FindEvaluatedParts2D(*scene, e2d);
	ok &= Expect(ctrl3d.runtimeMicCapturing && av2d.runtimeMicCapturing && ctrl3d.runtimeMicJawOpen > 0.5f && av2d.runtimeMicJawOpen > 0.5f,
		"Single shared mic PCM stream drives both 3D and 2D lip-sync telemetry simultaneously");
	ok &= Expect(skinned.GetMorphWeight("Fcl_MTH_U") > 0.4f && skinned.GetMorphWeight("Fcl_MTH_O") > 0.2f && skinned.GetMorphWeight("Fcl_MTH_A") < 0.05f,
		"3D VRoid maps low-frequency vowel to Fcl_MTH_U/Fcl_MTH_O without jawOpen clobbering Fcl_MTH_A");
	ok &= Expect(openParts2D.size() == 1u && openParts2D[0].deformedVertices[0].y < -0.42f,
		"2D avatar ParamMouthOpenY deforms mouth vertices downward in sync with microphone audio");

	// 4. 중주파 모음(~700 Hz, 진폭 0.35): 3D VRoid Fcl_MTH_A('아')가 우세 모음으로 전환되는지 검증
	const auto aaVowelWave = MakeSinePcm(48000u, 700.0f, 0.35f, 960u);
	for (int f = 0; f < 10; ++f)
	{
		sys->FeedSharedMicrophonePcm(-1, aaVowelWave, 48000u, 1u);
		sys->OnLateUpdate(reg, scenes, 1.0f / 30.0f);
	}
	ok &= Expect(skinned.GetMorphWeight("Fcl_MTH_A") > 0.5f && skinned.GetMorphWeight("Fcl_MTH_A") > skinned.GetMorphWeight("Fcl_MTH_U"),
		"3D VRoid transitions cleanly to Fcl_MTH_A ('aa') on mid-frequency speech formants");

	// 5. 무음 감쇠 및 비활성화 회수: 오디오 공급 중단 후 입이 부드럽게 닫혀 0으로 복귀하는지 검증
	ctrl3d.enableMicLipSync = false;
	av2d.enableMicLipSync = false;
	for (int f = 0; f < 30; ++f)
		sys->OnLateUpdate(reg, scenes, 1.0f / 30.0f);

	const auto closedParts2D = sys->FindEvaluatedParts2D(*scene, e2d);
	ok &= Expect(!ctrl3d.runtimeMicCapturing && !av2d.runtimeMicCapturing &&
		skinned.GetMorphWeight("Fcl_MTH_A") < 0.02f && skinned.GetMorphWeight("Fcl_MTH_U") < 0.02f &&
		closedParts2D.size() == 1u && std::abs(closedParts2D[0].deformedVertices[0].y - (-0.30f)) < 0.01f,
		"Disabling mic lip-sync smoothly closes both 3D VRoid morphs and 2D mouth vertices and releases capture");

	sys->Release();
	scene->Release();
	if (createdRM) ResourceManager::Destroy();
	std::error_code rmEc;
	std::filesystem::remove(tmp2DPath, rmEc);
	return ok ? 0 : 1;
}
