#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
	ENUM(DISPLAY_NAME("ENUM_WET_SURFACE_RESPONSE"))
	enum class EWetSurfaceResponse : uint8
	{
		Cloth,
		CoatedLeather
	};

	// Attach to the skinned mesh entity for each authored material region.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_SURFACE_WETNESS_RECEIVER"), CATEGORY("CATEGORY_RENDER"))
	struct SurfaceWetnessReceiverComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool IsEnabled = true;
		static constexpr auto ComponentEnableMember = &SurfaceWetnessReceiverComponent::IsEnabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WET_SURFACE_RESPONSE"))
		EWetSurfaceResponse Response = EWetSurfaceResponse::Cloth;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WET_SURFACE_SAMPLE_POINT"))
		vec3 SamplePoint{ 0.0f, 1.6f, 0.0f }; // Offset in the animator root's local space.

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f), DISPLAY_NAME("PROP_WET_SURFACE_EXPOSURE"))
		f32 Exposure = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WET_SURFACE_VERTEX_ALPHA"))
		bool UseVertexAlpha = false;

		PROPERTY(NOSERIALIZE, VISIBLE(false))
		f32 AbsorbedWater = 0.0f;

		PROPERTY(NOSERIALIZE, VISIBLE(false))
		f32 SurfaceWater = 0.0f;
	};
}
