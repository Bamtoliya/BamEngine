#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
	ENUM(DISPLAY_NAME("ENUM_SCENE_WEATHER"))
	enum class ESceneWeather : uint8
	{
		Clear,
		Overcast,
		Rain,
		Clearing
	};

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_SCENE_WEATHER"), CATEGORY("CATEGORY_RENDER"))
	struct SceneWeatherComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool IsEnabled = true;
		static constexpr auto ComponentEnableMember = &SceneWeatherComponent::IsEnabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_CONDITION"))
		ESceneWeather Condition = ESceneWeather::Clear;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 60.0f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_TRANSITION_SECONDS"))
		f32 TransitionSeconds = 5.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_RENDER_SCENE_RAIN"))
		bool RenderRain = false;
	};
}
