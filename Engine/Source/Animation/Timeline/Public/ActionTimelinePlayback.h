#pragma once

#include "FloatCurve.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace Engine
{
	// 재생 세션이 끝난 사유. 그래프 핀에는 정수로 전달되므로 순서를 바꾸지 않는다.
	enum class EActionTimelineEndReason : std::uint8_t
	{
		Completed,   // 끝 시점까지 재생했다.
		Stopped,     // Stop으로 멈췄다.
		Interrupted  // 재시작·에셋 교체·다른 타임라인의 Animator 인계로 끊겼다.
	};

	// 클립 타이밍 리매핑 모드 및 구간 핀 / 커브 트랙 데이터 모델
	ENUM(DISPLAY_NAME("ENUM_TIMELINE_WARP_MODE"))
	enum class ETimelineWarpMode : uint8
	{
		None = 0,       // 항등 매핑: τ(t) = t (구버전 파일 기본값)
		Sections,       // 구간 핀(TimelineTimingPin) + GLM 31종 이징 기반 리타이밍
		CustomCurve     // 정규화 [0, 1] -> [0, 1] FloatCurve 기반 정밀 탄젠트 제어
	};

	ENUM(DISPLAY_NAME("ENUM_TIMELINE_CURVE_TARGET"))
	enum class ETimelineCurveTarget : uint8
	{
		PlaybackRate = 0,     // 타임라인 전체 진행 배속 r(t) ∈ [0.01, 10.0]
		AnimatorLayerWeight,  // TargetName = Animator 레이어 이름, 값 ∈ [0.0, 1.0]
		MorphTargetWeight,    // TargetName = Morph/Blendshape 이름, 값 ∈ [0.0, 1.0]
		CameraFOVOffset,      // 활성 카메라 화각 오프셋(도), 종료 시 원본 복원
		CameraShakeScale,     // 카메라 셰이크 강도 배율 (>= 0.0)
		MaterialScalar        // TargetName = 머티리얼 스칼라/CustomData 파라미터 이름, 종료 시 복원
	};

	STRUCT(DISPLAY_NAME("STRUCT_TIMELINE_TIMING_PIN"))
	struct ENGINE_API TimelineTimingPin
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, RANGE(0.0, 600.0, 0.005), DISPLAY_NAME("PROP_TIMELINE_TIME"))
		float TimelineTime = 0.0f;

		PROPERTY(EDITABLE, RANGE(0.0, 600.0, 0.005), DISPLAY_NAME("PROP_CLIP_TIME"))
		float ClipTime = 0.0f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_EASING_TYPE"))
		EEasingType EaseToNext = EEasingType::Linear;

		bool operator==(const TimelineTimingPin& other) const = default;
	};

	STRUCT(DISPLAY_NAME("STRUCT_TIMELINE_CLIP_TIMING_WARP"))
	struct ENGINE_API TimelineClipTimingWarp
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WARP_MODE"))
		ETimelineWarpMode Mode = ETimelineWarpMode::None;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ALLOW_REVERSE"))
		bool AllowReverse = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TIMING_PINS"))
		std::vector<TimelineTimingPin> Pins;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CUSTOM_CURVE"))
		FloatCurve CustomCurve = FloatCurve::CreateLinear(0.0f, 1.0f);

		bool operator==(const TimelineClipTimingWarp& other) const = default;
	};

	STRUCT(DISPLAY_NAME("STRUCT_TIMELINE_FLOAT_CURVE_TRACK"))
	struct ENGINE_API TimelineFloatCurveTrack
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_NAME"))
		std::string TrackName = "Curve Track";

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_IS_MUTED"))
		bool IsMuted = false;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_CURVE_TARGET"))
		ETimelineCurveTarget Target = ETimelineCurveTarget::PlaybackRate;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TARGET_NAME"))
		std::string TargetName;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_CURVE"))
		FloatCurve Curve = FloatCurve::CreateConstant(1.0f);

		bool operator==(const TimelineFloatCurveTrack& other) const = default;
	};

	struct ActionTimelinePlaybackStep
	{
		float PreviousTime = 0.0f;
		float CurrentTime = 0.0f;
		float Delta = 0.0f;
		float Duration = 0.0f;
		std::size_t LoopCount = 0;
		bool Looping = false;
		bool IncludeStart = false;
		bool Finished = false;
	};

	inline constexpr float MinTimelinePlaybackRate = 0.01f;
	inline constexpr float MaxTimelinePlaybackRate = 10.0f;

	inline ActionTimelinePlaybackStep AdvanceActionTimeline(float currentTime, float delta, float duration, bool looping, bool includeStart)
	{
		ActionTimelinePlaybackStep result;
		result.PreviousTime = currentTime;
		result.CurrentTime = currentTime;
		result.Delta = delta;
		result.Duration = duration;
		result.Looping = looping;
		result.IncludeStart = includeStart;
		if (!std::isfinite(currentTime) || !std::isfinite(delta) || !std::isfinite(duration) || duration <= 0.0f)
			return result;

		if (delta < 0.0f)
		{
			result.CurrentTime = currentTime + delta;
			return result;
		}

		if (!looping)
		{
			const float nextTime = currentTime + delta;
			result.CurrentTime = nextTime >= duration ? duration : nextTime;
			result.Finished = nextTime >= duration;
			return result;
		}

		const float normalizedTime = std::fmod(currentTime, duration);
		result.PreviousTime = normalizedTime < 0.0f ? normalizedTime + duration : normalizedTime;
		const double elapsed = static_cast<double>(result.PreviousTime) + static_cast<double>(delta);
		const double loopCount = std::floor(elapsed / static_cast<double>(duration));
		result.LoopCount = loopCount >= static_cast<double>(std::numeric_limits<std::size_t>::max())
			? std::numeric_limits<std::size_t>::max() : static_cast<std::size_t>(loopCount);
		result.CurrentTime = static_cast<float>(std::fmod(elapsed, static_cast<double>(duration)));
		return result;
	}

	inline std::size_t CountActionTimelineCrossings(const ActionTimelinePlaybackStep& step, float time)
	{
		if (!std::isfinite(time) || !std::isfinite(step.PreviousTime) || !std::isfinite(step.Delta) ||
			!std::isfinite(step.Duration) || step.Duration <= 0.0f || time < 0.0f || time > step.Duration || step.Delta < 0.0f)
			return 0;

		if (!step.Looping)
		{
			const bool crossed = (step.IncludeStart ? time >= step.PreviousTime : time > step.PreviousTime) &&
				time <= step.CurrentTime;
			return crossed ? 1 : 0;
		}

		if (step.Delta == 0.0f)
		{
			return step.IncludeStart && time == step.PreviousTime ? 1 : 0;
		}

		const double duration = static_cast<double>(step.Duration);
		const double start = static_cast<double>(step.PreviousTime);
		const double firstDistance = time == step.Duration
			? duration - start
			: (time > step.PreviousTime || (step.IncludeStart && time == step.PreviousTime)
				? static_cast<double>(time) - start
				: duration - start + static_cast<double>(time));
		const double total = static_cast<double>(step.Delta);
		if (firstDistance > total) return 0;
		const double crossings = std::floor((total - firstDistance) / duration) + 1.0;
		return crossings >= static_cast<double>(std::numeric_limits<std::size_t>::max())
			? std::numeric_limits<std::size_t>::max() : static_cast<std::size_t>(crossings);
	}

	// 저작 시점에 핀과 커브를 정규화하여 무상태 O(1) 단조 평가가 성립하도록 보장한다.
	inline void NormalizeClipTimingWarp(TimelineClipTimingWarp& warp, float timelineDuration, float clipLength)
	{
		const float maxT = (std::isfinite(timelineDuration) && timelineDuration > 0.0f) ? timelineDuration : 1.0f;
		const float maxC = (std::isfinite(clipLength) && clipLength > 0.0f) ? clipLength : maxT;

		std::stable_sort(warp.Pins.begin(), warp.Pins.end(), [](const TimelineTimingPin& a, const TimelineTimingPin& b) { return a.TimelineTime < b.TimelineTime; });
		float prevPinT = 0.0f;
		float prevPinC = 0.0f;
		for (std::size_t i = 0; i < warp.Pins.size(); ++i)
		{
			auto& pin = warp.Pins[i];
			pin.TimelineTime = std::clamp(std::isfinite(pin.TimelineTime) ? pin.TimelineTime : prevPinT, prevPinT, maxT);
			pin.ClipTime = std::clamp(std::isfinite(pin.ClipTime) ? pin.ClipTime : prevPinC, 0.0f, maxC);
			if (!warp.AllowReverse && i > 0) pin.ClipTime = std::max(pin.ClipTime, prevPinC);
			prevPinT = pin.TimelineTime;
			prevPinC = pin.ClipTime;
		}

		warp.CustomCurve.SortKeys();
		if (!warp.AllowReverse)
		{
			float prevV = 0.0f;
			for (std::size_t i = 0; i < warp.CustomCurve.keys.size(); ++i)
			{
				auto& key = warp.CustomCurve.keys[i];
				key.time = std::clamp(std::isfinite(key.time) ? key.time : 0.0f, 0.0f, 1.0f);
				key.value = std::clamp(std::isfinite(key.value) ? key.value : prevV, prevV, 1.0f);
				prevV = key.value;
			}
			warp.CustomCurve.RecomputeAutoTangents();
		}
	}

	// 이중 시간축 분리: 타임라인 시각 t ∈ [0, timelineDuration]에서 클립 샘플링 시각 τ(t) ∈ [0, clipLength]를 무상태 순수 함수로 평가한다.
	inline float EvaluateClipSampleTime(const TimelineClipTimingWarp& warp, float timelineTime, float timelineDuration, float clipLength) noexcept
	{
		if (!std::isfinite(timelineTime)) return 0.0f;
		if (warp.Mode == ETimelineWarpMode::None || !std::isfinite(clipLength) || clipLength <= 0.0f) return timelineTime;

		const float safeDuration = (std::isfinite(timelineDuration) && timelineDuration > 1e-5f) ? timelineDuration : clipLength;
		const float t = std::clamp(timelineTime, 0.0f, safeDuration);

		if (warp.Mode == ETimelineWarpMode::Sections)
		{
			if (warp.Pins.empty()) return timelineTime;

			float t0 = 0.0f;
			float c0 = 0.0f;
			EEasingType ease = EEasingType::Linear;
			float t1 = safeDuration;
			float c1 = clipLength;

			if (t <= warp.Pins.front().TimelineTime)
			{
				t1 = warp.Pins.front().TimelineTime;
				c1 = warp.Pins.front().ClipTime;
				if (t1 <= 1e-5f) return std::clamp(c1, 0.0f, clipLength);
			}
			else if (t >= warp.Pins.back().TimelineTime)
			{
				t0 = warp.Pins.back().TimelineTime;
				c0 = warp.Pins.back().ClipTime;
				ease = warp.Pins.back().EaseToNext;
				if (t1 - t0 <= 1e-5f) return std::clamp(c0, 0.0f, clipLength);
			}
			else
			{
				auto it = std::upper_bound(warp.Pins.begin(), warp.Pins.end(), t, [](float val, const TimelineTimingPin& pin) { return val < pin.TimelineTime; });
				const auto& pin1 = *it;
				const auto& pin0 = *(it - 1);
				t0 = pin0.TimelineTime;
				c0 = pin0.ClipTime;
				ease = pin0.EaseToNext;
				t1 = pin1.TimelineTime;
				c1 = pin1.ClipTime;
			}

			const float span = std::max(t1 - t0, 1e-5f);
			const float u = std::clamp((t - t0) / span, 0.0f, 1.0f);
			const float e = warp.AllowReverse ? EvaluateEasing(ease, u) : EvaluateEasingClamped01(ease, u);
			float sample = c0 + (c1 - c0) * e;
			if (!warp.AllowReverse)
			{
				const float lo = std::min(c0, c1);
				const float hi = std::max(c0, c1);
				sample = std::clamp(sample, lo, hi);
			}
			return std::clamp(sample, 0.0f, clipLength);
		}

		if (warp.Mode == ETimelineWarpMode::CustomCurve)
		{
			if (warp.CustomCurve.IsEmpty()) return timelineTime;
			const float normT = std::clamp(t / safeDuration, 0.0f, 1.0f);
			float normClip = warp.CustomCurve.Evaluate(normT, normT);
			if (!std::isfinite(normClip)) normClip = normT;
			if (!warp.AllowReverse) normClip = std::clamp(normClip, 0.0f, 1.0f);
			return std::clamp(normClip * clipLength, 0.0f, clipLength);
		}

		return timelineTime;
	}

	// 활성화된 PlaybackRate 커브 트랙들을 평가해 [0.01, 10.0] 범위의 안전 배속 배율을 반환한다 (0 데드락 방지).
	inline float EvaluateTimelinePlaybackRateScale(const std::vector<TimelineFloatCurveTrack>& curveTracks, float timelineTime) noexcept
	{
		float scale = 1.0f;
		bool hasRateTrack = false;
		for (const auto& track : curveTracks)
		{
			if (track.IsMuted || track.Target != ETimelineCurveTarget::PlaybackRate || track.Curve.IsEmpty()) continue;
			const float val = track.Curve.Evaluate(timelineTime, 1.0f);
			if (std::isfinite(val))
			{
				scale *= std::clamp(val, MinTimelinePlaybackRate, MaxTimelinePlaybackRate);
				hasRateTrack = true;
			}
		}
		return hasRateTrack ? std::clamp(scale, MinTimelinePlaybackRate, MaxTimelinePlaybackRate) : 1.0f;
	}

	// 활성화된 CameraFOVOffset 커브 트랙들의 화각 오프셋 합계를 평가한다.
	inline float EvaluateTimelineCameraFOVOffset(const std::vector<TimelineFloatCurveTrack>& curveTracks, float timelineTime, bool* outHasActiveTrack = nullptr) noexcept
	{
		float offset = 0.0f;
		bool hasActive = false;
		for (const auto& track : curveTracks)
		{
			if (track.IsMuted || track.Target != ETimelineCurveTarget::CameraFOVOffset || track.Curve.IsEmpty()) continue;
			const float val = track.Curve.Evaluate(timelineTime, 0.0f);
			if (std::isfinite(val))
			{
				offset += val;
				hasActive = true;
			}
		}
		if (outHasActiveTrack) *outHasActiveTrack = hasActive;
		return hasActive ? offset : 0.0f;
	}

	// 활성화된 CameraShakeScale 커브 트랙들의 셰이크 배율 곱(>= 0.0)을 평가한다.
	inline float EvaluateTimelineCameraShakeScale(const std::vector<TimelineFloatCurveTrack>& curveTracks, float timelineTime) noexcept
	{
		float scale = 1.0f;
		bool hasActive = false;
		for (const auto& track : curveTracks)
		{
			if (track.IsMuted || track.Target != ETimelineCurveTarget::CameraShakeScale || track.Curve.IsEmpty()) continue;
			const float val = track.Curve.Evaluate(timelineTime, 1.0f);
			if (std::isfinite(val))
			{
				scale *= std::max(0.0f, val);
				hasActive = true;
			}
		}
		return hasActive ? std::max(0.0f, scale) : 1.0f;
	}

	// 구간 타이밍 핀(Sections)을 정규화 [0, 1] -> [0, 1] CustomCurve 키프레임으로 베이킹한다.
	inline FloatCurve BakeSectionsToCustomCurve(const TimelineClipTimingWarp& warp, float timelineDuration, float clipLength, std::size_t samplesPerSection = 7)
	{
		const float safeDuration = (std::isfinite(timelineDuration) && timelineDuration > 1e-4f) ? timelineDuration : 1.0f;
		const float safeClip = (std::isfinite(clipLength) && clipLength > 1e-4f) ? clipLength : safeDuration;
		if (warp.Pins.empty()) return FloatCurve::CreateLinear(0.0f, 1.0f);

		TimelineClipTimingWarp evalWarp = warp;
		evalWarp.Mode = ETimelineWarpMode::Sections;
		NormalizeClipTimingWarp(evalWarp, safeDuration, safeClip);

		std::vector<float> boundaries;
		boundaries.reserve(evalWarp.Pins.size() + 2);
		boundaries.push_back(0.0f);
		for (const auto& pin : evalWarp.Pins)
		{
			if (pin.TimelineTime > boundaries.back() + 1e-4f && pin.TimelineTime < safeDuration - 1e-4f)
				boundaries.push_back(pin.TimelineTime);
		}
		if (safeDuration > boundaries.back() + 1e-4f) boundaries.push_back(safeDuration);

		const std::size_t subSteps = std::max<std::size_t>(samplesPerSection, 2);
		const ETangentMode tanMode = evalWarp.AllowReverse ? ETangentMode::Aligned : ETangentMode::AutoClamped;
		FloatCurve baked;
		for (std::size_t seg = 0; seg + 1 < boundaries.size(); ++seg)
		{
			const float segStart = boundaries[seg];
			const float segEnd = boundaries[seg + 1];
			const std::size_t limit = (seg + 2 == boundaries.size()) ? subSteps : (subSteps - 1);
			for (std::size_t s = 0; s < limit; ++s)
			{
				const float alpha = static_cast<float>(s) / static_cast<float>(subSteps - 1);
				const float t = segStart + (segEnd - segStart) * alpha;
				const float tau = EvaluateClipSampleTime(evalWarp, t, safeDuration, safeClip);
				baked.keys.emplace_back(std::clamp(t / safeDuration, 0.0f, 1.0f), std::clamp(tau / safeClip, 0.0f, 1.0f),
					0.0f, 0.0f, ECurveInterpMode::CubicBezier, tanMode);
			}
		}
		baked.SortKeys();
		return baked;
	}

	// 타이밍 핀을 oldPinTime에서 newPinTime으로 옮길 때 인접 구간 [leftBoundTime, rightBoundTime] 안의 노티파이 시각을 비례 리매핑한다.
	inline float RemapNotifyTimeForTimingPinMove(float notifyTime, float oldPinTime, float newPinTime, float leftBoundTime, float rightBoundTime) noexcept
	{
		if (!std::isfinite(notifyTime) || notifyTime < leftBoundTime || notifyTime > rightBoundTime) return notifyTime;
		if (notifyTime <= oldPinTime)
		{
			const float oldSpan = oldPinTime - leftBoundTime;
			if (oldSpan <= 1e-5f) return newPinTime;
			const float u = std::clamp((notifyTime - leftBoundTime) / oldSpan, 0.0f, 1.0f);
			return leftBoundTime + u * (newPinTime - leftBoundTime);
		}
		const float oldSpan = rightBoundTime - oldPinTime;
		if (oldSpan <= 1e-5f) return newPinTime;
		const float u = std::clamp((notifyTime - oldPinTime) / oldSpan, 0.0f, 1.0f);
		return newPinTime + u * (rightBoundTime - newPinTime);
	}
}
