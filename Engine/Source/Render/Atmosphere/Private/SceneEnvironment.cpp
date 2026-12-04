#include "SceneEnvironment.h"

#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "FogComponent.h"
#include "RainVolumeComponent.h"
#include "LightComponent.h"
#include "SkyAtmosphereComponent.h"
#include "UnderwaterVolumeComponent.h"
#include "VolumetricCloudComponent.h"
#include "WindComponent.h"
#include "SurfaceWetnessComponent.h"
#include "SceneWeatherComponent.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <cmath>

namespace
{
	bool IsEnvironmentEntityActive(const entt::registry& registry, entt::entity entity)
	{
		const auto* flag = registry.try_get<Engine::FlagComponent>(entity);
		return !flag || (flag->IsActiveInHierarchy() && !HasFlag(flag->effectiveFlags, Engine::EEntityFlag::Dead));
	}

	template<class Component>
	entt::entity FindEnabledEnvironmentComponent(const entt::registry& registry)
	{
		for (auto [entity, component] : registry.view<const Component>().each())
			if (Engine::IsComponentEnabled(registry, entity, component) && IsEnvironmentEntityActive(registry, entity))
				return entity;
		return entt::null;
	}

	struct SceneWeatherTransition
	{
		entt::entity Source = entt::null;
		Engine::ESceneWeather Target = Engine::ESceneWeather::Clear;
		Engine::vec2 Start{ 0.0f };
		Engine::SceneWeather Current;
		Engine::f32 Elapsed = 0.0f;
		Engine::f32 Duration = 0.0f;
	};

	Engine::vec2 WeatherTarget(Engine::ESceneWeather condition)
	{
		using Engine::ESceneWeather;
		switch (condition)
		{
		case ESceneWeather::Overcast: return { 0.65f, 0.0f };
		case ESceneWeather::Rain: return { 1.0f, 1.0f };
		case ESceneWeather::Clearing: return { 0.2f, 0.0f };
		default: return { 0.0f, 0.0f };
		}
	}

	Engine::SceneCelestialLighting ResolveCelestialLighting(const entt::registry& registry)
	{
		using namespace Engine;
		SceneCelestialLighting result;
		entt::entity automaticSun = entt::null;
		for (auto [entity, source] : registry.view<const LightComponent>().each())
		{
			if (source.LightType != ELightType::Directional || !registry.all_of<WorldTransformComponent>(entity) ||
				!IsComponentEnabled(registry, entity, source) || !IsEnvironmentEntityActive(registry, entity))
				continue;

			if (source.AtmosphereRole == EAtmosphereLightRole::Sun && result.Sun == entt::null)
				result.Sun = entity;
			else if (source.AtmosphereRole == EAtmosphereLightRole::Moon && result.Moon == entt::null)
				result.Moon = entity;
			else if (source.AtmosphereRole == EAtmosphereLightRole::Automatic && automaticSun == entt::null)
				automaticSun = entity;
		}
		if (result.Sun == entt::null)
			result.Sun = automaticSun;

		const auto* sky = registry.try_get<SkyAtmosphereComponent>(FindSceneSky(registry));
		if (!sky) return result;

		const bool validTime = std::isfinite(sky->TimeOfDay) && std::isfinite(sky->Latitude);
		if (validTime)
		{
			result.SunDirection = sky->GetSunDirection();
			const f32 offset = std::isfinite(sky->MoonOrbitOffsetHours) ? std::clamp(sky->MoonOrbitOffsetHours, 0.0f, 24.0f) : 12.0f;
			const f32 tilt = std::isfinite(sky->MoonOrbitTilt) ? std::clamp(sky->MoonOrbitTilt, -90.0f, 90.0f) : 0.0f;
			const f32 hour = glm::radians((std::fmod(sky->TimeOfDay, 24.0f) - 12.0f + offset) * 15.0f);
			const f32 latitude = glm::radians(std::remainder(sky->Latitude, 360.0f) + tilt);
			const f32 sinHour = std::sin(hour), cosHour = std::cos(hour);
			const f32 sinLatitude = std::sin(latitude), cosLatitude = std::cos(latitude);
			result.MoonDirection = vec3(sinHour, cosHour * cosLatitude, -cosHour * sinLatitude);
			result.MoonTangent = vec3(cosHour, -sinHour * cosLatitude, sinHour * sinLatitude);
		}

		// shortcut: an authored phase and a 24-hour orbit, extend when a multi-day calendar is needed.
		const f32 phase = std::isfinite(sky->MoonPhase) ? std::clamp(sky->MoonPhase, 0.0f, 1.0f) : 0.5f;
		const f32 phaseAngle = glm::radians(360.0f * phase);
		result.MoonPhaseLight = vec2(std::sin(phaseAngle), -std::cos(phaseAngle));

		result.SunVisibility = glm::smoothstep(0.0f, std::sin(glm::radians(4.0f)), result.SunDirection.y);
		result.SyncDirectionalLights = validTime && sky->AutoSyncDirectionalLight;
		result.SunColor = sky->CustomSunColor;
		result.SunIntensity = sky->CustomSunIntensity;
		if (const auto* sun = result.SyncDirectionalLights ? registry.try_get<LightComponent>(result.Sun) : nullptr)
		{
			result.SunColor = sun->Color;
			result.SunIntensity = sun->Intensity;
		}
		if (const auto* moon = result.SyncDirectionalLights ? registry.try_get<LightComponent>(result.Moon) : nullptr)
		{
			const auto& color = moon->Color;
			if (std::isfinite(color.r) && std::isfinite(color.g) && std::isfinite(color.b) && std::isfinite(moon->Intensity))
			{
				result.MoonColor = glm::max(color, vec3(0.0f));
				result.MoonIntensity = glm::max(moon->Intensity, 0.0f);
			}
		}

		const f32 night = 1.0f - glm::smoothstep(std::sin(glm::radians(-12.0f)),
			std::sin(glm::radians(-3.0f)), result.SunDirection.y);
		const f32 aboveHorizon = glm::smoothstep(0.0f, std::sin(glm::radians(3.0f)), result.MoonDirection.y);
		result.MoonVisibility = night * aboveHorizon * (0.5f + 0.5f * result.MoonPhaseLight.y);
		return result;
	}
}

