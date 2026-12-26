#include "OceanClipmapMesh.h"
#include "Mesh.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <unordered_map>

namespace Engine
{
	namespace OceanClipmapDetail
	{
		constexpr uint32 kMinRingResolution = 16u;
		constexpr uint32 kMaxRingResolution = 128u;
		constexpr uint32 kMaxRingCount = 8u;
		constexpr f32 kDefaultNoGroundDepth = 1.0e4f;
		// 경계에서 2mm 이내 정점을 AABB 변에 직접 스냅해 모서리 슬리버 삼각형과 비매니폴드 구멍을 방지한다.
		constexpr f32 kBorderSnapEps = 0.002f;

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

		inline f32 SnapClampAxis(f32 value, f32 lo, f32 hi) noexcept
		{
			if (value <= lo + kBorderSnapEps)
				return lo;
			if (value >= hi - kBorderSnapEps)
				return hi;
			return value;
		}
	}

	void OceanClipmapMesh::ResolveClipBounds(const OceanClipmapConfig& config, vec2& outMinXZ, vec2& outMaxXZ) noexcept
	{
		const f32 ex = (std::isfinite(config.Extent.x) && config.Extent.x > 1.0f) ? config.Extent.x : 1024.0f;
		const f32 ez = (std::isfinite(config.Extent.y) && config.Extent.y > 1.0f) ? config.Extent.y : 1024.0f;
		const vec2 halfExtent(ex * 0.5f, ez * 0.5f);
		outMinXZ = -halfExtent;
		outMaxXZ = halfExtent;

		if (!config.UseCustomClipBounds)
			return;
		if (!std::isfinite(config.ClipBoundsMinXZ.x) || !std::isfinite(config.ClipBoundsMinXZ.y) ||
			!std::isfinite(config.ClipBoundsMaxXZ.x) || !std::isfinite(config.ClipBoundsMaxXZ.y))
			return;

		const vec2 reqMin(
			(std::min)(config.ClipBoundsMinXZ.x, config.ClipBoundsMaxXZ.x),
			(std::min)(config.ClipBoundsMinXZ.y, config.ClipBoundsMaxXZ.y));
		const vec2 reqMax(
			(std::max)(config.ClipBoundsMinXZ.x, config.ClipBoundsMaxXZ.x),
			(std::max)(config.ClipBoundsMinXZ.y, config.ClipBoundsMaxXZ.y));
		const vec2 clampedMin(
			std::clamp(reqMin.x, -halfExtent.x, halfExtent.x),
			std::clamp(reqMin.y, -halfExtent.y, halfExtent.y));
		const vec2 clampedMax(
			std::clamp(reqMax.x, -halfExtent.x, halfExtent.x),
			std::clamp(reqMax.y, -halfExtent.y, halfExtent.y));

		if (clampedMax.x - clampedMin.x > 0.05f && clampedMax.y - clampedMin.y > 0.05f)
		{
			outMinXZ = clampedMin;
			outMaxXZ = clampedMax;
		}
	}

