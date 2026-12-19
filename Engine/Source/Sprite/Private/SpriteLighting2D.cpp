#include "SpriteLighting2D.h"
#include "MathUtil.h"
#include <algorithm>
#include <cmath>

namespace Engine
{
	namespace
	{
		constexpr f32 kEpsilon = 1e-6f;
		constexpr f32 kEpsilonSq = 1e-12f;

		[[nodiscard]] vec3 NormalizeOrFallback(const vec3& v, const vec3& fallback) noexcept
		{
			if (!IsFinite(v)) return fallback;
			const f32 lenSq = glm::dot(v, v);
			if (!IsFinite(lenSq) || lenSq <= kEpsilonSq) return fallback;
			return v / std::sqrt(lenSq);
		}

		[[nodiscard]] f32 Cross2D(const vec2& a, const vec2& b) noexcept
		{
			return a.x * b.y - a.y * b.x;
		}

		[[nodiscard]] bool PointOnSegment2D(const vec2& p, const vec2& a, const vec2& b) noexcept
		{
			const f32 minX = glm::min(a.x, b.x) - kEpsilon;
			const f32 maxX = glm::max(a.x, b.x) + kEpsilon;
			const f32 minY = glm::min(a.y, b.y) - kEpsilon;
			const f32 maxY = glm::max(a.y, b.y) + kEpsilon;
			if (p.x < minX || p.x > maxX || p.y < minY || p.y > maxY) return false;
			return std::abs(Cross2D(b - a, p - a)) <= kEpsilon * (1.0f + glm::length(b - a));
		}

		[[nodiscard]] bool SegmentsIntersect2D(const vec2& p1, const vec2& p2, const vec2& q1, const vec2& q2) noexcept
		{
			const vec2 r = p2 - p1;
			const vec2 s = q2 - q1;
			const f32 rxs = Cross2D(r, s);
			const vec2 qp = q1 - p1;
			const f32 qpxr = Cross2D(qp, r);

			if (std::abs(rxs) <= kEpsilonSq)
			{
				if (std::abs(qpxr) > kEpsilon * (1.0f + glm::length(r) + glm::length(s)))
					return false;
				return PointOnSegment2D(q1, p1, p2) || PointOnSegment2D(q2, p1, p2)
					|| PointOnSegment2D(p1, q1, q2) || PointOnSegment2D(p2, q1, q2);
			}

			const f32 t = Cross2D(qp, s) / rxs;
			const f32 u = qpxr / rxs;
			return (t >= -kEpsilon && t <= 1.0f + kEpsilon && u >= -kEpsilon && u <= 1.0f + kEpsilon);
		}

		[[nodiscard]] bool PointInPolygon2D(const vec2& point, const std::vector<vec2>& vertices) noexcept
		{
			const sizet count = vertices.size();
			if (count < 3) return false;

			bool inside = false;
			for (sizet i = 0, j = count - 1; i < count; j = i++)
			{
				const vec2& vi = vertices[i];
				const vec2& vj = vertices[j];
				if (!IsFinite(vi) || !IsFinite(vj)) return false;

				const bool crossesY = ((vi.y > point.y) != (vj.y > point.y));
				if (crossesY)
				{
					const f32 xIntersect = vj.x + (point.y - vj.y) * (vi.x - vj.x) / (vi.y - vj.y);
					if (point.x < xIntersect) inside = !inside;
				}
			}
			return inside;
		}

		[[nodiscard]] vec2 ResolveLightPosition2D(const Light2DDesc& light) noexcept
		{
			return light.snapToPixelGrid
				? SnapLightPositionToPixelGrid(light.positionXY, light.pixelsPerUnit)
				: light.positionXY;
		}

		[[nodiscard]] f32 ComputePointAttenuation(f32 distXY, f32 radius, f32 falloff) noexcept
		{
			if (!IsFinite(distXY) || !IsFinite(radius) || radius <= 0.0f || distXY >= radius)
				return 0.0f;
			const f32 t = glm::clamp(distXY / radius, 0.0f, 1.0f);
			const f32 falloffExp = (IsFinite(falloff) && falloff > 0.0f) ? falloff : 1.0f;
			return std::pow(1.0f - t, falloffExp);
		}

		[[nodiscard]] f32 EstimateLuminance(const vec3& color) noexcept
		{
			if (!IsFinite(color)) return 0.0f;
			const vec3 c = glm::max(color, vec3(0.0f));
			return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
		}
	}

