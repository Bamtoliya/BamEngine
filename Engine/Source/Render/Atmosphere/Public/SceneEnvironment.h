#pragma once

#include "Engine_API.h"
#include "RainImpactWetness.h"
#include "Types.h"
#include <entt/entity/registry.hpp>
#include <span>
#include <vector>

namespace Engine
{
	class Scene;
	inline constexpr f32 MaxSceneRainIntensity = 16.0f;
	struct SkyAtmosphereComponent;
	struct VolumetricCloudComponent;
	struct WindComponent;
	struct FogComponent;

	// Directions point from the scene toward the celestial body.
	struct SceneCelestialLighting
	{
		entt::entity Sun = entt::null;
		entt::entity Moon = entt::null;
		vec3 SunDirection{ 0.0f, 1.0f, 0.0f };
		vec3 SunColor{ 1.0f, 0.95f, 0.85f };
		f32 SunIntensity = 2.5f;
		f32 SunVisibility = 1.0f;
		vec3 MoonDirection{ 0.0f, -1.0f, 0.0f };
		vec3 MoonTangent{ 1.0f, 0.0f, 0.0f };
		vec2 MoonPhaseLight{ 0.0f, 1.0f };
		vec3 MoonColor{ 0.0f };
		f32 MoonIntensity = 0.0f;
		f32 MoonVisibility = 0.0f;
		bool SyncDirectionalLights = false;
	};

	struct SceneWeather
	{
		f32 Overcast = 0.0f;
		f32 Rain = 0.0f;
		f32 Wetness = 0.0f;
		bool RenderRain = false;
		bool UseImpactWetness = false;

		f32 SunTransmission() const { return 1.0f - 0.7f * Overcast; }
	};

	struct SceneRainBox
	{
		vec3 Minimum;
		vec3 Maximum;
		f32 Intensity;
	};

	// Read from one scene. Component pointers are valid only until the registry changes.
	struct SceneEnvironment
	{
		const SkyAtmosphereComponent* Sky = nullptr;
		SceneCelestialLighting Celestial;
		const VolumetricCloudComponent* Clouds = nullptr;
		const WindComponent* Wind = nullptr;
		const FogComponent* Fog = nullptr;
		f32 SurfaceWetness = 0.0f;
		SceneWeather Weather;
	};

	struct UnderwaterViewData
	{
		vec4 MinimumAndImmersion{ 0.0f };
		vec4 MaximumAndDensity{ 0.0f };
		vec4 ScatterColor{ 0.0f };
	};
	static_assert(sizeof(UnderwaterViewData) == 48);

	ENGINE_API UnderwaterViewData ResolveUnderwaterView(const entt::registry& registry, const vec3& cameraPosition);
	ENGINE_API entt::entity FindSceneSky(const entt::registry& registry);
	ENGINE_API entt::entity FindSceneSun(const entt::registry& registry);
	ENGINE_API SceneCelestialLighting UpdateSceneCelestialLighting(entt::registry& registry);
	ENGINE_API SceneCelestialLighting ReadSceneCelestialLighting(const entt::registry& registry);
	ENGINE_API const WindComponent* FindSceneWind(const entt::registry& registry);
	// Normalized world XZ direction, speed, then strength.
	ENGINE_API vec4 ReadSceneWindMotion(const WindComponent* wind);
	void UpdateSceneWeatherAndWetness(Scene& scene, f32 dt);
	ENGINE_API void UpdateSceneWeather(entt::registry& registry, f32 dt);
	ENGINE_API void UpdateSurfaceWetnessReceivers(Scene& scene, f32 dt);
	ENGINE_API void UpdateGroundWetness(Scene& scene, f32 dt);
	ENGINE_API SceneWeather ReadSceneWeather(const entt::registry& registry);
	ENGINE_API std::vector<SceneRainBox> CollectSceneRainBoxes(const entt::registry& registry);
	ENGINE_API f32 ResolveSceneRainAt(const vec3& position, f32 sceneRain, std::span<const SceneRainBox> boxes);
	ENGINE_API const RainImpactWetness* ReadRainImpactWetness(const entt::registry& registry);
	ENGINE_API void AddRainWetnessImpact(entt::registry& registry, const vec3& position, const vec3& normal, f32 intensity);
	ENGINE_API SceneEnvironment ResolveSceneEnvironment(const entt::registry& registry);
}
