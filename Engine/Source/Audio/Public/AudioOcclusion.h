#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <functional>

namespace Engine
{
	struct ENGINE_API AudioOcclusionConfig
	{
		f32 occlusionPerHit = 0.5f;
		f32 maxOcclusion = 1.0f;
		f32 minVolumeScale = 0.25f;
		f32 openLowPassCutoffHz = 22000.0f;
		f32 occludedLowPassCutoffHz = 800.0f;
		f32 smoothingTimeSeconds = 0.12f;
	};

	struct ENGINE_API AudioOcclusionRayQuery
	{
		vec3 origin{ 0.0f };
		vec3 target{ 0.0f };
	};

	struct ENGINE_API AudioOcclusionRayResult
	{
		uint32 hitCount = 0;
		f32 materialAbsorption = 1.0f;
	};

	using AudioOcclusionRayCallback = std::function<AudioOcclusionRayResult(const AudioOcclusionRayQuery&)>;

	struct ENGINE_API AudioOcclusionState
	{
		f32 targetOcclusion = 0.0f;
		f32 currentOcclusion = 0.0f;
		f32 lowPassCutoffHz = 22000.0f;
		f32 volumeScale = 1.0f;
		uint32 lastHitCount = 0;
	};

	class ENGINE_API AudioOcclusionEvaluator
	{
	public:
		AudioOcclusionEvaluator() = default;
		explicit AudioOcclusionEvaluator(const AudioOcclusionConfig& config);
		AudioOcclusionEvaluator(const AudioOcclusionConfig& config, AudioOcclusionRayCallback rayCallback);

		void SetConfig(const AudioOcclusionConfig& config);
		[[nodiscard]] const AudioOcclusionConfig& GetConfig() const noexcept { return m_Config; }

		void SetRayCallback(AudioOcclusionRayCallback callback);
		void ClearRayCallback();
		[[nodiscard]] bool HasRayCallback() const noexcept { return static_cast<bool>(m_RayCallback); }

		[[nodiscard]] f32 ComputeTargetOcclusion(uint32 hitCount, f32 materialAbsorption = 1.0f) const noexcept;
		[[nodiscard]] f32 ComputeLowPassCutoffHz(f32 occlusionFactor) const noexcept;
		[[nodiscard]] f32 ComputeVolumeScale(f32 occlusionFactor) const noexcept;

		[[nodiscard]] static f32 SmoothOcclusion(f32 current, f32 target, f32 dt, f32 timeConstantSeconds) noexcept;

		AudioOcclusionState Evaluate(const vec3& listenerPos, const vec3& sourcePos, AudioOcclusionState& state, f32 dt) const;
		AudioOcclusionState EvaluateFromHits(uint32 hitCount, f32 materialAbsorption, AudioOcclusionState& state, f32 dt) const;

	private:
		AudioOcclusionConfig m_Config{};
		AudioOcclusionRayCallback m_RayCallback{};
	};

	// AudioSystem과 Physics/게임 코드를 강결합 없이 연결하는 선택적 전역 차폐 훅
	ENGINE_API void SetGlobalAudioOcclusionCallback(AudioOcclusionRayCallback callback);
	ENGINE_API void ClearGlobalAudioOcclusionCallback();
	[[nodiscard]] ENGINE_API bool HasGlobalAudioOcclusionCallback();
	[[nodiscard]] ENGINE_API AudioOcclusionRayCallback GetGlobalAudioOcclusionCallback();
	ENGINE_API void SetGlobalAudioOcclusionConfig(const AudioOcclusionConfig& config);
	[[nodiscard]] ENGINE_API AudioOcclusionConfig GetGlobalAudioOcclusionConfig();
}
