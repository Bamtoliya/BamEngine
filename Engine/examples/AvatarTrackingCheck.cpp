#include "AnimationEvaluator.h"
#include "AvatarTrackingTypes.h"
#include "HumanoidBoneMap.h"
#include "Mesh.h"
#include "MorphTarget.h"
#include "OscPacket.h"
#include "SkinnedMeshRendererComponent.h"
#include "Skeleton.h"
#include "Transport/NetworkAddress.h"
#include "Transport/SocketTransport.h"
#include "VmcTrackingReceiver.h"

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
			std::cerr << "[AvatarTrackingCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[AvatarTrackingCheck] PASS: " << description << '\n';
		return true;
	}

	Mesh* CreateFaceTestMesh()
	{
		std::vector<VertexPosition> positions = {
			VertexPosition(vec3(0.0f, 0.0f, 0.0f)),
			VertexPosition(vec3(1.0f, 0.0f, 0.0f)),
			VertexPosition(vec3(0.0f, 1.0f, 0.0f))
		};
		std::vector<VertexMaterial> materials = {
			VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)),
			VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(1.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)),
			VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f, 1.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f))
		};
		std::vector<uint32> indices = { 0u, 1u, 2u };

		MeshCreateDesc desc{};
		desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), 3u, static_cast<uint32>(sizeof(VertexPosition)) };
		desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), 3u, static_cast<uint32>(sizeof(VertexMaterial)) };
		desc.IndexData = indices.data();
		desc.IndexCount = 3u;
		desc.IndexStride = sizeof(uint32);
		desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal;

		MorphTargetData blink{};
		blink.name = "eyeBlinkLeft";
		blink.deltas.push_back({ 1u, vec3(0.0f, -0.2f, 0.0f), vec3(0.0f), vec3(0.0f) });

		MorphTargetData jaw{};
		jaw.name = "jawOpen";
		jaw.deltas.push_back({ 2u, vec3(0.0f, -0.5f, 0.0f), vec3(0.0f), vec3(0.0f) });

		desc.MorphTargets = { blink, jaw };
		return Mesh::Create(&desc);
	}

	vec3 ReadPos(const Mesh& mesh, uint32 index)
	{
		VertexPosition vp{};
		std::memcpy(&vp, mesh.GetRawStreamData(EMeshStream::Position).data() + static_cast<std::size_t>(index) * sizeof(VertexPosition), sizeof(VertexPosition));
		return vp.position;
	}
}

