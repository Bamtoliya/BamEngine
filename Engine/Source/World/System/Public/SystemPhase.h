#pragma once

#include "Types.h"

namespace Engine
{
	// 시스템이 관여하는 실행 페이즈 (비트마스크)
	enum class ESystemPhase : uint8
	{
		Gameplay = 1 << 0,  // 물리(Physics), 게임스크립트(Graph) 등 게임 규칙 및 상태 변형 로직
		Presentation = 1 << 1,  // 파티클(Particle), 애니메이션(Animation) 등 시각적 표현 및 연출
		All = Gameplay | Presentation
	};
}
