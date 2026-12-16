#pragma once

#include "Engine_API.h"
#include "GameplayFeedbackService.h"
#include "Types.h"
#include <optional>
#include <span>

namespace Engine
{
	// ── 타깃 락온 후보 ──
	struct ENGINE_API TargetCandidate
	{
		uint64 id = 0;
		vec3 position{ 0.0f };
	};

	// ── 타깃 락온 선택기 ──
	// 카메라 시야각(FOV), 거리 가중치, 좌/우 인접 방향을 기준으로 락온 대상을 선택·전환·검증한다.
	class ENGINE_API TargetLockOnSelector
	{
	public:
		[[nodiscard]] static std::optional<uint64> FindBestTarget(
			std::span<const TargetCandidate> candidates,
			const vec3& cameraPos,
			const vec3& cameraForward,
			f32 maxDistance,
			f32 maxFovDeg,
			f32 distanceWeight = 0.4f,
			f32 angleWeight = 0.6f);

		[[nodiscard]] static std::optional<uint64> SwitchTarget(
			std::span<const TargetCandidate> candidates,
			const vec3& cameraPos,
			const vec3& cameraForward,
			const vec3& cameraRight,
			f32 maxDistance,
			f32 maxFovDeg,
			uint64 currentTargetId,
			bool switchRight);

		[[nodiscard]] static bool IsTargetValid(
			const vec3& targetPos,
			const vec3& cameraPos,
			f32 maxDistance);
	};
}
