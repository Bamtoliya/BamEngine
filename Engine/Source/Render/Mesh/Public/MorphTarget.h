#pragma once

#include "Engine_API.h"
#include "ReflectionMacro.h"
#include "Types.h"
#include "Vertex.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
	class Mesh;

	// Morph Target(Blendshape)의 정점 1개 변위 (희소 저장 — 영변위 정점 제외).
	STRUCT()
	struct ENGINE_API MorphVertexDelta
	{
		REFLECT_BODY()

		PROPERTY()
		uint32 vertexIndex = 0u;

		PROPERTY()
		vec3 positionDelta = vec3(0.0f);

		PROPERTY()
		vec3 normalDelta = vec3(0.0f);

		PROPERTY(ALLOW_MISSING)
		vec3 tangentDelta = vec3(0.0f);

		bool operator==(const MorphVertexDelta& other) const = default;
	};

	// 표정·체형 변형 타깃 1개 (예: ARKit 52 / VRM 1.0 블렌드쉐이프 이름 + 희소 정점 델타).
	STRUCT()
	struct ENGINE_API MorphTargetData
	{
		REFLECT_BODY()

		PROPERTY()
		std::string name;

		PROPERTY()
		std::vector<MorphVertexDelta> deltas;

		bool operator==(const MorphTargetData& other) const = default;
	};

	// Pre-skinning CPU 희소 모프 평가: Base Position/Material 스트림에 가중 델타를 누적하고
	// 변형된 법선/탄젠트를 재정규화하여 스키닝 이전 정점과 바운드를 계산한다.
	ENGINE_API bool EvaluateMorphTargets(
		const Mesh& sourceMesh,
		std::span<const f32> weights,
		std::vector<VertexPosition>& outPositions,
		std::vector<VertexMaterial>& outMaterials,
		vec3& outBoundsMin,
		vec3& outBoundsMax);

	// 공유 원본 Mesh 자산을 변조하지 않고 엔티티별 동적 모프 메시를 유지·제자리 갱신하는 런타임 캐시.
	struct ENGINE_API MorphMeshRuntimeState
	{
		std::shared_ptr<Mesh> morphedMesh;
		std::deque<std::shared_ptr<Mesh>> retiredMeshes;
		const Mesh* sourceMesh = nullptr;
		uint64 sourceGeometryVersion = 0u;
		std::vector<f32> appliedWeights;
		std::vector<VertexPosition> scratchPositions;
		std::vector<VertexMaterial> scratchMaterials;

		void Reset();

		// 가중치가 모두 0이면 원본 Mesh를 그대로 반환하고, 비영 가중치가 있으면
		// 엔티티 전용 동적 Mesh를 UpdateStreamBufferInPlace로 갱신해 반환한다.
		Mesh* Resolve(
			Mesh* baseMesh,
			const std::unordered_map<std::string, f32>& overrideWeights,
			const std::unordered_map<std::string, f32>* animatedWeights = nullptr);
	};
}