int main()
{
	bool ok = true;

	// 1. OSC 1.0 단일 메시지 및 #bundle 인코딩/디코딩 + 손상 패킷 거부
	{
		OscMessage m1{ "/VMC/Ext/Blend/Val", { std::string("Blink_L"), 0.85f } };
		OscMessage m2{ "/VMC/Ext/Blend/Apply", {} };
		std::vector<uint8> bundleBytes;
		OscPacket::EncodeBundle({ m1, m2 }, 123456ull, bundleBytes);

		std::vector<OscMessage> decoded;
		uint64 timetag = 0u;
		ok &= Expect(OscPacket::Decode(bundleBytes, decoded, &timetag) && timetag == 123456ull && decoded.size() == 2u,
			"OSC 1.0 #bundle decodes 2 messages and timetag");

		std::string blendName;
		f32 blendVal = 0.0f;
		ok &= Expect(decoded[0].address == "/VMC/Ext/Blend/Val" &&
			decoded[0].TryGetString(0, blendName) && blendName == "Blink_L" &&
			decoded[0].TryGetFloat(1, blendVal) && std::abs(blendVal - 0.85f) < 1.0e-5f,
			"OSC message arguments decode accurately");

		const uint8 truncated[6] = { '/', 'V', 'M', 'C', 0, 0 };
		ok &= Expect(!OscPacket::Decode(truncated, decoded), "Malformed/truncated OSC packet safely rejected");
	}

	// 2. 실제 Loopback UDP SocketTransport -> VmcTrackingReceiver 수신 및 아바타 표정·본 구동
	{
		VmcTrackingReceiver receiver;
		VmcReceiverConfig rCfg{};
		rCfg.bindIp = "127.0.0.1";
		rCfg.port = 0u; // OS 임시 가용 포트 자동 할당
		ok &= Expect(receiver.Start(rCfg) && receiver.IsRunning() && receiver.GetBoundPort() > 0u,
			"VmcTrackingReceiver binds ephemeral loopback UDP port");

		// VMC 번들 송신 (Head 회전 + Blink_L=1.0 + A=0.6 + Blend/Apply)
		const quat headRot = glm::angleAxis(0.5f, vec3(0.0f, 1.0f, 0.0f));
		std::vector<OscMessage> vmcMsgs = {
			{ "/VMC/Ext/Bone/Pos", { std::string("Head"), 0.0f, 1.6f, 0.0f, headRot.x, headRot.y, headRot.z, headRot.w } },
			{ "/VMC/Ext/Blend/Val", { std::string("Blink_L"), 1.0f } },
			{ "/VMC/Ext/Blend/Val", { std::string("A"), 0.6f } },
			{ "/VMC/Ext/Blend/Apply", {} }
		};
		std::vector<uint8> datagram;
		OscPacket::EncodeBundle(vmcMsgs, 1u, datagram);

		Network::SocketTransport sender(Network::ENetworkProtocol::UDP);
		ok &= Expect(sender.Initialize() && sender.Bind(Network::NetworkAddress::Loopback(0u)) == Network::ENetworkResult::Success,
			"Loopback UDP sender socket ready");

		std::size_t bytesSent = 0u;
		const Network::NetworkAddress dst = Network::NetworkAddress::Loopback(receiver.GetBoundPort());
		ok &= Expect(sender.SendTo(datagram.data(), datagram.size(), dst, bytesSent) == Network::ENetworkResult::Success &&
			bytesSent == datagram.size(), "UDP VMC bundle sent to receiver");

		AvatarTrackingFrame frame{};
		bool received = false;
		for (int attempt = 0; attempt < 20 && !received; ++attempt)
		{
			received = receiver.Poll(1.0, frame);
		}
		ok &= Expect(received && frame.valid && frame.blendshapes.contains("Blink_L") && frame.bonePoses.contains("Head"),
			"VmcTrackingReceiver::Poll receives loopback VMC bundle cleanly");

		// 3. AvatarTrackingApplier: 별칭 매핑 + 역순 timestamp 폐기 + 스무딩 + 표정 메시/본 적용 + 끊김 시 중립 복귀
		AvatarTrackingMappingConfig mapCfg{};
		mapCfg.blendshapeAliases["Blink_L"] = "eyeBlinkLeft";
		mapCfg.blendshapeAliases["A"] = "jawOpen";
		mapCfg.boneAliases["Head"] = "AvatarHead";
		mapCfg.smoothingAlpha = 1.0f;
		mapCfg.timeoutSeconds = 0.5f;
		mapCfg.neutralReturnSpeed = 20.0f;

		AvatarTrackingApplier applier(mapCfg);
		ok &= Expect(applier.IngestFrame(frame, 1.0), "AvatarTrackingApplier ingests valid VMC frame");

		// 오래된 역순 timestamp 프레임 거부 검증
		AvatarTrackingFrame staleFrame = frame;
		staleFrame.timestampMicros = frame.timestampMicros - 500u;
		ok &= Expect(!applier.IngestFrame(staleFrame, 1.01), "Stale out-of-order tracking frame rejected");

		applier.Update(1.0f / 60.0f, 1.01);

		Mesh* faceMesh = CreateFaceTestMesh();
		SkinnedMeshRendererComponent skinned;
		applier.ApplyToSkinnedMesh(skinned);
		Mesh* morphed = skinned.morphRuntime.Resolve(faceMesh, skinned.morphWeights);
		ok &= Expect(morphed != faceMesh &&
			std::abs(ReadPos(*morphed, 1u).y - (-0.2f)) < 1.0e-4f &&
			std::abs(ReadPos(*morphed, 2u).y - 0.7f) < 1.0e-4f,
			"VMC blendshapes drive SkinnedMeshRendererComponent morph targets via alias map");

		// Skeleton Head 본 회전 적용 검증
		SkeletonCreateDesc skelDesc{};
		skelDesc.Bones.resize(2);
		skelDesc.Bones[0].Name = L"Root";
		skelDesc.Bones[0].ParentIndex = -1;
		skelDesc.Bones[1].Name = L"AvatarHead";
		skelDesc.Bones[1].ParentIndex = 0;
		Skeleton* skeleton = Skeleton::Create(&skelDesc);

		std::vector<BoneLocalPose> localPose(2);
		applier.ApplyToLocalPose(*skeleton, localPose);
		const f32 rotDot = std::abs(glm::dot(glm::normalize(localPose[1].Rotation), glm::normalize(headRot)));
		ok &= Expect(rotDot > 0.999f, "VMC Head bone rotation applies to mapped Skeleton bone");

		// 추적 끊김(timeout 초과) -> 자동 중립 복귀 검증
		for (int step = 0; step < 40; ++step)
			applier.Update(0.05f, 2.0 + 0.05 * static_cast<f64>(step));
		ok &= Expect(!applier.IsTrackingActive(), "Tracking transitions to inactive after timeout");
		applier.ApplyToSkinnedMesh(skinned);
		ok &= Expect(std::abs(skinned.GetMorphWeight("eyeBlinkLeft")) < 1.0e-3f &&
			std::abs(skinned.GetMorphWeight("jawOpen")) < 1.0e-3f,
			"Blendshape weights smoothly return to neutral (0) after tracking loss");

		// 다중 아바타 격리 검증
		AvatarTrackingApplier applier2(mapCfg);
		ok &= Expect(applier2.GetSmoothedBlendshapes().empty(), "Second AvatarTrackingApplier maintains isolated state");

		// 4. 상반신·팔·손·30손가락 VRoid 별칭 자동 매핑 + 좌우 반전(mirrorLeftRight) 본/표정 스왑 + 다중 번들(4096B 안전 분할) 수신 검증
		{
			SkeletonCreateDesc vroidDesc{};
			vroidDesc.Bones.resize(6);
			vroidDesc.Bones[0].Name = L"J_Bip_C_Hips"; vroidDesc.Bones[0].ParentIndex = -1;
			vroidDesc.Bones[1].Name = L"J_Bip_C_Spine"; vroidDesc.Bones[1].ParentIndex = 0;
			vroidDesc.Bones[2].Name = L"J_Bip_L_UpperArm"; vroidDesc.Bones[2].ParentIndex = 1;
			vroidDesc.Bones[2].LocalTransform = glm::translate(mat4(1.0f), vec3(-0.15f, 0.2f, 0.0f));
			vroidDesc.Bones[3].Name = L"J_Bip_R_UpperArm"; vroidDesc.Bones[3].ParentIndex = 1;
			vroidDesc.Bones[3].LocalTransform = glm::translate(mat4(1.0f), vec3(0.15f, 0.2f, 0.0f));
			vroidDesc.Bones[4].Name = L"J_Bip_L_Index1"; vroidDesc.Bones[4].ParentIndex = 2;
			vroidDesc.Bones[5].Name = L"J_Bip_R_Index1"; vroidDesc.Bones[5].ParentIndex = 3;
			Skeleton* vroidSkel = Skeleton::Create(&vroidDesc);

			HumanoidBoneMap hMap;
			(void)hMap.AutoMapFromSkeleton(*vroidSkel);
			const auto boneAliases = hMap.BuildTrackingBoneAliases(*vroidSkel);
			ok &= Expect(boneAliases.contains("LeftUpperArm") && boneAliases.at("LeftUpperArm") == "J_Bip_L_UpperArm" &&
				boneAliases.contains("LeftIndexProximal") && boneAliases.at("LeftIndexProximal") == "J_Bip_L_Index1" &&
				boneAliases.contains("RightIndexProximal") && boneAliases.at("RightIndexProximal") == "J_Bip_R_Index1",
				"HumanoidBoneMap auto-maps VRoid upper-body arms and finger bones (J_Bip_L/R_Index1)");

			// 다중 번들 송신 (번들 1: 상반신/팔/손가락 본, 번들 2: 표정 52개 + Blend/Apply) -> 단일 Poll에서 병합 수신 확인
			const quat armDown = glm::angleAxis(1.0f, vec3(0.0f, 0.0f, 1.0f));
			std::vector<uint8> dgramBones;
			OscPacket::EncodeBundle({
				{ "/VMC/Ext/OK", { 1 } },
				{ "/VMC/Ext/Bone/Pos", { std::string("LeftUpperArm"), 0.f, 0.f, 0.f, armDown.x, armDown.y, armDown.z, armDown.w } },
				{ "/VMC/Ext/Bone/Pos", { std::string("LeftIndexProximal"), 0.f, 0.f, 0.f, armDown.x, armDown.y, armDown.z, armDown.w } }
			}, 100u, dgramBones);

			std::vector<OscMessage> blendMsgs;
			for (int bi = 0; bi < 52; ++bi)
				blendMsgs.push_back({ "/VMC/Ext/Blend/Val", { "blend_" + std::to_string(bi), 0.25f } });
			blendMsgs.push_back({ "/VMC/Ext/Blend/Val", { std::string("eyeBlinkLeft"), 0.9f } });
			blendMsgs.push_back({ "/VMC/Ext/Blend/Apply", {} });
			std::vector<uint8> dgramBlends;
			OscPacket::EncodeBundle(blendMsgs, 100u, dgramBlends);

			std::size_t s1 = 0u, s2 = 0u;
			(void)sender.SendTo(dgramBones.data(), dgramBones.size(), dst, s1);
			(void)sender.SendTo(dgramBlends.data(), dgramBlends.size(), dst, s2);

			AvatarTrackingFrame multiFrame{};
			bool gotMulti = false;
			for (int attempt = 0; attempt < 20 && !gotMulti; ++attempt)
				gotMulti = receiver.Poll(3.0, multiFrame);

			ok &= Expect(gotMulti && multiFrame.bonePoses.contains("LeftUpperArm") &&
				multiFrame.bonePoses.contains("LeftIndexProximal") && multiFrame.blendshapes.size() >= 53u,
				"VmcTrackingReceiver merges split bone + 52-blendshape UDP bundles cleanly");

			// mirrorLeftRight 활성화 시 LeftUpperArm 입력이 J_Bip_R_UpperArm을 구동하고 eyeBlinkLeft가 eyeBlinkRight로 반전되는지 확인
			AvatarTrackingMappingConfig mirrorCfg{};
			mirrorCfg.boneAliases = boneAliases;
			mirrorCfg.mirrorLeftRight = true;
			mirrorCfg.smoothingAlpha = 1.0f;
			AvatarTrackingApplier mirrorApplier(mirrorCfg);
			ok &= Expect(mirrorApplier.IngestFrame(multiFrame, 3.0), "Mirror applier ingests multi-bundle VMC frame");
			mirrorApplier.Update(1.0f / 60.0f, 3.01);

			std::vector<BoneLocalPose> vroidPose(6);
			mirrorApplier.ApplyToLocalPose(*vroidSkel, vroidPose);
			const quat identityQ(1.0f, 0.0f, 0.0f, 0.0f);
			ok &= Expect(std::abs(glm::dot(vroidPose[2].Rotation, identityQ)) > 0.999f &&
				std::abs(glm::dot(vroidPose[3].Rotation, identityQ)) < 0.95f &&
				mirrorApplier.GetSmoothedBlendshapes().contains("eyeBlinkRight"),
				"mirrorLeftRight swaps LeftUpperArm/eyeBlinkLeft onto RightUpperArm/eyeBlinkRight");

			vroidSkel->Free();
			delete static_cast<Resource*>(vroidSkel);
		}

		skeleton->Free();
		delete static_cast<Resource*>(skeleton);
		faceMesh->Free();
		delete static_cast<Resource*>(faceMesh);
		sender.Close();
		sender.Shutdown();
		receiver.Stop();
	}

	return ok ? 0 : 1;
}
