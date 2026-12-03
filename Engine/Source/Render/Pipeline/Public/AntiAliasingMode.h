#pragma once

#include <cstdint>

namespace Engine
{
	// 기존 TemporalAAMode 저장값에 FXAA를 추가한다.
	enum class EAntiAliasingMode : std::int32_t
	{
		Inherit = 0,
		TAA = 1,
		Off = 2,
		FXAA = 3,
	};

	constexpr bool IsValidAntiAliasingMode(std::int32_t value)
	{
		return value >= 0 && value <= static_cast<std::int32_t>(EAntiAliasingMode::FXAA);
	}

	constexpr EAntiAliasingMode ToAntiAliasingMode(std::int32_t value)
	{
		return IsValidAntiAliasingMode(value) ? static_cast<EAntiAliasingMode>(value) : EAntiAliasingMode::Inherit;
	}

	constexpr EAntiAliasingMode ResolveAntiAliasingMode(EAntiAliasingMode project,
		EAntiAliasingMode graphics = EAntiAliasingMode::Inherit, EAntiAliasingMode viewport = EAntiAliasingMode::Inherit)
	{
		if (viewport != EAntiAliasingMode::Inherit)
			return viewport;
		if (graphics != EAntiAliasingMode::Inherit)
			return graphics;
		return project == EAntiAliasingMode::Inherit ? EAntiAliasingMode::Off : project;
	}
}
