#include "ShallowWaterSolver.h"
#include "TerrainUtility.h"
#include "Mesh.h"
#include "Vertex.h"
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace Engine
{
	void ShallowWaterSolver::Initialize(const entt::registry& registry, const mat4& worldMatrix, vec2 extent, uint32 gridSize, f32 initialCenterDepth)
	{
		m_GridSize = std::clamp(gridSize, 8u, 128u);
		m_Extent = vec2((std::max)(4.0f, extent.x), (std::max)(4.0f, extent.y));
		m_CellSizeX = m_Extent.x / static_cast<f32>(m_GridSize - 1u);
		m_CellSizeZ = m_Extent.y / static_cast<f32>(m_GridSize - 1u);
		m_WorldMatrix = worldMatrix;
		m_InvWorldMatrix = glm::inverse(worldMatrix);

		const std::size_t count = static_cast<std::size_t>(m_GridSize) * m_GridSize;
		m_TerrainY.assign(count, 0.0f);
		m_Depth.assign(count, 0.0f);
		m_FluxL.assign(count, 0.0f);
		m_FluxR.assign(count, 0.0f);
		m_FluxT.assign(count, 0.0f);
		m_FluxB.assign(count, 0.0f);
		m_Velocity.assign(count, vec2(0.0f));

		const f32 halfX = m_Extent.x * 0.5f;
		const f32 halfZ = m_Extent.y * 0.5f;
		f32 minTerrainY = FLT_MAX;

		for (uint32 z = 0; z < m_GridSize; ++z)
		{
			const f32 lz = -halfZ + static_cast<f32>(z) * m_CellSizeZ;
			for (uint32 x = 0; x < m_GridSize; ++x)
			{
				const f32 lx = -halfX + static_cast<f32>(x) * m_CellSizeX;
				const vec3 worldPt = vec3(m_WorldMatrix * vec4(lx, 0.0f, lz, 1.0f));
				const std::size_t idx = static_cast<std::size_t>(z) * m_GridSize + x;

				TerrainSurfaceSample sample{};
				if (TerrainUtility::SampleSceneHeightWorld(registry, worldPt.x, worldPt.z, sample))
				{
					const vec3 localHit = vec3(m_InvWorldMatrix * vec4(worldPt.x, sample.WorldY, worldPt.z, 1.0f));
					m_TerrainY[idx] = localHit.y;
					minTerrainY = (std::min)(minTerrainY, localHit.y);
				}
			}
		}

		m_HasSampledTerrain = (minTerrainY < FLT_MAX);
		// 가장 낮은 바닥 기준 수위(minTerrainY + initialCenterDepth) 아래 영역을 물로 채워
		// 시뮬레이션 시작 직후 물이 얇게 흩어져 사라지지 않게 한다.
		if (initialCenterDepth > 0.0f && m_HasSampledTerrain)
		{
			const f32 targetWaterY = minTerrainY + initialCenterDepth;
			for (std::size_t idx = 0; idx < count; ++idx)
			{
				if (m_TerrainY[idx] < targetWaterY)
					m_Depth[idx] = targetWaterY - m_TerrainY[idx];
			}
		}
	}

	void ShallowWaterSolver::Step(f32 dt, f32 damping, const vec2& windAccelXZ)
	{
		if (!IsInitialized() || !std::isfinite(dt) || dt <= 0.0f) return;
		const f32 clampedDt = (std::min)(dt, 1.0f / 30.0f);
		const f32 cellArea = m_CellSizeX * m_CellSizeZ;
		const f32 pipeFactor = clampedDt * 9.81f / (std::max)(0.25f, (m_CellSizeX + m_CellSizeZ) * 0.5f);
		const uint32 n = m_GridSize;
		const vec3 localWind = vec3(m_InvWorldMatrix * vec4(windAccelXZ.x, 0.0f, windAccelXZ.y, 0.0f));

		// 1. 수위 차 기반 4방향 파이프 유량 갱신 및 질량 보존 스케일링
		for (uint32 z = 0; z < n; ++z)
		{
			for (uint32 x = 0; x < n; ++x)
			{
				const std::size_t idx = static_cast<std::size_t>(z) * n + x;
				const f32 hCenter = m_TerrainY[idx] + m_Depth[idx];

				f32 fL = (x > 0) ? (std::max)(0.0f, m_FluxL[idx] * damping + pipeFactor * (hCenter - (m_TerrainY[idx - 1] + m_Depth[idx - 1]))) : 0.0f;
				f32 fR = (x + 1u < n) ? (std::max)(0.0f, m_FluxR[idx] * damping + pipeFactor * (hCenter - (m_TerrainY[idx + 1] + m_Depth[idx + 1]))) : 0.0f;
				f32 fB = (z > 0) ? (std::max)(0.0f, m_FluxB[idx] * damping + pipeFactor * (hCenter - (m_TerrainY[idx - n] + m_Depth[idx - n]))) : 0.0f;
				f32 fT = (z + 1u < n) ? (std::max)(0.0f, m_FluxT[idx] * damping + pipeFactor * (hCenter - (m_TerrainY[idx + n] + m_Depth[idx + n]))) : 0.0f;

				if (m_Depth[idx] > 0.001f)
				{
					const f32 windScale = clampedDt * 0.08f * (std::min)(m_Depth[idx], 0.5f);
					const f32 wx = localWind.x * windScale;
					const f32 wz = localWind.z * windScale;
					if (x > 0 && wx < 0.0f) fL += -wx;
					if (x + 1u < n && wx > 0.0f) fR += wx;
					if (z > 0 && wz < 0.0f) fB += -wz;
					if (z + 1u < n && wz > 0.0f) fT += wz;
				}

				const f32 totalOut = (fL + fR + fB + fT) * clampedDt;
				const f32 maxOut = m_Depth[idx] * cellArea;
				if (totalOut > maxOut && totalOut > 1e-6f)
				{
					const f32 k = maxOut / totalOut;
					fL *= k; fR *= k; fB *= k; fT *= k;
				}
				m_FluxL[idx] = fL; m_FluxR[idx] = fR; m_FluxB[idx] = fB; m_FluxT[idx] = fT;
			}
		}

		// 2. 유입/유출 발산으로 수심 h 및 유속 (u, v) 갱신
		const f32 invArea = 1.0f / (std::max)(cellArea, 1e-4f);
		for (uint32 z = 0; z < n; ++z)
		{
			for (uint32 x = 0; x < n; ++x)
			{
				const std::size_t idx = static_cast<std::size_t>(z) * n + x;
				const f32 inL = (x > 0) ? m_FluxR[idx - 1] : 0.0f;
				const f32 inR = (x + 1u < n) ? m_FluxL[idx + 1] : 0.0f;
				const f32 inB = (z > 0) ? m_FluxT[idx - n] : 0.0f;
				const f32 inT = (z + 1u < n) ? m_FluxB[idx + n] : 0.0f;

				const f32 outSum = m_FluxL[idx] + m_FluxR[idx] + m_FluxB[idx] + m_FluxT[idx];
				const f32 inSum = inL + inR + inB + inT;
				const f32 oldDepth = m_Depth[idx];
				f32 newDepth = (std::max)(0.0f, oldDepth + clampedDt * (inSum - outSum) * invArea);
				// 경계 셀은 흡수 경계로 처리해 사각형 벽에 물이 갇히지 않게 한다.
				if (x == 0 || x + 1u == n || z == 0 || z + 1u == n)
					newDepth *= 0.85f;
				m_Depth[idx] = newDepth;

				const f32 avgDepth = (std::max)(0.05f, (oldDepth + newDepth) * 0.5f);
				const f32 wx = 0.5f * ((inL - m_FluxL[idx]) + (m_FluxR[idx] - inR));
				const f32 wz = 0.5f * ((inB - m_FluxB[idx]) + (m_FluxT[idx] - inT));
				m_Velocity[idx] = vec2(wx / (m_CellSizeZ * avgDepth), wz / (m_CellSizeX * avgDepth));
			}
		}
	}

	bool ShallowWaterSolver::WorldToGrid(f32 worldX, f32 worldZ, f32& outGx, f32& outGz) const
	{
		if (!IsInitialized()) return false;
		const vec3 local = vec3(m_InvWorldMatrix * vec4(worldX, 0.0f, worldZ, 1.0f));
		const f32 u = (local.x + m_Extent.x * 0.5f) / m_Extent.x;
		const f32 v = (local.z + m_Extent.y * 0.5f) / m_Extent.y;
		if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return false;
		outGx = u * static_cast<f32>(m_GridSize - 1u);
		outGz = v * static_cast<f32>(m_GridSize - 1u);
		return true;
	}

	void ShallowWaterSolver::AddWater(f32 worldX, f32 worldZ, f32 radius, f32 volumeDelta)
	{
		f32 gx = 0.0f, gz = 0.0f;
		if (!WorldToGrid(worldX, worldZ, gx, gz) || radius <= 0.0f) return;
		const f32 rx = radius / m_CellSizeX;
		const f32 rz = radius / m_CellSizeZ;
		const int32 minX = std::clamp(static_cast<int32>(std::floor(gx - rx)), 0, static_cast<int32>(m_GridSize - 1u));
		const int32 maxX = std::clamp(static_cast<int32>(std::ceil(gx + rx)), 0, static_cast<int32>(m_GridSize - 1u));
		const int32 minZ = std::clamp(static_cast<int32>(std::floor(gz - rz)), 0, static_cast<int32>(m_GridSize - 1u));
		const int32 maxZ = std::clamp(static_cast<int32>(std::ceil(gz + rz)), 0, static_cast<int32>(m_GridSize - 1u));

		for (int32 z = minZ; z <= maxZ; ++z)
		{
			for (int32 x = minX; x <= maxX; ++x)
			{
				const f32 dx = (static_cast<f32>(x) - gx) * m_CellSizeX;
				const f32 dz = (static_cast<f32>(z) - gz) * m_CellSizeZ;
				const f32 d = std::sqrt(dx * dx + dz * dz);
				if (d > radius) continue;
				const f32 w = 1.0f - d / radius;
				const std::size_t idx = static_cast<std::size_t>(z) * m_GridSize + static_cast<uint32>(x);
				m_Depth[idx] = (std::max)(0.0f, m_Depth[idx] + volumeDelta * w);
			}
		}
	}

	void ShallowWaterSolver::AddWake(f32 worldX, f32 worldZ, f32 radius, const vec2& velocityXZ, f32 strength)
	{
		f32 gx = 0.0f, gz = 0.0f;
		if (!WorldToGrid(worldX, worldZ, gx, gz) || radius <= 0.0f) return;
		const f32 speed = glm::length(velocityXZ);
		if (speed < 0.05f) return;

		const vec2 dir = velocityXZ / speed;
		const f32 rx = radius / m_CellSizeX;
		const f32 rz = radius / m_CellSizeZ;
		const int32 minX = std::clamp(static_cast<int32>(std::floor(gx - rx)), 1, static_cast<int32>(m_GridSize - 2u));
		const int32 maxX = std::clamp(static_cast<int32>(std::ceil(gx + rx)), 1, static_cast<int32>(m_GridSize - 2u));
		const int32 minZ = std::clamp(static_cast<int32>(std::floor(gz - rz)), 1, static_cast<int32>(m_GridSize - 2u));
		const int32 maxZ = std::clamp(static_cast<int32>(std::ceil(gz + rz)), 1, static_cast<int32>(m_GridSize - 2u));

		for (int32 z = minZ; z <= maxZ; ++z)
		{
			for (int32 x = minX; x <= maxX; ++x)
			{
				const f32 dx = (static_cast<f32>(x) - gx) * m_CellSizeX;
				const f32 dz = (static_cast<f32>(z) - gz) * m_CellSizeZ;
				const f32 d = std::sqrt(dx * dx + dz * dz);
				if (d > radius) continue;
				const std::size_t idx = static_cast<std::size_t>(z) * m_GridSize + static_cast<uint32>(x);
				if (m_Depth[idx] <= 0.01f) continue;

				const f32 w = (1.0f - d / radius) * strength * (std::min)(speed, 5.0f);
				const f32 push = (dx * dir.x + dz * dir.y) / (std::max)(radius, 0.01f);
				m_Depth[idx] = (std::max)(0.0f, m_Depth[idx] + push * w * 0.02f);
			}
		}
	}

	bool ShallowWaterSolver::SampleAt(f32 worldX, f32 worldZ, f32& outWaterY, f32& outTerrainY, vec3& outVelocity) const
	{
		f32 gx = 0.0f, gz = 0.0f;
		if (!WorldToGrid(worldX, worldZ, gx, gz)) return false;

		const uint32 x0 = (std::min)(static_cast<uint32>(gx), m_GridSize - 1u);
		const uint32 z0 = (std::min)(static_cast<uint32>(gz), m_GridSize - 1u);
		const uint32 x1 = (std::min)(x0 + 1u, m_GridSize - 1u);
		const uint32 z1 = (std::min)(z0 + 1u, m_GridSize - 1u);
		const f32 tx = gx - static_cast<f32>(x0);
		const f32 tz = gz - static_cast<f32>(z0);

		const auto bilerp = [&](const std::vector<f32>& buf) -> f32
			{
				const f32 a = buf[static_cast<std::size_t>(z0) * m_GridSize + x0] * (1.0f - tx) + buf[static_cast<std::size_t>(z0) * m_GridSize + x1] * tx;
				const f32 b = buf[static_cast<std::size_t>(z1) * m_GridSize + x0] * (1.0f - tx) + buf[static_cast<std::size_t>(z1) * m_GridSize + x1] * tx;
				return a * (1.0f - tz) + b * tz;
			};

		const f32 depth = bilerp(m_Depth);
		if (depth <= 1e-3f) return false;

		const f32 localTerrain = bilerp(m_TerrainY);
		const f32 localWater = localTerrain + depth;
		const vec3 localPos = vec3(m_InvWorldMatrix * vec4(worldX, 0.0f, worldZ, 1.0f));
		outTerrainY = vec3(m_WorldMatrix * vec4(localPos.x, localTerrain, localPos.z, 1.0f)).y;
		outWaterY = vec3(m_WorldMatrix * vec4(localPos.x, localWater, localPos.z, 1.0f)).y;

		const vec2 vel = m_Velocity[static_cast<std::size_t>(z0) * m_GridSize + x0];
		const vec3 worldVel = mat3(m_WorldMatrix) * vec3(vel.x, 0.0f, vel.y);
		outVelocity = vec3(worldVel.x, 0.0f, worldVel.z);
		return true;
	}

	std::shared_ptr<Mesh> ShallowWaterSolver::BuildMesh() const
	{
		if (!IsInitialized()) return nullptr;
		const uint32 n = m_GridSize;
		const std::size_t count = static_cast<std::size_t>(n) * n;

		// 수심 외곽 각짐 및 얇은 물막 삼각형 찢어짐을 막기 위해 5mm 이상 영역을 수면으로 메싱하고 3x3 스무딩한다.
		constexpr f32 kMeshDepthThreshold = 0.005f;
		std::vector<f32> smoothedSurfY(count, 0.0f);
		for (uint32 z = 0; z < n; ++z)
		{
			for (uint32 x = 0; x < n; ++x)
			{
				const std::size_t idx = static_cast<std::size_t>(z) * n + x;
				if (m_Depth[idx] <= kMeshDepthThreshold)
				{
					smoothedSurfY[idx] = m_TerrainY[idx] - 0.12f;
					continue;
				}
				f32 sumY = 0.0f;
				f32 sumW = 0.0f;
				for (int32 dz = -1; dz <= 1; ++dz)
				{
					const int32 nz = static_cast<int32>(z) + dz;
					if (nz < 0 || nz >= static_cast<int32>(n)) continue;
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						const int32 nx = static_cast<int32>(x) + dx;
						if (nx < 0 || nx >= static_cast<int32>(n)) continue;
						const std::size_t nIdx = static_cast<std::size_t>(nz) * n + static_cast<uint32>(nx);
						if (m_Depth[nIdx] <= kMeshDepthThreshold) continue;
						const f32 w = (dx == 0 && dz == 0) ? 4.0f : ((dx == 0 || dz == 0) ? 2.0f : 1.0f);
						sumY += (m_TerrainY[nIdx] + m_Depth[nIdx]) * w;
						sumW += w;
					}
				}
				const f32 avgY = (sumW > 0.0f) ? (sumY / sumW) : (m_TerrainY[idx] + m_Depth[idx]);
				// 지형 대각선 삼각형 보간 오차를 넘어 충분히 띄워 삼각형 뚫림/아티팩트를 막는다.
				smoothedSurfY[idx] = (std::max)(avgY, m_TerrainY[idx] + 0.035f);
			}
		}

		std::vector<uint32> vertexMap(count, UINT32_MAX);
		std::vector<VertexPosition> positions;
		std::vector<VertexMaterial> materials;
		std::vector<uint32> indices;

		const f32 halfX = m_Extent.x * 0.5f;
		const f32 halfZ = m_Extent.y * 0.5f;
		vec3 minBounds(FLT_MAX);
		vec3 maxBounds(-FLT_MAX);

		const auto getOrAdd = [&](uint32 x, uint32 z) -> uint32
			{
				const std::size_t idx = static_cast<std::size_t>(z) * n + x;
				if (vertexMap[idx] != UINT32_MAX) return vertexMap[idx];

				const f32 lx = -halfX + static_cast<f32>(x) * m_CellSizeX;
				const f32 lz = -halfZ + static_cast<f32>(z) * m_CellSizeZ;
				f32 ly = smoothedSurfY[idx];
				if (m_Depth[idx] <= kMeshDepthThreshold)
				{
					// 마른 경계 코너는 지형 아래로 파고들게 하여 경계 삼각형이 스치며 찢어지지 않게 한다.
					ly = m_TerrainY[idx] - 0.12f;
				}
				const vec3 pos(lx, ly, lz);

				const uint32 outIdx = static_cast<uint32>(positions.size());
				vertexMap[idx] = outIdx;
				positions.push_back(VertexPosition{ pos });

				const vec2 vel = m_Velocity[idx];
				const f32 speed = glm::length(vel);
				const vec2 dir = (speed > 1e-4f) ? (vel / speed) : vec2(0.0f, 1.0f);

				// 동적 수면 높이에 따른 법선 계산(유체 출렁임이 반사·굴절에 바로 드러나도록)
				const auto surfYAt = [&](uint32 sx, uint32 sz) -> f32
					{
						const std::size_t sIdx = static_cast<std::size_t>(sz) * n + sx;
						return m_TerrainY[sIdx] + m_Depth[sIdx];
					};
				const uint32 xPrev = (x > 0) ? (x - 1u) : x;
				const uint32 xNext = (x + 1u < n) ? (x + 1u) : x;
				const uint32 zPrev = (z > 0) ? (z - 1u) : z;
				const uint32 zNext = (z + 1u < n) ? (z + 1u) : z;
				const f32 dhdx = (surfYAt(xNext, z) - surfYAt(xPrev, z)) / (std::max)(0.01f, static_cast<f32>(xNext - xPrev) * m_CellSizeX);
				const f32 dhdz = (surfYAt(x, zNext) - surfYAt(x, zPrev)) / (std::max)(0.01f, static_cast<f32>(zNext - zPrev) * m_CellSizeZ);
				const vec3 dynNormal = (m_Depth[idx] > 0.005f) ? glm::normalize(vec3(-dhdx, 1.0f, -dhdz)) : vec3(0.0f, 1.0f, 0.0f);

				VertexMaterial mat{};
				mat.texCoord = vec2(static_cast<f32>(x) / static_cast<f32>(n - 1u), static_cast<f32>(z) / static_cast<f32>(n - 1u));
				mat.texCoord1 = mat.texCoord;
				mat.normal = dynNormal;
				mat.tangent = glm::normalize(vec3(1.0f, -dhdx, 0.0f));
				mat.binormal = glm::normalize(vec3(0.0f, -dhdz, 1.0f));
				mat.color = vec4(dir.x * 0.5f + 0.5f, dir.y * 0.5f + 0.5f, std::clamp(speed / 4.0f, 0.0f, 1.0f), 0.0f);
				materials.push_back(mat);

				minBounds = glm::min(minBounds, pos);
				maxBounds = glm::max(maxBounds, pos);
				return outIdx;
			};

		for (uint32 z = 0; z + 1u < n; ++z)
		{
			for (uint32 x = 0; x + 1u < n; ++x)
			{
				const std::size_t i0 = static_cast<std::size_t>(z) * n + x;
				const std::size_t i1 = i0 + 1u;
				const std::size_t i2 = i0 + n;
				const std::size_t i3 = i2 + 1u;
				if (m_Depth[i0] <= kMeshDepthThreshold && m_Depth[i1] <= kMeshDepthThreshold &&
					m_Depth[i2] <= kMeshDepthThreshold && m_Depth[i3] <= kMeshDepthThreshold)
					continue;

				const uint32 v0 = getOrAdd(x, z);
				const uint32 v1 = getOrAdd(x + 1u, z);
				const uint32 v2 = getOrAdd(x, z + 1u);
				const uint32 v3 = getOrAdd(x + 1u, z + 1u);
				indices.push_back(v0); indices.push_back(v2); indices.push_back(v1);
				indices.push_back(v1); indices.push_back(v2); indices.push_back(v3);
			}
		}

		if (indices.empty()) return nullptr;
		MeshCreateDesc desc{};
		desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), static_cast<uint32>(positions.size()), sizeof(VertexPosition) };
		desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), static_cast<uint32>(materials.size()), sizeof(VertexMaterial) };
		desc.IndexData = indices.data();
		desc.IndexCount = static_cast<uint32>(indices.size());
		desc.IndexStride = sizeof(uint32);
		desc.BoundingBoxMin = minBounds;
		desc.BoundingBoxMax = maxBounds;
		desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;
		Mesh* rawMesh = Mesh::Create(&desc);
		if (!rawMesh) return nullptr;
		return std::shared_ptr<Mesh>(rawMesh, [](Mesh* value) { value->Free(); delete value; });
	}
}