namespace Engine
{
	UnderwaterViewData ResolveUnderwaterView(const entt::registry& registry, const vec3& cameraPosition)
	{
		UnderwaterViewData result;
		const auto finite = [](const vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		};
		if (!finite(cameraPosition))
			return result;

		for (auto [entity, volume, transform] : registry.view<const UnderwaterVolumeComponent, const WorldTransformComponent>().each())
		{
			if (!IsComponentEnabled(registry, entity, volume) || !IsEnvironmentEntityActive(registry, entity))
				continue;
			const vec3 center(transform.worldMatrix[3]);
			if (!finite(center) || !finite(volume.HalfExtents) || glm::any(glm::lessThanEqual(volume.HalfExtents, vec3(0.0f))) ||
				!std::isfinite(volume.Density) || volume.Density <= 0.0f || !finite(volume.ScatterColor))
				continue;
			const vec3 minimum = center - volume.HalfExtents;
			const vec3 maximum = center + volume.HalfExtents;
			if (glm::any(glm::lessThan(cameraPosition, minimum)) || glm::any(glm::greaterThan(cameraPosition, maximum)))
				continue;

			const f32 immersion = glm::smoothstep(0.0f, 0.18f, maximum.y - cameraPosition.y);
			if (immersion <= result.MinimumAndImmersion.w)
				continue;
			result.MinimumAndImmersion = vec4(minimum, immersion);
			result.MaximumAndDensity = vec4(maximum, std::min(volume.Density, 2.0f));
			result.ScatterColor = vec4(glm::clamp(volume.ScatterColor, vec3(0.0f), vec3(1.0f)), 0.0f);
			if (immersion >= 1.0f)
				break;
		}
		return result;
	}

	entt::entity FindSceneSky(const entt::registry& registry)
	{
		return FindEnabledEnvironmentComponent<SkyAtmosphereComponent>(registry);
	}

	entt::entity FindSceneSun(const entt::registry& registry)
	{
		return ResolveCelestialLighting(registry).Sun;
	}

	SceneCelestialLighting UpdateSceneCelestialLighting(entt::registry& registry)
	{
		const auto result = ResolveCelestialLighting(registry);
		if (auto* previous = registry.ctx().find<SceneCelestialLighting>())
			*previous = result;
		else
			registry.ctx().emplace<SceneCelestialLighting>(result);
		return result;
	}

	SceneCelestialLighting ReadSceneCelestialLighting(const entt::registry& registry)
	{
		if (const auto* previous = registry.ctx().find<SceneCelestialLighting>())
			return *previous;
		return ResolveCelestialLighting(registry);
	}

	const WindComponent* FindSceneWind(const entt::registry& registry)
	{
		return registry.try_get<WindComponent>(FindEnabledEnvironmentComponent<WindComponent>(registry));
	}

	vec4 ReadSceneWindMotion(const WindComponent* wind)
	{
		if (!wind) return vec4(0.0f);
		const f32 lengthSquared = glm::dot(wind->Direction, wind->Direction);
		const vec2 direction = std::isfinite(lengthSquared) && lengthSquared > 1e-6f
			? wind->Direction * glm::inversesqrt(lengthSquared) : vec2(0.0f);
		const f32 speed = std::isfinite(wind->Speed) ? std::clamp(wind->Speed, 0.0f, 50.0f) : 0.0f;
		const f32 strength = std::isfinite(wind->Strength) ? std::clamp(wind->Strength, 0.0f, 2.0f) : 0.0f;
		return vec4(direction, speed, strength);
	}

