#include "Avatar2DDeformer.h"
#include "AvatarRuntime.h"
#include "Mesh.h"
#include "MorphTarget.h"
#include "OscPacket.h"
#include "SkinnedMeshRendererComponent.h"
#include "Skeleton.h"
#include "Transport/NetworkAddress.h"
#include "Transport/SocketTransport.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <cstring>
#include <filesystem>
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
			std::cerr << "[AvatarRuntime2DCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[AvatarRuntime2DCheck] PASS: " << description << '\n';
		return true;
	}

	Skeleton* CreateAvatarSkeleton()
	{
		SkeletonCreateDesc desc{};
		desc.Bones.resize(4);
		desc.Bones[0].Name = L"mixamorig:Hips"; desc.Bones[0].ParentIndex = -1;
		desc.Bones[0].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 1.0f, 0.0f));
		desc.Bones[1].Name = L"mixamorig:Spine"; desc.Bones[1].ParentIndex = 0;
		desc.Bones[1].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 0.3f, 0.0f));
		desc.Bones[2].Name = L"mixamorig:Head"; desc.Bones[2].ParentIndex = 1;
		desc.Bones[2].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 0.25f, 0.0f));
		desc.Bones[3].Name = L"Hair_Tail"; desc.Bones[3].ParentIndex = 2;
		desc.Bones[3].LocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 0.0f, -0.15f));
		return Skeleton::Create(&desc);
	}

	Mesh* CreateFaceMesh()
	{
		std::vector<VertexPosition> pos = {
			VertexPosition(vec3(0.0f, 0.0f, 0.0f)),
			VertexPosition(vec3(1.0f, 0.0f, 0.0f)),
			VertexPosition(vec3(0.0f, 1.0f, 0.0f))
		};
		std::vector<VertexMaterial> mat(3, VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)));
		std::vector<uint32> idx = { 0u, 1u, 2u };
		MeshCreateDesc d{};
		d.Streams[static_cast<uint32>(EMeshStream::Position)] = { pos.data(), 3u, static_cast<uint32>(sizeof(VertexPosition)) };
		d.Streams[static_cast<uint32>(EMeshStream::Material)] = { mat.data(), 3u, static_cast<uint32>(sizeof(VertexMaterial)) };
		d.IndexData = idx.data(); d.IndexCount = 3u; d.IndexStride = sizeof(uint32);
		d.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal;
		MorphTargetData jaw{ "jawOpen", { { 2u, vec3(0.0f, -0.4f, 0.0f), vec3(0.0f), vec3(0.0f) } } };
		MorphTargetData blink{ "eyeBlinkLeft", { { 1u, vec3(0.0f, -0.2f, 0.0f), vec3(0.0f), vec3(0.0f) } } };
		d.MorphTargets = { jaw, blink };
		return Mesh::Create(&d);
	}

	vec3 ReadMeshPos(const Mesh& m, uint32 i)
	{
		VertexPosition vp{};
		std::memcpy(&vp, m.GetRawStreamData(EMeshStream::Position).data() + static_cast<std::size_t>(i) * sizeof(VertexPosition), sizeof(VertexPosition));
		return vp.position;
	}
}

