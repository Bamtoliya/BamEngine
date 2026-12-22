#include "FloatCurve.h"
#include <algorithm>
#include <cmath>

namespace Engine
{
	float FloatCurve::Evaluate(float time, float defaultValue) const
	{
		if (keys.empty()) return defaultValue;
		if (keys.size() == 1) return keys[0].value;
		if (time <= keys.front().time) return keys.front().value;
		if (time >= keys.back().time) return keys.back().value;

		auto it = std::upper_bound(keys.begin(), keys.end(), time, [](float t, const CurveKey& k) { return t < k.time; });
		const auto& k1 = *it;
		const auto& k0 = *(it - 1);

		const float dt = k1.time - k0.time;
		if (dt <= 1e-6f) return k0.value;

		const float u = (time - k0.time) / dt;
		switch (k0.interpMode)
		{
		case ECurveInterpMode::Constant:
			return k0.value;

		case ECurveInterpMode::Linear:
			return k0.value + u * (k1.value - k0.value);

		case ECurveInterpMode::CubicBezier:
		default:
		{
			const float u2 = u * u;
			const float u3 = u2 * u;

			// 3차 에르미트 기저 다항식
			const float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
			const float h10 = u3 - 2.0f * u2 + u;
			const float h01 = -2.0f * u3 + 3.0f * u2;
			const float h11 = u3 - u2;

			const float m0 = k0.outTangent * dt;
			const float m1 = k1.inTangent * dt;
			return h00 * k0.value + h10 * m0 + h01 * k1.value + h11 * m1;
		}
		}
	}

	int FloatCurve::AddKey(float time, float value, float inTangent, float outTangent, ECurveInterpMode interp, ETangentMode tanMode)
	{
		for (std::size_t i = 0; i < keys.size(); ++i)
		{
			if (std::abs(keys[i].time - time) <= 1e-4f)
			{
				keys[i].value = value;
				keys[i].inTangent = inTangent;
				keys[i].outTangent = outTangent;
				keys[i].interpMode = interp;
				keys[i].tangentMode = tanMode;
				RecomputeAutoTangents();
				return static_cast<int>(i);
			}
		}

		keys.emplace_back(time, value, inTangent, outTangent, interp, tanMode);
		SortKeys();

		for (std::size_t i = 0; i < keys.size(); ++i)
		{
			if (std::abs(keys[i].time - time) <= 1e-4f) return static_cast<int>(i);
		}
		return static_cast<int>(keys.size() - 1);
	}