	void UpdateSceneWeather(entt::registry& registry, f32 dt)
	{
		const auto entity = FindEnabledEnvironmentComponent<SceneWeatherComponent>(registry);
		const auto* weather = registry.try_get<SceneWeatherComponent>(entity);
		if (!weather)
		{
			registry.ctx().erase<SceneWeatherTransition>();
			return;
		}
		if (!std::isfinite(dt) || dt <= 0.0f) return;

		const vec2 target = WeatherTarget(weather->Condition);
		auto& state = registry.ctx().emplace<SceneWeatherTransition>();
		if (state.Source != entity)
		{
			state = { entity, weather->Condition, target, { target.x, target.y, 0.0f } };
		}
		else if (state.Target != weather->Condition)
		{
			state.Target = weather->Condition;
			state.Start = vec2(state.Current.Overcast, state.Current.Rain);
			state.Elapsed = 0.0f;
			state.Duration = std::isfinite(weather->TransitionSeconds) ? std::clamp(weather->TransitionSeconds, 0.0f, 60.0f) : 5.0f;
		}

		state.Elapsed = std::min(state.Elapsed + dt, state.Duration);
		const f32 progress = state.Duration > 0.0f ? glm::smoothstep(0.0f, 1.0f, state.Elapsed / state.Duration) : 1.0f;
		const vec2 current = glm::mix(state.Start, target, progress);
		state.Current.Overcast = current.x;
		state.Current.Rain = current.y;
		state.Current.Wetness += std::clamp(current.y - state.Current.Wetness, -dt / 24.0f, dt / 8.0f);
	}

	SceneWeather ReadSceneWeather(const entt::registry& registry)
	{
		const auto entity = FindEnabledEnvironmentComponent<SceneWeatherComponent>(registry);
		const auto* weather = registry.try_get<SceneWeatherComponent>(entity);
		if (!weather) return {};
		if (const auto* state = registry.ctx().find<SceneWeatherTransition>(); state && state->Source == entity)
		{
			auto result = state->Current;
			result.RenderRain = weather->RenderRain;
			return result;
		}
		const vec2 target = WeatherTarget(weather->Condition);
		return { target.x, target.y, 0.0f, weather->RenderRain };
	}

	std::vector<SceneRainBox> CollectSceneRainBoxes(const entt::registry& registry)
	{
		std::vector<SceneRainBox> boxes;
		for (auto [entity, rain, transform] : registry.view<const RainVolumeComponent, const WorldTransformComponent>().each())
		{
			if (!IsComponentEnabled(registry, entity, rain) || !IsEnvironmentEntityActive(registry, entity) || !std::isfinite(rain.Intensity))
				continue;
			const vec3 center(transform.worldMatrix[3]);
			const vec3 extent = rain.HalfExtents;
			if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
				!std::isfinite(extent.x) || !std::isfinite(extent.y) || !std::isfinite(extent.z) ||
				glm::any(glm::lessThanEqual(extent, vec3(0.0f))))
				continue;
			const vec3 halfExtents = glm::min(extent, vec3(1000.0f));
			boxes.push_back({ center - halfExtents, center + halfExtents, std::clamp(rain.Intensity, 0.0f, 1.0f) });
		}
		return boxes;
	}

	f32 ResolveSceneRainAt(const vec3& position, f32 sceneRain, std::span<const SceneRainBox> boxes)
	{
		f32 localRain = -1.0f;
		for (const auto& box : boxes)
			if (glm::all(glm::greaterThanEqual(position, box.Minimum)) && glm::all(glm::lessThanEqual(position, box.Maximum)))
				localRain = std::max(localRain, box.Intensity);
		return localRain >= 0.0f ? localRain : sceneRain;
	}

	SceneEnvironment ResolveSceneEnvironment(const entt::registry& registry)
	{
		const auto* wetness = registry.try_get<SurfaceWetnessComponent>(FindEnabledEnvironmentComponent<SurfaceWetnessComponent>(registry));
		const f32 surfaceWetness = wetness && std::isfinite(wetness->Wetness) ? std::clamp(wetness->Wetness, 0.0f, 1.0f) : 0.0f;
		const auto weather = ReadSceneWeather(registry);
		return {
			registry.try_get<SkyAtmosphereComponent>(FindSceneSky(registry)),
			ReadSceneCelestialLighting(registry),
			registry.try_get<VolumetricCloudComponent>(FindEnabledEnvironmentComponent<VolumetricCloudComponent>(registry)),
			FindSceneWind(registry),
			registry.try_get<FogComponent>(FindEnabledEnvironmentComponent<FogComponent>(registry)),
			std::max(surfaceWetness, weather.Wetness),
			weather
		};
	}
}
