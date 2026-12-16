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
		Clearing,
		Snow,
		Blizzard,
		Ashfall
	};

	ENUM(DISPLAY_NAME("ENUM_WEATHER_ACCUMULATION_TYPE"))
	enum class EWeatherAccumulationType : uint8
	{
		None = 0,
		Snow = 1,
		Ash = 2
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

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 16.0f, 0.05f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_RAIN_INTENSITY"))
		f32 RainIntensity = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_RAIN_IMPACT_WETNESS"))
		bool UseImpactWetness = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 32.0f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_RAIN_GROUND_WIDTH"))
		f32 GroundWetnessWidth = 0.0f; // Square ground region centered on this entity, in world meters.

		// ── Phase W1: 눈·재 표면 퇴적 및 공간 WeatherMap 제어 ──
		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_ACCUMULATION_TYPE"))
		EWeatherAccumulationType AccumulationType = EWeatherAccumulationType::None;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_ACCUMULATION_AMOUNT"))
		f32 AccumulationAmount = 0.0f; // 초기/고정 퇴적량 (0~1). AccumulationRate == 0이면 이 값을 유지

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 0.5f, 0.005f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_ACCUMULATION_RATE"))
		f32 AccumulationRate = 0.02f; // 강설/강재 시 초당 쌓임 속도

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 0.5f, 0.005f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_MELT_RATE"))
		f32 MeltRate = 0.01f; // 강수 종료 시 초당 녹음/날림 속도

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(-1000.0f, 2000.0f, 0.5f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_MIN_ALTITUDE"))
		f32 AccumulationMinAltitude = -1000.0f; // 이 고도(m) 이상부터 눈/재가 쌓임

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_USE_MAP"))
		bool UseWeatherMap = true; // 공간 WeatherMap으로 지역별 강수·퇴적량 변조

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(20.0f, 4000.0f, 5.0f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_MAP_SCALE"))
		f32 WeatherMapScale = 250.0f; // 지표 WeatherMap 1타일 크기 (m)

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), CATEGORY("CATEGORY_RENDER"), DISPLAY_NAME("PROP_WEATHER_MAP_CONTRAST"))
		f32 WeatherMapContrast = 0.6f; // 0: 씬 전체 균일, 1: WeatherMap 분포 강하게 반영
	};
}
