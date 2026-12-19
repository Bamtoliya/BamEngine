#include "AudioOcclusion.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

namespace Engine
{
	namespace AudioOcclusionDetail
	{
		static std::mutex g_GlobalOcclusionMutex;
		static AudioOcclusionRayCallback g_GlobalRayCallback{};
		static AudioOcclusionConfig g_GlobalConfig{};
	}

	AudioOcclusionEvaluator::AudioOcclusionEvaluator(const AudioOcclusionConfig& config)
		: m_Config(config)
	{
	}

	AudioOcclusionEvaluator::AudioOcclusionEvaluator(const AudioOcclusionConfig& config, AudioOcclusionRayCallback rayCallback)
		: m_Config(config)
		, m_RayCallback(std::move(rayCallback))
	{
	}

	void AudioOcclusionEvaluator::SetConfig(const AudioOcclusionConfig& config)
	{
		m_Config = config;
	}

	void AudioOcclusionEvaluator::SetRayCallback(AudioOcclusionRayCallback callback)
	{
		m_RayCallback = std::move(callback);
	}

	void AudioOcclusionEvaluator::ClearRayCallback()
	{
		m_RayCallback = nullptr;
	}

	f32 AudioOcclusionEvaluator::ComputeTargetOcclusion(uint32 hitCount, f32 materialAbsorption) const noexcept
	{
		if (hitCount == 0) return 0.0f;

		const f32 perHit = std::max(0.0f, m_Config.occlusionPerHit);
		const f32 absorption = std::max(0.0f, materialAbsorption);
		const f32 maxOcc = std::clamp(m_Config.maxOcclusion, 0.0f, 1.0f);
		const f32 raw = static_cast<f32>(hitCount) * perHit * absorption;
		return std::clamp(raw, 0.0f, maxOcc);
	}

	f32 AudioOcclusionEvaluator::ComputeLowPassCutoffHz(f32 occlusionFactor) const noexcept
	{
		const f32 t = std::clamp(occlusionFactor, 0.0f, 1.0f);
		const f32 openHz = std::max(20.0f, m_Config.openLowPassCutoffHz);
		const f32 occludedHz = std::clamp(m_Config.occludedLowPassCutoffHz, 20.0f, openHz);
		return std::lerp(openHz, occludedHz, t);
	}

	f32 AudioOcclusionEvaluator::ComputeVolumeScale(f32 occlusionFactor) const noexcept
	{
		const f32 t = std::clamp(occlusionFactor, 0.0f, 1.0f);
		const f32 minScale = std::clamp(m_Config.minVolumeScale, 0.0f, 1.0f);
		return std::lerp(1.0f, minScale, t);
	}

	f32 AudioOcclusionEvaluator::SmoothOcclusion(f32 current, f32 target, f32 dt, f32 timeConstantSeconds) noexcept
	{
		const f32 clampedCurrent = std::clamp(current, 0.0f, 1.0f);
		const f32 clampedTarget = std::clamp(target, 0.0f, 1.0f);

		if (dt <= 0.0f) return clampedCurrent;
		if (timeConstantSeconds <= 0.0f) return clampedTarget;

		const f32 alpha = 1.0f - std::exp(-dt / timeConstantSeconds);
		return std::clamp(clampedCurrent + (clampedTarget - clampedCurrent) * alpha, 0.0f, 1.0f);
	}

	AudioOcclusionState AudioOcclusionEvaluator::Evaluate(
		const vec3& listenerPos, const vec3& sourcePos, AudioOcclusionState& state, f32 dt) const
	{
		AudioOcclusionRayResult rayResult{};
		if (m_RayCallback)
		{
			rayResult = m_RayCallback(AudioOcclusionRayQuery{ listenerPos, sourcePos });
		}

		return EvaluateFromHits(rayResult.hitCount, rayResult.materialAbsorption, state, dt);
	}

	AudioOcclusionState AudioOcclusionEvaluator::EvaluateFromHits(
		uint32 hitCount, f32 materialAbsorption, AudioOcclusionState& state, f32 dt) const
	{
		state.lastHitCount = hitCount;
		state.targetOcclusion = ComputeTargetOcclusion(hitCount, materialAbsorption);
		state.currentOcclusion = SmoothOcclusion(state.currentOcclusion, state.targetOcclusion, dt, m_Config.smoothingTimeSeconds);
		state.lowPassCutoffHz = ComputeLowPassCutoffHz(state.currentOcclusion);
		state.volumeScale = ComputeVolumeScale(state.currentOcclusion);
		return state;
	}

	void SetGlobalAudioOcclusionCallback(AudioOcclusionRayCallback callback)
	{
		std::lock_guard<std::mutex> lock(AudioOcclusionDetail::g_GlobalOcclusionMutex);
		AudioOcclusionDetail::g_GlobalRayCallback = std::move(callback);
	}

	void ClearGlobalAudioOcclusionCallback()
	{
		std::lock_guard<std::mutex> lock(AudioOcclusionDetail::g_GlobalOcclusionMutex);
		AudioOcclusionDetail::g_GlobalRayCallback = nullptr;
	}

	bool HasGlobalAudioOcclusionCallback()
	{
		std::lock_guard<std::mutex> lock(AudioOcclusionDetail::g_GlobalOcclusionMutex);
		return static_cast<bool>(AudioOcclusionDetail::g_GlobalRayCallback);
	}

	AudioOcclusionRayCallback GetGlobalAudioOcclusionCallback()
	{
		std::lock_guard<std::mutex> lock(AudioOcclusionDetail::g_GlobalOcclusionMutex);
		return AudioOcclusionDetail::g_GlobalRayCallback;
	}

	void SetGlobalAudioOcclusionConfig(const AudioOcclusionConfig& config)
	{
		std::lock_guard<std::mutex> lock(AudioOcclusionDetail::g_GlobalOcclusionMutex);
		AudioOcclusionDetail::g_GlobalConfig = config;
	}

	AudioOcclusionConfig GetGlobalAudioOcclusionConfig()
	{
		std::lock_guard<std::mutex> lock(AudioOcclusionDetail::g_GlobalOcclusionMutex);
		return AudioOcclusionDetail::g_GlobalConfig;
	}
}
