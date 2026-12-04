#pragma once

#include <reflection/Annotations.h>
#include "Types.h"
#include "EnumBit.h"

namespace Engine
{
	ENUM(DISPLAY_NAME("ENUM_LIGHT_TYPE"))
	enum class ELightType
	{
		Point = 0,
		Directional = 1,
		Spot = 2,
		Sky = 3
	};

	ENUM(DISPLAY_NAME("ENUM_ATMOSPHERE_LIGHT_ROLE"))
	enum class EAtmosphereLightRole : uint8
	{
		Automatic = 0,
		Sun = 1,
		Moon = 2,
		None = 3
	};

	ENUM(DISPLAY_NAME("ENUM_ATTENUATION_MODE"))
	enum class EAttenuationMode : uint8
	{
		Coefficients = 0,
		InverseSquare = 1,
		Disabled = 2
	};

	ENUM(BITMASK, DISPLAY_NAME("ENUM_LIGHT_FLAGS"))
		enum class ELightFlags
	{
		None = 0,
		CastShadows = 1 << 0,
		UseInForwardRendering = 1 << 1,
		UseInDeferredRendering = 1 << 2,
		Volumetric = 1 << 3,
		AffectDiffuse = 1 << 4,
		AffectSpecular = 1 << 5
	};

	ENABLE_BITMASK_OPERATORS(ELightFlags)
}