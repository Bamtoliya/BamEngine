#include "Collision.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "PhysicsDomainHooks.h"
#include "TerrainComponent.h"
#include "WaterQuery.h"
#include "WorldTransformComponent.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

BEGIN(Engine)

namespace TerrainCollisionDetail
{
	bool TryPrepareTerrainRay(const Ray& ray, f32 maxDistance, glm::dvec3& origin, glm::dvec3& direction)
	{
		if (!IsFinite(ray.origin) || !IsFinite(ray.direction) ||
			!std::isfinite(maxDistance) || maxDistance < 0.f)
			return false;

		const glm::dvec3 candidateDirection(ray.direction);
		const double length = glm::length(candidateDirection);
		if (!std::isfinite(length) || length <= 0.0)
			return false;

		origin = glm::dvec3(ray.origin);
		direction = candidateDirection / length;
		return true;
	}

	bool TryCommitTerrainRayHit(const glm::dvec3& point, const glm::dvec3& normal, double distance, HitResult& result)
	{
		const double limit = std::numeric_limits<f32>::max();
		if (!std::isfinite(distance) || distance < 0.0 || distance > limit)
			return false;

		for (int axis = 0; axis < 3; ++axis)
		{
			if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit ||
				!std::isfinite(normal[axis]) || std::abs(normal[axis]) > limit)
				return false;
		}