	vec3 EvaluateSpriteTangentNormal(const vec3& normalMapSample01, bool flipX, bool flipY, f32 rotationRad) noexcept
	{
		if (!IsFinite(normalMapSample01)) return vec3(0.0f, 0.0f, 1.0f);

		vec3 n = normalMapSample01 * 2.0f - vec3(1.0f);
		const f32 rawLenSq = glm::dot(n, n);
		if (!IsFinite(rawLenSq) || rawLenSq <= kEpsilonSq)
			return vec3(0.0f, 0.0f, 1.0f);

		if (flipX) n.x = -n.x;
		if (flipY) n.y = -n.y;

		if (IsFinite(rotationRad) && rotationRad != 0.0f)
		{
			const f32 c = std::cos(rotationRad);
			const f32 s = std::sin(rotationRad);
			const f32 rx = n.x * c - n.y * s;
			const f32 ry = n.x * s + n.y * c;
			n.x = rx;
			n.y = ry;
		}

		return NormalizeOrFallback(n, vec3(0.0f, 0.0f, 1.0f));
	}

	vec2 SnapLightPositionToPixelGrid(const vec2& posXY, f32 pixelsPerUnit) noexcept
	{
		if (!IsFinite(posXY)) return vec2(0.0f);
		if (!IsFinite(pixelsPerUnit) || pixelsPerUnit <= 0.0f) return posXY;
		return vec2(
			std::round(posXY.x * pixelsPerUnit) / pixelsPerUnit,
			std::round(posXY.y * pixelsPerUnit) / pixelsPerUnit);
	}

	bool SegmentIntersectsOccluder2D(const vec2& a, const vec2& b, const ShadowOccluder2D& occluder) noexcept
	{
		if (!IsFinite(a) || !IsFinite(b)) return false;
		const sizet count = occluder.vertices.size();
		if (count < 2) return false;

		const sizet edgeCount = (occluder.closed && count >= 3) ? count : (count - 1);
		for (sizet i = 0; i < edgeCount; ++i)
		{
			const vec2& v0 = occluder.vertices[i];
			const vec2& v1 = occluder.vertices[(i + 1) % count];
			if (!IsFinite(v0) || !IsFinite(v1)) continue;
			if (SegmentsIntersect2D(a, b, v0, v1)) return true;
		}

		if (occluder.closed && count >= 3)
		{
			if (PointInPolygon2D(a, occluder.vertices) || PointInPolygon2D(b, occluder.vertices))
				return true;
		}

		return false;
	}

	bool IsOccluded2D(
		const vec2& lightPosXY,
		const vec2& targetPosXY,
		uint32 spriteLayerMask,
		std::span<const ShadowOccluder2D> occluders) noexcept
	{
		if (spriteLayerMask == 0u) return false;
		for (const ShadowOccluder2D& occluder : occluders)
		{
			if ((occluder.layerMask & spriteLayerMask) == 0u) continue;
			if (SegmentIntersectsOccluder2D(lightPosXY, targetPosXY, occluder)) return true;
		}
		return false;
	}

	vec3 EvaluatePointLight2D(
		const Light2DDesc& light,
		const vec2& spritePosXY,
		const vec3& spriteNormal,
		uint32 spriteLayerMask,
		std::span<const ShadowOccluder2D> occluders) noexcept
	{
		if (light.type != ELight2DType::Point) return vec3(0.0f);
		if ((light.layerMask & spriteLayerMask) == 0u) return vec3(0.0f);
		if (!IsFinite(light.intensity) || light.intensity <= 0.0f) return vec3(0.0f);
		if (!IsFinite(light.color) || !IsFinite(spritePosXY)) return vec3(0.0f);

		const vec2 lightPos = ResolveLightPosition2D(light);
		if (!IsFinite(lightPos)) return vec3(0.0f);

		const vec2 deltaXY = lightPos - spritePosXY;
		const f32 distXY = glm::length(deltaXY);
		const f32 attenuation = ComputePointAttenuation(distXY, light.radius, light.falloff);
		if (attenuation <= 0.0f) return vec3(0.0f);

		if (light.castShadows && !occluders.empty() && IsOccluded2D(lightPos, spritePosXY, spriteLayerMask, occluders))
			return vec3(0.0f);

		const f32 heightZ = IsFinite(light.heightZ) ? light.heightZ : 0.0f;
		const vec3 L = NormalizeOrFallback(vec3(deltaXY.x, deltaXY.y, heightZ), vec3(0.0f, 0.0f, 1.0f));
		const vec3 N = NormalizeOrFallback(spriteNormal, vec3(0.0f, 0.0f, 1.0f));
		const f32 ndotl = glm::max(0.0f, glm::dot(N, L));

		return glm::max(light.color, vec3(0.0f)) * (light.intensity * attenuation * ndotl);
	}

