#pragma once

#include "FogComponent.h"
#include "RenderTargetTypes.h"
#include "WaterSurface.h"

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
		// 바다 파도 표(WaterSurface::BuildOceanSpectrum). oceanWaves.hlsli의 정점 변위와 CPU 부력이 같은 값을 쓴다.
		uint32 OceanWaveCount = 0;
		f32 OceanUnresolvedSlopeVariance = 0.0f; // 러프니스로 옮길 표현 밖 물결의 평균 제곱 기울기
		vec2 OceanPadding{ 0.0f };
		vec4 OceanWaveShape[Engine::WaterSurface::kMaxOceanWaves]{};  // 방향 XZ, 파장(m), 진폭(m)
		vec4 OceanWaveMotion[Engine::WaterSurface::kMaxOceanWaves]{}; // 뾰족함, 위상(rad)
		vec4 OceanRipple{ 1.0f, 0.0f, 0.0f, 8.0f }; // 잔물결 기울기 맵: 풍향 XZ, 기울기 분산, 첫 층 타일 크기(m)
		// IBL이 없을 때 반사 하늘로 쓰는 SkyView LUT(t14, space3). 하늘 패스가 이번 프레임에 구운 것과 같다.
		vec4 SkyViewSun{ 0.0f, 1.0f, 0.0f, 0.0f }; // LUT를 구운 태양 방향, w: LUT가 묶였으면 1
		vec4 SkyViewRadiance{ 0.0f };              // LUT 값에 곱할 태양 복사(rgb, 하늘 패스와 같은 배율), w: 행성 중심~카메라 거리(m)
	};
	static_assert(sizeof(WaterLightingData) == 752 && offsetof(WaterLightingData, SunDirection) == 48);
	static_assert(offsetof(WaterLightingData, SkyViewSun) == 720 && offsetof(WaterLightingData, SkyViewRadiance) == 736);
	static_assert(offsetof(WaterLightingData, OceanWaveCount) == 176 && offsetof(WaterLightingData, OceanWaveShape) == 192);
	static_assert(offsetof(WaterLightingData, OceanWaveMotion) == 448 && offsetof(WaterLightingData, OceanRipple) == 704);
	static_assert(offsetof(WaterLightingData, HasPrefilteredMap) == 108 && offsetof(WaterLightingData, HasSceneLighting) == 124);
	static_assert(offsetof(WaterLightingData, MoonDirection) == 128 && offsetof(WaterLightingData, UnderwaterImmersion) == 140);
	static_assert(offsetof(WaterLightingData, Aerial) == 144);

	Engine::FogData BuildSceneFogData(const Engine::SceneEnvironment& environment);
	WaterLightingData BuildWaterLighting(const Engine::SceneEnvironment& environment, const Engine::SkyAtmosphereData& skyData,
		const Engine::Scene* scene, const Engine::FogData& fog, const CameraBuffer& camera);
}
