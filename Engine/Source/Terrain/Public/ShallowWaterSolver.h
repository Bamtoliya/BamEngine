#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <entt/entity/registry.hpp>
#include <memory>
#include <vector>

namespace Engine
{
	class Mesh;

	// 로컬 2D 천수 방정식(Shallow Water Equations, Virtual Pipes 모델) 시뮬레이터(W4).
	// 질량 보존 스케일링으로 음수 수심을 방지하고, 지형 경사를 따라 흐르는 물과 동적 물결(Wake)을 계산한다.
	class ENGINE_API ShallowWaterSolver
	{
	public:
		void Initialize(const entt::registry& registry, const mat4& worldMatrix, vec2 extent, uint32 gridSize, f32 initialCenterDepth);
		bool HasSampledTerrain() const { return m_HasSampledTerrain; }
		void Step(f32 dt, f32 damping = 0.992f, const vec2& windAccelXZ = vec2(0.0f));

		void AddWater(f32 worldX, f32 worldZ, f32 radius, f32 volumeDelta);
		void AddWake(f32 worldX, f32 worldZ, f32 radius, const vec2& velocityXZ, f32 strength = 0.35f);

		bool SampleAt(f32 worldX, f32 worldZ, f32& outWaterY, f32& outTerrainY, vec3& outVelocity) const;
		std::shared_ptr<Mesh> BuildMesh() const;

		// 물에 닿은 셀(m_Depth > threshold)의 월드 XZ 좌표를 순회하며 젖은 지형 마킹에 사용한다.
		template <typename Fn>
		void ForEachWetCell(f32 depthThreshold, Fn&& fn) const
		{
			if (!IsInitialized()) return;
			const f32 halfX = m_Extent.x * 0.5f;
			const f32 halfZ = m_Extent.y * 0.5f;
			for (uint32 z = 0; z < m_GridSize; ++z)
			{
				const f32 lz = -halfZ + static_cast<f32>(z) * m_CellSizeZ;
				for (uint32 x = 0; x < m_GridSize; ++x)
				{
					const std::size_t idx = static_cast<std::size_t>(z) * m_GridSize + x;
					if (m_Depth[idx] <= depthThreshold) continue;
					const vec3 worldPt = vec3(m_WorldMatrix * vec4(-halfX + static_cast<f32>(x) * m_CellSizeX, 0.0f, lz, 1.0f));
					fn(worldPt.x, worldPt.z);
				}
			}
		}

		bool IsInitialized() const { return m_GridSize >= 4u && m_Depth.size() == static_cast<std::size_t>(m_GridSize) * m_GridSize; }
		uint32 GetGridSize() const { return m_GridSize; }
		vec2 GetExtent() const { return m_Extent; }

	private:
		bool WorldToGrid(f32 worldX, f32 worldZ, f32& outGx, f32& outGz) const;

		uint32 m_GridSize = 0;
		bool m_HasSampledTerrain = false;
		vec2 m_Extent{ 64.0f, 64.0f };
		f32 m_CellSizeX = 1.0f;
		f32 m_CellSizeZ = 1.0f;
		mat4 m_WorldMatrix{ 1.0f };
		mat4 m_InvWorldMatrix{ 1.0f };

		std::vector<f32> m_TerrainY; // 로컬 Y 바닥 높이
		std::vector<f32> m_Depth;    // 수심 h (>= 0)
		std::vector<f32> m_FluxL;
		std::vector<f32> m_FluxR;
		std::vector<f32> m_FluxT;
		std::vector<f32> m_FluxB;
		std::vector<vec2> m_Velocity;
	};
}
