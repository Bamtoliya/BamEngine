#pragma once

#include "Types.h"
#include <array>

namespace Engine
{
	struct RainWetnessPatch
	{
		vec4 PositionAndStrength{ 0.0f };
		vec4 NormalAndHold{ 0.0f }; // xyz: surface normal, w: seconds before drying.
	};
	static_assert(sizeof(RainWetnessPatch) == 32);

	struct GroundWetnessGrid
	{
		static constexpr uint32 Side = 64;
		vec4 CenterAndWidth{ 0.0f };
		std::array<vec4, Side * Side / 4> Water{};
	};
	static_assert(sizeof(GroundWetnessGrid) == 16400);

	struct RainImpactWetness
	{
		static constexpr uint32 Capacity = 24;
		std::array<RainWetnessPatch, Capacity> Patches{};
		uint32 Count = 0;
	};
}
