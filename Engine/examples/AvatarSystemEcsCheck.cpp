#include "AnimatorComponent.h"
#include "AvatarControllerComponent.h"
#include "AvatarSystem.h"
#include "Mesh.h"
#include "MorphTarget.h"
#include "ModelRendererComponent.h"
#include "OscPacket.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "Transport/NetworkAddress.h"
#include "Transport/SocketTransport.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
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
			std::cerr << "[AvatarSystemEcsCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[AvatarSystemEcsCheck] PASS: " << description << '\n';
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

	const bool createdRM = (ResourceManager::Create() != nullptr);
	auto& rm = ResourceManager::Get();

	SkeletonCreateDesc skelDesc{};
	skelDesc.Key = L"AvatarSystemEcsCheck_Skeleton";
	skelDesc.Bones.resize(3);
	skelDesc.Bones[0].Name = L"mixamorig:Hips"; skelDesc.Bones[0].ParentIndex = -1;
	skelDesc.Bones[0].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 1.0f, 0.0f));
	skelDesc.Bones[1].Name = L"mixamorig:Spine"; skelDesc.Bones[1].ParentIndex = 0;
	skelDesc.Bones[1].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 0.3f, 0.0f));
	skelDesc.Bones[2].Name = L"mixamorig:Head"; skelDesc.Bones[2].ParentIndex = 1;
	skelDesc.Bones[2].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 0.25f, 0.0f));
	auto skelHandle = rm.AddResource<Skeleton>(skelDesc.Key, Skeleton::Create(&skelDesc));

	std::vector<VertexPosition> positions = {
		VertexPosition(vec3(0.0f, 0.0f, 0.0f)),
		VertexPosition(vec3(1.0f, 0.0f, 0.0f)),
		VertexPosition(vec3(0.0f, 1.0f, 0.0f))
	};
	std::vector<VertexMaterial> materials(3, VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)));
	std::vector<uint32> indices = { 0u, 1u, 2u };
	MeshCreateDesc meshDesc{};
	meshDesc.Key = L"AvatarSystemEcsCheck_FaceMesh";
	meshDesc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), 3u, static_cast<uint32>(sizeof(VertexPosition)) };
	meshDesc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), 3u, static_cast<uint32>(sizeof(VertexMaterial)) };
	meshDesc.IndexData = indices.data(); meshDesc.IndexCount = 3u; meshDesc.IndexStride = sizeof(uint32);
	meshDesc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal;
	meshDesc.MorphTargets = {
		{ "eyeBlinkLeft", { { 1u, vec3(0.0f, -0.25f, 0.0f), vec3(0.0f), vec3(0.0f) } } },
		{ "jawOpen", { { 2u, vec3(0.0f, -0.40f, 0.0f), vec3(0.0f), vec3(0.0f) } } }
	};
	auto meshHandle = rm.AddResource<Mesh>(meshDesc.Key, Mesh::Create(&meshDesc));

	SceneCreateDesc sceneDesc{};
	sceneDesc.name = L"AvatarSystemEcsCheckScene";
	Scene* scene = Scene::Create(&sceneDesc);
	scene->SetActive(true);

	auto& reg = scene->GetRegistry();
	const entt::entity e = scene->CreateEntity().GetEntityHandle();
	reg.emplace<WorldTransformComponent>(e);
	auto& animator = reg.emplace<AnimatorComponent>(e);
	auto& skinned = reg.emplace<SkinnedMeshRendererComponent>(e);
	skinned.meshHandle = meshHandle;
	skinned.skeletonHandle = skelHandle;

	auto& avatar = reg.emplace<AvatarControllerComponent>(e);
	avatar.enableVmcReceiver = true;
	avatar.vmcBindIp = "127.0.0.1";
	avatar.vmcPort = 0; // OS 임시 가용 포트
	avatar.smoothingAlpha = 1.0f;

	AvatarSystem* system = AvatarSystem::Create();
	ok &= Expect(system != nullptr, "AvatarSystem::Create succeeds");

	std::vector<Scene*> activeScenes = { scene };
	system->OnLateUpdate(reg, activeScenes, 1.0f / 60.0f);

	ok &= Expect(avatar.runtimeVmcListening && avatar.runtimeBoundPort > 0u && avatar.runtimeMappedHumanoidBones >= 3u,
		"AvatarSystem binds UDP VMC receiver and auto-maps humanoid bones on first LateUpdate");

	// 루프백 VMC 번들 송신
	const quat headRot = glm::angleAxis(0.55f, vec3(0.0f, 1.0f, 0.0f));
	std::vector<uint8> datagram;
	OscPacket::EncodeBundle({
		{ "/VMC/Ext/Bone/Pos", { std::string("Head"), 0.f, 0.f, 0.f, headRot.x, headRot.y, headRot.z, headRot.w } },
		{ "/VMC/Ext/Blend/Val", { std::string("eyeBlinkLeft"), 1.0f } },
		{ "/VMC/Ext/Blend/Val", { std::string("jawOpen"), 0.5f } },
		{ "/VMC/Ext/Blend/Apply", {} }
	}, 42u, datagram);

	Network::SocketTransport sender(Network::ENetworkProtocol::UDP);
	ok &= Expect(sender.Initialize() && sender.Bind(Network::NetworkAddress::Loopback(0u)) == Network::ENetworkResult::Success,
		"UDP test sender bound");
	std::size_t sent = 0u;
	(void)sender.SendTo(datagram.data(), datagram.size(), Network::NetworkAddress::Loopback(avatar.runtimeBoundPort), sent);

	for (int i = 0; i < 10 && !avatar.runtimeTrackingActive; ++i)
		system->OnLateUpdate(reg, activeScenes, 1.0f / 60.0f);

	ok &= Expect(avatar.runtimeTrackingActive && avatar.runtimePacketsReceived >= 1u,
		"AvatarSystem receives VMC UDP bundle and updates live telemetry");
	ok &= Expect(animator.finalBoneMatrices.size() == 3u,
		"AvatarSystem rebuilds AnimatorComponent::finalBoneMatrices from tracked Head pose");
	ok &= Expect(skinned.GetMorphWeight("eyeBlinkLeft") > 0.9f && skinned.GetMorphWeight("jawOpen") > 0.45f,
		"AvatarSystem writes tracked blendshapes to SkinnedMeshRendererComponent");

	Mesh* baseMesh = meshHandle.Get();
	Mesh* morphed = skinned.morphRuntime.Resolve(baseMesh, skinned.morphWeights);
	ok &= Expect(morphed != baseMesh &&
		std::abs(ReadPos(*morphed, 1u).y - (-0.25f)) < 1.0e-4f &&
		std::abs(ReadPos(*morphed, 2u).y - 0.80f) < 1.0e-4f,
		"End-to-end ECS AvatarSystem + Pre-skinning MorphTarget moves face mesh vertices");

	// 비활성화 시 UDP 소켓 및 런타임 자동 회수 검증
	avatar.Enabled = false;
	system->OnLateUpdate(reg, activeScenes, 1.0f / 60.0f);
	ok &= Expect(!avatar.runtimeVmcListening && system->FindRuntime(*scene, e) == nullptr,
		"Disabling AvatarControllerComponent shuts down UDP receiver cleanly");


	// The same avatar controller must work when the authored face is inside a compact model.
	ModelCreateDesc modelDesc{};
	modelDesc.Key = L"AvatarSystemEcsCheck_CompactModel";
	modelDesc.Meshes = { meshHandle };
	modelDesc.Skeleton = skelHandle;
	ModelNode faceNode;
	faceNode.Name = L"Face";
	faceNode.MeshIndices = { 0u };
	modelDesc.Nodes.push_back(faceNode);
	auto modelHandle = rm.AddResource<Model>(modelDesc.Key, Model::Create(&modelDesc));
	reg.remove<SkinnedMeshRendererComponent>(e);
	auto& compact = reg.emplace<ModelRendererComponent>(e);
	compact.modelHandle = modelHandle;
	avatar.Enabled = true;
	ok &= Expect(compact.GetMorphTargetNames() == std::vector<std::string>{ "eyeBlinkLeft", "jawOpen" },
		"Compact model exposes authored morph parameter names");
	system->OnLateUpdate(reg, activeScenes, 1.0f / 60.0f);
	ok &= Expect(avatar.runtimeVmcListening && avatar.runtimeMappedHumanoidBones >= 3u && avatar.runtimeMappedBlendshapes > 0u,
		"Compact model supplies the AvatarController skeleton without a legacy mesh component");
	(void)sender.SendTo(datagram.data(), datagram.size(), Network::NetworkAddress::Loopback(avatar.runtimeBoundPort), sent);
	for (int i = 0; i < 10 && !avatar.runtimeTrackingActive; ++i)
		system->OnLateUpdate(reg, activeScenes, 1.0f / 60.0f);
	ok &= Expect(compact.GetMorphWeight("eyeBlinkLeft") > 0.9f && compact.GetMorphWeight("jawOpen") > 0.45f,
		"AvatarSystem writes tracked blendshapes to compact ModelRendererComponent");
	Mesh* compactMorphed = compact.morphRuntime[0].Resolve(baseMesh, compact.morphWeights);
	ok &= Expect(compactMorphed && compactMorphed != baseMesh &&
		std::abs(ReadPos(*compactMorphed, 1u).y - (-0.25f)) < 1.0e-4f,
		"Compact avatar uses its own morph state to deform the face mesh");

	sender.Close();
	sender.Shutdown();
	system->Release();
	scene->Release();
	if (createdRM) ResourceManager::Destroy();

	return ok ? 0 : 1;
}
