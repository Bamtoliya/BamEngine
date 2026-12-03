#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"
#include <glm/glm.hpp>

namespace Engine
{
	ENUM()
	enum class ENavMeshMovement : uint8
	{
		Jump,
		Drop
	};

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_NAV_MESH_LINK"), CATEGORY("CATEGORY_NAVIGATION"))
	struct NavMeshLinkComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool enabled = true;

		static constexpr auto ComponentEnableMember = &NavMeshLinkComponent::enabled;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_NAV_MESH_LINK_LANDING_OFFSET"), CATEGORY("CATEGORY_NAV_MOVEMENT"))
		vec3 landingOffset{ 0.0f, 0.0f, 2.0f };

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_NAV_MESH_LINK_MOVEMENT"), CATEGORY("CATEGORY_NAV_MOVEMENT"))
		ENavMeshMovement movement = ENavMeshMovement::Jump;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_NAV_MESH_LINK_BIDIRECTIONAL"), EDITCONDITION(movement == Jump),
		    CATEGORY("CATEGORY_NAV_MOVEMENT"))
		bool bidirectional = false;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_DURATION"), RANGE(0.01f, 60.0f), CATEGORY("CATEGORY_NAV_MOVEMENT"))
		f32 duration = 0.5f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_NAV_MESH_LINK_ARC_HEIGHT"), RANGE(0.0f, 100.0f),
		    CATEGORY("CATEGORY_NAV_MOVEMENT"), EDITCONDITION(movement == Jump))
		f32 arcHeight = 1.0f;
	};
}