		result.point = vec3(point);
		result.normal = vec3(normal);
		result.distance = static_cast<f32>(distance);
		result.hasHit = true;
		return true;
	}

	bool TryUpdateClosestTriangleHit(
		const glm::dvec3& origin,
		const glm::dvec3& direction,
		const glm::dvec3& v0,
		const glm::dvec3& v1,
		const glm::dvec3& v2,
		double& closestDistance,
		HitResult& closestHit)
	{
		const glm::dvec3 edge1 = v1 - v0;
		const glm::dvec3 edge2 = v2 - v0;
		const glm::dvec3 faceCross = glm::cross(edge1, edge2);
		const double normalLength = glm::length(faceCross);
		if (!std::isfinite(normalLength) || normalLength <= 0.0)
			return false;

		const glm::dvec3 pvec = glm::cross(direction, edge2);
		const double determinant = glm::dot(edge1, pvec);
		if (!std::isfinite(determinant) || determinant == 0.0)
			return false;

		const double inverseDeterminant = 1.0 / determinant;
		const glm::dvec3 offset = origin - v0;
		const double u = glm::dot(offset, pvec) * inverseDeterminant;
		if (!std::isfinite(u) || u < 0.0 || u > 1.0)
			return false;

		const glm::dvec3 qvec = glm::cross(offset, edge1);
		const double v = glm::dot(direction, qvec) * inverseDeterminant;
		if (!std::isfinite(v) || v < 0.0 || u + v > 1.0)
			return false;

		const double distance = glm::dot(edge2, qvec) * inverseDeterminant;
		if (!std::isfinite(distance) || distance < 0.0 || distance > closestDistance)
			return false;

		const glm::dvec3 point = origin + direction * distance;
		const glm::dvec3 normal = faceCross / normalLength;
		if (!TryCommitTerrainRayHit(point, normal, distance, closestHit))
			return false;

		closestHit.barycentric = vec3(1.0 - u - v, u, v);
		closestDistance = distance;
		return true;
	}

	bool IsTerrainCollidable(const entt::registry& world, entt::entity entity, entt::entity ignoreEntity)
	{
		if (entity == ignoreEntity || !IsComponentEnabled<TerrainComponent>(world, entity)) return false;
		const auto* flag = world.try_get<FlagComponent>(entity);
		return !flag || (flag->IsActive() && !HasFlag(flag->flags, EEntityFlag::Paused) && !HasFlag(flag->flags, EEntityFlag::Dead));
	}

	BoundingBox ComputeTerrainWorldBounds(const TerrainComponent& terrain, const mat4& worldMatrix)
	{
		vec3 minPt(std::numeric_limits<f32>::max());
		vec3 maxPt(std::numeric_limits<f32>::lowest());
		for (int i = 0; i < 8; ++i)
		{
			const vec3 local((i & 1) ? terrain.Width * 0.5f : -terrain.Width * 0.5f, (i & 2) ? terrain.MaxHeight : 0.0f,
				(i & 4) ? terrain.Length * 0.5f : -terrain.Length * 0.5f);
			const vec3 p = vec3(worldMatrix * vec4(local, 1.0f));
			minPt = glm::min(minPt, p);
			maxPt = glm::max(maxPt, p);
		}
		return BoundingBox(minPt, maxPt);
	}

	bool BoundsOverlap(const BoundingBox& a, const BoundingBox& b)
	{
		return glm::all(glm::lessThanEqual(a.min, b.max)) && glm::all(glm::lessThanEqual(b.min, a.max));
	}

	vec3 ClosestPointOnTriangle(const vec3& p, const vec3& a, const vec3& b, const vec3& c)
	{
		const vec3 ab = b - a, ac = c - a, ap = p - a;
		const f32 d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
		if (d1 <= 0.0f && d2 <= 0.0f) return a;
		const vec3 bp = p - b;
		const f32 d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
		if (d3 >= 0.0f && d4 <= d3) return b;
		const f32 vc = d1 * d4 - d3 * d2;
		if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
		const vec3 cp = p - c;
		const f32 d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
		if (d6 >= 0.0f && d5 <= d6) return c;
		const f32 vb = d5 * d2 - d1 * d6;
		if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
		const f32 va = d3 * d6 - d5 * d4;
		if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
		const f32 denom = 1.0f / (va + vb + vc);
		return a + ab * (vb * denom) + ac * (vc * denom);
	}

	vec3 ClosestPointOnProbeCore(const TerrainProbeShape& shape, const vec3& p)
	{
		vec3 result = shape.center;
		for (const vec3& axis : shape.axes)
		{
			const f32 lengthSq = glm::dot(axis, axis);
			if (lengthSq > 1.0e-12f)
				result += axis * std::clamp(glm::dot(p - shape.center, axis) / lengthSq, -1.0f, 1.0f);
		}
		return result;
	}

	bool ProbeBoxOverlapsTriangle(const TerrainProbeShape& shape, const vec3& a, const vec3& b, const vec3& c, const vec3& faceNormal)
	{
		const auto separated = [&](vec3 axis)
		{
			const f32 lengthSq = glm::dot(axis, axis);
			if (lengthSq < 1.0e-10f) return false;
			axis /= std::sqrt(lengthSq);
			const f32 center = glm::dot(shape.center, axis), extent = shape.Extent(axis);
			const f32 pa = glm::dot(a, axis), pb = glm::dot(b, axis), pc = glm::dot(c, axis);
			return std::min({ pa, pb, pc }) > center + extent || std::max({ pa, pb, pc }) < center - extent;
		};
		if (separated(faceNormal)) return false;
		const vec3 edges[3] = { b - a, c - b, a - c };
		for (const vec3& axis : shape.axes)
		{
			if (separated(axis)) return false;
			for (const vec3& edge : edges)
				if (separated(glm::cross(axis, edge))) return false;
		}
		return true;
	}

	bool TestTerrainTriangle(const TerrainProbeShape& shape, const vec3& a, const vec3& b, const vec3& c, HitResult& outHit)
	{
		vec3 n = glm::cross(b - a, c - a);
		const f32 area = glm::length(n);
		if (!(area > 1.0e-8f)) return false;
		n /= area;
		if (n.y < 0.0f) n = -n;

		const f32 extent = shape.Extent(n);
		const f32 planeDist = glm::dot(shape.center - a, n);
		if (planeDist >= extent || planeDist < -(extent + 1.0f)) return false;

		vec3 normal = n;
		f32 depth = 0.0f;
		vec3 point = ClosestPointOnTriangle(shape.center, a, b, c);
		bool faceContact = true;
		if (shape.radius > 0.0f)
		{
			vec3 p = shape.center;
			for (int i = 0; i < 4; ++i)
			{
				p = ClosestPointOnProbeCore(shape, point);
				point = ClosestPointOnTriangle(p, a, b, c);
			}
			const vec3 gap = p - point;
			const f32 dist = glm::length(gap);
			const f32 along = glm::dot(gap, n);
			const bool underFace = along < 0.0f && glm::length(gap - n * along) <= 1.0e-4f;
			if (dist > 1.0e-4f && !underFace && gap.y > 0.0f)
			{
				if (dist >= shape.radius) return false;
				normal = gap / dist;
				depth = shape.radius - dist;
				faceContact = false;
			}
		}
		else if (!ProbeBoxOverlapsTriangle(shape, a, b, c, n))
		{
			return false;
		}

		if (faceContact)
		{
			depth = extent - planeDist;
			const vec3 up(0.0f, 1.0f, 0.0f);
			const f32 upDepth = std::max({ a.y, b.y, c.y }) - (shape.center.y - shape.Extent(up));
			if (upDepth < depth)
			{
				normal = up;
				depth = upDepth;
			}
		}

		if (!(depth > 0.0f)) return false;
		outHit.Reset();
		outHit.hasHit = true;
		outHit.normal = normal;
		outHit.point = point;
		outHit.denetrationDepth = depth;
		return true;
	}

	bool TestTerrainContact(const TerrainComponent& terrain, const mat4& worldMatrix, const TerrainProbeShape& shape, HitResult& outHit,
		std::vector<HitResult>* outContacts = nullptr)
	{
		outHit.Reset();
		if (outContacts) outContacts->clear();
		const uint32 res = terrain.Resolution;
		const size_t axisCount = static_cast<size_t>(res) + 1;
		if (res == 0 || !(terrain.Width > 0.0f) || !(terrain.Length > 0.0f) || terrain.HeightData.size() != axisCount * axisCount)
			return false;
		const bool hasAttributes = terrain.AttributeData.size() == terrain.HeightData.size();

		const mat4 inverse = glm::inverse(worldMatrix);
		const BoundingBox bounds = shape.Bounds();
		vec2 localMin(std::numeric_limits<f32>::max()), localMax(std::numeric_limits<f32>::lowest());
		for (int i = 0; i < 8; ++i)
		{
			const vec3 corner((i & 1) ? bounds.max.x : bounds.min.x, (i & 2) ? bounds.max.y : bounds.min.y, (i & 4) ? bounds.max.z : bounds.min.z);
			const vec3 local = vec3(inverse * vec4(corner, 1.0f));
			localMin = glm::min(localMin, vec2(local.x, local.z));
			localMax = glm::max(localMax, vec2(local.x, local.z));
		}

		const f32 startX = -terrain.Width * 0.5f, startZ = -terrain.Length * 0.5f;
		const f32 stepX = terrain.Width / static_cast<f32>(res), stepZ = terrain.Length / static_cast<f32>(res);
		const auto cellRange = [res](f32 lo, f32 hi, f32 start, f32 step, uint32& first, uint32& last)
		{
			const f32 a = std::floor((lo - start) / step), b = std::floor((hi - start) / step);
			if (!(b >= 0.0f && a < static_cast<f32>(res))) return false;
			first = static_cast<uint32>(std::max(a, 0.0f));
			last = static_cast<uint32>(std::min(b, static_cast<f32>(res - 1)));
			return true;
		};
		uint32 x0 = 0, x1 = 0, z0 = 0, z1 = 0;
		if (!cellRange(localMin.x, localMax.x, startX, stepX, x0, x1) || !cellRange(localMin.y, localMax.y, startZ, stepZ, z0, z1))
			return false;

		const auto vertex = [&](uint32 x, uint32 z)
		{
			const f32 h = terrain.HeightData[static_cast<size_t>(z) * axisCount + x] * terrain.MaxHeight;
			return vec3(worldMatrix * vec4(startX + static_cast<f32>(x) * stepX, h, startZ + static_cast<f32>(z) * stepZ, 1.0f));
		};
		const auto isHole = [&](uint32 x, uint32 z)
		{
			return hasAttributes && terrain.AttributeData[static_cast<size_t>(z) * axisCount + x] == static_cast<uint8>(ETerrainAttribute::Hole);
		};

		const auto testTriangle = [&](const vec3& a, const vec3& b, const vec3& c)
		{
			HitResult hit{};
			if (!TestTerrainTriangle(shape, a, b, c, hit)) return;
			if (outContacts) outContacts->push_back(hit);
			if (!outHit.hasHit || hit.denetrationDepth > outHit.denetrationDepth) outHit = hit;
		};

		for (uint32 z = z0; z <= z1; ++z)
		{
			for (uint32 x = x0; x <= x1; ++x)
			{
				const bool h00 = isHole(x, z), h10 = isHole(x + 1, z), h01 = isHole(x, z + 1), h11 = isHole(x + 1, z + 1);
				const vec3 v0 = vertex(x, z), v1 = vertex(x + 1, z), v2 = vertex(x, z + 1), v3 = vertex(x + 1, z + 1);
				if (!(h00 || h01 || h10)) testTriangle(v0, v2, v1);
				if (!(h10 || h01 || h11)) testTriangle(v1, v2, v3);
			}
		}
		return outHit.hasHit;
	}

	bool SweepTerrain(const TerrainComponent& terrain, const mat4& worldMatrix, TerrainProbeShape shape, const vec3& dir, f32 maxDist, HitResult& outHit)
	{
		if (TestTerrainContact(terrain, worldMatrix, shape, outHit))
		{
			outHit.distance = 0.0f;
			return true;
		}

		const f32 cell = std::min(terrain.Width, terrain.Length) / static_cast<f32>(std::max(terrain.Resolution, 1u));
		const f32 step = std::max(std::clamp(std::min(cell, shape.Extent(dir)) * 0.5f, 0.01f, 0.5f), maxDist / 256.0f);
		const vec3 start = shape.center;
		f32 previous = 0.0f;
		for (f32 t = std::min(step, maxDist); ; t = std::min(t + step, maxDist))
		{
			shape.center = start + dir * t;
			HitResult hit{};
			if (TestTerrainContact(terrain, worldMatrix, shape, hit))
			{
				f32 lo = previous, hi = t;
				for (int i = 0; i < 8; ++i)
				{
					const f32 mid = 0.5f * (lo + hi);
					shape.center = start + dir * mid;
					HitResult midHit{};
					if (TestTerrainContact(terrain, worldMatrix, shape, midHit)) { hi = mid; hit = midHit; }
					else lo = mid;
				}
				outHit = hit;
				outHit.distance = lo;
				return true;
			}
			previous = t;
			if (t >= maxDist) return false;
		}
	}
}

