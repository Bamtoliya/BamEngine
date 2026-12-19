#pragma once

#include "Engine_API.h"
#include "RenderDomainHooks.h"
#include "Types.h"
#include <entt/entity/registry.hpp>

namespace Engine
{
	struct WaterBodyComponent;
	class OceanFFTSolver;
	class ShallowWater2DSolver;
	namespace WaterSurface { struct OceanSpectrum; }

	struct WaterQueryResult
	{
		bool HasWater = false;
		bool HasTerrain = false;
		f32 WaterHeight = 0.0f;
		f32 TerrainHeight = 0.0f;
		f32 Depth = 0.0f;
		vec3 Velocity{ 0.0f };
		vec3 SurfaceNormal{ 0.0f, 1.0f, 0.0f };
		vec2 RestOffset{ 0.0f }; // 파도 바다 수면 점의 수평 변위(WaterSurface::Sample::RestOffset), 그 밖의 물은 0
	};

	// W2(타일 수면 높이맵) + W3(WaterBodyComponent: River/Lake/Ocean) + 지형 높이를 통합 조회하는 단일 질의 계층.
	class ENGINE_API WaterQuery
	{
	public:
		static bool SampleAt(const entt::registry& registry, f32 worldX, f32 worldZ, f32 time, WaterQueryResult& outResult);
		// U4: Unifies base terrain/water-body query with optional U2 OceanFFTSolver and U3 ShallowWater2DSolver
		// without duplicating simulation state.
		static bool SampleUnified(
			const entt::registry& registry,
			f32 worldX,
			f32 worldZ,
			f32 time,
			const OceanFFTSolver* oceanFft,
			const ShallowWater2DSolver* shallowWater2D,
			WaterQueryResult& outResult,
			f32* outJacobian = nullptr,
			f32* outFoamHint = nullptr);
		static RenderWaterSample ToRenderWaterSample(const WaterQueryResult& query) noexcept;
		// 수체 파도의 수심 감쇠 배율(R6c-3, WaterSurface::DepthWaveScale). 수심 = 정지 수면 − (x, z)의 지형 높이.
		// 새 물 경로 머티리얼(Absorption 매개변수)만 줄인다. GPU가 그 머티리얼에만 정점 수심을 굽기 때문이다. 지형이 없으면 1.
		static f32 BodyWaveScale(const entt::registry& registry, const WaterBodyComponent& body, const WaterSurface::OceanSpectrum& spectrum,
			f32 restLevel, f32 worldX, f32 worldZ);
	};
}