	OceanClipmapConfig OceanClipmapMesh::SanitizeConfig(const OceanClipmapConfig& config) noexcept
	{
		using namespace OceanClipmapDetail;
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

		vec2 clipMin{};
		vec2 clipMax{};
		ResolveClipBounds(out, clipMin, clipMax);
		if (out.UseCustomClipBounds)
		{
			out.ClipBoundsMinXZ = clipMin;
			out.ClipBoundsMaxXZ = clipMax;
		}
		if (!std::isfinite(out.FocusLocalXZ.x) || !std::isfinite(out.FocusLocalXZ.y))
		{
			out.FocusLocalXZ = (clipMin + clipMax) * 0.5f;
			out.HasFocusOverride = false;
		}

		const vec2 clipSpan = clipMax - clipMin;
		const f32 maxSpan = (std::max)(clipSpan.x, clipSpan.y);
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

	OceanClipmapConfig OceanClipmapMesh::MakeLakeConfig(
		const vec2& extent,
		f32 targetMinSpacing,
		uint32 ringResolution,
		bool bakeDepth) noexcept
	{
		OceanClipmapConfig cfg{};
		cfg.Extent = extent;
		cfg.BaseCellSize = (std::isfinite(targetMinSpacing) && targetMinSpacing > 0.0f)
			? std::clamp(targetMinSpacing, 0.05f, 1.0f) : 0.20f;
		const uint32 alignedRes = std::clamp((ringResolution / 4u) * 4u, 16u, 64u);
		cfg.RingResolution = alignedRes;
		cfg.RingCount = 0u;
		cfg.BakeDepth = bakeDepth;
		return SanitizeConfig(cfg);
	}

	f32 OceanClipmapMesh::ComputeSnapStep(const OceanClipmapConfig& config) noexcept
	{
		const OceanClipmapConfig cfg = SanitizeConfig(config);
		if (cfg.HasFocusOverride)
			return cfg.BaseCellSize;
		// 근거리 링(0~3)의 격자 배수에 맞춰 스냅하되 Ring 0 반경의 절반을 넘지 않도록 제한한다.
		const uint32 snapShift = (std::min)(cfg.RingCount > 0u ? (cfg.RingCount - 1u) : 0u, 3u);
		const f32 maxSnap = static_cast<f32>(cfg.RingResolution / 4u) * cfg.BaseCellSize;
		return (std::min)(cfg.BaseCellSize * static_cast<f32>(1u << snapShift), (std::max)(maxSnap, cfg.BaseCellSize));
	}

	vec2 OceanClipmapMesh::SnapCenterXZ(const vec2& cameraLocalXZ, const OceanClipmapConfig& config) noexcept
	{
		const OceanClipmapConfig cfg = SanitizeConfig(config);
		vec2 clipMin{};
		vec2 clipMax{};
		ResolveClipBounds(cfg, clipMin, clipMax);
		const vec2 clipMid = (clipMin + clipMax) * 0.5f;
		const vec2 targetXZ = cfg.HasFocusOverride ? cfg.FocusLocalXZ : cameraLocalXZ;
		const f32 safeX = std::isfinite(targetXZ.x) ? std::clamp(targetXZ.x, clipMin.x, clipMax.x) : clipMid.x;
		const f32 safeZ = std::isfinite(targetXZ.y) ? std::clamp(targetXZ.y, clipMin.y, clipMax.y) : clipMid.y;
		const f32 step = (std::max)(ComputeSnapStep(cfg), 0.05f);
		return vec2(
			std::clamp(std::round(safeX / step) * step, clipMin.x, clipMax.x),
			std::clamp(std::round(safeZ / step) * step, clipMin.y, clipMax.y));
	}

	OceanClipmapMeshData OceanClipmapMesh::BuildGeometry(
		const OceanClipmapConfig& config,
		const vec2& cameraLocalXZ,
		const std::function<f32(f32 localX, f32 localZ)>& sampleDepth)
	{
		using namespace OceanClipmapDetail;
		const OceanClipmapConfig cfg = SanitizeConfig(config);
		const vec2 halfExtent = cfg.Extent * 0.5f;
		vec2 clipMin{};
		vec2 clipMax{};
		ResolveClipBounds(cfg, clipMin, clipMax);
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
			const f32 x = SnapClampAxis(rawX, clipMin.x, clipMax.x);
			const f32 z = SnapClampAxis(rawZ, clipMin.y, clipMax.y);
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

		const auto boxOverlapsClip = [&](f32 minX, f32 maxX, f32 minZ, f32 maxZ) -> bool
		{
			return maxX > clipMin.x + kBorderSnapEps && minX < clipMax.x - kBorderSnapEps &&
				maxZ > clipMin.y + kBorderSnapEps && minZ < clipMax.y - kBorderSnapEps;
		};

		// +Y 상향 법선(CCW: (p1 - p0) x (p2 - p0) 의 y > 0)을 만족하는 비퇴화 삼각형만 추가한다.
		const auto emitTriangle = [&](uint32 i0, uint32 i1, uint32 i2)
		{
			if (i0 == i1 || i1 == i2 || i2 == i0)
				return;
			const vec3& p0 = out.Positions[i0].position;
			const vec3& p1 = out.Positions[i1].position;
			const vec3& p2 = out.Positions[i2].position;
			const f64 e1x = static_cast<f64>(p1.x) - static_cast<f64>(p0.x);
			const f64 e1z = static_cast<f64>(p1.z) - static_cast<f64>(p0.z);
			const f64 e2x = static_cast<f64>(p2.x) - static_cast<f64>(p0.x);
			const f64 e2z = static_cast<f64>(p2.z) - static_cast<f64>(p0.z);
			// cross(e1, e2).y = e1z * e2x - e1x * e2z
			const f64 crossY = e1z * e2x - e1x * e2z;
			if (crossY <= 1.0e-6)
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

			const auto rawX = [&](int32 ix) -> f32 { return centerXZ.x + static_cast<f32>(ix) * step; };
			const auto rawZ = [&](int32 iz) -> f32 { return centerXZ.y + static_cast<f32>(iz) * step; };
			const auto ringVertex = [&](int32 ix, int32 iz) -> uint32
			{
				return getOrAddVertex(rawX(ix), rawZ(iz));
			};

			// 1. 일반 내부 셀(외부 1셀 스티치 띠와 내부 링 구멍, AABB 완전 외부 셀 제외)
			for (int32 iz = minCell; iz < maxCell; ++iz)
			{
				const f32 z0 = rawZ(iz);
				const f32 z1 = rawZ(iz + 1);
				if (z1 <= clipMin.y + kBorderSnapEps || z0 >= clipMax.y - kBorderSnapEps)
					continue;
				for (int32 ix = minCell; ix < maxCell; ++ix)
				{
					if (ring > 0u && ix >= -quarterN && ix < quarterN && iz >= -quarterN && iz < quarterN)
						continue;
					const f32 x0 = rawX(ix);
					const f32 x1 = rawX(ix + 1);
					if (x1 <= clipMin.x + kBorderSnapEps || x0 >= clipMax.x - kBorderSnapEps)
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
			{
				const f32 bz0 = rawZ(-halfN);
				const f32 bz1 = rawZ(-halfN + 1);
				if (bz1 > clipMin.y + kBorderSnapEps && bz0 < clipMax.y - kBorderSnapEps)
				{
					for (int32 x0 = -halfN; x0 < halfN; x0 += 2)
					{
						const f32 bx0 = rawX(x0);
						const f32 bx1 = rawX(x0 + 1);
						const f32 bx2 = rawX(x0 + 2);
						if (!boxOverlapsClip(bx0, bx2, bz0, bz1))
							continue;
						const uint32 A = ringVertex(x0, -halfN);
						const uint32 C = ringVertex(x0 + 2, -halfN);
						const uint32 B1 = ringVertex(x0 + 1, -halfN + 1);
						if (x0 > -halfN && SnapClampAxis(bx0, clipMin.x, clipMax.x) < SnapClampAxis(bx1, clipMin.x, clipMax.x))
							emitTriangle(A, ringVertex(x0, -halfN + 1), B1);
						emitTriangle(A, B1, C);
						if (x0 + 2 < halfN && SnapClampAxis(bx1, clipMin.x, clipMax.x) < SnapClampAxis(bx2, clipMin.x, clipMax.x))
							emitTriangle(C, B1, ringVertex(x0 + 2, -halfN + 1));
					}
				}
			}

			// South border (iz = +halfN, inward = -Z)
			{
				const f32 bz0 = rawZ(halfN - 1);
				const f32 bz1 = rawZ(halfN);
				if (bz1 > clipMin.y + kBorderSnapEps && bz0 < clipMax.y - kBorderSnapEps)
				{
					for (int32 x0 = -halfN; x0 < halfN; x0 += 2)
					{
						const f32 bx0 = rawX(x0);
						const f32 bx1 = rawX(x0 + 1);
						const f32 bx2 = rawX(x0 + 2);
						if (!boxOverlapsClip(bx0, bx2, bz0, bz1))
							continue;
						const uint32 A = ringVertex(x0, halfN);
						const uint32 C = ringVertex(x0 + 2, halfN);
						const uint32 B1 = ringVertex(x0 + 1, halfN - 1);
						if (x0 > -halfN && SnapClampAxis(bx0, clipMin.x, clipMax.x) < SnapClampAxis(bx1, clipMin.x, clipMax.x))
							emitTriangle(A, B1, ringVertex(x0, halfN - 1));
						emitTriangle(A, C, B1);
						if (x0 + 2 < halfN && SnapClampAxis(bx1, clipMin.x, clipMax.x) < SnapClampAxis(bx2, clipMin.x, clipMax.x))
							emitTriangle(C, ringVertex(x0 + 2, halfN - 1), B1);
					}
				}
			}

			// West border (ix = -halfN, inward = +X)
			{
				const f32 bx0 = rawX(-halfN);
				const f32 bx1 = rawX(-halfN + 1);
				if (bx1 > clipMin.x + kBorderSnapEps && bx0 < clipMax.x - kBorderSnapEps)
				{
					for (int32 z0 = -halfN; z0 < halfN; z0 += 2)
					{
						const f32 bz0 = rawZ(z0);
						const f32 bz1 = rawZ(z0 + 1);
						const f32 bz2 = rawZ(z0 + 2);
						if (!boxOverlapsClip(bx0, bx1, bz0, bz2))
							continue;
						const uint32 A = ringVertex(-halfN, z0);
						const uint32 C = ringVertex(-halfN, z0 + 2);
						const uint32 B1 = ringVertex(-halfN + 1, z0 + 1);
						if (z0 > -halfN && SnapClampAxis(bz0, clipMin.y, clipMax.y) < SnapClampAxis(bz1, clipMin.y, clipMax.y))
							emitTriangle(A, B1, ringVertex(-halfN + 1, z0));
						emitTriangle(A, C, B1);
						if (z0 + 2 < halfN && SnapClampAxis(bz1, clipMin.y, clipMax.y) < SnapClampAxis(bz2, clipMin.y, clipMax.y))
							emitTriangle(C, ringVertex(-halfN + 1, z0 + 2), B1);
					}
				}
			}

			// East border (ix = +halfN, inward = -X)
			{
				const f32 bx0 = rawX(halfN - 1);
				const f32 bx1 = rawX(halfN);
				if (bx1 > clipMin.x + kBorderSnapEps && bx0 < clipMax.x - kBorderSnapEps)
				{
					for (int32 z0 = -halfN; z0 < halfN; z0 += 2)
					{
						const f32 bz0 = rawZ(z0);
						const f32 bz1 = rawZ(z0 + 1);
						const f32 bz2 = rawZ(z0 + 2);
						if (!boxOverlapsClip(bx0, bx1, bz0, bz2))
							continue;
						const uint32 A = ringVertex(halfN, z0);
						const uint32 C = ringVertex(halfN, z0 + 2);
						const uint32 B1 = ringVertex(halfN - 1, z0 + 1);
						if (z0 > -halfN && SnapClampAxis(bz0, clipMin.y, clipMax.y) < SnapClampAxis(bz1, clipMin.y, clipMax.y))
							emitTriangle(A, ringVertex(halfN - 1, z0), B1);
						emitTriangle(A, B1, C);
						if (z0 + 2 < halfN && SnapClampAxis(bz1, clipMin.y, clipMax.y) < SnapClampAxis(bz2, clipMin.y, clipMax.y))
							emitTriangle(C, B1, ringVertex(halfN - 1, z0 + 2));
					}
				}
			}
		}

		out.Stats.VertexCount = static_cast<uint32>(out.Positions.size());
		out.Stats.TriangleCount = static_cast<uint32>(out.Indices.size() / 3u);
		if (!out.Positions.empty())
		{
			out.Stats.BoundsMin = minBounds;
			out.Stats.BoundsMax = maxBounds;

			// 외곽 AABB 경계 정점을 -Z -> +X -> +Z -> -X 순으로 정렬해 닫힌 볼륨 스커트 고리를 구성한다.
			constexpr f32 kEdgeEps = 1.0e-3f;
			std::vector<vec3> edgeMinZ;
			std::vector<vec3> edgeMaxX;
			std::vector<vec3> edgeMaxZ;
			std::vector<vec3> edgeMinX;
			for (const auto& vp : out.Positions)
			{
				const vec3& p = vp.position;
				if (std::abs(p.z - minBounds.z) <= kEdgeEps && p.x < maxBounds.x - kEdgeEps)
					edgeMinZ.push_back(p);
				if (std::abs(p.x - maxBounds.x) <= kEdgeEps && p.z < maxBounds.z - kEdgeEps)
					edgeMaxX.push_back(p);
				if (std::abs(p.z - maxBounds.z) <= kEdgeEps && p.x > minBounds.x + kEdgeEps)
					edgeMaxZ.push_back(p);
				if (std::abs(p.x - minBounds.x) <= kEdgeEps && p.z > minBounds.z + kEdgeEps)
					edgeMinX.push_back(p);
			}
			std::sort(edgeMinZ.begin(), edgeMinZ.end(), [](const vec3& a, const vec3& b) { return a.x < b.x; });
			std::sort(edgeMaxX.begin(), edgeMaxX.end(), [](const vec3& a, const vec3& b) { return a.z < b.z; });
			std::sort(edgeMaxZ.begin(), edgeMaxZ.end(), [](const vec3& a, const vec3& b) { return a.x > b.x; });
			std::sort(edgeMinX.begin(), edgeMinX.end(), [](const vec3& a, const vec3& b) { return a.z > b.z; });
			out.OuterOutline.reserve(edgeMinZ.size() + edgeMaxX.size() + edgeMaxZ.size() + edgeMinX.size());
			out.OuterOutline.insert(out.OuterOutline.end(), edgeMinZ.begin(), edgeMinZ.end());
			out.OuterOutline.insert(out.OuterOutline.end(), edgeMaxX.begin(), edgeMaxX.end());
			out.OuterOutline.insert(out.OuterOutline.end(), edgeMaxZ.begin(), edgeMaxZ.end());
			out.OuterOutline.insert(out.OuterOutline.end(), edgeMinX.begin(), edgeMinX.end());
		}
		return out;
	}

	Mesh* OceanClipmapMesh::BuildRenderMesh(
		const OceanClipmapConfig& config,
		const vec2& cameraLocalXZ,
		const std::function<f32(f32 localX, f32 localZ)>& sampleDepth,
		std::vector<vec3>* outOuterOutline)
	{
		OceanClipmapMeshData data = BuildGeometry(config, cameraLocalXZ, sampleDepth);
		if (data.Positions.empty() || data.Indices.empty())
		{
			if (outOuterOutline)
				outOuterOutline->clear();
			return nullptr;
		}
		if (outOuterOutline)
			*outOuterOutline = std::move(data.OuterOutline);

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
