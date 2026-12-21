#include "Animation.h"
#include "AnimationEvaluator.h"
#include "Mesh.h"
#include "MorphTarget.h"
#include "ReflectionRegistry.h"
#include "SkinnedMeshRendererComponent.h"

#include <archive/JsonArchive.h>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace
{
	using namespace Engine;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[MorphTargetCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[MorphTargetCheck] PASS: " << description << '\n';
		return true;
	}

	Mesh* CreateMorphableTriangleMesh(bool withMorphTargets)
	{
		std::vector<VertexPosition> positions = {
			VertexPosition(vec3(0.0f, 0.0f, 0.0f)),
			VertexPosition(vec3(1.0f, 0.0f, 0.0f)),
			VertexPosition(vec3(0.0f, 1.0f, 0.0f))
		};
		std::vector<VertexMaterial> materials = {
			VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)),
			VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(1.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f)),
			VertexMaterial(vec3(0.0f, 0.0f, 1.0f), vec2(0.0f, 1.0f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec4(1.0f))
		};
		std::vector<uint32> indices = { 0u, 1u, 2u };

		MeshCreateDesc desc{};
		desc.Key = L"MorphTargetCheck_Triangle";
		desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), 3u, static_cast<uint32>(sizeof(VertexPosition)) };
		desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), 3u, static_cast<uint32>(sizeof(VertexMaterial)) };
		desc.IndexData = indices.data();
		desc.IndexCount = 3u;
		desc.IndexStride = sizeof(uint32);
		desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord;

		if (withMorphTargets)
		{
			MorphTargetData smile{};
			smile.name = "mouthSmileLeft";
			smile.deltas.push_back({ 1u, vec3(0.0f, 0.5f, 0.0f), vec3(0.0f, 1.0f, 0.0f), vec3(0.0f) });

			MorphTargetData jaw{};
			jaw.name = "jawOpen";
			jaw.deltas.push_back({ 2u, vec3(0.0f, -0.4f, 0.2f), vec3(0.0f), vec3(0.0f) });
			jaw.deltas.push_back({ 1u, vec3(0.2f, 0.0f, 0.0f), vec3(0.0f), vec3(0.0f) });

			desc.MorphTargets.push_back(std::move(smile));
			desc.MorphTargets.push_back(std::move(jaw));
		}

		return Mesh::Create(&desc);
	}

	vec3 ReadVertexPosition(const Mesh& mesh, uint32 index)
	{
		const auto& raw = mesh.GetRawStreamData(EMeshStream::Position);
		VertexPosition vp{};
		std::memcpy(&vp, raw.data() + static_cast<std::size_t>(index) * sizeof(VertexPosition), sizeof(VertexPosition));
		return vp.position;
	}

	vec3 ReadVertexNormal(const Mesh& mesh, uint32 index)
	{
		const auto& raw = mesh.GetRawStreamData(EMeshStream::Material);
		VertexMaterial vm{};
		std::memcpy(&vm, raw.data() + static_cast<std::size_t>(index) * sizeof(VertexMaterial), sizeof(VertexMaterial));
		return vm.normal;
	}
}

