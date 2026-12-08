#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <entt/entity/registry.hpp>

namespace Engine
{
	struct WaterQueryResult
	{
		bool HasWater = false;
		bool HasTerrain = false;
		f32 WaterHeight = 0.0f;
		f32 TerrainHeight = 0.0f;
		f32 Depth = 0.0f;
		vec3 Velocity{ 0.0f };
		vec3 SurfaceNormal{ 0.0f, 1.0f, 0.0f };
	};

	// W2(타일 수면 높이맵) + W3(WaterBodyComponent: River/Lake/Ocean) + 지형 높이를 통합 조회하는 단일 질의 계층.
	class ENGINE_API WaterQuery
	{
	public:
		static bool SampleAt(const entt::registry& registry, f32 worldX, f32 worldZ, f32 time, WaterQueryResult& outResult);
	};
}
