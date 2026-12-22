#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "ReflectionMacro.h"

namespace Engine
{
	ENUM(DISPLAY_NAME("ENUM_EASING_TYPE"))
	enum class EEasingType : uint8
	{
		Linear = 0,
		QuadIn, QuadOut, QuadInOut,
		CubicIn, CubicOut, CubicInOut,
		QuartIn, QuartOut, QuartInOut,
		QuintIn, QuintOut, QuintInOut,
		SineIn, SineOut, SineInOut,
		CircIn, CircOut, CircInOut,
		ExpoIn, ExpoOut, ExpoInOut,
		ElasticIn, ElasticOut, ElasticInOut,
		BackIn, BackOut, BackInOut,
		BounceIn, BounceOut, BounceInOut
	};

	// 정규화 진행도 t ∈ [0, 1]에 대한 31종 Penner/GLM 이징 평가.
	// 경계 밖 입력은 [0, 1]로 클램프해 GLM Debug assert를 방지하며, Back/Elastic의 중간 오버슈트는 그대로 반환한다.
	ENGINE_API float EvaluateEasing(EEasingType type, float t) noexcept;

	// 시간 역행이 허용되지 않는 타이밍 워프용 평가 (결과를 [0, 1]로 제한).
	ENGINE_API float EvaluateEasingClamped01(EEasingType type, float t) noexcept;
}