	bool FloatCurve::RemoveKey(std::size_t index)
	{
		if (index >= keys.size()) return false;
		keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(index));
		RecomputeAutoTangents();
		return true;
	}

	void FloatCurve::SortKeys()
	{
		std::stable_sort(keys.begin(), keys.end(), [](const CurveKey& a, const CurveKey& b) { return a.time < b.time; });
		RecomputeAutoTangents();
	}

	void FloatCurve::Clear()
	{
		keys.clear();
	}

	void FloatCurve::RecomputeAutoTangents() noexcept
	{
		const std::size_t n = keys.size();
		if (n == 0) return;

		for (auto& key : keys)
		{
			if (key.tangentMode == ETangentMode::Aligned) key.outTangent = key.inTangent;
		}

		if (n == 1)
		{
			if (keys[0].tangentMode == ETangentMode::AutoClamped)
			{
				keys[0].inTangent = 0.0f;
				keys[0].outTangent = 0.0f;
			}
			return;
		}

		if (keys.front().tangentMode == ETangentMode::AutoClamped)
		{
			keys.front().inTangent = 0.0f;
			keys.front().outTangent = 0.0f;
		}
		if (keys.back().tangentMode == ETangentMode::AutoClamped)
		{
			keys.back().inTangent = 0.0f;
			keys.back().outTangent = 0.0f;
		}

		for (std::size_t i = 1; i + 1 < n; ++i)
		{
			if (keys[i].tangentMode != ETangentMode::AutoClamped) continue;

			const float h0 = std::max(keys[i].time - keys[i - 1].time, 1e-6f);
			const float h1 = std::max(keys[i + 1].time - keys[i].time, 1e-6f);
			const float d0 = (keys[i].value - keys[i - 1].value) / h0;
			const float d1 = (keys[i + 1].value - keys[i].value) / h1;

			float slope = 0.0f;
			if (d0 * d1 > 0.0f)
			{
				const float w1 = 2.0f * h1 + h0;
				const float w2 = h1 + 2.0f * h0;
				slope = (w1 + w2) / ((w1 / d0) + (w2 / d1));
			}
			keys[i].inTangent = slope;
			keys[i].outTangent = slope;
		}
	}

	FloatCurve FloatCurve::CreateConstant(float value)
	{
		FloatCurve curve;
		curve.keys.emplace_back(0.0f, value, 0.0f, 0.0f, ECurveInterpMode::Constant);
		curve.keys.emplace_back(1.0f, value, 0.0f, 0.0f, ECurveInterpMode::Constant);
		return curve;
	}

	FloatCurve FloatCurve::CreateLinear(float startValue, float endValue)
	{
		FloatCurve curve;
		const float slope = endValue - startValue;
		curve.keys.emplace_back(0.0f, startValue, slope, slope, ECurveInterpMode::Linear);
		curve.keys.emplace_back(1.0f, endValue, slope, slope, ECurveInterpMode::Linear);
		return curve;
	}

	FloatCurve FloatCurve::CreateEaseIn(float startValue, float endValue)
	{
		FloatCurve curve;
		const float delta = endValue - startValue;
		curve.keys.emplace_back(0.0f, startValue, 0.0f, 0.0f, ECurveInterpMode::CubicBezier);
		curve.keys.emplace_back(1.0f, endValue, 2.0f * delta, 0.0f, ECurveInterpMode::CubicBezier);
		return curve;
	}

	FloatCurve FloatCurve::CreateEaseOut(float startValue, float endValue)
	{
		FloatCurve curve;
		const float delta = endValue - startValue;
		curve.keys.emplace_back(0.0f, startValue, 0.0f, 2.5f * delta, ECurveInterpMode::CubicBezier);
		curve.keys.emplace_back(1.0f, endValue, 0.0f, 0.0f, ECurveInterpMode::CubicBezier);
		return curve;
	}

	FloatCurve FloatCurve::CreateEaseInOut(float startValue, float endValue)
	{
		FloatCurve curve;
		curve.keys.emplace_back(0.0f, startValue, 0.0f, 0.0f, ECurveInterpMode::CubicBezier);
		curve.keys.emplace_back(1.0f, endValue, 0.0f, 0.0f, ECurveInterpMode::CubicBezier);
		return curve;
	}

	FloatCurve FloatCurve::CreateSpike(float peakValue, float peakTime)
	{
		FloatCurve curve;
		const float clampedPeak = std::clamp(peakTime, 0.01f, 0.99f);
		curve.keys.emplace_back(0.0f, 0.0f, 0.0f, (peakValue / clampedPeak) * 1.5f, ECurveInterpMode::CubicBezier);
		curve.keys.emplace_back(clampedPeak, peakValue, 0.0f, 0.0f, ECurveInterpMode::CubicBezier);
		curve.keys.emplace_back(1.0f, 0.0f, 0.0f, 0.0f, ECurveInterpMode::CubicBezier);
		return curve;
	}

	FloatCurve FloatCurve::BakeFromEasing(EEasingType type, float startTime, float endTime, float startValue, float endValue, std::size_t sampleCount, bool clamp01)
	{
		FloatCurve curve;
		const float spanT = std::max(endTime - startTime, 1e-4f);
		const float spanV = endValue - startValue;
		if (type == EEasingType::Linear)
		{
			const float slope = spanV / spanT;
			curve.keys.emplace_back(startTime, startValue, slope, slope, ECurveInterpMode::Linear, ETangentMode::Free);
			curve.keys.emplace_back(endTime, endValue, slope, slope, ECurveInterpMode::Linear, ETangentMode::Free);
			return curve;
		}

		const std::size_t count = std::max<std::size_t>(sampleCount, 3);
		curve.keys.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			const float u = static_cast<float>(i) / static_cast<float>(count - 1);
			const float e = clamp01 ? EvaluateEasingClamped01(type, u) : EvaluateEasing(type, u);
			curve.keys.emplace_back(startTime + u * spanT, startValue + e * spanV, 0.0f, 0.0f, ECurveInterpMode::CubicBezier, ETangentMode::AutoClamped);
		}
		curve.RecomputeAutoTangents();
		return curve;
	}
}
