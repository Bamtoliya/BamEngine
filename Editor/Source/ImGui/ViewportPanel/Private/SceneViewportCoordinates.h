#pragma once

#include <glm/glm.hpp>
#include <imgui.h>
#include <cmath>
#include <limits>

namespace Editor
{
	inline bool WorldToViewportScreen(const glm::vec3& worldPos, const glm::mat4& viewProj,
		const ImVec2& imageScreenPos, const ImVec2& imageSize, ImVec2& outScreenPos)
	{
		if (!std::isfinite(imageSize.x) || !std::isfinite(imageSize.y) ||
			imageSize.x <= 0.0f || imageSize.y <= 0.0f)
			return false;

		const glm::vec4 clip = viewProj * glm::vec4(worldPos, 1.0f);
		if (!std::isfinite(clip.x) || !std::isfinite(clip.y) ||
			!std::isfinite(clip.z) || !std::isfinite(clip.w) || clip.w <= 0.000001f)
			return false;

		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		if (ndc.z < 0.0f || ndc.z > 1.0f ||
			ndc.x < -1.0f || ndc.x > 1.0f || ndc.y < -1.0f || ndc.y > 1.0f)
			return false;

		const ImVec2 candidate(
			imageScreenPos.x + (ndc.x * 0.5f + 0.5f) * imageSize.x,
			imageScreenPos.y + (0.5f - ndc.y * 0.5f) * imageSize.y);

		if (!std::isfinite(candidate.x) || !std::isfinite(candidate.y))
			return false;

		outScreenPos = candidate;
		return true;
	}

	inline bool TryTransformLocalPoint(const glm::dmat4& matrix, const glm::vec3& position, glm::vec3& result)
	{
		const glm::dvec4 transformed = matrix * glm::dvec4(position, 1.0);
		const double limit = static_cast<double>((std::numeric_limits<float>::max)());

		if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y) || !std::isfinite(transformed.z) ||
			std::abs(transformed.x) > limit || std::abs(transformed.y) > limit || std::abs(transformed.z) > limit)
			return false;

		result = glm::vec3(transformed);
		return true;
	}
}