int main()
{
	bool ok = true;

	// 1. 3D AvatarRuntime 통합 E2E: VMC UDP + HumanoidBoneMap + LipSync + SpringBone + Pre-skinning Morph
	{
		Skeleton* skel = CreateAvatarSkeleton();
		Mesh* faceMesh = CreateFaceMesh();
		std::vector<BoneLocalPose> pose(4);
		for (std::size_t i = 0; i < 4u; ++i)
			pose[i].Position = vec3(skel->GetBones()[i].LocalTransform[3]);

		AvatarRuntimeConfig cfg{};
		cfg.enableVmcReceiver = true;
		cfg.vmcConfig.bindIp = "127.0.0.1";
		cfg.vmcConfig.port = 0u;
		cfg.trackingMapping.smoothingAlpha = 1.0f;
		cfg.lipSyncBlendMode = ELipSyncBlendMode::Max;

		SpringBoneJointDesc hair{};
		hair.boneIndex = 3;
		hair.tailLocalOffset = vec3(0.0f, -0.2f, 0.0f);
		hair.gravityPower = 1.0f;

		AvatarRuntime runtime;
		ok &= Expect(runtime.Initialize(*skel, cfg, { hair }, {}, mat4(1.0f), pose) &&
			runtime.GetHumanoidBoneMap().HasRequiredCoreBones() &&
			runtime.GetVmcReceiver().GetBoundPort() > 0u,
			"3D AvatarRuntime initializes VMC + HumanoidBoneMap + SpringBone");

		// VMC 번들(Head 회전 + eyeBlinkLeft=1.0) 송신
		const quat headRot = glm::angleAxis(0.4f, vec3(0.0f, 1.0f, 0.0f));
		std::vector<uint8> datagram;
		OscPacket::EncodeBundle({
			{ "/VMC/Ext/Bone/Pos", { std::string("Head"), 0.f, 0.f, 0.f, headRot.x, headRot.y, headRot.z, headRot.w } },
			{ "/VMC/Ext/Blend/Val", { std::string("eyeBlinkLeft"), 1.0f } },
			{ "/VMC/Ext/Blend/Apply", {} }
		}, 10u, datagram);

		Network::SocketTransport sender(Network::ENetworkProtocol::UDP);
		ok &= Expect(sender.Initialize() && sender.Bind(Network::NetworkAddress::Loopback(0u)) == Network::ENetworkResult::Success,
			"UDP sender initialized");
		std::size_t sent = 0u;
		(void)sender.SendTo(datagram.data(), datagram.size(), Network::NetworkAddress::Loopback(runtime.GetVmcReceiver().GetBoundPort()), sent);

		// 음성 PCM(600Hz) 주입 -> jawOpen 립싱크 생성
		std::vector<f32> pcm(320u, 0.0f);
		for (std::size_t i = 0; i < pcm.size(); ++i)
			pcm[i] = 0.25f * std::sin(2.0f * 3.14159265f * 600.0f * static_cast<f32>(i) / 16000.0f);

		SkinnedMeshRendererComponent skinned;
		for (int f = 0; f < 10; ++f)
		{
			pose[2].Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			pose[3].Rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			(void)runtime.ProcessAudioPcm(pcm, 16000u, 1u, 0.02f);
			runtime.UpdateAndApply(0.02f, 1.0 + 0.02 * f, *skel, mat4(1.0f), pose, &skinned);
		}

		const f32 headDot = std::abs(glm::dot(glm::normalize(pose[2].Rotation), glm::normalize(headRot)));
		ok &= Expect(headDot > 0.99f, "3D AvatarRuntime applies VMC Head rotation via auto-mapped Mixamo alias");
		ok &= Expect(skinned.GetMorphWeight("eyeBlinkLeft") > 0.9f && skinned.GetMorphWeight("jawOpen") > 0.5f,
			"3D AvatarRuntime merges VMC eyeBlinkLeft and LipSync jawOpen into SkinnedMeshRendererComponent");

		Mesh* morphed = skinned.morphRuntime.Resolve(faceMesh, skinned.morphWeights);
		ok &= Expect(morphed != faceMesh && ReadMeshPos(*morphed, 1u).y < -0.15f && ReadMeshPos(*morphed, 2u).y < 0.8f,
			"3D AvatarRuntime drives actual B1 pre-skinning vertex displacement");

		sender.Close();
		sender.Shutdown();
		runtime.Shutdown();
		faceMesh->Free(); delete static_cast<Resource*>(faceMesh);
		skel->Free(); delete static_cast<Resource*>(skel);
	}

	// 2. 독자 2D 아바타 디포머 런타임 (.bamavatar2d.json 라운드트립 + 공통 TrackingFrame 구동 + 숨김 생략 + 순환 거부)
	{
		Avatar2DModelAsset asset{};
		asset.name = "Bam2DAvatarSample";
		asset.parameters = {
			{ "ParamHeadRoll", -1.0f, 1.0f, 0.0f },
			{ "ParamMouthOpenY", 0.0f, 1.0f, 0.0f },
			{ "ParamCheekSquish", 0.0f, 1.0f, 0.0f }
		};
		asset.rotationDeformers.push_back({ "RotHead", "", vec2(0.0f, 0.0f), "ParamHeadRoll", -1.5707963f, 1.5707963f });
		asset.warpDeformers.push_back({
			"WarpCheek", "RotHead", vec2(0.0f, 0.0f), vec2(2.0f, 2.0f), "ParamCheekSquish",
			{ vec2(0.0f), vec2(0.4f, 0.0f), vec2(0.0f), vec2(0.4f, 0.2f) }
		});

		Avatar2DPartDesc mouthPart{};
		mouthPart.id = "Mouth";
		mouthPart.texturePath = "Project://Assets/Textures/Avatar2D/mouth.png";
		mouthPart.parentDeformerId = "WarpCheek";
		mouthPart.drawOrder = 20;
		mouthPart.clippingMaskPartId = "FaceBase";
		mouthPart.baseVertices = { vec2(0.0f, 0.0f), vec2(2.0f, 0.0f), vec2(0.0f, 2.0f) };
		mouthPart.uvs = { vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(0.0f, 1.0f) };
		mouthPart.indices = { 0u, 1u, 2u };
		mouthPart.paramKeyforms["ParamMouthOpenY"] = {
			{ 0.0f, { vec2(0.0f), vec2(0.0f), vec2(0.0f) } },
			{ 1.0f, { vec2(0.0f, -0.4f), vec2(0.0f, -0.4f), vec2(0.0f, 0.0f) } }
		};

		Avatar2DPartDesc facePart = mouthPart;
		facePart.id = "FaceBase";
		facePart.parentDeformerId = "RotHead";
		facePart.drawOrder = 10;
		facePart.clippingMaskPartId.clear();
		facePart.paramKeyforms.clear();

		Avatar2DPartDesc hiddenPart = facePart;
		hiddenPart.id = "HiddenAccessory";
		hiddenPart.drawOrder = 30;
		hiddenPart.visible = false;

		asset.parts = { mouthPart, hiddenPart, facePart };
		asset.trackingBindings = {
			{ "jawOpen", "ParamMouthOpenY", 1.0f, 0.0f, false },
			{ "mouthSmileLeft", "ParamCheekSquish", 1.0f, 0.0f, false }
		};

		// .bamavatar2d.json 저장/로드 라운드트립
		const std::filesystem::path tmpFile = std::filesystem::temp_directory_path() / "bamengine_avatar2d_check.bamavatar2d.json";
		std::string err;
		ok &= Expect(asset.SaveToFile(tmpFile.string(), err), "Avatar2DModelAsset saves .bamavatar2d.json");
		Avatar2DModelAsset loaded{};
		ok &= Expect(loaded.LoadFromFile(tmpFile.string(), err) && loaded.parts.size() == 3u && loaded.trackingBindings.size() == 2u,
			"Avatar2DModelAsset loads .bamavatar2d.json with all parts/deformers/bindings");
		std::error_code rmEc;
		std::filesystem::remove(tmpFile, rmEc);

		// 공통 AvatarTrackingFrame으로 2D 아바타 구동
		Avatar2DRuntime rt2d;
		ok &= Expect(rt2d.LoadAsset(loaded, err), "Avatar2DRuntime loads asset");

		AvatarTrackingFrame sharedFrame{};
		sharedFrame.valid = true;
		sharedFrame.blendshapes["jawOpen"] = 0.5f;
		sharedFrame.blendshapes["mouthSmileLeft"] = 1.0f;
		rt2d.ApplyTrackingFrame(sharedFrame);

		std::vector<Avatar2DEvaluatedPart> evalParts;
		rt2d.Evaluate(evalParts);
		ok &= Expect(evalParts.size() == 2u && evalParts[0].id == "FaceBase" && evalParts[1].id == "Mouth",
			"Avatar2DRuntime sorts by drawOrder and culls hidden parts");
		ok &= Expect(evalParts[1].clippingMaskPartId == "FaceBase", "Clipping mask reference preserved");
		// Mouth vertex 1: base(2,0) + keyform(jawOpen=0.5 -> (0,-0.2)) + warp(u=1,v=0 -> (0.4,0)) = (2.4, -0.2), RotHead=0
		ok &= Expect(glm::length(evalParts[1].deformedVertices[1] - vec2(2.4f, -0.2f)) < 1.0e-4f,
			"2D keyform interpolation + warp deformer matches exact geometry math");

		// RotHead = +1.0 -> +90deg 회전 검증: FaceBase vertex 1 (2,0) -> (0, 2)
		ok &= Expect(rt2d.SetParameter("ParamHeadRoll", 1.0f), "SetParameter updates ParamHeadRoll");
		rt2d.Evaluate(evalParts);
		ok &= Expect(glm::length(evalParts[0].deformedVertices[1] - vec2(0.0f, 2.0f)) < 1.0e-4f,
			"Hierarchical RotationDeformer rotates FaceBase accurately (+90 deg)");

		// 순환 디포머 거부 검증
		Avatar2DModelAsset cyclic = asset;
		cyclic.rotationDeformers[0].parentDeformerId = "WarpCheek"; // RotHead -> WarpCheek -> RotHead 순환
		ok &= Expect(!cyclic.Validate(err) && !err.empty(), "Cyclic 2D deformer hierarchy is rejected");
	}

	return ok ? 0 : 1;
}