bool Collision::Raycast(const Ray& ray, const TerrainComponent& terrain, const mat4& worldMatrix, HitResult& outHitResult, f32 maxDistance)
{
	using namespace TerrainCollisionDetail;
	outHitResult.Reset();

	glm::dvec3 worldOrigin, worldDirection;
	if (!TryPrepareTerrainRay(ray, maxDistance, worldOrigin, worldDirection))
		return false;

	if (terrain.Resolution == 0 ||
		!std::isfinite(terrain.Width) || terrain.Width <= 0.f ||
		!std::isfinite(terrain.Length) || terrain.Length <= 0.f ||
		!std::isfinite(terrain.MaxHeight) || terrain.MaxHeight < 0.f)
		return false;

	const uint64 axisCount = static_cast<uint64>(terrain.Resolution) + 1;
	const uint64 sampleLimit = (std::numeric_limits<std::size_t>::max)() / sizeof(f32);
	if (axisCount > sampleLimit / axisCount)
		return false;

	const std::size_t sampleCount = static_cast<std::size_t>(axisCount * axisCount);
	if (terrain.HeightData.size() != sampleCount)
		return false;

	for (int column = 0; column < 4; ++column)
	{
		for (int row = 0; row < 4; ++row)
		{
			if (!std::isfinite(worldMatrix[column][row]))
				return false;
		}
	}

	if (worldMatrix[0][3] != 0.f || worldMatrix[1][3] != 0.f ||
		worldMatrix[2][3] != 0.f || worldMatrix[3][3] != 1.f)
		return false;

	const glm::dmat4 world(worldMatrix);
	const double determinant = glm::determinant(glm::dmat3(world));
	if (!std::isfinite(determinant) || determinant == 0.0)
		return false;

	const glm::dmat4 inverse = glm::inverse(world);
	for (int column = 0; column < 4; ++column)
	{
		for (int row = 0; row < 4; ++row)
		{
			if (!std::isfinite(inverse[column][row]))
				return false;
		}
	}

	const glm::dvec3 localOrigin(inverse * glm::dvec4(worldOrigin, 1.0));
	const glm::dvec3 localDirection(inverse * glm::dvec4(worldDirection, 0.0));
	for (int axis = 0; axis < 3; ++axis)
	{
		if (!std::isfinite(localOrigin[axis]) || !std::isfinite(localDirection[axis]))
			return false;
	}
	if (localDirection.x == 0.0 && localDirection.y == 0.0 && localDirection.z == 0.0)
		return false;

	const f32 stepX = terrain.Width / static_cast<f32>(terrain.Resolution);
	const f32 stepZ = terrain.Length / static_cast<f32>(terrain.Resolution);
	const f32 startX = -terrain.Width * 0.5f;
	const f32 startZ = -terrain.Length * 0.5f;
	const f32 endX = startX + static_cast<f32>(terrain.Resolution) * stepX;
	const f32 endZ = startZ + static_cast<f32>(terrain.Resolution) * stepZ;

	if (!std::isfinite(stepX) || stepX <= 0.f ||
		!std::isfinite(stepZ) || stepZ <= 0.f ||
		!std::isfinite(endX) || !std::isfinite(endZ))
		return false;

	const auto intersectLocalBox = [&](const glm::dvec3& bMin, const glm::dvec3& bMax, double& ioNear, double& ioFar) -> bool
	{
		for (int axis = 0; axis < 3; ++axis)
		{
			if (localDirection[axis] == 0.0)
			{
				if (localOrigin[axis] < bMin[axis] || localOrigin[axis] > bMax[axis])
					return false;
				continue;
			}
			double first = (bMin[axis] - localOrigin[axis]) / localDirection[axis];
			double second = (bMax[axis] - localOrigin[axis]) / localDirection[axis];
			if (first > second) std::swap(first, second);
			ioNear = std::max(ioNear, first);
			ioFar = std::min(ioFar, second);
			if (ioNear > ioFar) return false;
		}
		return true;
	};

	double tNear = 0.0;
	double tFar = maxDistance;
	if (!intersectLocalBox(glm::dvec3(startX, 0.0, startZ), glm::dvec3(endX, terrain.MaxHeight, endZ), tNear, tFar))
		return false;

	const std::size_t stride = static_cast<std::size_t>(axisCount);
	const std::size_t resolution = terrain.Resolution;
	const bool hasAttributes = terrain.AttributeData.size() == sampleCount;
	const uint8 holeAttr = static_cast<uint8>(ETerrainAttribute::Hole);

	const auto readWorldPosition = [&](std::size_t x, std::size_t z, glm::dvec3& outPos) -> bool
	{
		const f32 h = terrain.HeightData[z * stride + x];
		if (!std::isfinite(h) || h < 0.f || h > 1.f)
			return false;
		const vec3 localPosition(
			startX + static_cast<f32>(x) * stepX,
			h * terrain.MaxHeight,
			startZ + static_cast<f32>(z) * stepZ);
		outPos = glm::dvec3(world * glm::dvec4(glm::dvec3(localPosition), 1.0));
		return true;
	};

	double closestDistance = maxDistance;
	HitResult closestHit{};
	closestHit.Reset();

	const double tolerance = 64.0 * std::numeric_limits<double>::epsilon();
	const double dStartX = static_cast<double>(startX);
	const double dStartZ = static_cast<double>(startZ);
	const double dStepX = static_cast<double>(stepX);
	const double dStepZ = static_cast<double>(stepZ);

	const auto testCellRange = [&](std::size_t rangeMinX, std::size_t rangeMaxX, std::size_t rangeMinZ, std::size_t rangeMaxZ, double segNear, double segFar)
	{
		const double clampedFar = std::min(segFar, closestDistance);
		if (segNear > clampedFar) return;

		const double xA = localOrigin.x + localDirection.x * segNear;
		const double xB = localOrigin.x + localDirection.x * clampedFar;
		const double padX = tolerance * std::max({ 1.0, std::abs(localOrigin.x), std::abs(xA), std::abs(xB) });
		const double minHitX = std::min(xA, xB) - padX;
		const double maxHitX = std::max(xA, xB) + padX;

		const int64 rawMinX = static_cast<int64>(std::floor((minHitX - dStartX) / dStepX));
		const int64 rawMaxX = static_cast<int64>(std::floor((maxHitX - dStartX) / dStepX));
		if (rawMaxX < static_cast<int64>(rangeMinX) || rawMinX >= static_cast<int64>(rangeMaxX))
			return;

		const std::size_t xBegin = static_cast<std::size_t>(std::max<int64>(rawMinX, static_cast<int64>(rangeMinX)));
		const std::size_t xEnd = static_cast<std::size_t>(std::min<int64>(rawMaxX + 1, static_cast<int64>(rangeMaxX)));

		const double minRangeZCoord = dStartZ + static_cast<double>(rangeMinZ) * dStepZ;
		const double maxRangeZCoord = dStartZ + static_cast<double>(rangeMaxZ) * dStepZ;

		for (std::size_t x = xBegin; x < xEnd; ++x)
		{
			double enter = segNear;
			double exit = std::min(segFar, closestDistance);
			if (enter > exit) break;

			const double lowerX = dStartX + static_cast<double>(x) * dStepX;
			const double upperX = dStartX + static_cast<double>(x + 1) * dStepX;
			const double paddingX = tolerance * std::max({ 1.0, std::abs(localOrigin.x), std::abs(lowerX), std::abs(upperX) });

			if (localDirection.x == 0.0)
			{
				if (localOrigin.x < lowerX - paddingX || localOrigin.x > upperX + paddingX)
					continue;
			}
			else
			{
				double first = (lowerX - paddingX - localOrigin.x) / localDirection.x;
				double second = (upperX + paddingX - localOrigin.x) / localDirection.x;
				if (first > second) std::swap(first, second);
				enter = std::max(enter, first);
				exit = std::min(exit, second);
			}

			if (enter > exit) continue;

			const double firstZ = localOrigin.z + localDirection.z * enter;
			const double lastZ = localOrigin.z + localDirection.z * exit;
			const double paddingZ = tolerance * std::max({
				1.0, std::abs(localOrigin.z), std::abs(firstZ), std::abs(lastZ),
				std::abs(localDirection.z * enter), std::abs(localDirection.z * exit) });

			const double lowerZ = glm::clamp(std::min(firstZ, lastZ) - paddingZ, minRangeZCoord, maxRangeZCoord);
			const double upperZ = glm::clamp(std::max(firstZ, lastZ) + paddingZ, minRangeZCoord, maxRangeZCoord);

			const int64 rawMinZ = static_cast<int64>(std::floor((lowerZ - dStartZ) / dStepZ));
			const int64 rawMaxZ = static_cast<int64>(std::floor((upperZ - dStartZ) / dStepZ));
			const std::size_t firstCell = static_cast<std::size_t>(std::clamp<int64>(rawMinZ, static_cast<int64>(rangeMinZ), static_cast<int64>(rangeMaxZ - 1)));
			const std::size_t endCell = static_cast<std::size_t>(std::clamp<int64>(rawMaxZ + 1, static_cast<int64>(rangeMinZ + 1), static_cast<int64>(rangeMaxZ)));

			for (std::size_t z = firstCell; z < endCell; ++z)
			{
				const std::size_t i00 = z * stride + x;
				const std::size_t i10 = i00 + 1;
				const std::size_t i01 = i00 + stride;
				const std::size_t i11 = i01 + 1;

				const bool hole00 = hasAttributes && terrain.AttributeData[i00] == holeAttr;
				const bool hole10 = hasAttributes && terrain.AttributeData[i10] == holeAttr;
				const bool hole01 = hasAttributes && terrain.AttributeData[i01] == holeAttr;
				const bool hole11 = hasAttributes && terrain.AttributeData[i11] == holeAttr;

				const bool skipTri1 = hole00 || hole01 || hole10;
				const bool skipTri2 = hole10 || hole01 || hole11;
				if (skipTri1 && skipTri2) continue;

				glm::dvec3 v0, v1, v2, v3;
				if (!readWorldPosition(x, z, v0) || !readWorldPosition(x + 1, z, v1) ||
					!readWorldPosition(x, z + 1, v2) || !readWorldPosition(x + 1, z + 1, v3))
					continue;

				if (!skipTri1)
					TryUpdateClosestTriangleHit(worldOrigin, worldDirection, v0, v2, v1, closestDistance, closestHit);
				if (!skipTri2)
					TryUpdateClosestTriangleHit(worldOrigin, worldDirection, v1, v2, v3, closestDistance, closestHit);
			}
		}
	};

	const bool useChunks = !terrain.Chunks.empty() && !terrain.ChunkBoundsDirty &&
		terrain.BuiltChunkResolution == terrain.Resolution &&
		terrain.BuiltChunkWidth == terrain.Width &&
		terrain.BuiltChunkLength == terrain.Length &&
		terrain.BuiltChunkMaxHeight == terrain.MaxHeight;

	if (useChunks)
	{
		struct ChunkCandidate { double tMin; double tMax; std::size_t index; };
		std::vector<ChunkCandidate> candidates;
		candidates.reserve(terrain.Chunks.size());
		for (std::size_t i = 0; i < terrain.Chunks.size(); ++i)
		{
			const auto& chunk = terrain.Chunks[i];
			double cNear = tNear;
			double cFar = tFar;
			if (intersectLocalBox(glm::dvec3(chunk.LocalBounds.min), glm::dvec3(chunk.LocalBounds.max), cNear, cFar))
				candidates.push_back({ cNear, cFar, i });
		}
		std::sort(candidates.begin(), candidates.end(), [](const ChunkCandidate& a, const ChunkCandidate& b) { return a.tMin < b.tMin; });
		for (const auto& candidate : candidates)
		{
			if (candidate.tMin > closestDistance) break;
			const auto& chunk = terrain.Chunks[candidate.index];
			testCellRange(chunk.MinVertexX, chunk.MaxVertexX, chunk.MinVertexZ, chunk.MaxVertexZ, candidate.tMin, candidate.tMax);
		}
	}
	else
	{
		testCellRange(0, resolution, 0, resolution, tNear, tFar);
	}

	if (!closestHit.hasHit)
		return false;

	outHitResult = closestHit;
	return true;
}

