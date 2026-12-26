#pragma once

#include "FogComponent.h"
#include "RenderTargetTypes.h"
#include "WaterSurface.h"
#include <array>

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
	// 물 패스(ForwardTransparent·OIT 누적)가 읽는 거품 지속성 버퍼(R5c-1). 거품 Compute에서는 이전 버퍼 입력이다.
	inline constexpr uint32 WaterFoamHistorySlot = MAX_MATERIAL_TEXTURE_SLOTS + 15;
	// GPU PBF 실제 수면 접촉점 밀도장(t12, space3). waterFoamHistoryCS·waterWakeCS가 입력으로 읽는다(aerialPerspective t16과 분리).
	inline constexpr uint32 WaterImpactMapSlot = MAX_MATERIAL_TEXTURE_SLOTS + 12;
	// 2D 해안선 SDF(t17, space3). waterWakeCS가 장애물 노이만 반사 경계로 읽는다(수면·거품은 space4 Bindless로 공유).
	inline constexpr uint32 WaterShoreSdfSlot = MAX_MATERIAL_TEXTURE_SLOTS + 17;
	// 물 패스(정점·픽셀)가 읽는 물체 항적 높이장(B1). 항적 Compute에서는 이전 상태 입력이다.
	inline constexpr uint32 WaterWakeSlot = MAX_MATERIAL_TEXTURE_SLOTS + 18;
	// 수면·3D 액체 전용 반해상도 DXR 레이트레이싱 반사(U1-2, t19, space3).
	inline constexpr uint32 WaterRaytracedReflectionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 19;
	// 베이크된 2D RG16F 강 유속장(Feature 4, t20, space3). waterWakeCS가 항적 하류 이류에 읽는다(거품·수면은 space4 Bindless 공유).
	inline constexpr uint32 WaterRiverFlowSlot = MAX_MATERIAL_TEXTURE_SLOTS + 20;
	// 수중 반해상도 시간 누적 볼류메트릭 빛줄기(Feature 5, t21, space3). postProcessAtmospherePS가 샘플링한다.
	inline constexpr uint32 UnderwaterGodRaysSlot = MAX_MATERIAL_TEXTURE_SLOTS + 21;
	inline constexpr const wchar_t* ScreenSpaceAOShaderKey = L"Resources/Shader/ScreenSpaceAmbientOcclusionCS";
	inline constexpr const wchar_t* ScreenSpaceAOShaderFile = L"screenSpaceAmbientOcclusionCS.cso";
	inline constexpr const wchar_t* RaytracedAOShaderKey = L"Resources/Shader/RaytracedAmbientOcclusionRTCS";
	inline constexpr const wchar_t* RaytracedAOShaderFile = L"raytracedAmbientOcclusionRTCS.cso";
	inline constexpr const wchar_t* AmbientOcclusionTemporalShaderKey = L"Resources/Shader/AmbientOcclusionTemporalCS";
	inline constexpr const wchar_t* AmbientOcclusionTemporalShaderFile = L"ambientOcclusionTemporalCS.cso";
	// 시간 누적 Compute의 입력(t14 이번 프레임 값, t15 이전 결과, t19 표면 모션 벡터). 이후 그림자 마스크·반사가 t14·t15를 다시 묶는다.
	inline constexpr Engine::uint32 AmbientOcclusionRawSlot = MAX_MATERIAL_TEXTURE_SLOTS + 14;
	inline constexpr Engine::uint32 AmbientOcclusionHistorySlot = MAX_MATERIAL_TEXTURE_SLOTS + 15;
	inline constexpr Engine::uint32 AmbientOcclusionMotionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 19;

	struct AerialPerspectiveData
	{
		vec3 SunDirection{ 0.0f };
		uint32 Enabled = 0;
		vec3 SunRadiance{ 0.0f };
		float Padding = 0.0f;
	};
	static_assert(sizeof(AerialPerspectiveData) == 32 && offsetof(AerialPerspectiveData, SunRadiance) == 16);

	inline constexpr uint32 MaxWaterPointLights = 8;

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
		uint32 HasWaterRaytracedReflection = 0u; // 1이면 t19(space3) 반해상도 DXR 수면 반사 활성(U1-2)
		f32 OceanPadding = 0.0f;
		vec4 OceanWaveShape[Engine::WaterSurface::kMaxOceanWaves]{};  // 방향 XZ, 파장(m), 진폭(m)
		vec4 OceanWaveMotion[Engine::WaterSurface::kMaxOceanWaves]{}; // 뾰족함, 위상(rad)
		vec4 OceanRipple{ 1.0f, 0.0f, 0.0f, 8.0f }; // 잔물결 기울기 맵: 풍향 XZ, 기울기 분산, 첫 층 타일 크기(m)
		// IBL이 없을 때 반사 하늘로 쓰는 SkyView LUT(t14, space3). 하늘 패스가 이번 프레임에 구운 것과 같다.
		vec4 SkyViewSun{ 0.0f, 1.0f, 0.0f, 0.0f }; // LUT를 구운 태양 방향, w: LUT가 묶였으면 1
		vec4 SkyViewRadiance{ 0.0f };              // LUT 값에 곱할 태양 복사(rgb, 하늘 패스와 같은 배율), w: 행성 중심~카메라 거리(m)
		// 거품 지속성 버퍼(R5c-1, t15): xy 버퍼 최소 정지 XZ(m), z 한 변 길이(m, 0이면 버퍼 없음), w 버퍼를 만든 파도 시각.
		vec4 FoamHistory{ 0.0f };
		// 물체 항적 높이장(B1, t18): xy 버퍼 최소 월드 XZ(m), z 한 변 길이(m, 0이면 없음), w 예약.
		vec4 WakeHeight{ 0.0f };
		// 수면 동적 포인트 라이트(야간 발광 추, 케미라이트, 랜턴 등). 최대 8개.
		uint32 PointLightCount = 0;
		uint32 PointLightPad[3]{ 0u, 0u, 0u };
		vec4 PointLightPosRange[MaxWaterPointLights]{};       // xyz = 월드 위치, w = 반경(m)
		vec4 PointLightColorIntensity[MaxWaterPointLights]{}; // rgb = 색상, w = 세기
		// U3-1: GPU FFT 오션 변위·법선/야코비안(space4 Bindless 텍스처 인덱스). 0xFFFFFFFF이면 비활성.
		uint32 OceanFftDispTex = 0xFFFFFFFFu;
		uint32 OceanFftNormJacTex = 0xFFFFFFFFu;
		f32 OceanFftPatchSize = 100.0f;
		f32 OceanFftBlend = 0.0f;
		// U3-3: 2D 천수 방정식(SWE) 시뮬레이션 영역(xy = OriginXZ, zw = ExtentXZ, z <= 0이면 비활성) 및 surface 텍스처(space4 Bindless).
		vec4 ShallowWaterDomain{ 0.0f };
		uint32 ShallowWaterSurfaceTex = 0xFFFFFFFFu;
		f32 ShallowWaterCellSize = 0.5f;
		f32 ShallowWaterRestY = 0.0f;
		f32 ShallowWaterPad = 0.0f;
		// 해안선 2D SDF(R=signedDist m, GB=벽→물 법선 XZ, A=수심 m, space4 Bindless). z<=0 또는 0xFFFFFFFF이면 비활성.
		vec4 ShoreSdfDomain{ 0.0f }; // xy = OriginXZ, z = Span(m), w = WaterY(m)
		uint32 ShoreSdfTex = 0xFFFFFFFFu;
		f32 ShoreSdfCellSize = 0.5f;
		f32 ShoreReflectStrength = 1.0f;
		f32 ShoreSdfPad = 0.0f;
		// Feature (4): 베이크된 2D RG16F 강 유속장(xy = OriginXZ m, z = Span m <=0 비활성, w = MaxSpeed m/s, space4 Bindless).
		vec4 RiverFlowDomain{ 0.0f };
		uint32 RiverFlowTex = 0xFFFFFFFFu;
		f32 RiverFlowStrength = 1.0f;
		// Feature (2): 통합 GPU 스플래시 8x8 플립북 컬러/옵티컬 플로우 아틀라스(space4 Bindless, 0xFFFFFFFFu 비활성/프로시저럴).
		uint32 SplashAtlasTex = 0xFFFFFFFFu;
		uint32 SplashFlowMapTex = 0xFFFFFFFFu;
		// Feature (3): 해안선·폭포 바위 수막 파라미터(U2-4.4..U2-4.6).
		f32 WetnessFilmStrength = 1.0f;
		f32 WetnessStreakSpeed = 1.0f;
		f32 WetnessPorosityDarken = 0.56f;
		f32 WetnessPad = 0.0f;
	};
	static_assert(sizeof(WaterLightingData) == 1184 && offsetof(WaterLightingData, SunDirection) == 48);
	static_assert(offsetof(WaterLightingData, OceanFftDispTex) == 1056 && offsetof(WaterLightingData, ShallowWaterDomain) == 1072 && offsetof(WaterLightingData, ShallowWaterSurfaceTex) == 1088);
	static_assert(offsetof(WaterLightingData, ShoreSdfDomain) == 1104 && offsetof(WaterLightingData, ShoreSdfTex) == 1120);
	static_assert(offsetof(WaterLightingData, RiverFlowDomain) == 1136 && offsetof(WaterLightingData, RiverFlowTex) == 1152 && offsetof(WaterLightingData, RiverFlowStrength) == 1156);
	static_assert(offsetof(WaterLightingData, SplashAtlasTex) == 1160 && offsetof(WaterLightingData, SplashFlowMapTex) == 1164);
	static_assert(offsetof(WaterLightingData, WetnessFilmStrength) == 1168 && offsetof(WaterLightingData, WetnessStreakSpeed) == 1172 && offsetof(WaterLightingData, WetnessPorosityDarken) == 1176);
	static_assert(offsetof(WaterLightingData, PointLightCount) == 784 && offsetof(WaterLightingData, PointLightPosRange) == 800 && offsetof(WaterLightingData, PointLightColorIntensity) == 928);
	static_assert(offsetof(WaterLightingData, FoamHistory) == 752 && offsetof(WaterLightingData, WakeHeight) == 768);
	static_assert(offsetof(WaterLightingData, SkyViewSun) == 720 && offsetof(WaterLightingData, SkyViewRadiance) == 736);
	static_assert(offsetof(WaterLightingData, OceanWaveCount) == 176 && offsetof(WaterLightingData, OceanWaveShape) == 192);
	static_assert(offsetof(WaterLightingData, OceanWaveMotion) == 448 && offsetof(WaterLightingData, OceanRipple) == 704);
	static_assert(offsetof(WaterLightingData, HasPrefilteredMap) == 108 && offsetof(WaterLightingData, HasSceneLighting) == 124);
	static_assert(offsetof(WaterLightingData, MoonDirection) == 128 && offsetof(WaterLightingData, UnderwaterImmersion) == 140);
	static_assert(offsetof(WaterLightingData, Aerial) == 144);

	Engine::FogData BuildSceneFogData(const Engine::SceneEnvironment& environment);
	// 항적 원천(R5c-3, B1): 물에 잠긴 부력 강체. 원천마다 vec4 세 개(xy 위치 XZ, z 반지름 m, w 잠긴 비율 / xy 수평 속도 m/s, z 흘수 m,
	// w 물에 대한 수평 상대 속력 m/s / xy 선체 로컬 X축의 XZ 방향(단위), z 그 축 반길이 m, w 직교 축 반길이 m). 거품 버퍼·항적 높이장이 같이 쓴다.
	inline constexpr uint32 MaxWaterWakeSources = 16;
	inline constexpr uint32 WaterWakeSourceVectors = 3;
	uint32 CollectWaterWakeSources(const Engine::Scene* scene, const vec3& cameraPosition, std::array<vec4, WaterWakeSourceVectors * MaxWaterWakeSources>& out,
		std::array<uint64, MaxWaterWakeSources>* outIds = nullptr, bool includeWaterfallFallback = true);
	WaterLightingData BuildWaterLighting(const Engine::SceneEnvironment& environment, const Engine::SkyAtmosphereData& skyData,
		const Engine::Scene* scene, const Engine::FogData& fog, const CameraBuffer& camera);
}
