#include "MorphTarget.h"
#include "Mesh.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace Engine
{
	namespace
	{
		constexpr f32 kWeightEpsilon = 1.0e-5f;

		vec3 SafeNormalize(const vec3& v, const vec3& fallback)
		{
			const f32 lenSq = glm::dot(v, v);
			if (!std::isfinite(lenSq) || lenSq <= 1.0e-10f)
				return fallback;
			return v / std::sqrt(lenSq);
		}
	}

	bool EvaluateMorphTargets(
		const Mesh& sourceMesh,
		std::span<const f32> weights,
		std::vector<VertexPosition>& outPositions,
		std::vector<VertexMaterial>& outMaterials,
		vec3& outBoundsMin,
		vec3& outBoundsMax)
	{
		const uint32 vertexCount = sourceMesh.GetVertexCount();
		if (vertexCount == 0u) return false;
		if (sourceMesh.GetStreamStride(EMeshStream::Position) != sizeof(VertexPosition)) return false;

		const auto& rawPos = sourceMesh.GetRawStreamData(EMeshStream::Position);
		if (rawPos.size() != static_cast<std::size_t>(vertexCount) * sizeof(VertexPosition)) return false;

		outPositions.resize(vertexCount);
		std::memcpy(outPositions.data(), rawPos.data(), rawPos.size());

		const bool hasMaterials =
			sourceMesh.GetStreamCount(EMeshStream::Material) == vertexCount &&
			sourceMesh.GetStreamStride(EMeshStream::Material) == sizeof(VertexMaterial) &&
			sourceMesh.GetRawStreamData(EMeshStream::Material).size() == static_cast<std::size_t>(vertexCount) * sizeof(VertexMaterial);
		if (hasMaterials)
		{
			const auto& rawMat = sourceMesh.GetRawStreamData(EMeshStream::Material);
			outMaterials.resize(vertexCount);
			std::memcpy(outMaterials.data(), rawMat.data(), rawMat.size());
		}
		else
		{
			outMaterials.clear();
		}

		const auto& targets = sourceMesh.GetMorphTargets();
		const std::size_t targetCount = std::min(targets.size(), weights.size());
		std::vector<uint8> touchedNormal;
		if (hasMaterials) touchedNormal.assign(vertexCount, 0u);

		for (std::size_t t = 0; t < targetCount; ++t)
		{
			const f32 w = weights[t];
			if (!std::isfinite(w) || std::abs(w) <= kWeightEpsilon)
				continue;

			for (const auto& delta : targets[t].deltas)
			{
				if (delta.vertexIndex >= vertexCount)
					continue;
				outPositions[delta.vertexIndex].position += delta.positionDelta * w;
				if (hasMaterials)
				{
					const bool hasNorm = glm::dot(delta.normalDelta, delta.normalDelta) > 1.0e-12f;
					const bool hasTan = glm::dot(delta.tangentDelta, delta.tangentDelta) > 1.0e-12f;
					if (hasNorm || hasTan)
					{
						outMaterials[delta.vertexIndex].normal += delta.normalDelta * w;
						outMaterials[delta.vertexIndex].tangent += delta.tangentDelta * w;
						touchedNormal[delta.vertexIndex] = 1u;
					}
				}
			}
		}

		vec3 minBound(FLT_MAX);
		vec3 maxBound(-FLT_MAX);
		for (uint32 i = 0; i < vertexCount; ++i)
		{
			const vec3& p = outPositions[i].position;
			minBound = glm::min(minBound, p);
			maxBound = glm::max(maxBound, p);

			if (hasMaterials && touchedNormal[i] != 0u)
			{
				outMaterials[i].normal = SafeNormalize(outMaterials[i].normal, vec3(0.0f, 1.0f, 0.0f));
				if (glm::dot(outMaterials[i].tangent, outMaterials[i].tangent) > 1.0e-12f)
				{
					// Gram-Schmidt로 변형된 노멀에 수직인 탄젠트 재정렬
					const vec3 n = outMaterials[i].normal;
					const vec3 orthoT = outMaterials[i].tangent - n * glm::dot(n, outMaterials[i].tangent);
					outMaterials[i].tangent = SafeNormalize(orthoT, outMaterials[i].tangent);
				}
			}
		}

		outBoundsMin = minBound;
		outBoundsMax = maxBound;
		return true;
	}

	void MorphMeshRuntimeState::Reset()
	{
		if (morphedMesh)
		{
			retiredMeshes.push_back(std::move(morphedMesh));
			while (retiredMeshes.size() > 4u)
				retiredMeshes.pop_front();
		}
		sourceMesh = nullptr;
		sourceGeometryVersion = 0u;
		appliedWeights.clear();
		scratchPositions.clear();
		scratchMaterials.clear();
	}

	Mesh* MorphMeshRuntimeState::Resolve(
		Mesh* baseMesh,
		const std::unordered_map<std::string, f32>& overrideWeights,
		const std::unordered_map<std::string, f32>* animatedWeights)
	{
		if (!baseMesh || !baseMesh->HasMorphTargets())
		{
			if (morphedMesh) Reset();
			return baseMesh;
		}

		const auto& targets = baseMesh->GetMorphTargets();
		const std::size_t targetCount = targets.size();
		std::vector<f32> resolvedWeights(targetCount, 0.0f);
		bool anyNonZero = false;

		for (std::size_t i = 0; i < targetCount; ++i)
		{
			f32 w = 0.0f;
			if (const auto itOv = overrideWeights.find(targets[i].name); itOv != overrideWeights.end())
			{
				w = itOv->second;
			}
			else if (animatedWeights)
			{
				if (const auto itAnim = animatedWeights->find(targets[i].name); itAnim != animatedWeights->end())
					w = itAnim->second;
			}
			if (std::isfinite(w))
			{
				resolvedWeights[i] = std::clamp(w, -2.0f, 2.0f);
				if (std::abs(resolvedWeights[i]) > kWeightEpsilon)
					anyNonZero = true;
			}
		}

		// 모든 가중치가 0이면 원본 공유 메시를 반환하되, 직전 프레임 RenderThread/GPU가
		// 참조 중일 수 있는 morphedMesh는 즉시 해제하지 않고 유지(재사용)해 UAF 크래시를 방지한다.
		if (!anyNonZero)
		{
			appliedWeights.clear();
			return baseMesh;
		}

		const uint64 srcVersion = baseMesh->GetGeometryVersion();
		const bool sourceChanged = !morphedMesh || sourceMesh != baseMesh || sourceGeometryVersion != srcVersion;
		bool weightsChanged = sourceChanged || appliedWeights.size() != targetCount;
		if (!weightsChanged)
		{
			for (std::size_t i = 0; i < targetCount; ++i)
			{
				if (std::abs(appliedWeights[i] - resolvedWeights[i]) > kWeightEpsilon)
				{
					weightsChanged = true;
					break;
				}
			}
		}

		if (!weightsChanged)
			return morphedMesh.get();

		vec3 boundsMin(0.0f);
		vec3 boundsMax(0.0f);
		if (!EvaluateMorphTargets(*baseMesh, resolvedWeights, scratchPositions, scratchMaterials, boundsMin, boundsMax))
			return baseMesh;

		const uint32 vertexCount = static_cast<uint32>(scratchPositions.size());

		if (sourceChanged)
		{
			if (morphedMesh)
			{
				retiredMeshes.push_back(std::move(morphedMesh));
				while (retiredMeshes.size() > 4u)
					retiredMeshes.pop_front();
			}
			MeshCreateDesc desc{};
			desc.Streams[static_cast<uint32>(EMeshStream::Position)] = {
				scratchPositions.data(), vertexCount, static_cast<uint32>(sizeof(VertexPosition))
			};
			if (scratchMaterials.size() == vertexCount)
			{
				desc.Streams[static_cast<uint32>(EMeshStream::Material)] = {
					scratchMaterials.data(), vertexCount, static_cast<uint32>(sizeof(VertexMaterial))
				};
			}
			const auto& rawSkin = baseMesh->GetRawStreamData(EMeshStream::SkinData);
			const uint32 skinCount = baseMesh->GetStreamCount(EMeshStream::SkinData);
			const uint32 skinStride = baseMesh->GetStreamStride(EMeshStream::SkinData);
			if (!rawSkin.empty() && skinCount > 0u && skinStride > 0u)
			{
				desc.Streams[static_cast<uint32>(EMeshStream::SkinData)] = {
					const_cast<uint8*>(rawSkin.data()), skinCount, skinStride
				};
			}

			const auto& rawIndices = baseMesh->GetRawIndexData();
			if (!rawIndices.empty() && baseMesh->GetIndexCount() > 0u && baseMesh->GetIndexStride() > 0u)
			{
				desc.IndexData = const_cast<uint8*>(rawIndices.data());
				desc.IndexCount = baseMesh->GetIndexCount();
				desc.IndexStride = baseMesh->GetIndexStride();
			}

			desc.SkinBindingSignature = baseMesh->GetSkinBindingSignature();
			desc.BoundingBoxMin = boundsMin;
			desc.BoundingBoxMax = boundsMax;
			desc.Flags = EMeshFlag::Dynamic | EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal |
				EMeshFlag::HasTexCoord | EMeshFlag::HasTangent | EMeshFlag::HasBinormal | EMeshFlag::HasColor;

			Mesh* created = Mesh::Create(&desc);
			if (!created) return baseMesh;

			morphedMesh = std::shared_ptr<Mesh>(created, [](Mesh* value)
			{
				value->Free();
				delete static_cast<Resource*>(value);
			});
			sourceMesh = baseMesh;
			sourceGeometryVersion = srcVersion;
		}
		else
		{
			(void)morphedMesh->UpdateStreamBufferInPlace(
				EMeshStream::Position, scratchPositions.data(), vertexCount, static_cast<uint32>(sizeof(VertexPosition)));
			if (scratchMaterials.size() == vertexCount)
			{
				(void)morphedMesh->UpdateStreamBufferInPlace(
					EMeshStream::Material, scratchMaterials.data(), vertexCount, static_cast<uint32>(sizeof(VertexMaterial)));
			}
		}

		appliedWeights = std::move(resolvedWeights);
		return morphedMesh.get();
	}
}
