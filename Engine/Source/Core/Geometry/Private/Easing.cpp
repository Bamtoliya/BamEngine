#include "Easing.h"

#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/glm.hpp>
#include <glm/gtx/easing.hpp>
#include <algorithm>
#include <cmath>

namespace Engine
{
	float EvaluateEasing(EEasingType type, float t) noexcept
	{
		if (!std::isfinite(t) || t <= 0.0f) return 0.0f;
		if (t >= 1.0f) return 1.0f;

		switch (type)
		{
		case EEasingType::Linear: return glm::linearInterpolation(t);
		case EEasingType::QuadIn: return glm::quadraticEaseIn(t);
		case EEasingType::QuadOut: return glm::quadraticEaseOut(t);
		case EEasingType::QuadInOut: return glm::quadraticEaseInOut(t);
		case EEasingType::CubicIn: return glm::cubicEaseIn(t);
		case EEasingType::CubicOut: return glm::cubicEaseOut(t);
		case EEasingType::CubicInOut: return glm::cubicEaseInOut(t);
		case EEasingType::QuartIn: return glm::quarticEaseIn(t);
		case EEasingType::QuartOut: return glm::quarticEaseOut(t);
		case EEasingType::QuartInOut: return glm::quarticEaseInOut(t);
		case EEasingType::QuintIn: return glm::quinticEaseIn(t);
		case EEasingType::QuintOut: return glm::quinticEaseOut(t);
		case EEasingType::QuintInOut: return glm::quinticEaseInOut(t);
		case EEasingType::SineIn: return glm::sineEaseIn(t);
		case EEasingType::SineOut: return glm::sineEaseOut(t);
		case EEasingType::SineInOut: return glm::sineEaseInOut(t);
		case EEasingType::CircIn: return glm::circularEaseIn(t);
		case EEasingType::CircOut: return glm::circularEaseOut(t);
		case EEasingType::CircInOut: return glm::circularEaseInOut(t);
		case EEasingType::ExpoIn: return glm::exponentialEaseIn(t);
		case EEasingType::ExpoOut: return glm::exponentialEaseOut(t);
		case EEasingType::ExpoInOut: return glm::exponentialEaseInOut(t);
		case EEasingType::ElasticIn: return glm::elasticEaseIn(t);
		case EEasingType::ElasticOut: return glm::elasticEaseOut(t);
		case EEasingType::ElasticInOut: return glm::elasticEaseInOut(t);
		case EEasingType::BackIn: return glm::backEaseIn(t);
		case EEasingType::BackOut: return glm::backEaseOut(t);
		case EEasingType::BackInOut: return glm::backEaseInOut(t);
		case EEasingType::BounceIn: return glm::bounceEaseIn(t);
		case EEasingType::BounceOut: return glm::bounceEaseOut(t);
		case EEasingType::BounceInOut: return glm::bounceEaseInOut(t);
		default: return t;
		}
	}

	float EvaluateEasingClamped01(EEasingType type, float t) noexcept
	{
		return std::clamp(EvaluateEasing(type, t), 0.0f, 1.0f);
	}
}
