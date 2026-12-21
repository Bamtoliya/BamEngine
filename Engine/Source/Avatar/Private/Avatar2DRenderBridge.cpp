#include "Avatar2DRenderBridge.h"

#include <algorithm>
#include <cmath>

namespace Engine::Avatar
{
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

		outCommands.reserve(evaluatedParts.size());
		for (std::size_t partIdx = 0; partIdx < evaluatedParts.size(); ++partIdx)
		{
			const auto& part = evaluatedParts[partIdx];
			if (part.deformedVertices.empty() || part.indices.size() < 3u || part.uvs.size() != part.deformedVertices.size())
				continue;

			Texture* tex = resolveTexture ? resolveTexture(part.texturePath) : nullptr;
			DynamicGeometryDrawCommand cmd{};
			cmd.texture = tex;
			cmd.material = material;
			cmd.topology = ETopology::TriangleList;
			cmd.color = vec4(tintColor.r, tintColor.g, tintColor.b, std::clamp(tintColor.a * part.opacity, 0.0f, 1.0f));
			cmd.pickingId = pickingId;

			const std::size_t triVertexCount = (part.indices.size() / 3u) * 3u;
			cmd.positions.reserve(triVertexCount);
			cmd.attributes.reserve(triVertexCount);

			// drawOrder 정렬 순서에 맞춰 미세 Z 오프셋을 주어 앞 파츠가 뒤에 가리지 않게 한다(LH -Z가 카메라 방향).
			const f32 localZ = -safeZStep * static_cast<f32>(partIdx);
			for (std::size_t k = 0; k < triVertexCount; ++k)
			{
				const uint32 vi = part.indices[k];
				if (vi >= part.deformedVertices.size()) continue;
				const vec2 p2 = part.deformedVertices[vi] * safeScale;
				const vec4 worldPos = worldMatrix * vec4(p2.x, p2.y, localZ, 1.0f);
				cmd.positions.emplace_back(vec3(worldPos));
				cmd.attributes.emplace_back(worldNormal, part.uvs[vi], worldTangent, worldBinormal, vec4(1.0f));
			}

			if (cmd.positions.size() >= 3u)
				outCommands.push_back(std::move(cmd));
		}
	}
}
