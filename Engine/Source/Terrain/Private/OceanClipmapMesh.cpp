#include "OceanClipmapMesh.h"
#include "Mesh.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <unordered_map>

namespace Engine
{
	namespace
	{
		constexpr uint32 kMinRingResolution = 16u;
		constexpr uint32 kMaxRingResolution = 128u;
		constexpr uint32 kMaxRingCount = 8u;
		constexpr f32 kDefaultNoGroundDepth = 1.0e4f;

		struct QuantizedKey
		{
			int64 X = 0;
			int64 Z = 0;

			bool operator==(const QuantizedKey& other) const noexcept
			{
				return X == other.X && Z == other.Z;
			}
		};

		struct QuantizedKeyHash
		{
			std::size_t operator()(const QuantizedKey& k) const noexcept
			{
				const uint64 ux = static_cast<uint64>(k.X) * 0x9e3779b97f4a7c15ull;
				const uint64 uz = static_cast<uint64>(k.Z) * 0xbf58476d1ce4e5b9ull;
				return static_cast<std::size_t>(ux ^ (uz + (ux << 6u) + (ux >> 2u)));
			}
		};
	}

	OceanClipmapConfig OceanClipmapMesh::SanitizeConfig(const OceanClipmapConfig& config) noexcept
	{
		OceanClipmapConfig out = config;
		out.Extent.x = (std::isfinite(config.Extent.x) && config.Extent.x > 1.0f) ? config.Extent.x : 1024.0f;
		out.Extent.y = (std::isfinite(config.Extent.y) && config.Extent.y > 1.0f) ? config.Extent.y : 1024.0f;

		uint32 res = std::clamp(config.RingResolution, kMinRingResolution, kMaxRingResolution);
		// 4의 배수로 정렬해야 halfN이 짝수가 되어 인접 링 간 2:1 경계가 정확히 일치한다.
		res = (res / 4u) * 4u;
		if (res < kMinRingResolution) res = kMinRingResolution;
		out.RingResolution = res;

		out.BaseCellSize = (std::isfinite(config.BaseCellSize) && config.BaseCellSize > 0.0f)
			? std::clamp(config.BaseCellSize, 0.05f, 16.0f) : 0.40f;

		const f32 maxSpan = (std::max)(out.Extent.x, out.Extent.y);
		if (config.RingCount == 0u)
		{
			uint32 rings = 1u;
			// 최악의 경우 카메라가 한쪽 구석에 있을 때 반대편 끝까지 maxSpan 전체를 덮어야 한다.
			f32 halfReach = static_cast<f32>(out.RingResolution / 2u) * out.BaseCellSize;
			while (rings < kMaxRingCount && halfReach < maxSpan)
			{
				++rings;
				halfReach *= 2.0f;
			}
			out.RingCount = rings;
		}
		else
		{
			out.RingCount = std::clamp(config.RingCount, 1u, kMaxRingCount);
		}
		return out;
	}

	f32 OceanClipmapMesh::ComputeSnapStep(const OceanClipmapConfig& config) noexcept
	{
		const OceanClipmapConfig cfg = SanitizeConfig(config);
		// 근거리 링(0~3)의 격자 배수에 맞춰 스냅해 카메라 이동 시 정점 수영과 불필요한 재빌드를 막는다.
		const uint32 snapShift = (std::min)(cfg.RingCount > 0u ? (cfg.RingCount - 1u) : 0u, 3u);
		return cfg.BaseCellSize * static_cast<f32>(1u << snapShift);
	}

	vec2 OceanClipmapMesh::SnapCenterXZ(const vec2& cameraLocalXZ, const OceanClipmapConfig& config) noexcept
	{
		const OceanClipmapConfig cfg = SanitizeConfig(config);
		const vec2 halfExtent = cfg.Extent * 0.5f;
		const f32 safeX = std::isfinite(cameraLocalXZ.x) ? std::clamp(cameraLocalXZ.x, -halfExtent.x, halfExtent.x) : 0.0f;
		const f32 safeZ = std::isfinite(cameraLocalXZ.y) ? std::clamp(cameraLocalXZ.y, -halfExtent.y, halfExtent.y) : 0.0f;
		const f32 step = (std::max)(ComputeSnapStep(cfg), 0.05f);
		return vec2(
			std::clamp(std::round(safeX / step) * step, -halfExtent.x, halfExtent.x),
			std::clamp(std::round(safeZ / step) * step, -halfExtent.y, halfExtent.y));
	}

