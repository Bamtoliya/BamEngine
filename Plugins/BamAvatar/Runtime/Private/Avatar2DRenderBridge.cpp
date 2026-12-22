#include "Avatar2DRenderBridge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace Engine::Avatar
{
	namespace
	{
		struct ClipVertex2D
		{
			vec2 pos = vec2(0.0f);
			vec2 uv = vec2(0.0f);
		};

		using ClipTriangle2D = std::array<ClipVertex2D, 3>;

		struct Aabb2D
		{
			vec2 minPt = vec2(0.0f);
			vec2 maxPt = vec2(0.0f);
		};

		Aabb2D ComputeTriangleAabb(const ClipTriangle2D& tri)
		{
			Aabb2D box{};
			box.minPt = glm::min(glm::min(tri[0].pos, tri[1].pos), tri[2].pos);
			box.maxPt = glm::max(glm::max(tri[0].pos, tri[1].pos), tri[2].pos);
			return box;
		}

		bool OverlapsAabb(const Aabb2D& a, const Aabb2D& b)
		{
			constexpr f32 kEps = 1.0e-5f;
			return !(a.maxPt.x < b.minPt.x - kEps || a.minPt.x > b.maxPt.x + kEps ||
				a.maxPt.y < b.minPt.y - kEps || a.minPt.y > b.maxPt.y + kEps);
		}

		f32 SignedTwiceArea(const vec2& a, const vec2& b, const vec2& c)
		{
			return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
		}

		// 볼록 삼각형 subjectTri를 반시계 정렬된 마스크 삼각형 maskTri에 대해 Sutherland-Hodgman으로 정밀 절단한다.
		void ClipTriangleAgainstMaskTriangle2D(
			const ClipTriangle2D& subjectTri,
			const ClipTriangle2D& maskTri,
			std::vector<ClipTriangle2D>& outClippedTris)
		{
			const f32 maskArea2 = SignedTwiceArea(maskTri[0].pos, maskTri[1].pos, maskTri[2].pos);
			if (!std::isfinite(maskArea2) || std::abs(maskArea2) <= 1.0e-8f)
				return;

			vec2 clipPts[3] = { maskTri[0].pos, maskTri[1].pos, maskTri[2].pos };
			if (maskArea2 < 0.0f)
				std::swap(clipPts[1], clipPts[2]); // 항상 CCW 반평면(왼쪽이 내부)으로 정규화

			std::array<ClipVertex2D, 12> bufA{};
			std::array<ClipVertex2D, 12> bufB{};
			std::size_t countA = 3u;
			bufA[0] = subjectTri[0];
			bufA[1] = subjectTri[1];
			bufA[2] = subjectTri[2];

			constexpr f32 kInsideEps = -1.0e-6f;
			for (int edge = 0; edge < 3; ++edge)
			{
				const vec2 edgeA = clipPts[edge];
				const vec2 edgeB = clipPts[(edge + 1) % 3];
				const vec2 edgeDir = edgeB - edgeA;

				auto signedDist = [&](const vec2& p) -> f32
				{
					return edgeDir.x * (p.y - edgeA.y) - edgeDir.y * (p.x - edgeA.x);
				};

				std::size_t countB = 0u;
				ClipVertex2D prev = bufA[countA - 1u];
				f32 dPrev = signedDist(prev.pos);
				bool inPrev = (dPrev >= kInsideEps);

				for (std::size_t i = 0u; i < countA; ++i)
				{
					const ClipVertex2D curr = bufA[i];
					const f32 dCurr = signedDist(curr.pos);
					const bool inCurr = (dCurr >= kInsideEps);

					if (inPrev != inCurr)
					{
						const f32 denom = dPrev - dCurr;
						const f32 t = (std::abs(denom) > 1.0e-12f) ? std::clamp(dPrev / denom, 0.0f, 1.0f) : 0.5f;
						if (countB < bufB.size())
						{
							bufB[countB++] = ClipVertex2D{
								glm::mix(prev.pos, curr.pos, t),
								glm::mix(prev.uv, curr.uv, t)
							};
						}
					}
					if (inCurr && countB < bufB.size())
					{
						bufB[countB++] = curr;
					}

					prev = curr;
					dPrev = dCurr;
					inPrev = inCurr;
				}

				if (countB < 3u)
					return;
				bufA = bufB;
				countA = countB;
			}

			const bool origCcw = SignedTwiceArea(subjectTri[0].pos, subjectTri[1].pos, subjectTri[2].pos) >= 0.0f;
			for (std::size_t i = 1u; i + 1u < countA; ++i)
			{
				ClipTriangle2D tri = { bufA[0], bufA[i], bufA[i + 1u] };
				const f32 area2 = SignedTwiceArea(tri[0].pos, tri[1].pos, tri[2].pos);
				if (!std::isfinite(area2) || std::abs(area2) <= 1.0e-8f)
					continue;
				if ((area2 >= 0.0f) != origCcw)
					std::swap(tri[1], tri[2]);
				outClippedTris.push_back(tri);
			}
		}

		void ExtractPartRawTriangles(const Avatar2DEvaluatedPart& part, std::vector<ClipTriangle2D>& outTris)
		{
			outTris.clear();
			if (part.deformedVertices.empty() || part.indices.size() < 3u || part.uvs.size() != part.deformedVertices.size())
				return;

			const std::size_t triCount = part.indices.size() / 3u;
			outTris.reserve(triCount);
			for (std::size_t t = 0u; t < triCount; ++t)
			{
				const uint32 i0 = part.indices[t * 3u + 0u];
				const uint32 i1 = part.indices[t * 3u + 1u];
				const uint32 i2 = part.indices[t * 3u + 2u];
				if (i0 >= part.deformedVertices.size() || i1 >= part.deformedVertices.size() || i2 >= part.deformedVertices.size())
					continue;
				const ClipTriangle2D tri = {
					ClipVertex2D{ part.deformedVertices[i0], part.uvs[i0] },
					ClipVertex2D{ part.deformedVertices[i1], part.uvs[i1] },
					ClipVertex2D{ part.deformedVertices[i2], part.uvs[i2] }
				};
				if (std::abs(SignedTwiceArea(tri[0].pos, tri[1].pos, tri[2].pos)) > 1.0e-8f)
					outTris.push_back(tri);
			}
		}
	}

	void BuildAvatar2DDrawCommands(
		const std::vector<Avatar2DEvaluatedPart>& evaluatedParts,
		const mat4& worldMatrix,
		f32 scale,
		const vec4& tintColor,
		MaterialInterface* material,
		const Avatar2DTextureResolver& resolveTexture,
		uint32 pickingId,
		std::vector<DynamicGeometryDrawCommand>& outCommands,
		f32 zStepPerPart)
	{
		outCommands.clear();
		if (evaluatedParts.empty()) return;

		const f32 safeScale = (std::isfinite(scale) && scale > 1.0e-4f) ? scale : 1.0f;
		const f32 safeZStep = std::isfinite(zStepPerPart) ? zStepPerPart : 0.001f;
		const vec3 worldNormal = glm::normalize(mat3(worldMatrix) * vec3(0.0f, 0.0f, -1.0f));
		const vec3 worldTangent = glm::normalize(mat3(worldMatrix) * vec3(1.0f, 0.0f, 0.0f));
		const vec3 worldBinormal = glm::normalize(mat3(worldMatrix) * vec3(0.0f, 1.0f, 0.0f));

		std::unordered_map<std::string_view, std::size_t> partIndexById;
		partIndexById.reserve(evaluatedParts.size());
		for (std::size_t i = 0u; i < evaluatedParts.size(); ++i)
		{
			if (!evaluatedParts[i].id.empty() && !partIndexById.contains(evaluatedParts[i].id))
				partIndexById.emplace(evaluatedParts[i].id, i);
		}

		// 다단계(중첩) 클리핑 마스크를 메모이제이션 및 순환 참조 방어(depth <= 8)와 함께 평가
		enum class EClipEvalState : uint8 { Unvisited = 0, Visiting, Ready };
		std::vector<EClipEvalState> evalStates(evaluatedParts.size(), EClipEvalState::Unvisited);
		std::vector<std::vector<ClipTriangle2D>> resolvedPartTris(evaluatedParts.size());

		auto resolvePartTriangles = [&](auto& self, std::size_t idx, uint32 depth) -> const std::vector<ClipTriangle2D>&
		{
			static const std::vector<ClipTriangle2D> kEmpty;
			if (idx >= evaluatedParts.size() || depth > 8u)
				return kEmpty;
			if (evalStates[idx] == EClipEvalState::Ready)
				return resolvedPartTris[idx];
			if (evalStates[idx] == EClipEvalState::Visiting)
				return kEmpty; // 순환 마스크 체인 안전 차단

			evalStates[idx] = EClipEvalState::Visiting;
			const auto& part = evaluatedParts[idx];
			std::vector<ClipTriangle2D> subjectTris;
			ExtractPartRawTriangles(part, subjectTris);

			if (part.clippingMaskPartId.empty() || part.clippingMaskPartId == part.id)
			{
				resolvedPartTris[idx] = std::move(subjectTris);
			}
			else if (const auto itMask = partIndexById.find(part.clippingMaskPartId); itMask != partIndexById.end())
			{
				const auto& maskTris = self(self, itMask->second, depth + 1u);
				if (!subjectTris.empty() && !maskTris.empty())
				{
					std::vector<Aabb2D> maskBoxes;
					maskBoxes.reserve(maskTris.size());
					for (const auto& mt : maskTris)
						maskBoxes.push_back(ComputeTriangleAabb(mt));

					std::vector<ClipTriangle2D> clipped;
					clipped.reserve(subjectTris.size() * 2u);
					for (const auto& st : subjectTris)
					{
						const Aabb2D sBox = ComputeTriangleAabb(st);
						for (std::size_t m = 0u; m < maskTris.size(); ++m)
						{
							if (!OverlapsAabb(sBox, maskBoxes[m]))
								continue;
							ClipTriangleAgainstMaskTriangle2D(st, maskTris[m], clipped);
						}
					}
					resolvedPartTris[idx] = std::move(clipped);
				}
			}
			// 마스크 파츠가 숨김(visible=false / opacity=0)되어 evaluatedParts에 없으면 자식도 완전히 마스킹(빈 삼각형)된다.

			evalStates[idx] = EClipEvalState::Ready;
			return resolvedPartTris[idx];
		};

		outCommands.reserve(evaluatedParts.size());
		for (std::size_t partIdx = 0u; partIdx < evaluatedParts.size(); ++partIdx)
		{
			const auto& part = evaluatedParts[partIdx];
			const auto& tris = resolvePartTriangles(resolvePartTriangles, partIdx, 0u);
			if (tris.empty())
				continue;

			Texture* tex = resolveTexture ? resolveTexture(part.texturePath) : nullptr;
			DynamicGeometryDrawCommand cmd{};
			cmd.texture = tex;
			cmd.material = material;
			cmd.topology = ETopology::TriangleList;
			cmd.color = vec4(tintColor.r, tintColor.g, tintColor.b, std::clamp(tintColor.a * part.opacity, 0.0f, 1.0f));
			cmd.pickingId = pickingId;

			const std::size_t vertexCount = tris.size() * 3u;
			cmd.positions.reserve(vertexCount);
			cmd.attributes.reserve(vertexCount);

			// drawOrder 정렬 순서에 맞춰 미세 Z 오프셋을 주어 앞 파츠가 뒤에 가리지 않게 한다(LH -Z가 카메라 방향).
			const f32 localZ = -safeZStep * static_cast<f32>(partIdx);
			for (const auto& tri : tris)
			{
				for (const auto& v : tri)
				{
					const vec2 p2 = v.pos * safeScale;
					const vec4 worldPos = worldMatrix * vec4(p2.x, p2.y, localZ, 1.0f);
					cmd.positions.emplace_back(vec3(worldPos));
					cmd.attributes.emplace_back(worldNormal, v.uv, worldTangent, worldBinormal, vec4(1.0f));
				}
			}

			if (cmd.positions.size() >= 3u)
				outCommands.push_back(std::move(cmd));
		}
	}
}
