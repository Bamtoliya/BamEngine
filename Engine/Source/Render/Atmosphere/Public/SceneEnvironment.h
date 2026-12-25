#pragma once

#include "Engine_API.h"
#include "RainImpactWetness.h"
#include "Types.h"
#include <entt/entity/registry.hpp>
#include <span>
#include <vector>

namespace Engine
{
	class MaterialInterface;
	class RHITexture;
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
		vec3 SunTransmittance{ 1.0f, 1.0f, 1.0f };
		bool UsePhysicalUnits = false;
	};

	struct SceneWeather
	{
		f32 Overcast = 0.0f;
		f32 Rain = 0.0f;
		f32 Wetness = 0.0f;
		f32 Snow = 0.0f;
		f32 Ash = 0.0f;
		f32 Accumulation = 0.0f;       // 현재 누적 눈/재 퇴적량 (0~1)
		uint32 AccumulationType = 0u;  // 0: None, 1: Snow, 2: Ash
		f32 MinAltitude = -1000.0f;
		f32 WeatherMapScale = 250.0f;
		f32 WeatherMapContrast = 0.6f;
		bool UseWeatherMap = false;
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
		// 물 표면 머티리얼(waterSurfacePS) 아래에서만 채운다. ScatterTint.w가 1이면 대기 패스가 이 계수와 픽셀별 수면선을 쓴다(물 렌더링 계획 3.13절 R4b).
		vec4 Absorption{ 0.0f };  // rgb: 흡수(1/m), w: 후방 산란(1/m)
		vec4 ScatterTint{ 0.0f }; // rgb: 머티리얼 ScatterTint, w: 1이면 물 표면 광학
		vec4 Surface{ 0.0f };     // x: 정지 수면 Y, y: 파도 진폭 배율(0이면 파도 없음, R6c-3), z: 배율을 곱한 파도 진폭 합(m), w: 렌더러 customData.w(음수면 고정 파도 시각 −w)
		vec4 Caustics{ 0.0f };    // x: 머티리얼 CausticStrength, y: RippleStrength (R4c 빛줄기·물속 커스틱)
	};
	static_assert(sizeof(UnderwaterViewData) == 112);

	// 조명 패스가 물 패스에 묶은 물 조명 값(WaterLightingData, b1·t11·t14 space3)을 대기 패스도 쓰도록 렌더 스레드에서 매 프레임 채운다.
	// Constants가 비어 있으면 이번 프레임에 채우지 않았다. 텍스처는 Constants의 HasPrefilteredMap·SkyViewSun.w가 켜졌을 때만 쓴다.
	struct WaterViewBinding
	{
		std::vector<uint8> Constants;
		RHITexture* Prefiltered = nullptr;
		RHITexture* SkyViewLut = nullptr;
		RHITexture* RaytracedReflection = nullptr;
	};

	// waterMaterial이 있으면 물 표면 광학을 쓸 때 그 머티리얼을 돌려준다(잔물결 맵 등 GPU 리소스용). 없으면 nullptr.
	ENGINE_API UnderwaterViewData ResolveUnderwaterView(const entt::registry& registry, const vec3& cameraPosition,
		const MaterialInterface** waterMaterial = nullptr);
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
