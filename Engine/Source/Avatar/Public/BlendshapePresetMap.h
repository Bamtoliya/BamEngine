#pragma once

#include "Engine_API.h"

#include <span>
#include <string>
#include <unordered_map>

namespace Engine::Avatar
{
	// ARKit 52 / MediaPipe / VMC / LipSync 표준 표정 키를
	// 실제 메시의 Morph Target 이름(VRoid Fcl_*, VRM 1.0, ARKit 52 등)에 자동 매핑한다.
	class ENGINE_API BlendshapePresetMap
	{
	public:
		// meshMorphNames에 실제로 존재하는 타깃을 찾아 (외부 표준 키 -> 실제 메시 모프 이름) 별칭 맵을 생성한다.
		[[nodiscard]] static std::unordered_map<std::string, std::string> BuildAutoAliases(
			std::span<const std::string> meshMorphNames);
	};
}
