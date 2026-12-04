#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_SURFACE_WETNESS"), CATEGORY("CATEGORY_RENDER"))
	struct SurfaceWetnessComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool IsEnabled = true;
		static constexpr auto ComponentEnableMember = &SurfaceWetnessComponent::IsEnabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_SURFACE_WETNESS"))
		f32 Wetness = 0.0f;
	};
}