int main()
{
	bool ok = true;

	// 1. 희소 MorphTarget 생성, 조회, 잘못된 정점 인덱스 거부
	Mesh* baseMesh = CreateMorphableTriangleMesh(true);
	ok &= Expect(baseMesh != nullptr && baseMesh->HasMorphTargets() && baseMesh->GetMorphTargetCount() == 2u,
		"Mesh creates and stores 2 sparse morph targets");
	ok &= Expect(baseMesh && baseMesh->FindMorphTargetIndex("mouthSmileLeft") == 0 &&
		baseMesh->FindMorphTargetIndex("jawOpen") == 1 &&
		baseMesh->FindMorphTargetIndex("missing") == -1,
		"FindMorphTargetIndex resolves ARKit/VRM blendshape names accurately");

	{
		std::vector<VertexPosition> positions = { VertexPosition(vec3(0.0f)), VertexPosition(vec3(1.0f, 0.0f, 0.0f)), VertexPosition(vec3(0.0f, 1.0f, 0.0f)) };
		MeshCreateDesc badDesc{};
		badDesc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), 3u, static_cast<uint32>(sizeof(VertexPosition)) };
		MorphTargetData badTarget{};
		badTarget.name = "bad";
		badTarget.deltas.push_back({ 99u, vec3(1.0f, 0.0f, 0.0f), vec3(0.0f), vec3(0.0f) });
		badDesc.MorphTargets.push_back(badTarget);
		Mesh* badMesh = Mesh::Create(&badDesc);
		ok &= Expect(badMesh == nullptr, "Mesh::Create rejects out-of-range morph vertex index");
	}

	// 2. Pre-skinning EvaluateMorphTargets 수학적 정확성(가산 블렌드 + 노멀 재정규화 + 바운드 갱신)
	if (baseMesh)
	{
		const std::vector<f32> weights = { 1.0f, 0.5f };
		std::vector<VertexPosition> outPos;
		std::vector<VertexMaterial> outMat;
		vec3 minB(0.0f), maxB(0.0f);
		ok &= Expect(EvaluateMorphTargets(*baseMesh, weights, outPos, outMat, minB, maxB),
			"EvaluateMorphTargets succeeds");

		// vertex 1: base(1,0,0) + 1.0*(0,0.5,0) + 0.5*(0.2,0,0) = (1.1, 0.5, 0)
		ok &= Expect(glm::length(outPos[1].position - vec3(1.1f, 0.5f, 0.0f)) < 1.0e-5f,
			"Multi-target additive vertex delta matches exact math");
		// vertex 2: base(0,1,0) + 0.5*(0,-0.4,0.2) = (0, 0.8, 0.1)
		ok &= Expect(glm::length(outPos[2].position - vec3(0.0f, 0.8f, 0.1f)) < 1.0e-5f,
			"Second sparse morph target moves vertex 2 cleanly");
		// vertex 1 normal: normalize((0,0,1) + (0,1,0)) = (0, 0.7071, 0.7071)
		ok &= Expect(std::abs(glm::length(outMat[1].normal) - 1.0f) < 1.0e-5f && outMat[1].normal.y > 0.7f,
			"Morphed vertex normal is re-normalized");
		ok &= Expect(std::abs(maxB.x - 1.1f) < 1.0e-5f && std::abs(maxB.z - 0.1f) < 1.0e-5f,
			"Morphed tight bounding box reflects displaced vertices");
	}

	// 3. 엔티티별 독립 인스턴스 격리 (공유 baseMesh 원본 비변조 + 0 복원)
	if (baseMesh)
	{
		SkinnedMeshRendererComponent compA;
		SkinnedMeshRendererComponent compB;
		compA.SetMorphWeight("mouthSmileLeft", 1.0f);
		compB.SetMorphWeight("jawOpen", 1.0f);

		Mesh* meshA = compA.morphRuntime.Resolve(baseMesh, compA.morphWeights);
		Mesh* meshB = compB.morphRuntime.Resolve(baseMesh, compB.morphWeights);

		ok &= Expect(meshA != nullptr && meshA != baseMesh && meshB != nullptr && meshB != baseMesh && meshA != meshB,
			"Two entities sharing one Mesh get isolated runtime morphed meshes");
		ok &= Expect(glm::length(ReadVertexPosition(*baseMesh, 1u) - vec3(1.0f, 0.0f, 0.0f)) < 1.0e-5f,
			"Shared base Mesh raw vertex data remains untouched");
		ok &= Expect(glm::length(ReadVertexPosition(*meshA, 1u) - vec3(1.0f, 0.5f, 0.0f)) < 1.0e-5f,
			"Entity A reflects mouthSmileLeft=1.0");
		ok &= Expect(glm::length(ReadVertexPosition(*meshB, 2u) - vec3(0.0f, 0.6f, 0.2f)) < 1.0e-5f,
			"Entity B reflects jawOpen=1.0");
		ok &= Expect(ReadVertexNormal(*meshA, 1u).y > 0.7f && ReadVertexNormal(*baseMesh, 1u).y < 1.0e-5f,
			"Normal update applies only to morphed instance");

		// 제자리 갱신(In-Place): 같은 포인터 재사용 확인
		compA.SetMorphWeight("mouthSmileLeft", 0.5f);
		Mesh* meshA2 = compA.morphRuntime.Resolve(baseMesh, compA.morphWeights);
		ok &= Expect(meshA2 == meshA && glm::length(ReadVertexPosition(*meshA2, 1u) - vec3(1.0f, 0.25f, 0.0f)) < 1.0e-5f,
			"Subsequent weight change updates morphed mesh in-place without reallocation");

		// 0 복원 시 원본 공유 메시로 복귀
		compA.ClearMorphWeights();
		Mesh* meshA0 = compA.morphRuntime.Resolve(baseMesh, compA.morphWeights);
		ok &= Expect(meshA0 == baseMesh, "Zero morph weights fall back to shared base Mesh");
	}

	// 4. Animation MorphAnimationTrack 보간 및 컴포넌트 오버라이드 우선순위 검증
	if (baseMesh)
	{
		AnimationCreateDesc animDesc{};
		animDesc.Key = L"MorphCheck_Anim";
		animDesc.Name = L"Blink";
		animDesc.Duration = 2.0;
		animDesc.TicksPerSecond = 1.0;

		MorphAnimationTrack track{};
		track.TargetMorphName = "mouthSmileLeft";
		ScalarKeyframe k0{}; k0.Time = 0.0; k0.Value = 0.0f;
		ScalarKeyframe k1{}; k1.Time = 1.0; k1.Value = 1.0f;
		ScalarKeyframe k2{}; k2.Time = 2.0; k2.Value = 0.0f;
		track.WeightKeyframes = { k0, k1, k2 };
		animDesc.MorphTracks.push_back(std::move(track));

		Animation* anim = Animation::Create(&animDesc);
		ok &= Expect(anim != nullptr && anim->HasMorphTracks(), "Animation stores MorphAnimationTrack");

		std::unordered_map<std::string, f32> evalWeights;
		AnimationEvaluator::EvaluateMorphWeights(*anim, 0.5f, evalWeights, true);
		ok &= Expect(evalWeights.contains("mouthSmileLeft") && std::abs(evalWeights["mouthSmileLeft"] - 0.5f) < 1.0e-5f,
			"EvaluateMorphWeights interpolates keyframe weight at t=0.5s -> 0.5");

		SkinnedMeshRendererComponent comp;
		Mesh* animMesh = comp.morphRuntime.Resolve(baseMesh, comp.morphWeights, &evalWeights);
		ok &= Expect(animMesh != baseMesh && glm::length(ReadVertexPosition(*animMesh, 1u) - vec3(1.0f, 0.25f, 0.0f)) < 1.0e-5f,
			"Animated morph track drives runtime morphed mesh");

		anim->Free();
		delete static_cast<Resource*>(anim);
	}

	// 5. JsonArchive 직렬화/역직렬화 라운드트립 (m_MorphTargets 보존 및 구버전 호환)
	if (baseMesh)
	{
		const bool createdReg = (Engine::ReflectionRegistry::Create() != nullptr);
		archive::JsonArchive writeAr;
		std::string serialized;
		const auto writeRes = baseMesh->WriteArchive(writeAr);
		ok &= Expect(static_cast<bool>(writeRes) && static_cast<bool>(writeAr.ToJson(serialized)),
			"Mesh with MorphTargets writes to JsonArchive");

		archive::JsonArchive readAr;
		ok &= Expect(static_cast<bool>(readAr.Parse(serialized)), "Serialized Mesh JSON parses cleanly");

		Mesh* loadedMesh = CreateMorphableTriangleMesh(false);
		ok &= Expect(loadedMesh != nullptr && !loadedMesh->HasMorphTargets(), "Empty target mesh has 0 morph targets before load");
		if (loadedMesh)
		{
			const auto readRes = loadedMesh->ReadArchive(readAr);
			ok &= Expect(static_cast<bool>(readRes) && loadedMesh->GetMorphTargetCount() == 2u &&
				loadedMesh->FindMorphTargetIndex("mouthSmileLeft") == 0 &&
				loadedMesh->FindMorphTargetIndex("jawOpen") == 1 &&
				loadedMesh->GetMorphTargets()[0].deltas.size() == 1u,
				"Mesh::ReadArchive restores sparse MorphTargets accurately");
			loadedMesh->Free();
			delete static_cast<Resource*>(loadedMesh);
		}
		if (createdReg) Engine::ReflectionRegistry::Destroy();
	}

	if (baseMesh)
	{
		baseMesh->Free();
		delete static_cast<Resource*>(baseMesh);
	}

	return ok ? 0 : 1;
}
