#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
	STRUCT(COMPONENT, CATEGORY("CATEGORY_CAMERA"), DISPLAY_NAME("STRUCT_CAMERA_2D_ROOM"))
	struct Camera2DRoomComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool Enable = true;
		static constexpr auto ComponentEnableMember = &Camera2DRoomComponent::Enable;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_BOUNDS"), DISPLAY_NAME("PROP_CAMERA_ROOM_MIN"))
		vec2 roomMin{ -20.0f, -10.0f };

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_BOUNDS"), DISPLAY_NAME("PROP_CAMERA_ROOM_MAX"))
		vec2 roomMax{ 20.0f, 10.0f };
	};
}
