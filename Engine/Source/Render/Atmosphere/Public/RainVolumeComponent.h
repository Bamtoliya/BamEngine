#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_RAIN_VOLUME"), CATEGORY("CATEGORY_RENDER"))
	struct RainVolumeComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool IsEnabled = true;
		static constexpr auto ComponentEnableMember = &RainVolumeComponent::IsEnabled;

		// The entity's world translation is the center of this axis-aligned box in meters.
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.1f, 1000.0f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_RAIN_HALF_EXTENTS"))
		vec3 HalfExtents{ 6.0f, 5.0f, 6.0f };

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 16.0f, 0.05f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_RAIN_INTENSITY"))
		f32 Intensity = 1.0f;
	};
}