	vec3 EvaluateDirectionalLight2D(
		const Light2DDesc& light,
		const vec3& spriteNormal,
		uint32 spriteLayerMask) noexcept
	{
		if (light.type != ELight2DType::Directional) return vec3(0.0f);
		if ((light.layerMask & spriteLayerMask) == 0u) return vec3(0.0f);
		if (!IsFinite(light.intensity) || light.intensity <= 0.0f) return vec3(0.0f);
		if (!IsFinite(light.color)) return vec3(0.0f);

		const vec2 dirXY = IsFinite(light.directionXY) ? light.directionXY : vec2(0.0f);
		const f32 heightZ = IsFinite(light.heightZ) ? light.heightZ : 1.0f;
		const vec3 L = NormalizeOrFallback(vec3(-dirXY.x, -dirXY.y, heightZ), vec3(0.0f, 0.0f, 1.0f));
		const vec3 N = NormalizeOrFallback(spriteNormal, vec3(0.0f, 0.0f, 1.0f));
		const f32 ndotl = glm::max(0.0f, glm::dot(N, L));

		return glm::max(light.color, vec3(0.0f)) * (light.intensity * ndotl);
	}

	std::vector<uint32> FilterAffectingLights2D(
		std::span<const Light2DDesc> lights,
		const vec2& spritePosXY,
		uint32 spriteLayerMask,
		uint32 maxLights) noexcept
	{
		struct LightCandidate
		{
			uint32 index = 0u;
			f32 score = 0.0f;
		};

		std::vector<LightCandidate> candidates;
		candidates.reserve(lights.size());

		for (uint32 i = 0; i < static_cast<uint32>(lights.size()); ++i)
		{
			const Light2DDesc& light = lights[i];
			if ((light.layerMask & spriteLayerMask) == 0u) continue;
			if (!IsFinite(light.intensity) || light.intensity <= 0.0f) continue;

			f32 weight = light.intensity * glm::max(EstimateLuminance(light.color), kEpsilon);
			if (light.type == ELight2DType::Point)
			{
				const vec2 lightPos = ResolveLightPosition2D(light);
				if (!IsFinite(lightPos) || !IsFinite(spritePosXY)) continue;
				const f32 distXY = glm::length(lightPos - spritePosXY);
				const f32 attenuation = ComputePointAttenuation(distXY, light.radius, light.falloff);
				if (attenuation <= 0.0f) continue;
				weight *= attenuation;
			}

			candidates.push_back(LightCandidate{ i, weight });
		}

		if (maxLights > 0u && candidates.size() > maxLights)
		{
			std::sort(candidates.begin(), candidates.end(),
				[](const LightCandidate& lhs, const LightCandidate& rhs)
				{
					if (lhs.score != rhs.score) return lhs.score > rhs.score;
					return lhs.index < rhs.index;
				});
			candidates.resize(maxLights);
		}

		std::vector<uint32> result;
		result.reserve(candidates.size());
		for (const LightCandidate& c : candidates) result.push_back(c.index);
		return result;
	}

	vec3 EvaluateCompositeLighting2D(
		std::span<const Light2DDesc> lights,
		const vec2& spritePosXY,
		const vec3& spriteNormal,
		uint32 spriteLayerMask,
		std::span<const ShadowOccluder2D> occluders,
		const vec3& ambientColor,
		uint32 maxLights) noexcept
	{
		vec3 total = IsFinite(ambientColor) ? glm::max(ambientColor, vec3(0.0f)) : vec3(0.0f);
		const std::vector<uint32> affectingIndices = FilterAffectingLights2D(lights, spritePosXY, spriteLayerMask, maxLights);

		for (const uint32 index : affectingIndices)
		{
			const Light2DDesc& light = lights[index];
			if (light.type == ELight2DType::Point)
				total += EvaluatePointLight2D(light, spritePosXY, spriteNormal, spriteLayerMask, occluders);
			else if (light.type == ELight2DType::Directional)
				total += EvaluateDirectionalLight2D(light, spriteNormal, spriteLayerMask);
		}

		return total;
	}
}
