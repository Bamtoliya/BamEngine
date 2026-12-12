#pragma once

#include "FogComponent.h"
#include "RenderTargetTypes.h"

struct CameraBuffer;

namespace Engine
{
	class Scene;
	struct SceneEnvironment;
	struct SkyAtmosphereData;
}

namespace Engine::DeferredSceneInputs
{
	inline constexpr uint32 WaterReflectionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 11;
	inline constexpr uint32 SkyViewSlot = MAX_MATERIAL_TEXTURE_SLOTS + 14;
	inline constexpr uint32 CloudTraceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 22;
	inline constexpr uint32 AerialPerspectiveSlot = MAX_MATERIAL_TEXTURE_SLOTS + 16;
	inline constexpr const wchar_t* ScreenSpaceAOShaderKey = L"Resources/Shader/ScreenSpaceAmbientOcclusionCS";
	inline constexpr const wchar_t* ScreenSpaceAOShaderFile = L"screenSpaceAmbientOcclusionCS.cso";
	inline constexpr const wchar_t* RaytracedAOShaderKey = L"Resources/Shader/RaytracedAmbientOcclusionRTCS";
	inline constexpr const wchar_t* RaytracedAOShaderFile = L"raytracedAmbientOcclusionRTCS.cso";
	inline constexpr const wchar_t* AmbientOcclusionTemporalShaderKey = L"Resources/Shader/AmbientOcclusionTemporalCS";
	inline constexpr const wchar_t* AmbientOcclusionTemporalShaderFile = L"ambientOcclusionTemporalCS.cso";
	// 시간 누적 Compute의 입력(t14 이번 프레임 값, t15 이전 결과). 이후 그림자 마스크·반사가 같은 번호를 다시 묶는다.
	inline constexpr Engine::uint32 AmbientOcclusionRawSlot = MAX_MATERIAL_TEXTURE_SLOTS + 14;
	inline constexpr Engine::uint32 AmbientOcclusionHistorySlot = MAX_MATERIAL_TEXTURE_SLOTS + 15;

	struct AerialPerspectiveData
	{
		vec3 SunDirection{ 0.0f };
		uint32 Enabled = 0;
		vec3 SunRadiance{ 0.0f };
		float Padding = 0.0f;
	};
	static_assert(sizeof(AerialPerspectiveData) == 32 && offsetof(AerialPerspectiveData, SunRadiance) == 16);

	struct WaterLightingData
	{
		Engine::FogData Fog;
		vec3 SunDirection{ 0.0f, 1.0f, 0.0f };
		f32 SunIntensity = 0.0f;
		vec3 SunColor{ 0.0f };
		f32 MoonIntensity = 0.0f;
		vec3 MoonColor{ 0.0f };
		f32 IBLIntensity = 1.0f;
		vec3 SkyZenith{ 0.65f, 0.78f, 0.92f };
		uint32 HasPrefilteredMap = 0;
		vec3 SkyHorizon{ 0.35f, 0.48f, 0.65f };
		uint32 HasSceneLighting = 0;
		vec3 MoonDirection{ 0.0f, -1.0f, 0.0f };
		float UnderwaterImmersion = 0.0f;
		AerialPerspectiveData Aerial;
	};
	static_assert(sizeof(WaterLightingData) == 176 && offsetof(WaterLightingData, SunDirection) == 48);
	static_assert(offsetof(WaterLightingData, HasPrefilteredMap) == 108 && offsetof(WaterLightingData, HasSceneLighting) == 124);
	static_assert(offsetof(WaterLightingData, MoonDirection) == 128 && offsetof(WaterLightingData, UnderwaterImmersion) == 140);
	static_assert(offsetof(WaterLightingData, Aerial) == 144);

	Engine::FogData BuildSceneFogData(const Engine::SceneEnvironment& environment);
	WaterLightingData BuildWaterLighting(const Engine::SceneEnvironment& environment, const Engine::SkyAtmosphereData& skyData,
		const Engine::Scene* scene, const Engine::FogData& fog, const CameraBuffer& camera);
}