namespace
{
	struct PhysicsTerrainHooksAutoRegister
	{
		PhysicsTerrainHooksAutoRegister()
		{
			using namespace TerrainCollisionDetail;
			PhysicsTerrainHooks hooks{};
			hooks.IsTerrainEntity = [](const entt::registry& world, entt::entity entity) -> bool
			{
				return TryGetEnabledComponent<TerrainComponent>(world, entity) != nullptr;
			};
			hooks.RaycastTerrain = [](const entt::registry& world, const Ray& ray, f32 maxDistance, entt::entity ignoreEntity, SceneRaycastHit& outHit) -> bool
			{
				f32 closestDistance = maxDistance;
				bool hasHit = false;
				SceneRaycastHit bestHit{};
				for (auto [entity, terrain, worldTransform] : world.view<const TerrainComponent, const WorldTransformComponent>().each())
				{
					if (!IsTerrainCollidable(world, entity, ignoreEntity)) continue;
					HitResult terrainHit{};
					if (Collision::Raycast(ray, terrain, worldTransform.worldMatrix, terrainHit, closestDistance) &&
						terrainHit.hasHit && terrainHit.distance < closestDistance)
					{
						closestDistance = terrainHit.distance;
						bestHit = { entity, terrainHit };
						hasHit = true;
					}
				}
				if (hasHit)
				{
					outHit = bestHit;
					return true;
				}
				return false;
			};
			hooks.RaycastTerrainAll = [](const entt::registry& world, const Ray& ray, f32 maxDistance, entt::entity ignoreEntity, std::vector<SceneRaycastHit>& outHits)
			{
				for (auto [entity, terrain, worldTransform] : world.view<const TerrainComponent, const WorldTransformComponent>().each())
				{
					if (!IsTerrainCollidable(world, entity, ignoreEntity)) continue;
					HitResult terrainHit{};
					if (Collision::Raycast(ray, terrain, worldTransform.worldMatrix, terrainHit, maxDistance) &&
						terrainHit.hasHit && terrainHit.distance <= maxDistance)
					{
						outHits.push_back({ entity, terrainHit });
					}
				}
			};
			hooks.ForEachTerrainSweepHit = [](const entt::registry& world, const TerrainProbeShape& shape, const vec3& dir, f32 maxDist, entt::entity ignoreEntity,
				const std::function<void(entt::entity, const HitResult&)>& onHit)
			{
				TerrainProbeShape endShape = shape;
				endShape.center += dir * maxDist;
				BoundingBox swept = shape.Bounds();
				const BoundingBox endBounds = endShape.Bounds();
				swept = BoundingBox(glm::min(swept.min, endBounds.min), glm::max(swept.max, endBounds.max));

				for (auto [entity, terrain, worldTr] : world.view<const TerrainComponent, const WorldTransformComponent>().each())
				{
					if (!IsTerrainCollidable(world, entity, ignoreEntity) || !BoundsOverlap(swept, ComputeTerrainWorldBounds(terrain, worldTr.worldMatrix)))
						continue;
					HitResult hit{};
					if (SweepTerrain(terrain, worldTr.worldMatrix, shape, dir, maxDist, hit))
						onHit(entity, hit);
				}
			};
			hooks.AppendTerrainOverlaps = [](const entt::registry& world, const TerrainProbeShape& shape, entt::entity ignoreEntity, std::vector<SceneOverlapHit>& results)
			{
				const BoundingBox bounds = shape.Bounds();
				for (auto [entity, terrain, worldTr] : world.view<const TerrainComponent, const WorldTransformComponent>().each())
				{
					if (!IsTerrainCollidable(world, entity, ignoreEntity) || !BoundsOverlap(bounds, ComputeTerrainWorldBounds(terrain, worldTr.worldMatrix)))
						continue;
					HitResult hit{};
					if (TestTerrainContact(terrain, worldTr.worldMatrix, shape, hit))
						results.push_back({ entity, hit });
				}
			};
			hooks.ForEachTerrainContact = [](const entt::registry& world, const BoundingBox& proxyWorldAABB, const TerrainProbeShape& probe, bool collectAllContacts,
				const std::function<void(entt::entity, const HitResult&, const std::vector<HitResult>&)>& onContact)
			{
				std::vector<HitResult> extraContacts;
				for (auto [entity, terrain, worldTr] : world.view<const TerrainComponent, const WorldTransformComponent>().each())
				{
					if (!IsTerrainCollidable(world, entity, entt::null))
						continue;
					if (!BoundsOverlap(proxyWorldAABB, ComputeTerrainWorldBounds(terrain, worldTr.worldMatrix)))
						continue;
					HitResult hit{};
					if (TestTerrainContact(terrain, worldTr.worldMatrix, probe, hit, collectAllContacts ? &extraContacts : nullptr))
						onContact(entity, hit, extraContacts);
				}
			};
			hooks.SampleWaterAt = [](const entt::registry& world, f32 worldX, f32 worldZ, f32 time, PhysicsWaterSample& outSample) -> bool
			{
				WaterQueryResult query{};
				if (!WaterQuery::SampleAt(world, worldX, worldZ, time, query))
					return false;
				outSample.Height = query.WaterHeight;
				outSample.Normal = query.SurfaceNormal;
				outSample.Velocity = query.Velocity;
				outSample.RestOffset = query.RestOffset;
				return true;
			};
			PhysicsDomainHooks::SetTerrainHooks(hooks);
		}
	};
	PhysicsTerrainHooksAutoRegister g_PhysicsTerrainHooksAutoRegister;
}

END
