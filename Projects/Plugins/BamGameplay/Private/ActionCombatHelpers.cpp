#include "ActionCombatHelpers.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Engine
{
	namespace ActionCombatDetail
	{
		constexpr f32 EpsilonSq = 1e-8f;

		bool IsFiniteVec3(const vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		bool TryNormalize(const vec3& v, vec3& outNormalized)
		{
			if (!IsFiniteVec3(v))
				return false;

			const f32 lenSq = glm::dot(v, v);
			if (lenSq <= EpsilonSq)
				return false;

			outNormalized = v / std::sqrt(lenSq);
			return true;
		}
	}

	// ═══════════════════════════════════════════════════════════════════════════
	// TargetLockOnSelector
	// ═══════════════════════════════════════════════════════════════════════════

	std::optional<uint64> TargetLockOnSelector::FindBestTarget(
		std::span<const TargetCandidate> candidates,
		const vec3& cameraPos,
		const vec3& cameraForward,
		f32 maxDistance,
		f32 maxFovDeg,
		f32 distanceWeight,
		f32 angleWeight)
	{
		if (candidates.empty() || !ActionCombatDetail::IsFiniteVec3(cameraPos))
			return std::nullopt;
		if (!std::isfinite(maxDistance) || maxDistance <= 0.0f || !std::isfinite(maxFovDeg) || maxFovDeg <= 0.0f)
			return std::nullopt;

		vec3 fwd{};
		if (!ActionCombatDetail::TryNormalize(cameraForward, fwd))
			return std::nullopt;

		const f32 clampedFov = std::clamp(maxFovDeg, 0.0f, 360.0f);
		const f32 halfFovRad = glm::radians(clampedFov * 0.5f);
		const f32 cosHalfFov = std::cos(halfFovRad);
		const f32 safeDistW = std::isfinite(distanceWeight) ? std::max(0.0f, distanceWeight) : 0.4f;
		const f32 safeAngleW = std::isfinite(angleWeight) ? std::max(0.0f, angleWeight) : 0.6f;

		std::optional<uint64> bestId = std::nullopt;
		f32 bestScore = std::numeric_limits<f32>::max();

		for (const TargetCandidate& candidate : candidates)
		{
			if (!ActionCombatDetail::IsFiniteVec3(candidate.position))
				continue;

			const vec3 toTarget = candidate.position - cameraPos;
			const f32 distSq = glm::dot(toTarget, toTarget);
			if (distSq > maxDistance * maxDistance)
				continue;

			f32 dist = 0.0f;
			f32 angleRad = 0.0f;
			if (distSq > ActionCombatDetail::EpsilonSq)
			{
				dist = std::sqrt(distSq);
				const vec3 dir = toTarget / dist;
				const f32 cosAngle = std::clamp(glm::dot(fwd, dir), -1.0f, 1.0f);
				if (cosAngle < cosHalfFov)
					continue;
				angleRad = std::acos(cosAngle);
			}

			const f32 distNorm = dist / maxDistance;
			const f32 angleNorm = (halfFovRad > 1e-5f) ? (angleRad / halfFovRad) : 0.0f;
			const f32 score = safeDistW * distNorm + safeAngleW * angleNorm;

			if (score < bestScore)
			{
				bestScore = score;
				bestId = candidate.id;
			}
		}

		return bestId;
	}

	std::optional<uint64> TargetLockOnSelector::SwitchTarget(
		std::span<const TargetCandidate> candidates,
		const vec3& cameraPos,
		const vec3& cameraForward,
		const vec3& cameraRight,
		f32 maxDistance,
		f32 maxFovDeg,
		uint64 currentTargetId,
		bool switchRight)
	{
		if (candidates.empty() || !ActionCombatDetail::IsFiniteVec3(cameraPos))
			return std::nullopt;
		if (!std::isfinite(maxDistance) || maxDistance <= 0.0f || !std::isfinite(maxFovDeg) || maxFovDeg <= 0.0f)
			return std::nullopt;

		vec3 fwd{};
		vec3 right{};
		if (!ActionCombatDetail::TryNormalize(cameraForward, fwd) || !ActionCombatDetail::TryNormalize(cameraRight, right))
			return std::nullopt;

		const f32 clampedFov = std::clamp(maxFovDeg, 0.0f, 360.0f);
		const f32 cosHalfFov = std::cos(glm::radians(clampedFov * 0.5f));

		f32 referenceAngle = 0.0f;
		for (const TargetCandidate& candidate : candidates)
		{
			if (candidate.id != currentTargetId || !ActionCombatDetail::IsFiniteVec3(candidate.position))
				continue;

			const vec3 toCurrent = candidate.position - cameraPos;
			const f32 lenSq = glm::dot(toCurrent, toCurrent);
			if (lenSq > ActionCombatDetail::EpsilonSq)
			{
				const vec3 dir = toCurrent / std::sqrt(lenSq);
				referenceAngle = std::atan2(glm::dot(dir, right), glm::dot(dir, fwd));
			}
			break;
		}

		std::optional<uint64> bestId = std::nullopt;
		f32 bestAngleDelta = std::numeric_limits<f32>::max();
		f32 bestDistSq = std::numeric_limits<f32>::max();

		for (const TargetCandidate& candidate : candidates)
		{
			if (candidate.id == currentTargetId || !ActionCombatDetail::IsFiniteVec3(candidate.position))
				continue;

			const vec3 toTarget = candidate.position - cameraPos;
			const f32 distSq = glm::dot(toTarget, toTarget);
			if (distSq <= ActionCombatDetail::EpsilonSq || distSq > maxDistance * maxDistance)
				continue;

			const vec3 dir = toTarget / std::sqrt(distSq);
			const f32 cosAngle = std::clamp(glm::dot(fwd, dir), -1.0f, 1.0f);
			if (cosAngle < cosHalfFov)
				continue;

			const f32 signedAngle = std::atan2(glm::dot(dir, right), glm::dot(dir, fwd));
			const f32 delta = switchRight ? (signedAngle - referenceAngle) : (referenceAngle - signedAngle);
			if (delta <= 1e-4f)
				continue;

			if (delta < bestAngleDelta - 1e-4f || (std::abs(delta - bestAngleDelta) <= 1e-4f && distSq < bestDistSq))
			{
				bestAngleDelta = delta;
				bestDistSq = distSq;
				bestId = candidate.id;
			}
		}

		return bestId;
	}

	bool TargetLockOnSelector::IsTargetValid(const vec3& targetPos, const vec3& cameraPos, f32 maxDistance)
	{
		if (!ActionCombatDetail::IsFiniteVec3(targetPos) || !ActionCombatDetail::IsFiniteVec3(cameraPos))
			return false;
		if (!std::isfinite(maxDistance) || maxDistance <= 0.0f)
			return false;

		const vec3 delta = targetPos - cameraPos;
		return glm::dot(delta, delta) <= maxDistance * maxDistance;
	}
}