	OceanClipmapMeshData OceanClipmapMesh::BuildGeometry(
		const OceanClipmapConfig& config,
		const vec2& cameraLocalXZ,
		const std::function<f32(f32 localX, f32 localZ)>& sampleDepth)
	{
		const OceanClipmapConfig cfg = SanitizeConfig(config);
		const vec2 halfExtent = cfg.Extent * 0.5f;
		const vec2 centerXZ = SnapCenterXZ(cameraLocalXZ, cfg);
		const int32 halfN = static_cast<int32>(cfg.RingResolution / 2u);
		const int32 quarterN = halfN / 2;
		const f32 invW = 1.0f / cfg.Extent.x;
		const f32 invL = 1.0f / cfg.Extent.y;

		OceanClipmapMeshData out{};
		out.Stats.RingResolution = cfg.RingResolution;
		out.Stats.RingCount = cfg.RingCount;
		out.Stats.MinCellSize = cfg.BaseCellSize;
		out.Stats.MaxCellSize = cfg.BaseCellSize * static_cast<f32>(1u << (cfg.RingCount - 1u));
		out.Stats.SnappedCenterXZ = centerXZ;

		// 링 경계 공유 정점을 중복 없이 합쳐(1mm 양자화 키) GPU 정점 수와 경계 정밀도를 동시에 확보한다.
		std::unordered_map<QuantizedKey, uint32, QuantizedKeyHash> vertexLookup;
		const std::size_t approxVerts = static_cast<std::size_t>(cfg.RingCount) * (cfg.RingResolution + 1u) * (cfg.RingResolution + 1u);
		vertexLookup.reserve(approxVerts);
		out.Positions.reserve(approxVerts);
		out.Materials.reserve(approxVerts);
		out.Indices.reserve(approxVerts * 6u);

		vec3 minBounds(FLT_MAX);
		vec3 maxBounds(-FLT_MAX);

		const auto getOrAddVertex = [&](f32 rawX, f32 rawZ) -> uint32
		{
			const f32 x = std::clamp(rawX, -halfExtent.x, halfExtent.x);
			const f32 z = std::clamp(rawZ, -halfExtent.y, halfExtent.y);
			const QuantizedKey key{
				static_cast<int64>(std::llround(static_cast<double>(x) * 1000.0)),
				static_cast<int64>(std::llround(static_cast<double>(z) * 1000.0))
			};
			if (const auto it = vertexLookup.find(key); it != vertexLookup.end())
				return it->second;

			const uint32 idx = static_cast<uint32>(out.Positions.size());
			vertexLookup.emplace(key, idx);

			VertexPosition pos{};
			pos.position = vec3(x, 0.0f, z);
			out.Positions.push_back(pos);

			VertexMaterial mat{};
			mat.texCoord = vec2((x + halfExtent.x) * invW, (z + halfExtent.y) * invL);
			mat.texCoord1 = mat.texCoord;
			mat.normal = vec3(0.0f, 1.0f, 0.0f);
			mat.tangent = vec3(1.0f, 0.0f, 0.0f);
			mat.binormal = vec3(0.0f, 0.0f, 1.0f);
			f32 depthVal = 1.0f;
			if (cfg.BakeDepth)
			{
				const f32 sampled = sampleDepth ? sampleDepth(x, z) : kDefaultNoGroundDepth;
				depthVal = std::isfinite(sampled) ? sampled : kDefaultNoGroundDepth;
			}
			mat.color = vec4(1.0f, 1.0f, 1.0f, depthVal);
			out.Materials.push_back(mat);

			minBounds = glm::min(minBounds, pos.position);
			maxBounds = glm::max(maxBounds, pos.position);
			return idx;
		};

		// +Y 상향 법선(CCW: (p1 - p0) x (p2 - p0) 의 y > 0)을 만족하는 비퇴화 삼각형만 추가한다.
		const auto emitTriangle = [&](uint32 i0, uint32 i1, uint32 i2)
		{
			if (i0 == i1 || i1 == i2 || i2 == i0)
				return;
			const vec3& p0 = out.Positions[i0].position;
			const vec3& p1 = out.Positions[i1].position;
			const vec3& p2 = out.Positions[i2].position;
			const f32 e1x = p1.x - p0.x;
			const f32 e1z = p1.z - p0.z;
			const f32 e2x = p2.x - p0.x;
			const f32 e2z = p2.z - p0.z;
			// cross(e1, e2).y = e1z * e2x - e1x * e2z
			const f32 crossY = e1z * e2x - e1x * e2z;
			if (crossY <= 1.0e-6f)
				return;
			out.Indices.push_back(i0);
			out.Indices.push_back(i1);
			out.Indices.push_back(i2);
		};

		const auto emitQuad = [&](uint32 v00, uint32 v10, uint32 v01, uint32 v11)
		{
			emitTriangle(v00, v01, v10);
			emitTriangle(v10, v01, v11);
		};

		for (uint32 ring = 0u; ring < cfg.RingCount; ++ring)
		{
			const f32 step = cfg.BaseCellSize * static_cast<f32>(1u << ring);
			const bool hasOuterStitch = (ring + 1u < cfg.RingCount);
			const int32 minCell = hasOuterStitch ? (-halfN + 1) : -halfN;
			const int32 maxCell = hasOuterStitch ? (halfN - 1) : halfN;

			const auto ringVertex = [&](int32 ix, int32 iz) -> uint32
			{
				return getOrAddVertex(
					centerXZ.x + static_cast<f32>(ix) * step,
					centerXZ.y + static_cast<f32>(iz) * step);
			};

			// 1. 일반 내부 셀(외부 1셀 스티치 띠와 내부 링 구멍을 제외)
			for (int32 iz = minCell; iz < maxCell; ++iz)
			{
				for (int32 ix = minCell; ix < maxCell; ++ix)
				{
					if (ring > 0u && ix >= -quarterN && ix < quarterN && iz >= -quarterN && iz < quarterN)
						continue;
					const uint32 v00 = ringVertex(ix, iz);
					const uint32 v10 = ringVertex(ix + 1, iz);
					const uint32 v01 = ringVertex(ix, iz + 1);
					const uint32 v11 = ringVertex(ix + 1, iz + 1);
					emitQuad(v00, v10, v01, v11);
				}
			}

			if (!hasOuterStitch)
				continue;

			// 2. 외부 경계 2-to-1 팬 스티칭: Ring r의 외곽 짝수 정점을 Ring r+1의 내부 구멍 변과 1:1 공유해 T-junction을 제거한다.
			// North border (iz = -halfN, inward = +Z)
			for (int32 x0 = -halfN; x0 < halfN; x0 += 2)
			{
				const uint32 A = ringVertex(x0, -halfN);
				const uint32 C = ringVertex(x0 + 2, -halfN);
				const uint32 B1 = ringVertex(x0 + 1, -halfN + 1);
				if (x0 > -halfN)
					emitTriangle(A, ringVertex(x0, -halfN + 1), B1);
				emitTriangle(A, B1, C);
				if (x0 + 2 < halfN)
					emitTriangle(C, B1, ringVertex(x0 + 2, -halfN + 1));
			}

			// South border (iz = +halfN, inward = -Z)
			for (int32 x0 = -halfN; x0 < halfN; x0 += 2)
			{
				const uint32 A = ringVertex(x0, halfN);
				const uint32 C = ringVertex(x0 + 2, halfN);
				const uint32 B1 = ringVertex(x0 + 1, halfN - 1);
				if (x0 > -halfN)
					emitTriangle(A, B1, ringVertex(x0, halfN - 1));
				emitTriangle(A, C, B1);
				if (x0 + 2 < halfN)
					emitTriangle(C, ringVertex(x0 + 2, halfN - 1), B1);
			}

			// West border (ix = -halfN, inward = +X)
			for (int32 z0 = -halfN; z0 < halfN; z0 += 2)
			{
				const uint32 A = ringVertex(-halfN, z0);
				const uint32 C = ringVertex(-halfN, z0 + 2);
				const uint32 B1 = ringVertex(-halfN + 1, z0 + 1);
				if (z0 > -halfN)
					emitTriangle(A, B1, ringVertex(-halfN + 1, z0));
				emitTriangle(A, C, B1);
				if (z0 + 2 < halfN)
					emitTriangle(C, ringVertex(-halfN + 1, z0 + 2), B1);
			}

			// East border (ix = +halfN, inward = -X)
			for (int32 z0 = -halfN; z0 < halfN; z0 += 2)
			{
				const uint32 A = ringVertex(halfN, z0);
				const uint32 C = ringVertex(halfN, z0 + 2);
				const uint32 B1 = ringVertex(halfN - 1, z0 + 1);
				if (z0 > -halfN)
					emitTriangle(A, ringVertex(halfN - 1, z0), B1);
				emitTriangle(A, B1, C);
				if (z0 + 2 < halfN)
					emitTriangle(C, B1, ringVertex(halfN - 1, z0 + 2));
			}
		}

		out.Stats.VertexCount = static_cast<uint32>(out.Positions.size());
		out.Stats.TriangleCount = static_cast<uint32>(out.Indices.size() / 3u);
		if (!out.Positions.empty())
		{
			out.Stats.BoundsMin = minBounds;
			out.Stats.BoundsMax = maxBounds;
		}
		return out;
	}

	Mesh* OceanClipmapMesh::BuildRenderMesh(
		const OceanClipmapConfig& config,
		const vec2& cameraLocalXZ,
		const std::function<f32(f32 localX, f32 localZ)>& sampleDepth)
	{
		OceanClipmapMeshData data = BuildGeometry(config, cameraLocalXZ, sampleDepth);
		if (data.Positions.empty() || data.Indices.empty())
			return nullptr;

		MeshCreateDesc desc{};
		desc.Streams[static_cast<uint32>(EMeshStream::Position)] =
		{
			data.Positions.data(),
			static_cast<uint32>(data.Positions.size()),
			sizeof(VertexPosition)
		};
		desc.Streams[static_cast<uint32>(EMeshStream::Material)] =
		{
			data.Materials.data(),
			static_cast<uint32>(data.Materials.size()),
			sizeof(VertexMaterial)
		};
		desc.IndexData = data.Indices.data();
		desc.IndexCount = static_cast<uint32>(data.Indices.size());
		desc.IndexStride = sizeof(uint32);
		desc.BoundingBoxMin = data.Stats.BoundsMin;
		desc.BoundingBoxMax = data.Stats.BoundsMax;
		desc.Flags = EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;
		return Mesh::Create(&desc);
	}
}
