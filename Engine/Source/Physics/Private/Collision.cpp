#pragma once

#include "TerrainComponent.h"
#include "Collision.h"
#include "Mesh.h"

#pragma region Helper
static bool TryPrepareCollisionRay(const Ray& ray, f32 maxDistance, glm::dvec3& origin, glm::dvec3& direction)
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

static bool TryCommitCollisionRayHit(const glm::dvec3& point, const glm::dvec3& normal, double distance, HitResult& result)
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

// direction은 단위 벡터이며, 입력 도형과 maxDistance는 호출부에서 검증합니다.
static bool TryFindSphereBoxSweepDistance(const glm::dvec3& origin, const glm::dvec3& direction, double maxDistance, double radius, const BoundingBox& box, double& hitDistance)
{
	const glm::dvec3 minimum(box.min);
	const glm::dvec3 maximum(box.max);
	const double radiusSquared = radius * radius;
	const glm::dvec3 initialOffset = origin - glm::clamp(origin, minimum, maximum);

	if (glm::dot(initialOffset, initialOffset) <= radiusSquared)
	{
		hitDistance = 0.0;
		return true;
	}

	if (maxDistance == 0.0)
		return false;

	// 시작·끝과 각 축의 두 경계면 통과 시점: 최대 8개입니다.
	std::array<double, 8> boundaries{};
	int count = 0;
	boundaries[count++] = 0.0;
	boundaries[count++] = maxDistance;

	for (int axis = 0; axis < 3; ++axis)
	{
		if (direction[axis] == 0.0)
			continue;

		const double first = (minimum[axis] - origin[axis]) / direction[axis];
		const double second = (maximum[axis] - origin[axis]) / direction[axis];

		if (first > 0.0 && first < maxDistance)
			boundaries[count++] = first;

		if (second > 0.0 && second < maxDistance)
			boundaries[count++] = second;
	}

	std::sort(boundaries.begin(), boundaries.begin() + count);

	for (int index = 0; index + 1 < count; ++index)
	{
		const double start = boundaries[index];
		const double end = boundaries[index + 1];

		if (end <= start)
			continue;

		const glm::dvec3 startCenter = origin + direction * start;
		const glm::dvec3 middleCenter = origin + direction * (start + (end - start) * 0.5);
		glm::dvec3 offset(0.0);
		glm::dvec3 velocity(0.0);

		for (int axis = 0; axis < 3; ++axis)
		{
			if (middleCenter[axis] < minimum[axis])
			{
				offset[axis] = startCenter[axis] - minimum[axis];
				velocity[axis] = direction[axis];
			}
			else if (middleCenter[axis] > maximum[axis])
			{
				offset[axis] = startCenter[axis] - maximum[axis];
				velocity[axis] = direction[axis];
			}
		}

		// 구간 시작을 기준으로 a*s*s + 2*b*s + c = 0을 풉니다.
		const double c = glm::dot(offset, offset) - radiusSquared;
		if (c <= 0.0)
		{
			hitDistance = start;
			return true;
		}

		const double a = glm::dot(velocity, velocity);
		const double b = glm::dot(offset, velocity);

		if (a == 0.0 || b >= 0.0)
			continue;

		const glm::dvec3 perpendicular = offset - velocity * (b / a);
		const double radialSquared = radiusSquared - glm::dot(perpendicular, perpendicular);

		if (radialSquared < 0.0)
			continue;

		// 작은 진입 거리를 계산할 때의 뺄셈 오차를 줄인 근 공식입니다.
		const double root = std::sqrt(a * radialSquared);
		const double localDistance = c / (-b + root);

		if (localDistance < 0.0 || localDistance > end - start)
			continue;

		hitDistance = start + localDistance;
		return true;
	}

	return false;
}

// direction은 단위 벡터입니다. 실패하면 기존 최근접 결과를 유지합니다.
static bool TryUpdateClosestTriangleHit(const glm::dvec3& origin, const glm::dvec3& direction, const glm::dvec3& v0, const glm::dvec3& v1, const glm::dvec3& v2, double& closestDistance, HitResult& closestHit)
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
	if (!TryCommitCollisionRayHit(point, normal, distance, closestHit))
		return false;

	closestHit.barycentric = vec3(1.0 - u - v, u, v);
	closestDistance = distance;
	return true;
}

static bool IsValidCollisionRect(const Rect& rect)
{
	return std::isfinite(rect.left) && std::isfinite(rect.top) &&
		std::isfinite(rect.width) && std::isfinite(rect.height) &&
		std::isfinite(rect.Right()) && std::isfinite(rect.Bottom()) &&
		rect.width > 0.f && rect.height > 0.f;
}

static bool TryBuildCollisionRectCorners(const Rect& rect, const mat3& matrix, std::array<glm::dvec2, 4>& corners)
{
	if (!IsValidCollisionRect(rect))
		return false;

	for (int column = 0; column < 3; ++column)
	{
		for (int row = 0; row < 3; ++row)
		{
			if (!std::isfinite(matrix[column][row]))
				return false;
		}
	}

	if (matrix[0][2] != 0.f || matrix[1][2] != 0.f || matrix[2][2] != 1.f)
		return false;

	const std::array<glm::dvec2, 4> localCorners{
		glm::dvec2(rect.left, rect.top),
		glm::dvec2(rect.Right(), rect.top),
		glm::dvec2(rect.Right(), rect.Bottom()),
		glm::dvec2(rect.left, rect.Bottom())
	};

	const glm::dmat3 transform(matrix);
	for (size_t index = 0; index < corners.size(); ++index)
	{
		corners[index] = glm::dvec2(transform * glm::dvec3(localCorners[index], 1.0));

		if (!std::isfinite(corners[index].x) || !std::isfinite(corners[index].y))
			return false;
	}

	const glm::dvec2 horizontal = corners[1] - corners[0];
	const glm::dvec2 vertical = corners[3] - corners[0];
	const double area = horizontal.x * vertical.y - horizontal.y * vertical.x;
	return std::isfinite(area) && area != 0.0;
}

static bool TryGetTransformedRectContact(const Rect& a, const mat3& transformA, const Rect& b, const mat3& transformB,
	glm::dvec2& normal, double& depth, glm::dvec2& point)
{
	std::array<glm::dvec2, 4> cornersA{}, cornersB{};
	if (!TryBuildCollisionRectCorners(a, transformA, cornersA) ||
		!TryBuildCollisionRectCorners(b, transformB, cornersB))
		return false;

	const std::array<glm::dvec2, 4> edges{
		cornersA[1] - cornersA[0], cornersA[3] - cornersA[0],
		cornersB[1] - cornersB[0], cornersB[3] - cornersB[0]
	};

	const glm::dvec2 origin = cornersA[0];
	normal = glm::dvec2(0.0);
	depth = std::numeric_limits<double>::max();

	for (const glm::dvec2& edge : edges)
	{
		const glm::dvec2 axis = glm::normalize(glm::dvec2(-edge.y, edge.x));
		double minimumA = std::numeric_limits<double>::max();
		double maximumA = std::numeric_limits<double>::lowest();
		double minimumB = std::numeric_limits<double>::max();
		double maximumB = std::numeric_limits<double>::lowest();

		for (size_t index = 0; index < cornersA.size(); ++index)
		{
			const double projectionA = glm::dot(cornersA[index] - origin, axis);
			const double projectionB = glm::dot(cornersB[index] - origin, axis);
			minimumA = glm::min(minimumA, projectionA);
			maximumA = glm::max(maximumA, projectionA);
			minimumB = glm::min(minimumB, projectionB);
			maximumB = glm::max(maximumB, projectionB);
		}

		const double moveNegative = maximumA - minimumB;
		const double movePositive = maximumB - minimumA;
		if (moveNegative < 0.0 || movePositive < 0.0)
			return false;

		const double candidateDepth = glm::min(moveNegative, movePositive);
		if (candidateDepth < depth)
		{
			depth = candidateDepth;
			normal = moveNegative <= movePositive ? -axis : axis;
		}
	}

	// 첫 도형에서 상대 도형을 향하는 면 또는 꼭짓점의 대표점을 구합니다.
	double minimumProjection = std::numeric_limits<double>::max();
	glm::dvec2 relativePoint(0.0);
	int count = 0;

	for (const glm::dvec2& corner : cornersA)
	{
		const glm::dvec2 relative = corner - origin;
		const double projection = glm::dot(relative, normal);

		if (projection < minimumProjection)
		{
			minimumProjection = projection;
			relativePoint = relative;
			count = 1;
		}
		else if (projection == minimumProjection)
		{
			relativePoint += relative;
			++count;
		}
	}

	point = origin + relativePoint / static_cast<double>(count);
	return true;
}

static glm::dvec3 ClosestPointOnCapsuleSegment(const Capsule& capsule, const glm::dvec3& point)
{
	const glm::dvec3 start(capsule.pointA);
	const glm::dvec3 segment = glm::dvec3(capsule.pointB) - start;
	const double lengthSquared = glm::dot(segment, segment);

	const double t = lengthSquared > 0.0
		? glm::clamp(glm::dot(point - start, segment) / lengthSquared, 0.0, 1.0)
		: 0.0;

	return start + segment * t;
}

static bool TryGetCapsuleRectContact(const Capsule& capsule, const Rect& rect, glm::dvec2& normal, double& depth)
{
	if (!capsule.IsValid() || !IsValidCollisionRect(rect) ||
		capsule.pointA.z != 0.f || capsule.pointB.z != 0.f)
		return false;

	const glm::dvec2 minimum(rect.left, rect.top);
	const glm::dvec2 maximum(rect.Right(), rect.Bottom());
	const glm::dvec2 center = (minimum + maximum) * 0.5;
	const glm::dvec2 halfSize = (maximum - minimum) * 0.5;
	const glm::dvec2 start(capsule.pointA);
	const glm::dvec2 end(capsule.pointB);
	const glm::dvec2 segment = end - start;

	std::array<glm::dvec2, 7> axes{
		glm::dvec2(1.0, 0.0),
		glm::dvec2(0.0, 1.0),
		glm::dvec2(-segment.y, segment.x)
	};

	const std::array<glm::dvec2, 4> corners{
		minimum, glm::dvec2(maximum.x, minimum.y),
		maximum, glm::dvec2(minimum.x, maximum.y)
	};

	for (size_t index = 0; index < corners.size(); ++index)
	{
		const glm::dvec3 closest = ClosestPointOnCapsuleSegment(capsule, glm::dvec3(corners[index], 0.0));
		axes[index + 3] = glm::dvec2(closest) - corners[index];
	}

	normal = glm::dvec2(0.0);
	depth = std::numeric_limits<double>::max();

	// 박스 중심을 기준으로 투영하여 큰 월드 좌표끼리의 연산을 줄입니다.
	const glm::dvec2 relativeStart = start - center;
	const glm::dvec2 relativeEnd = end - center;

	for (const glm::dvec2& candidate : axes)
	{
		const double length = glm::length(candidate);
		if (length == 0.0)
			continue;

		const glm::dvec2 axis = candidate / length;
		const double first = glm::dot(relativeStart, axis);
		const double second = glm::dot(relativeEnd, axis);
		const double boxRadius = glm::dot(halfSize, glm::abs(axis));

		const double moveNegative = (glm::max(first, second) + boxRadius) + capsule.radius;
		const double movePositive = (boxRadius - glm::min(first, second)) + capsule.radius;

		if (moveNegative < 0.0 || movePositive < 0.0)
			return false;

		const double candidateDepth = glm::min(moveNegative, movePositive);
		if (candidateDepth < depth)
		{
			depth = candidateDepth;
			normal = moveNegative <= movePositive ? -axis : axis;
		}
	}

	return true;
}

static bool TryGetTransformedRectCircleContact(const Rect& rect, const mat3& transform, const Circle& circle,
	glm::dvec2& normal, double& depth, glm::dvec2& point)
{
	if (!circle.IsValid())
		return false;

	std::array<glm::dvec2, 4> corners{};
	if (!TryBuildCollisionRectCorners(rect, transform, corners))
		return false;

	const glm::dvec2 horizontal = corners[1] - corners[0];
	const glm::dvec2 vertical = corners[3] - corners[0];
	const bool counterClockwise = horizontal.x * vertical.y - horizontal.y * vertical.x > 0.0;

	const glm::dvec2 center(circle.center);
	double closestSquared = std::numeric_limits<double>::max();
	glm::dvec2 closestOffset(0.0);
	glm::dvec2 boundaryNormal(0.0);
	bool inside = true;

	for (size_t index = 0; index < corners.size(); ++index)
	{
		const glm::dvec2 edge = corners[(index + 1) % corners.size()] - corners[index];
		const double lengthSquared = glm::dot(edge, edge);
		if (lengthSquared == 0.0)
			continue;

		const glm::dvec2 relativeStart = corners[index] - center;
		const double side = edge.y * relativeStart.x - edge.x * relativeStart.y;
		if (counterClockwise ? side < 0.0 : side > 0.0)
			inside = false;

		const double parameter = glm::clamp(-glm::dot(relativeStart, edge) / lengthSquared, 0.0, 1.0);
		const glm::dvec2 offset = relativeStart + edge * parameter;
		const double squared = glm::dot(offset, offset);

		if (squared < closestSquared)
		{
			closestSquared = squared;
			closestOffset = offset;

			// 원 중심이 경계 위에 있어 거리 방향을 사용할 수 없는 경우의 분리 방향입니다.
			const glm::dvec2 inward = counterClockwise
				? glm::dvec2(-edge.y, edge.x)
				: glm::dvec2(edge.y, -edge.x);

			boundaryNormal = inward / std::sqrt(lengthSquared);
		}
	}

	const double radius = circle.radius;
	if (!inside && closestSquared > radius * radius)
		return false;

	const double distance = std::sqrt(closestSquared);
	if (distance > 0.0)
		normal = (inside ? -closestOffset : closestOffset) / distance;
	else
		normal = boundaryNormal;

	depth = inside ? radius + distance : glm::max(radius - distance, 0.0);
	point = center + closestOffset;
	return true;
}

static bool TryGetCapsulePairContact2D(const Capsule& a, const Capsule& b, glm::dvec2& normal, double& depth)
{
	if (!a.IsValid() || !b.IsValid() ||
		a.pointA.z != 0.f || a.pointB.z != 0.f ||
		b.pointA.z != 0.f || b.pointB.z != 0.f)
		return false;

	const glm::dvec2 origin(a.pointA);
	const glm::dvec2 directionA = glm::dvec2(a.pointB) - origin;
	const glm::dvec2 directionB = glm::dvec2(b.pointB) - glm::dvec2(b.pointA);
	const glm::dvec2 relativeBStart = glm::dvec2(b.pointA) - origin;
	const glm::dvec2 relativeBEnd = glm::dvec2(b.pointB) - origin;
	const double radiusSum = static_cast<double>(a.radius) + b.radius;

	std::array<glm::dvec2, 8> axes{
		glm::dvec2(1.0, 0.0),
		glm::dvec2(0.0, 1.0),
		glm::dvec2(-directionA.y, directionA.x),
		glm::dvec2(-directionB.y, directionB.x)
	};

	const std::array<glm::dvec3, 2> endpointsA{
		glm::dvec3(a.pointA), glm::dvec3(a.pointB)
	};
	const std::array<glm::dvec3, 2> endpointsB{
		glm::dvec3(b.pointA), glm::dvec3(b.pointB)
	};

	for (size_t index = 0; index < endpointsA.size(); ++index)
	{
		axes[index + 4] = glm::dvec2(endpointsA[index] - ClosestPointOnCapsuleSegment(b, endpointsA[index]));
		axes[index + 6] = glm::dvec2(ClosestPointOnCapsuleSegment(a, endpointsB[index]) - endpointsB[index]);
	}

	normal = glm::dvec2(0.0);
	depth = std::numeric_limits<double>::max();

	for (const glm::dvec2& candidate : axes)
	{
		const double length = glm::length(candidate);
		if (length == 0.0)
			continue;

		const glm::dvec2 axis = candidate / length;
		const double aEnd = glm::dot(directionA, axis);
		const double bStart = glm::dot(relativeBStart, axis);
		const double bEnd = glm::dot(relativeBEnd, axis);

		const double moveNegative = (glm::max(0.0, aEnd) - glm::min(bStart, bEnd)) + radiusSum;
		const double movePositive = (glm::max(bStart, bEnd) - glm::min(0.0, aEnd)) + radiusSum;

		if (moveNegative < 0.0 || movePositive < 0.0)
			return false;

		const double candidateDepth = glm::min(moveNegative, movePositive);
		if (candidateDepth < depth)
		{
			depth = candidateDepth;
			normal = moveNegative <= movePositive ? -axis : axis;
		}
	}

	return true;
}

static bool TryGetCapsuleTransformedRectContact(const Capsule& capsule, const Rect& rect, const mat3& transform,
	glm::dvec2& normal, double& depth, glm::dvec2& point)
{
	if (!capsule.IsValid() || capsule.pointA.z != 0.f || capsule.pointB.z != 0.f)
		return false;

	std::array<glm::dvec2, 4> corners{};
	if (!TryBuildCollisionRectCorners(rect, transform, corners))
		return false;

	const glm::dvec2 start(capsule.pointA);
	const glm::dvec2 end(capsule.pointB);
	const glm::dvec2 segment = end - start;
	const glm::dvec2 horizontal = corners[1] - corners[0];
	const glm::dvec2 vertical = corners[3] - corners[0];

	std::array<glm::dvec2, 7> axes{
		glm::dvec2(vertical.y, -vertical.x),
		glm::dvec2(-horizontal.y, horizontal.x),
		glm::dvec2(-segment.y, segment.x)
	};

	for (size_t index = 0; index < corners.size(); ++index)
	{
		const glm::dvec3 closest = ClosestPointOnCapsuleSegment(capsule, glm::dvec3(corners[index], 0.0));
		axes[index + 3] = glm::dvec2(closest) - corners[index];
	}

	normal = glm::dvec2(0.0);
	depth = std::numeric_limits<double>::max();

	for (const glm::dvec2& candidate : axes)
	{
		const double length = glm::length(candidate);
		if (length == 0.0)
			continue;

		const glm::dvec2 axis = candidate / length;
		const double capsuleEnd = glm::dot(segment, axis);
		double minimumBox = std::numeric_limits<double>::max();
		double maximumBox = std::numeric_limits<double>::lowest();

		for (const glm::dvec2& corner : corners)
		{
			const double projection = glm::dot(corner - start, axis);
			minimumBox = glm::min(minimumBox, projection);
			maximumBox = glm::max(maximumBox, projection);
		}

		const double moveNegative = (glm::max(0.0, capsuleEnd) - minimumBox) + capsule.radius;
		const double movePositive = (maximumBox - glm::min(0.0, capsuleEnd)) + capsule.radius;
		if (moveNegative < 0.0 || movePositive < 0.0)
			return false;

		const double candidateDepth = glm::min(moveNegative, movePositive);
		if (candidateDepth < depth)
		{
			depth = candidateDepth;
			normal = moveNegative <= movePositive ? -axis : axis;
		}
	}

	const double alignment = glm::dot(segment, normal);
	glm::dvec2 corePoint;

	if (alignment > 0.0)
		corePoint = start;
	else if (alignment < 0.0)
		corePoint = end;
	else
	{
		const glm::dvec2 boxCenter = (corners[0] + corners[2]) * 0.5;
		corePoint = glm::dvec2(ClosestPointOnCapsuleSegment(capsule, glm::dvec3(boxCenter, 0.0)));
	}

	point = corePoint - normal * static_cast<double>(capsule.radius);
	return true;
}



#pragma endregion

#pragma region Raycasts
bool Collision::Raycast(const Ray& ray, const Rect& rect, HitResult& outHitResult, f32 maxDistance)
{
	outHitResult.Reset();

	glm::dvec3 origin, direction;
	if (!TryPrepareCollisionRay(ray, maxDistance, origin, direction))
		return false;

	if (!std::isfinite(rect.left) || !std::isfinite(rect.top) ||
		!std::isfinite(rect.width) || !std::isfinite(rect.height) ||
		!std::isfinite(rect.Right()) || !std::isfinite(rect.Bottom()) ||
		rect.width < 0.f || rect.height < 0.f)
		return false;

	if (direction.z == 0.0)
		return false;

	const double distance = -origin.z / direction.z;
	if (!std::isfinite(distance) || distance < 0.0 || distance > maxDistance)
		return false;

	glm::dvec3 point = origin + direction * distance;
	if (point.x < rect.left || point.x > rect.Right() ||
		point.y < rect.top || point.y > rect.Bottom())
		return false;

	point.z = 0.0;
	const glm::dvec3 normal(0.0, 0.0, direction.z > 0.0 ? -1.0 : 1.0);
	return TryCommitCollisionRayHit(point, normal, distance, outHitResult);
}

bool Collision::Raycast(const Ray& ray, const BoundingBox& aabb, HitResult& outHitResult, f32 maxDistance)
{
	return Raycast(ray, aabb, mat4(1.0f), outHitResult, maxDistance);
}
bool Collision::Raycast(const Ray& ray, const BoundingBox& aabb, const mat4& worldMatrix, HitResult& outHitResult, f32 maxDistance)
{
	outHitResult.Reset();
	if (!IsFinite(ray.origin) || !IsFinite(ray.direction) || !IsFinite(aabb.min) || !IsFinite(aabb.max) ||
		!std::isfinite(maxDistance) || maxDistance < 0.0f || glm::any(glm::greaterThan(aabb.min, aabb.max)))
		return false;
	const f32 length = glm::length(ray.direction);
	const f32 determinant = glm::determinant(worldMatrix);
	if (!std::isfinite(length) || length <= 0.0f || !std::isfinite(determinant) || determinant == 0.0f)
		return false;
	const vec3 worldDir = ray.direction / length;
	const mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 origin = vec3(invWorld * vec4(ray.origin, 1.0f));
	const vec3 direction = vec3(invWorld * vec4(worldDir, 0.0f));
	if (!IsFinite(origin) || !IsFinite(direction))
		return false;
	f32 enter = 0.0f;
	f32 exit = maxDistance;
	int hitAxis = -1;
	f32 hitSign = 0.0f;
	for (int axis = 0; axis < 3; ++axis)
	{
		if (direction[axis] == 0.0f)
		{
			if (origin[axis] < aabb.min[axis] || origin[axis] > aabb.max[axis]) return false;
			continue;
		}
		const f32 inv = 1.0f / direction[axis];
		f32 first = (aabb.min[axis] - origin[axis]) * inv;
		f32 second = (aabb.max[axis] - origin[axis]) * inv;
		f32 nearSign = -1.0f;
		if (first > second)
		{
			std::swap(first, second);
			nearSign = 1.0f;
		}
		if (first > enter)
		{
			enter = first;
			hitAxis = axis;
			hitSign = nearSign;
		}
		exit = glm::min(exit, second);
		if (enter > exit) return false;
	}
	outHitResult.hasHit = true;
	outHitResult.distance = enter;
	outHitResult.point = ray.origin + worldDir * enter;
	if (hitAxis >= 0)
	{
		vec3 localNormal(0.0f);
		localNormal[hitAxis] = hitSign;
		const vec3 worldNormal = vec3(glm::transpose(invWorld) * vec4(localNormal, 0.0f));
		const f32 normalLength = glm::length(worldNormal);
		outHitResult.normal = (std::isfinite(normalLength) && normalLength > 0.0f) ? (worldNormal / normalLength) : localNormal;
	}
	else
	{
		outHitResult.normal = -worldDir;
	}
	return true;
}

bool Collision::Raycast(const Ray& ray, const vec3& v0, const vec3& v1, const vec3& v2, HitResult& outHitResult, f32 maxDistance)
{
	outHitResult.Reset();

	glm::dvec3 origin, direction;
	if (!TryPrepareCollisionRay(ray, maxDistance, origin, direction) ||
		!IsFinite(v0) || !IsFinite(v1) || !IsFinite(v2))
		return false;

	double closestDistance = maxDistance;
	return TryUpdateClosestTriangleHit(origin, direction, glm::dvec3(v0),
		glm::dvec3(v1), glm::dvec3(v2), closestDistance, outHitResult);
}

bool Collision::Raycast(const Ray& ray, const Mesh& mesh, const mat4& worldMatrix, HitResult& outHitResult, f32 maxDistance)
{
	outHitResult.Reset();
	if (mesh.GetTopology() != ETopology::TriangleList ||
		!IsFinite(ray.origin) || !IsFinite(ray.direction) ||
		!std::isfinite(maxDistance) || maxDistance < 0.0f)
		return false;

	const uint32 vertexCount = mesh.GetStreamCount(EMeshStream::Position);
	const uint32 vertexStride = mesh.GetStreamStride(EMeshStream::Position);
	const auto& rawPositions = mesh.GetRawStreamData(EMeshStream::Position);
	if (vertexCount < 3 || vertexStride < sizeof(vec3) ||
		rawPositions.size() < static_cast<uint64>(vertexCount) * vertexStride)
		return false;

	const f32 worldDirLength = glm::length(ray.direction);
	const f32 determinant = glm::determinant(worldMatrix);
	if (!std::isfinite(worldDirLength) || worldDirLength <= 0.0f ||
		!std::isfinite(determinant) || determinant == 0.0f)
		return false;

	const vec3 worldDir = ray.direction / worldDirLength;
	const mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 localOrigin = vec3(invWorld * vec4(ray.origin, 1.0f));
	const vec3 localDirVector = vec3(invWorld * vec4(worldDir, 0.0f));
	const f32 localDirLength = glm::length(localDirVector);
	if (!IsFinite(localOrigin) || !IsFinite(localDirVector) ||
		!std::isfinite(localDirLength) || localDirLength <= 0.0f)
		return false;

	const auto& bvh = mesh.GetRaycastBVH();
	if (bvh.Nodes.empty()) return false;

	const Ray localRay(localOrigin, localDirVector / localDirLength);
	f32 closestLocalDistance = maxDistance * localDirLength;
	if (!std::isfinite(closestLocalDistance)) closestLocalDistance = FLT_MAX;

	const auto readPosition = [&](uint32 index) -> vec3
		{
			vec3 position{};
			std::memcpy(&position, rawPositions.data() + static_cast<sizet>(index) * vertexStride, sizeof(vec3));
			return position;
		};

	// 노드 검사만 보수적으로 넓힙니다. 실제 삼각형 검사는 정확한 거리 제한을 사용합니다.
	const double tolerance = 8.0 * std::numeric_limits<f32>::epsilon();
	const auto distanceLimit = [&]() -> double
		{
			const double distance = closestLocalDistance;
			return distance + tolerance * std::max(1.0, distance);
		};
	const auto intersectNode = [&](uint32 index, double& entry) -> bool
		{
			const auto& node = bvh.Nodes[index];
			double enter = 0.0;
			double exit = distanceLimit();
			for (int axis = 0; axis < 3; ++axis)
			{
				const double origin = localRay.origin[axis];
				const double direction = localRay.direction[axis];
				const double lower = node.BoundsMin[axis];
				const double upper = node.BoundsMax[axis];
				const double padding = tolerance * std::max({ 1.0, std::abs(lower), std::abs(upper) });
				if (direction == 0.0)
				{
					if (origin < lower - padding || origin > upper + padding) return false;
					continue;
				}

				double first = (lower - padding - origin) / direction;
				double second = (upper + padding - origin) / direction;
				if (first > second) std::swap(first, second);
				enter = std::max(enter, first);
				exit = std::min(exit, second);
				if (enter > exit) return false;
			}
			entry = enter;
			return true;
		};

	bool hasHit = false;
	uint32 bestSourceIndex = 0;
	HitResult bestLocalHit{};
	const auto visit = [&](auto&& self, uint32 index, double entry) -> void
		{
			if (entry > distanceLimit()) return;
			const auto& node = bvh.Nodes[index];
			if (node.Count > 0)
			{
				for (uint32 i = node.First; i < node.First + node.Count; ++i)
				{
					const auto& triangle = bvh.Triangles[i];
					HitResult hit{};
					if (!Raycast(localRay, readPosition(triangle.Indices[0]), readPosition(triangle.Indices[1]),
						readPosition(triangle.Indices[2]), hit, closestLocalDistance))
						continue;

					if (!hasHit || hit.distance < closestLocalDistance ||
						(hit.distance == closestLocalDistance && triangle.SourceIndex > bestSourceIndex))
					{
						hasHit = true;
						closestLocalDistance = hit.distance;
						bestSourceIndex = triangle.SourceIndex;
						bestLocalHit = hit;
					}
				}
				return;
			}

			uint32 left = node.Left, right = node.Right;
			double leftEntry = 0.0, rightEntry = 0.0;
			const bool hasLeft = intersectNode(left, leftEntry);
			const bool hasRight = intersectNode(right, rightEntry);
			if (hasLeft && hasRight && rightEntry < leftEntry)
			{
				std::swap(left, right);
				std::swap(leftEntry, rightEntry);
			}
			if (hasLeft) self(self, left, leftEntry);
			if (hasRight) self(self, right, rightEntry);
		};

	double rootEntry = 0.0;
	if (!intersectNode(0, rootEntry)) return false;
	visit(visit, 0, rootEntry);
	if (!hasHit) return false;

	const f32 worldDistance = bestLocalHit.distance / localDirLength;
	if (!std::isfinite(worldDistance) || worldDistance < 0.0f || worldDistance > maxDistance)
		return false;

	outHitResult.hasHit = true;
	outHitResult.distance = worldDistance;
	outHitResult.point = ray.origin + worldDir * worldDistance;
	outHitResult.barycentric = bestLocalHit.barycentric;
	const f32 sign = determinant < 0.0f ? -1.0f : 1.0f;
	const vec3 worldNormal = vec3(glm::transpose(invWorld) * vec4(bestLocalHit.normal * sign, 0.0f));
	const f32 normalLength = glm::length(worldNormal);
	outHitResult.normal = std::isfinite(normalLength) && normalLength > 0.0f ?
		worldNormal / normalLength : bestLocalHit.normal;
	return true;
}

bool Collision::Raycast(const Ray& ray, const BoundingSphere& sphere, HitResult& outHitResult, f32 maxDistance)
{
	outHitResult.Reset();

	glm::dvec3 origin, direction;
	if (!TryPrepareCollisionRay(ray, maxDistance, origin, direction) || !sphere.IsValid())
		return false;

	const glm::dvec3 center(sphere.center);
	const glm::dvec3 toCenter = center - origin;
	const double radius = sphere.radius;
	const double radiusSquared = radius * radius;

	// 내부·표면 시작은 Box 조회와 동일하게 거리 0으로 처리합니다.
	if (glm::dot(toCenter, toCenter) <= radiusSquared)
		return TryCommitCollisionRayHit(origin, -direction, 0.0, outHitResult);

	const double projection = glm::dot(toCenter, direction);
	if (projection < 0.0)
		return false;

	const glm::dvec3 perpendicular = toCenter - direction * projection;
	const double perpendicularSquared = glm::dot(perpendicular, perpendicular);
	if (perpendicularSquared > radiusSquared)
		return false;

	const double halfChord = std::sqrt(glm::max(radiusSquared - perpendicularSquared, 0.0));
	const double distance = projection - halfChord;
	if (!std::isfinite(distance) || distance < 0.0 || distance > maxDistance)
		return false;

	const glm::dvec3 point = origin + direction * distance;
	const glm::dvec3 surfaceNormal = point - center;
	const double normalLength = glm::length(surfaceNormal);
	const glm::dvec3 normal = normalLength > 0.0 ? surfaceNormal / normalLength : -direction;

	return TryCommitCollisionRayHit(point, normal, distance, outHitResult);
}

bool Collision::Raycast(const Ray& ray, const Capsule& capsule, HitResult& outHitResult, f32 maxDistance)
{
	outHitResult.Reset();

	glm::dvec3 origin, direction;
	if (!TryPrepareCollisionRay(ray, maxDistance, origin, direction) || !capsule.IsValid())
		return false;

	if (capsule.Contains(ray.origin))
		return TryCommitCollisionRayHit(origin, -direction, 0.0, outHitResult);

	double bestDistance = maxDistance;
	glm::dvec3 bestPoint(0.0);
	glm::dvec3 bestNormal(0.0);
	bool found = false;

	const auto testSphere = [&](const glm::dvec3& center, double radius) {
		const glm::dvec3 toCenter = center - origin;
		const double radiusSq = radius * radius;
		const double proj = glm::dot(toCenter, direction);
		if (proj < 0.0) return;
		const glm::dvec3 perp = toCenter - direction * proj;
		const double perpSq = glm::dot(perp, perp);
		if (perpSq > radiusSq) return;
		const double halfChord = std::sqrt(glm::max(radiusSq - perpSq, 0.0));
		const double dist = proj - halfChord;
		if (dist >= 0.0 && dist < bestDistance)
		{
			bestDistance = dist;
			bestPoint = origin + direction * dist;
			const glm::dvec3 sNorm = bestPoint - center;
			const double len = glm::length(sNorm);
			bestNormal = len > 0.0 ? sNorm / len : -direction;
			found = true;
		}
	};

	testSphere(glm::dvec3(capsule.pointA), capsule.radius);
	testSphere(glm::dvec3(capsule.pointB), capsule.radius);

	const glm::dvec3 pA(capsule.pointA);
	const glm::dvec3 pB(capsule.pointB);
	const glm::dvec3 seg = pB - pA;
	const double segLen = glm::length(seg);
	if (segLen > 1.0e-6)
	{
		const glm::dvec3 axis = seg / segLen;
		const glm::dvec3 m = origin - pA;
		const glm::dvec3 vd = direction - axis * glm::dot(direction, axis);
		const glm::dvec3 vm = m - axis * glm::dot(m, axis);
		const double a = glm::dot(vd, vd);
		const double b = glm::dot(vd, vm);
		const double c = glm::dot(vm, vm) - static_cast<double>(capsule.radius) * capsule.radius;
		const double discr = b * b - a * c;
		if (a > 1.0e-12 && discr >= 0.0)
		{
			const double root = std::sqrt(discr);
			const double t0 = (-b - root) / a;
			if (t0 >= 0.0 && t0 < bestDistance)
			{
				const glm::dvec3 hitP = origin + direction * t0;
				const double h = glm::dot(hitP - pA, axis);
				if (h >= 0.0 && h <= segLen)
				{
					bestDistance = t0;
					bestPoint = hitP;
					const glm::dvec3 radial = hitP - (pA + axis * h);
					const double rLen = glm::length(radial);
					bestNormal = rLen > 0.0 ? radial / rLen : -direction;
					found = true;
				}
			}
		}
	}

	if (!found || bestDistance > maxDistance)
		return false;

	return TryCommitCollisionRayHit(bestPoint, bestNormal, bestDistance, outHitResult);
}

bool Collision::Raycast(const Ray& ray, const TerrainComponent& terrain, const mat4& worldMatrix, HitResult& outHitResult, f32 maxDistance)
{
	outHitResult.Reset();

	glm::dvec3 worldOrigin, worldDirection;
	if (!TryPrepareCollisionRay(ray, maxDistance, worldOrigin, worldDirection))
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

	// 후보 범위만 보수적으로 넓힙니다. 실제 삼각형 검사는 기존 거리 제한을 사용합니다.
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
#pragma endregion

#pragma region Contains
bool Collision::Contains(const Rect& rect, const vec2& point)
{
	return rect.Contains(point);
}

bool Collision::Contains(const BoundingBox& box, const vec3& point)
{
	return box.Contains(point);
}

bool Collision::Contains(const BoundingBox& box, const mat4& worldMatrix, const vec3& point)
{
	mat4 invWorld = glm::inverse(worldMatrix);
	vec3 localPoint = vec3(invWorld * vec4(point, 1.0f));
	return Contains(box, localPoint);
}

bool Collision::Contains(const BoundingSphere& sphere, const vec3& point)
{
	return sphere.Contains(point);
}
#pragma endregion

#pragma region Intersects
bool Collision::Intersects(const Rect& a, const Rect& b)
{
	return a.Intersects(b);
}

bool Collision::Intersects(const Rect& a, const Rect& b, HitResult& outHitResult)
{
	outHitResult.Reset();

	if (!IsValidCollisionRect(a) || !IsValidCollisionRect(b) || !Intersects(a, b))
		return false;

	const f32 moveLeft = a.Right() - b.left;
	const f32 moveRight = b.Right() - a.left;
	const f32 moveDown = a.Bottom() - b.top;
	const f32 moveUp = b.Bottom() - a.top;

	const f32 depthX = glm::min(moveLeft, moveRight);
	const f32 depthY = glm::min(moveDown, moveUp);
	if (!std::isfinite(depthX) || !std::isfinite(depthY))
		return false;

	const vec2 overlapMin(glm::max(a.left, b.left), glm::max(a.top, b.top));
	const vec2 overlapMax(glm::min(a.Right(), b.Right()), glm::min(a.Bottom(), b.Bottom()));
	const vec2 halfSize = (overlapMax - overlapMin) * 0.5f;

	outHitResult.point = vec3(overlapMin + halfSize, 0.f);
	outHitResult.extents = vec3(halfSize, 0.f);

	if (depthX < depthY)
	{
		outHitResult.denetrationDepth = depthX;
		outHitResult.normal = moveLeft < moveRight ? vec3(-1.f, 0.f, 0.f) : vec3(1.f, 0.f, 0.f);
	}
	else
	{
		outHitResult.denetrationDepth = depthY;
		outHitResult.normal = moveDown < moveUp ? vec3(0.f, -1.f, 0.f) : vec3(0.f, 1.f, 0.f);
	}

	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const Rect& a, const mat3& transformA, const Rect& b, const mat3& transformB)
{
	glm::dvec2 normal, point;
	double depth;
	return TryGetTransformedRectContact(a, transformA, b, transformB, normal, depth, point);
}

bool Collision::Intersects(const Rect& a, const mat3& transformA, const Rect& b, const mat3& transformB, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec2 normal, point;
	double depth;
	if (!TryGetTransformedRectContact(a, transformA, b, transformB, normal, depth, point))
		return false;

	const double limit = std::numeric_limits<f32>::max();
	if (!std::isfinite(depth) || depth > limit)
		return false;

	for (int axis = 0; axis < 2; ++axis)
	{
		if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit)
			return false;
	}

	outHitResult.point = vec3(vec2(point), 0.f);
	outHitResult.normal = vec3(vec2(normal), 0.f);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const Circle& a, const Circle& b)
{
	return Intersects(BoundingSphere(vec3(a.center, 0.f), a.radius),
		BoundingSphere(vec3(b.center, 0.f), b.radius));
}

bool Collision::Intersects(const Circle& a, const Circle& b, HitResult& outHitResult)
{
	return Intersects(BoundingSphere(vec3(a.center, 0.f), a.radius),
		BoundingSphere(vec3(b.center, 0.f), b.radius), outHitResult);
}

bool Collision::Intersects(const Rect& rect, const Circle& circle)
{
	if (!IsValidCollisionRect(rect) || !circle.IsValid())
		return false;

	const glm::dvec2 center(circle.center);
	const glm::dvec2 minimum(rect.left, rect.top);
	const glm::dvec2 maximum(rect.Right(), rect.Bottom());
	const glm::dvec2 closest = glm::clamp(center, minimum, maximum);
	const glm::dvec2 delta = closest - center;

	return glm::dot(delta, delta) <= static_cast<double>(circle.radius) * circle.radius;
}

bool Collision::Intersects(const Rect& rect, const Circle& circle, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!Intersects(rect, circle))
		return false;

	const glm::dvec2 center(circle.center);
	const glm::dvec2 minimum(rect.left, rect.top);
	const glm::dvec2 maximum(rect.Right(), rect.Bottom());
	glm::dvec2 point = glm::clamp(center, minimum, maximum);
	const glm::dvec2 delta = point - center;
	const double distance = glm::length(delta);

	glm::dvec2 normal(0.0);
	double depth = 0.0;

	if (distance > 0.0)
	{
		normal = delta / distance;
		depth = glm::max(static_cast<double>(circle.radius) - distance, 0.0);
	}
	else
	{
		double faceDistance = std::numeric_limits<double>::max();

		for (int axis = 0; axis < 2; ++axis)
		{
			const double toMin = center[axis] - minimum[axis];
			const double toMax = maximum[axis] - center[axis];
			const double candidateDistance = glm::min(toMin, toMax);

			if (candidateDistance < faceDistance)
			{
				faceDistance = candidateDistance;
				normal = glm::dvec2(0.0);
				normal[axis] = toMin <= toMax ? 1.0 : -1.0;
				point = center;
				point[axis] = toMin <= toMax ? minimum[axis] : maximum[axis];
			}
		}

		depth = faceDistance + static_cast<double>(circle.radius);
	}

	const vec3 resultPoint(vec2(point), 0.f);
	if (!std::isfinite(depth) || depth > std::numeric_limits<f32>::max() || !IsFinite(resultPoint))
		return false;

	outHitResult.point = resultPoint;
	outHitResult.normal = vec3(vec2(normal), 0.f);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const Circle& circle, const Rect& rect)
{
	return Intersects(rect, circle);
}

bool Collision::Intersects(const Circle& circle, const Rect& rect, HitResult& outHitResult)
{
	if (!Intersects(rect, circle, outHitResult))
		return false;

	outHitResult.normal = -outHitResult.normal;
	return true;
}

bool Collision::Intersects(const Rect& rect, const mat3& transform, const Circle& circle)
{
	glm::dvec2 normal, point;
	double depth;
	return TryGetTransformedRectCircleContact(rect, transform, circle, normal, depth, point);
}

bool Collision::Intersects(const Rect& rect, const mat3& transform, const Circle& circle, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec2 normal, point;
	double depth;
	if (!TryGetTransformedRectCircleContact(rect, transform, circle, normal, depth, point))
		return false;

	const double limit = std::numeric_limits<f32>::max();
	if (!std::isfinite(depth) || depth > limit)
		return false;

	for (int axis = 0; axis < 2; ++axis)
	{
		if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit)
			return false;
	}

	outHitResult.point = vec3(vec2(point), 0.f);
	outHitResult.normal = vec3(vec2(normal), 0.f);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const Circle& circle, const Rect& rect, const mat3& transform)
{
	return Intersects(rect, transform, circle);
}

bool Collision::Intersects(const Circle& circle, const Rect& rect, const mat3& transform, HitResult& outHitResult)
{
	if (!Intersects(rect, transform, circle, outHitResult))
		return false;

	outHitResult.normal = -outHitResult.normal;
	return true;
}

bool Collision::Intersects(const Capsule& capsule, const Rect& rect, const mat3& transform)
{
	glm::dvec2 normal, point;
	double depth;
	return TryGetCapsuleTransformedRectContact(capsule, rect, transform, normal, depth, point);
}

bool Collision::Intersects(const Capsule& capsule, const Rect& rect, const mat3& transform, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec2 normal, point;
	double depth;
	if (!TryGetCapsuleTransformedRectContact(capsule, rect, transform, normal, depth, point))
		return false;

	const double limit = std::numeric_limits<f32>::max();
	if (!std::isfinite(depth) || depth > limit)
		return false;

	for (int axis = 0; axis < 2; ++axis)
	{
		if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit)
			return false;
	}

	outHitResult.point = vec3(vec2(point), 0.f);
	outHitResult.normal = vec3(vec2(normal), 0.f);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const Rect& rect, const mat3& transform, const Capsule& capsule)
{
	return Intersects(capsule, rect, transform);
}

bool Collision::Intersects(const Rect& rect, const mat3& transform, const Capsule& capsule, HitResult& outHitResult)
{
	if (!Intersects(capsule, rect, transform, outHitResult))
		return false;

	outHitResult.normal = -outHitResult.normal;
	return true;
}

bool Collision::Intersects(const Capsule& capsule, const Circle& circle)
{
	if (!circle.IsValid() || capsule.pointA.z != 0.f || capsule.pointB.z != 0.f)
		return false;

	return Intersects(capsule, BoundingSphere(vec3(circle.center, 0.f), circle.radius));
}

bool Collision::Intersects(const Capsule& capsule, const Circle& circle, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!circle.IsValid() || capsule.pointA.z != 0.f || capsule.pointB.z != 0.f)
		return false;

	return Intersects(capsule, BoundingSphere(vec3(circle.center, 0.f), circle.radius), outHitResult);
}

bool Collision::Intersects(const Circle& circle, const Capsule& capsule)
{
	return Intersects(capsule, circle);
}

bool Collision::Intersects(const Circle& circle, const Capsule& capsule, HitResult& outHitResult)
{
	if (!Intersects(capsule, circle, outHitResult))
		return false;

	outHitResult.normal = -outHitResult.normal;
	return true;
}

bool Collision::Intersects(const Capsule& capsule, const Rect& rect)
{
	glm::dvec2 normal;
	double depth;
	return TryGetCapsuleRectContact(capsule, rect, normal, depth);
}

bool Collision::Intersects(const Capsule& capsule, const Rect& rect, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec2 normal;
	double depth;
	if (!TryGetCapsuleRectContact(capsule, rect, normal, depth))
		return false;

	const glm::dvec2 start(capsule.pointA);
	const glm::dvec2 end(capsule.pointB);
	const double alignment = glm::dot(end - start, normal);
	glm::dvec2 corePoint;

	if (alignment > 0.0)
		corePoint = start;
	else if (alignment < 0.0)
		corePoint = end;
	else
	{
		const glm::dvec3 center(
			(static_cast<double>(rect.left) + rect.Right()) * 0.5,
			(static_cast<double>(rect.top) + rect.Bottom()) * 0.5, 0.0);

		corePoint = glm::dvec2(ClosestPointOnCapsuleSegment(capsule, center));
	}

	// 캡슐 표면에서 박스를 향하는 대표 접촉점입니다.
	const glm::dvec2 point = corePoint - normal * static_cast<double>(capsule.radius);
	const double limit = std::numeric_limits<f32>::max();

	if (!std::isfinite(depth) || depth > limit)
		return false;

	for (int axis = 0; axis < 2; ++axis)
	{
		if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit)
			return false;
	}

	outHitResult.point = vec3(vec2(point), 0.f);
	outHitResult.normal = vec3(vec2(normal), 0.f);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const Rect& rect, const Capsule& capsule)
{
	return Intersects(capsule, rect);
}

bool Collision::Intersects(const Rect& rect, const Capsule& capsule, HitResult& outHitResult)
{
	if (!Intersects(capsule, rect, outHitResult))
		return false;

	outHitResult.normal = -outHitResult.normal;
	return true;
}

bool Collision::Intersects2D(const Capsule& a, const Capsule& b)
{
	glm::dvec2 normal;
	double depth;
	return TryGetCapsulePairContact2D(a, b, normal, depth);
}

bool Collision::Intersects2D(const Capsule& a, const Capsule& b, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec2 normal;
	double depth;
	if (!TryGetCapsulePairContact2D(a, b, normal, depth))
		return false;

	const glm::dvec2 start(a.pointA);
	const glm::dvec2 end(a.pointB);
	const double alignment = glm::dot(end - start, normal);
	glm::dvec2 corePoint;

	if (alignment > 0.0)
		corePoint = start;
	else if (alignment < 0.0)
		corePoint = end;
	else
	{
		const glm::dvec3 centerB = (glm::dvec3(b.pointA) + glm::dvec3(b.pointB)) * 0.5;
		corePoint = glm::dvec2(ClosestPointOnCapsuleSegment(a, centerB));
	}

	const glm::dvec2 point = corePoint - normal * static_cast<double>(a.radius);
	const double limit = std::numeric_limits<f32>::max();

	if (!std::isfinite(depth) || depth > limit)
		return false;

	for (int axis = 0; axis < 2; ++axis)
	{
		if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit)
			return false;
	}

	outHitResult.point = vec3(vec2(point), 0.f);
	outHitResult.normal = vec3(vec2(normal), 0.f);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const BoundingBox& a, const BoundingBox& b)
{
	if (!a.IsValid() || !b.IsValid())
		return false;

	return a.min.x <= b.max.x && a.max.x >= b.min.x &&
		a.min.y <= b.max.y && a.max.y >= b.min.y &&
		a.min.z <= b.max.z && a.max.z >= b.min.z;
}

bool Collision::Intersects(const BoundingBox& a, const BoundingBox& b, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!Intersects(a, b))
		return false;

	double depth = std::numeric_limits<double>::max();
	vec3 normal(0.f);

	for (int axis = 0; axis < 3; ++axis)
	{
		const double moveNegative = static_cast<double>(a.max[axis]) - b.min[axis];
		const double movePositive = static_cast<double>(b.max[axis]) - a.min[axis];
		const double axisDepth = glm::min(moveNegative, movePositive);

		if (axisDepth < depth)
		{
			depth = axisDepth;
			normal = vec3(0.f);
			normal[axis] = moveNegative <= movePositive ? -1.f : 1.f;
		}
	}

	if (!std::isfinite(depth) || depth > std::numeric_limits<f32>::max())
		return false;

	const glm::dvec3 overlapMin = glm::max(glm::dvec3(a.min), glm::dvec3(b.min));
	const glm::dvec3 overlapMax = glm::min(glm::dvec3(a.max), glm::dvec3(b.max));
	const glm::dvec3 halfSize = (overlapMax - overlapMin) * 0.5;

	outHitResult.point = vec3(overlapMin + halfSize);
	outHitResult.extents = vec3(halfSize);
	outHitResult.normal = normal;
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const BoundingSphere& a, const BoundingSphere& b)
{
	if (!a.IsValid() || !b.IsValid())
		return false;

	const glm::dvec3 delta = glm::dvec3(a.center) - glm::dvec3(b.center);
	const double radiusSum = static_cast<double>(a.radius) + b.radius;
	return glm::dot(delta, delta) <= radiusSum * radiusSum;
}

bool Collision::Intersects(const BoundingSphere& a, const BoundingSphere& b, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!Intersects(a, b))
		return false;

	const glm::dvec3 delta = glm::dvec3(a.center) - glm::dvec3(b.center);
	const double distance = glm::length(delta);
	const double radiusSum = static_cast<double>(a.radius) + b.radius;
	const double depth = glm::max(radiusSum - distance, 0.0);

	if (!std::isfinite(depth) || depth > std::numeric_limits<f32>::max())
		return false;

	const glm::dvec3 normal = distance > 0.0 ? delta / distance : glm::dvec3(1.0, 0.0, 0.0);
	const glm::dvec3 point = glm::dvec3(a.center) - normal * static_cast<double>(a.radius);
	const vec3 resultPoint(point);
	if (!IsFinite(resultPoint))
		return false;

	outHitResult.point = resultPoint;
	outHitResult.normal = vec3(normal);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const BoundingBox& box, const BoundingSphere& sphere)
{
	if (!box.IsValid() || !sphere.IsValid())
		return false;

	const glm::dvec3 center(sphere.center);
	const glm::dvec3 closest = glm::clamp(center, glm::dvec3(box.min), glm::dvec3(box.max));
	const glm::dvec3 delta = closest - center;
	return glm::dot(delta, delta) <= static_cast<double>(sphere.radius) * sphere.radius;
}

bool Collision::Intersects(const BoundingBox& box, const BoundingSphere& sphere, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!Intersects(box, sphere))
		return false;

	const glm::dvec3 center(sphere.center);
	glm::dvec3 point = glm::clamp(center, glm::dvec3(box.min), glm::dvec3(box.max));
	const glm::dvec3 delta = point - center;
	const double distance = glm::length(delta);

	glm::dvec3 normal(0.0);
	double depth;

	if (distance > 0.0)
	{
		normal = delta / distance;
		depth = glm::max(static_cast<double>(sphere.radius) - distance, 0.0);
	}
	else
	{
		// 구 중심이 박스 내부 또는 표면에 있으면 가장 가까운 면을 선택합니다.
		double faceDistance = std::numeric_limits<double>::max();

		for (int axis = 0; axis < 3; ++axis)
		{
			const double toMin = center[axis] - box.min[axis];
			const double toMax = static_cast<double>(box.max[axis]) - center[axis];
			const double candidateDistance = glm::min(toMin, toMax);

			if (candidateDistance < faceDistance)
			{
				faceDistance = candidateDistance;
				normal = glm::dvec3(0.0);
				normal[axis] = toMin <= toMax ? 1.0 : -1.0;
				point = center;
				point[axis] = toMin <= toMax ? box.min[axis] : box.max[axis];
			}
		}

		depth = faceDistance + static_cast<double>(sphere.radius);
	}

	if (!std::isfinite(depth) || depth > std::numeric_limits<f32>::max())
		return false;

	outHitResult.point = vec3(point);
	outHitResult.normal = vec3(normal);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

static void ClosestPointsSegmentSegment3D(const glm::dvec3& p1, const glm::dvec3& q1,
	const glm::dvec3& p2, const glm::dvec3& q2, glm::dvec3& c1, glm::dvec3& c2);

struct CollisionOBB3D
{
	glm::dvec3 Center{};
	std::array<glm::dvec3, 3> Axes{};
	std::array<glm::dvec3, 3> FaceNormals{};
	std::array<glm::dvec3, 3> HalfEdges{};
};

static bool TryBuildCollisionOBB3D(const BoundingBox& box, const mat4& transform, CollisionOBB3D& outObb)
{
	if (!box.IsValid())
		return false;

	for (int column = 0; column < 4; ++column)
	{
		for (int row = 0; row < 4; ++row)
		{
			if (!std::isfinite(transform[column][row]))
				return false;
		}
	}

	if (transform[0][3] != 0.f || transform[1][3] != 0.f ||
		transform[2][3] != 0.f || transform[3][3] != 1.f)
		return false;

	const glm::dmat4 dtransform(transform);
	const glm::dvec3 localCenter = (glm::dvec3(box.min) + glm::dvec3(box.max)) * 0.5;
	const glm::dvec3 localHalf = (glm::dvec3(box.max) - glm::dvec3(box.min)) * 0.5;
	outObb.Center = glm::dvec3(dtransform * glm::dvec4(localCenter, 1.0));

	const double limit = std::numeric_limits<f32>::max();
	for (int axis = 0; axis < 3; ++axis)
	{
		if (!std::isfinite(outObb.Center[axis]) || std::abs(outObb.Center[axis]) > limit)
			return false;

		const glm::dvec3 col(dtransform[axis]);
		const double scale = glm::length(col);
		if (!std::isfinite(scale) || scale <= 1.0e-6)
			return false;

		outObb.Axes[axis] = col / scale;
		outObb.HalfEdges[axis] = col * localHalf[axis];
		for (int component = 0; component < 3; ++component)
		{
			if (!std::isfinite(outObb.HalfEdges[axis][component]) ||
				std::abs(outObb.HalfEdges[axis][component]) > limit)
				return false;
		}
	}

	const double det = glm::dot(outObb.Axes[0], glm::cross(outObb.Axes[1], outObb.Axes[2]));
	if (!std::isfinite(det) || std::abs(det) <= 1.0e-6)
		return false;

	const bool isOrthogonal =
		std::abs(glm::dot(outObb.Axes[0], outObb.Axes[1])) <= 1.0e-6 &&
		std::abs(glm::dot(outObb.Axes[0], outObb.Axes[2])) <= 1.0e-6 &&
		std::abs(glm::dot(outObb.Axes[1], outObb.Axes[2])) <= 1.0e-6;

	if (isOrthogonal)
	{
		outObb.FaceNormals = outObb.Axes;
	}
	else
	{
		for (int i = 0; i < 3; ++i)
		{
			const glm::dvec3 faceCross = glm::cross(outObb.Axes[(i + 1) % 3], outObb.Axes[(i + 2) % 3]);
			const double len = glm::length(faceCross);
			if (!std::isfinite(len) || len <= 1.0e-6)
				return false;
			glm::dvec3 faceNormal = faceCross / len;
			if (glm::dot(faceNormal, outObb.Axes[i]) < 0.0)
				faceNormal = -faceNormal;
			outObb.FaceNormals[i] = faceNormal;
		}
	}

	return true;
}

static void ClipCollisionPolygonAgainstPlane(
	std::array<glm::dvec3, 16>& vertices, int& vertexCount,
	const glm::dvec3& planePoint, const glm::dvec3& planeOutwardNormal, double clipEpsilon)
{
	if (vertexCount <= 0)
		return;

	std::array<glm::dvec3, 16> output{};
	int outputCount = 0;

	glm::dvec3 prev = vertices[vertexCount - 1];
	double prevDist = glm::dot(prev - planePoint, planeOutwardNormal);

	for (int i = 0; i < vertexCount; ++i)
	{
		const glm::dvec3& curr = vertices[i];
		const double currDist = glm::dot(curr - planePoint, planeOutwardNormal);
		const bool prevInside = prevDist <= clipEpsilon;
		const bool currInside = currDist <= clipEpsilon;

		if (currInside)
		{
			if (!prevInside && outputCount < 16)
			{
				const double t = prevDist / (prevDist - currDist);
				output[outputCount++] = prev + (curr - prev) * t;
			}
			if (outputCount < 16)
				output[outputCount++] = curr;
		}
		else if (prevInside && outputCount < 16)
		{
			const double t = prevDist / (prevDist - currDist);
			output[outputCount++] = prev + (curr - prev) * t;
		}

		prev = curr;
		prevDist = currDist;
	}

	vertices = output;
	vertexCount = outputCount;
}

static glm::dvec3 SupportPointCollisionOBB3D(const CollisionOBB3D& obb, const glm::dvec3& direction)
{
	glm::dvec3 point = obb.Center;
	for (int i = 0; i < 3; ++i)
	{
		const double proj = glm::dot(obb.HalfEdges[i], direction);
		if (proj > 0.0) point += obb.HalfEdges[i];
		else if (proj < 0.0) point -= obb.HalfEdges[i];
	}
	return point;
}

static glm::dvec3 ComputeCollisionOBBContactPoint(
	const CollisionOBB3D& obbA, const CollisionOBB3D& obbB,
	int bestAxisIndex, const glm::dvec3& normalFromBToA)
{
	if (bestAxisIndex >= 6)
	{
		const int edgePair = bestAxisIndex - 6;
		const int axisA = edgePair / 3;
		const int axisB = edgePair % 3;

		glm::dvec3 edgeCenterA = obbA.Center;
		for (int k = 0; k < 3; ++k)
		{
			if (k == axisA) continue;
			const double proj = glm::dot(obbA.HalfEdges[k], normalFromBToA);
			if (proj > 0.0) edgeCenterA -= obbA.HalfEdges[k];
			else if (proj < 0.0) edgeCenterA += obbA.HalfEdges[k];
		}

		glm::dvec3 edgeCenterB = obbB.Center;
		for (int k = 0; k < 3; ++k)
		{
			if (k == axisB) continue;
			const double proj = glm::dot(obbB.HalfEdges[k], normalFromBToA);
			if (proj > 0.0) edgeCenterB += obbB.HalfEdges[k];
			else if (proj < 0.0) edgeCenterB -= obbB.HalfEdges[k];
		}

		glm::dvec3 closestA{}, closestB{};
		ClosestPointsSegmentSegment3D(
			edgeCenterA - obbA.HalfEdges[axisA], edgeCenterA + obbA.HalfEdges[axisA],
			edgeCenterB - obbB.HalfEdges[axisB], edgeCenterB + obbB.HalfEdges[axisB],
			closestA, closestB);
		return (closestA + closestB) * 0.5;
	}

	const bool refIsA = bestAxisIndex < 3;
	const CollisionOBB3D& ref = refIsA ? obbA : obbB;
	const CollisionOBB3D& inc = refIsA ? obbB : obbA;
	const int refAxis = refIsA ? bestAxisIndex : (bestAxisIndex - 3);

	const glm::dvec3 refNormal = refIsA ? -normalFromBToA : normalFromBToA;
	const double refSideSign = glm::dot(ref.FaceNormals[refAxis], refNormal) >= 0.0 ? 1.0 : -1.0;
	const glm::dvec3 refFaceCenter = ref.Center + ref.HalfEdges[refAxis] * refSideSign;

	int incAxis = 0;
	double incSign = 1.0;
	double minDot = std::numeric_limits<double>::max();
	for (int k = 0; k < 3; ++k)
	{
		const double d = glm::dot(inc.FaceNormals[k], refNormal);
		if (d < minDot)
		{
			minDot = d;
			incAxis = k;
			incSign = 1.0;
		}
		if (-d < minDot)
		{
			minDot = -d;
			incAxis = k;
			incSign = -1.0;
		}
	}

	const int incU = (incAxis + 1) % 3;
	const int incV = (incAxis + 2) % 3;
	const glm::dvec3 incFaceCenter = inc.Center + inc.HalfEdges[incAxis] * incSign;

	std::array<glm::dvec3, 16> polygon{};
	int vertexCount = 4;
	polygon[0] = incFaceCenter - inc.HalfEdges[incU] - inc.HalfEdges[incV];
	polygon[1] = incFaceCenter + inc.HalfEdges[incU] - inc.HalfEdges[incV];
	polygon[2] = incFaceCenter + inc.HalfEdges[incU] + inc.HalfEdges[incV];
	polygon[3] = incFaceCenter - inc.HalfEdges[incU] + inc.HalfEdges[incV];

	const double scaleHint = std::max({
		1.0,
		glm::length(ref.HalfEdges[0]), glm::length(ref.HalfEdges[1]), glm::length(ref.HalfEdges[2]),
		glm::length(inc.HalfEdges[0]), glm::length(inc.HalfEdges[1]), glm::length(inc.HalfEdges[2])
	});
	const double clipEpsilon = 1.0e-7 * scaleHint;

	for (int k = 0; k < 3; ++k)
	{
		if (k == refAxis) continue;
		ClipCollisionPolygonAgainstPlane(polygon, vertexCount, ref.Center + ref.HalfEdges[k], ref.FaceNormals[k], clipEpsilon);
		ClipCollisionPolygonAgainstPlane(polygon, vertexCount, ref.Center - ref.HalfEdges[k], -ref.FaceNormals[k], clipEpsilon);
	}

	if (vertexCount > 0)
	{
		glm::dvec3 pointSum(0.0);
		int keptCount = 0;
		double minSignedDist = std::numeric_limits<double>::max();
		glm::dvec3 deepestPoint = polygon[0];

		for (int i = 0; i < vertexCount; ++i)
		{
			const double signedDist = glm::dot(polygon[i] - refFaceCenter, refNormal);
			if (signedDist < minSignedDist)
			{
				minSignedDist = signedDist;
				deepestPoint = polygon[i];
			}
			if (signedDist <= clipEpsilon)
			{
				pointSum += polygon[i] - refNormal * (0.5 * std::max(0.0, -signedDist));
				++keptCount;
			}
		}

		if (keptCount > 0)
			return pointSum / static_cast<double>(keptCount);

		return deepestPoint;
	}

	const glm::dvec3 supportA = SupportPointCollisionOBB3D(obbA, -normalFromBToA);
	const glm::dvec3 supportB = SupportPointCollisionOBB3D(obbB, normalFromBToA);
	return (supportA + supportB) * 0.5;
}

static bool TryGetTransformedBoxContact(
	const BoundingBox& a, const mat4& transformA,
	const BoundingBox& b, const mat4& transformB,
	glm::dvec3* outNormal, double* outDepth, glm::dvec3* outPoint)
{
	CollisionOBB3D obbA{}, obbB{};
	if (!TryBuildCollisionOBB3D(a, transformA, obbA) ||
		!TryBuildCollisionOBB3D(b, transformB, obbB))
		return false;

	const glm::dvec3 centerToA = obbA.Center - obbB.Center;
	double bestDepth = std::numeric_limits<double>::max();
	glm::dvec3 bestNormal(0.0);
	int bestAxisIndex = -1;

	const auto testAxis = [&](int axisIndex, const glm::dvec3& axis, double tieBias) -> bool
		{
			const double centerProj = glm::dot(centerToA, axis);
			const double distance = std::abs(centerProj);
			const double radiusA =
				std::abs(glm::dot(obbA.HalfEdges[0], axis)) +
				std::abs(glm::dot(obbA.HalfEdges[1], axis)) +
				std::abs(glm::dot(obbA.HalfEdges[2], axis));
			const double radiusB =
				std::abs(glm::dot(obbB.HalfEdges[0], axis)) +
				std::abs(glm::dot(obbB.HalfEdges[1], axis)) +
				std::abs(glm::dot(obbB.HalfEdges[2], axis));
			const double overlap = (radiusA + radiusB) - distance;
			if (overlap < 0.0)
				return false;

			if (overlap < bestDepth - tieBias)
			{
				bestDepth = overlap;
				bestAxisIndex = axisIndex;
				bestNormal = centerProj >= 0.0 ? axis : -axis;
			}
			return true;
		};

	for (int i = 0; i < 3; ++i)
	{
		if (!testAxis(i, obbA.FaceNormals[i], 0.0))
			return false;
	}
	for (int i = 0; i < 3; ++i)
	{
		if (!testAxis(3 + i, obbB.FaceNormals[i], 0.0))
			return false;
	}

	constexpr double crossLenSqEpsilon = 1.0e-10;
	constexpr double edgeTieBias = 1.0e-12;
	for (int i = 0; i < 3; ++i)
	{
		for (int j = 0; j < 3; ++j)
		{
			const glm::dvec3 crossAxis = glm::cross(obbA.Axes[i], obbB.Axes[j]);
			const double lenSq = glm::dot(crossAxis, crossAxis);
			if (!std::isfinite(lenSq) || lenSq <= crossLenSqEpsilon)
				continue;

			const glm::dvec3 unitAxis = crossAxis / std::sqrt(lenSq);
			if (!testAxis(6 + i * 3 + j, unitAxis, edgeTieBias))
				return false;
		}
	}

	if (bestAxisIndex < 0)
		return false;

	if (outNormal)
		*outNormal = bestNormal;
	if (outDepth)
		*outDepth = bestDepth;
	if (outPoint)
		*outPoint = ComputeCollisionOBBContactPoint(obbA, obbB, bestAxisIndex, bestNormal);

	return true;
}

bool Collision::Intersects(const BoundingBox& a, const BoundingBox& b, const mat4& worldMatrixb)
{
	return TryGetTransformedBoxContact(a, mat4(1.0f), b, worldMatrixb, nullptr, nullptr, nullptr);
}

bool Collision::Intersects(const BoundingBox& a, const BoundingBox& b, const mat4& worldMatrixb, HitResult& outHitResult)
{
	return Intersects(a, mat4(1.0f), b, worldMatrixb, outHitResult);
}

bool Collision::Intersects(const BoundingBox& a, const mat4& worldMatrixa, const BoundingBox& b, const mat4& worldMatrixb)
{
	return TryGetTransformedBoxContact(a, worldMatrixa, b, worldMatrixb, nullptr, nullptr, nullptr);
}

bool Collision::Intersects(const BoundingBox& a, const mat4& worldMatrixa, const BoundingBox& b, const mat4& worldMatrixb, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec3 normal, point;
	double depth;
	if (!TryGetTransformedBoxContact(a, worldMatrixa, b, worldMatrixb, &normal, &depth, &point))
		return false;

	const double limit = std::numeric_limits<f32>::max();
	if (!std::isfinite(depth) || depth > limit)
		return false;

	for (int axis = 0; axis < 3; ++axis)
	{
		if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit ||
			!std::isfinite(normal[axis]) || std::abs(normal[axis]) > limit)
			return false;
	}

	outHitResult.point = vec3(point);
	outHitResult.normal = vec3(normal);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}
bool Collision::Intersects(const Capsule& capsule, const BoundingSphere& sphere)
{
	if (!capsule.IsValid() || !sphere.IsValid())
		return false;

	const glm::dvec3 center(sphere.center);
	const glm::dvec3 delta = ClosestPointOnCapsuleSegment(capsule, center) - center;
	const double radiusSum = static_cast<double>(capsule.radius) + sphere.radius;

	return glm::dot(delta, delta) <= radiusSum * radiusSum;
}

bool Collision::Intersects(const Capsule& capsule, const BoundingSphere& sphere, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!capsule.IsValid() || !sphere.IsValid())
		return false;

	const glm::dvec3 center(sphere.center);
	const glm::dvec3 closest = ClosestPointOnCapsuleSegment(capsule, center);
	const glm::dvec3 delta = closest - center;
	const double radiusSum = static_cast<double>(capsule.radius) + sphere.radius;
	const double distanceSquared = glm::dot(delta, delta);

	if (distanceSquared > radiusSum * radiusSum)
		return false;

	const double distance = std::sqrt(distanceSquared);
	const double depth = glm::max(radiusSum - distance, 0.0);
	glm::dvec3 normal;

	if (distance > 0.0)
	{
		normal = delta / distance;
	}
	else
	{
		// 구 중심이 중심선 위에 있으면 중심선에 수직인 방향을 선택합니다.
		const glm::dvec3 segment = glm::dvec3(capsule.pointB) - glm::dvec3(capsule.pointA);
		const glm::dvec3 perpendicular(-segment.y, segment.x, 0.0);
		const double perpendicularLength = glm::length(perpendicular);

		normal = perpendicularLength > 0.0
			? perpendicular / perpendicularLength
			: glm::dvec3(1.0, 0.0, 0.0);
	}

	const glm::dvec3 point = closest - normal * static_cast<double>(capsule.radius);
	const double limit = std::numeric_limits<f32>::max();

	if (!std::isfinite(depth) || depth > limit)
		return false;

	for (int axis = 0; axis < 3; ++axis)
	{
		if (!std::isfinite(point[axis]) || std::abs(point[axis]) > limit)
			return false;
	}

	outHitResult.point = vec3(point);
	outHitResult.normal = vec3(normal);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Intersects(const BoundingSphere& sphere, const Capsule& capsule)
{
	return Intersects(capsule, sphere);
}

bool Collision::Intersects(const BoundingSphere& sphere, const Capsule& capsule, HitResult& outHitResult)
{
	if (!Intersects(capsule, sphere, outHitResult))
		return false;

	outHitResult.normal = -outHitResult.normal;
	return true;
}
#pragma endregion

static void ClosestPointsSegmentSegment3D(const glm::dvec3& p1, const glm::dvec3& q1,
	const glm::dvec3& p2, const glm::dvec3& q2, glm::dvec3& c1, glm::dvec3& c2)
{
	const glm::dvec3 d1 = q1 - p1;
	const glm::dvec3 d2 = q2 - p2;
	const glm::dvec3 r = p1 - p2;
	const double a = glm::dot(d1, d1);
	const double e = glm::dot(d2, d2);
	const double f = glm::dot(d2, r);

	double s = 0.0, t = 0.0;
	if (a <= 1.0e-12 && e <= 1.0e-12)
	{
		c1 = p1;
		c2 = p2;
		return;
	}
	if (a <= 1.0e-12)
	{
		s = 0.0;
		t = glm::clamp(f / e, 0.0, 1.0);
	}
	else
	{
		const double c = glm::dot(d1, r);
		if (e <= 1.0e-12)
		{
			t = 0.0;
			s = glm::clamp(-c / a, 0.0, 1.0);
		}
		else
		{
			const double b = glm::dot(d1, d2);
			const double denom = a * e - b * b;
			if (denom != 0.0)
				s = glm::clamp((b * f - c * e) / denom, 0.0, 1.0);
			else
				s = 0.0;
			t = (b * s + f) / e;
			if (t < 0.0)
			{
				t = 0.0;
				s = glm::clamp(-c / a, 0.0, 1.0);
			}
			else if (t > 1.0)
			{
				t = 1.0;
				s = glm::clamp((b - c) / a, 0.0, 1.0);
			}
		}
	}
	c1 = p1 + d1 * s;
	c2 = p2 + d2 * t;
}

static void ClosestPointSegmentAABB3D(const glm::dvec3& pA, const glm::dvec3& pB,
	const glm::dvec3& bMin, const glm::dvec3& bMax, glm::dvec3& outSegPoint, glm::dvec3& outBoxPoint)
{
	const auto distSqAtT = [&](double t) {
		const glm::dvec3 p = pA + (pB - pA) * t;
		const glm::dvec3 q = glm::clamp(p, bMin, bMax);
		const glm::dvec3 diff = p - q;
		return glm::dot(diff, diff);
	};

	double left = 0.0;
	double right = 1.0;
	for (int iter = 0; iter < 16; ++iter)
	{
		const double m1 = left + (right - left) / 3.0;
		const double m2 = right - (right - left) / 3.0;
		if (distSqAtT(m1) < distSqAtT(m2))
			right = m2;
		else
			left = m1;
	}

	double bestT = (left + right) * 0.5;
	if (distSqAtT(0.0) < distSqAtT(bestT)) bestT = 0.0;
	if (distSqAtT(1.0) < distSqAtT(bestT)) bestT = 1.0;
	outSegPoint = pA + (pB - pA) * bestT;
	outBoxPoint = glm::clamp(outSegPoint, bMin, bMax);
}

bool Collision::Intersects(const Capsule& capsule, const BoundingBox& box)
{
	HitResult hit{};
	return Intersects(capsule, box, hit);
}

bool Collision::Intersects(const Capsule& capsule, const BoundingBox& box, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!capsule.IsValid() || !box.IsValid())
		return false;

	glm::dvec3 segPt, boxPt;
	ClosestPointSegmentAABB3D(glm::dvec3(capsule.pointA), glm::dvec3(capsule.pointB),
		glm::dvec3(box.min), glm::dvec3(box.max), segPt, boxPt);

	const glm::dvec3 diff = segPt - boxPt;
	const double distSq = glm::dot(diff, diff);
	const double r = capsule.radius;
	if (distSq > r * r)
		return false;

	const double dist = std::sqrt(distSq);
	double depth = r - dist;
	glm::dvec3 normal(0.0, 1.0, 0.0);
	if (dist > 1.0e-6)
	{
		normal = diff / dist;
	}
	else
	{
		const glm::dvec3 bMin(box.min);
		const glm::dvec3 bMax(box.max);
		const glm::dvec3 towardMin = glm::max(glm::dvec3(capsule.pointA), glm::dvec3(capsule.pointB)) - bMin;
		const glm::dvec3 towardMax = bMax - glm::min(glm::dvec3(capsule.pointA), glm::dvec3(capsule.pointB));
		int faceAxis = 0;
		double faceSign = -1.0;
		double faceDepth = towardMin.x;
		for (int axis = 0; axis < 3; ++axis)
		{
			const bool useMin = towardMin[axis] <= towardMax[axis];
			const double candidate = useMin ? towardMin[axis] : towardMax[axis];
			if (candidate >= faceDepth) continue;
			faceAxis = axis;
			faceSign = useMin ? -1.0 : 1.0;
			faceDepth = candidate;
		}
		normal = glm::dvec3(0.0);
		normal[faceAxis] = faceSign;
		boxPt[faceAxis] = faceSign < 0.0 ? bMin[faceAxis] : bMax[faceAxis];
		depth = r + faceDepth;
	}

	outHitResult.point = vec3(boxPt);
	outHitResult.normal = vec3(normal);
	outHitResult.denetrationDepth = static_cast<f32>(depth);
	outHitResult.hasHit = true;
	return true;
}

namespace
{
	struct CapsuleBoxFrame
	{
		mat3 Axes{};
		vec3 Origin{};
		BoundingBox Bounds;

		Capsule ToLocal(const Capsule& capsule) const
		{
			const mat3 localAxes = glm::transpose(Axes);
			return Capsule(localAxes * (capsule.pointA - Origin), localAxes * (capsule.pointB - Origin), capsule.radius);
		}
	};

	bool MakeCapsuleBoxFrame(const BoundingBox& box, const mat4& matrix, CapsuleBoxFrame& frame)
	{
		if (!box.IsValid() || !IsFinite(vec3(matrix[3]))) return false;
		if (matrix[0][3] != 0.0f || matrix[1][3] != 0.0f || matrix[2][3] != 0.0f || matrix[3][3] != 1.0f)
			return false;
		vec3 scale;
		for (int i = 0; i < 3; ++i)
		{
			const vec3 axis(matrix[i]);
			scale[i] = glm::length(axis);
			if (scale[i] <= 1.0e-6f || !std::isfinite(scale[i])) return false;
			frame.Axes[i] = axis / scale[i];
		}

		// 직교 축에는 박스 크기에만 배율을 적용해 캡슐의 반지름을 월드 단위로 유지한다.
		if (std::abs(glm::dot(frame.Axes[0], frame.Axes[1])) <= 1.0e-5f &&
			std::abs(glm::dot(frame.Axes[0], frame.Axes[2])) <= 1.0e-5f &&
			std::abs(glm::dot(frame.Axes[1], frame.Axes[2])) <= 1.0e-5f)
		{
			frame.Origin = vec3(matrix[3]);
			frame.Bounds = BoundingBox(box.min * scale, box.max * scale);
			return frame.Bounds.IsValid();
		}

		// 전단된 박스는 직교 축으로 표현할 수 없어 보수적인 월드 AABB를 사용한다.
		frame.Axes = mat3(1.0f);
		frame.Origin = vec3(0.0f);
		return box.TryTransformToAABB(matrix, frame.Bounds);
	}
}

bool Collision::Intersects(const Capsule& capsule, const BoundingBox& box, const mat4& worldMatrixBox, HitResult& outHitResult)
{
	outHitResult.Reset();
	CapsuleBoxFrame frame;
	if (!capsule.IsValid() || !MakeCapsuleBoxFrame(box, worldMatrixBox, frame) ||
		!Intersects(frame.ToLocal(capsule), frame.Bounds, outHitResult))
		return false;

	outHitResult.point = frame.Origin + frame.Axes * outHitResult.point;
	outHitResult.normal = frame.Axes * outHitResult.normal;
	return true;
}

bool Collision::Intersects3D(const Capsule& a, const Capsule& b)
{
	HitResult hit{};
	return Intersects3D(a, b, hit);
}

bool Collision::Intersects3D(const Capsule& a, const Capsule& b, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!a.IsValid() || !b.IsValid())
		return false;

	glm::dvec3 cA, cB;
	ClosestPointsSegmentSegment3D(glm::dvec3(a.pointA), glm::dvec3(a.pointB),
		glm::dvec3(b.pointA), glm::dvec3(b.pointB), cA, cB);

	const glm::dvec3 diff = cA - cB;
	const double distSq = glm::dot(diff, diff);
	const double rSum = static_cast<double>(a.radius) + b.radius;
	if (distSq > rSum * rSum)
		return false;

	const double dist = std::sqrt(distSq);
	const glm::dvec3 normal = dist > 1.0e-6 ? diff / dist : glm::dvec3(0.0, 1.0, 0.0);
	const glm::dvec3 point = cB + normal * static_cast<double>(b.radius);

	outHitResult.point = vec3(point);
	outHitResult.normal = vec3(normal);
	outHitResult.denetrationDepth = static_cast<f32>(rSum - dist);
	outHitResult.distance = static_cast<f32>(dist);
	outHitResult.hasHit = true;
	return true;
}

#pragma region Sweep

// 첫 도형이 direction 방향으로 최대 distance만큼 평행 이동할 때의 최초 접촉을 검사합니다.
// 결과 distance는 월드 이동 거리이며, 초기 겹침·접촉은 0입니다.
// normal은 이동 도형의 분리 방향입니다. 초기 겹침·접촉에서는 -direction의 단위 방향입니다.
bool Collision::Sweep(const BoundingBox& box, const vec3& direction, f32 distance, const BoundingBox& obstacle, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec3 origin, unitDirection;
	if (!box.IsValid() || !obstacle.IsValid() ||
		!TryPrepareCollisionRay(Ray(vec3(0.f), direction), distance, origin, unitDirection))
		return false;

	// 이동량이 이 범위 안에 있으면 두 박스가 겹칩니다.
	const glm::dvec3 lower = glm::dvec3(obstacle.min) - glm::dvec3(box.max);
	const glm::dvec3 upper = glm::dvec3(obstacle.max) - glm::dvec3(box.min);

	double enter = 0.0;
	double exit = distance;
	glm::dvec3 normal = -unitDirection;

	for (int axis = 0; axis < 3; ++axis)
	{
		if (unitDirection[axis] == 0.0)
		{
			if (lower[axis] > 0.0 || upper[axis] < 0.0)
				return false;

			continue;
		}

		double first = lower[axis] / unitDirection[axis];
		double second = upper[axis] / unitDirection[axis];
		const double nearSign = unitDirection[axis] > 0.0 ? -1.0 : 1.0;

		if (first > second)
			std::swap(first, second);

		if (first > enter)
		{
			enter = first;
			normal = glm::dvec3(0.0);
			normal[axis] = nearSign;
		}

		exit = glm::min(exit, second);
		if (enter > exit)
			return false;
	}

	const glm::dvec3 center = (glm::dvec3(box.min) + glm::dvec3(box.max)) * 0.5;
	const glm::dvec3 movedCenter = center + unitDirection * enter;
	const glm::dvec3 point = glm::clamp(movedCenter, glm::dvec3(obstacle.min), glm::dvec3(obstacle.max));

	return TryCommitCollisionRayHit(point, normal, enter, outHitResult);
}

bool Collision::Sweep(const BoundingSphere& sphere, const vec3& direction, f32 distance, const BoundingSphere& obstacle, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec3 origin, unitDirection;
	if (!sphere.IsValid() || !obstacle.IsValid() ||
		!TryPrepareCollisionRay(Ray(sphere.center, direction), distance, origin, unitDirection))
		return false;

	const glm::dvec3 obstacleCenter(obstacle.center);
	const glm::dvec3 toCenter = obstacleCenter - origin;
	const double radiusSum = static_cast<double>(sphere.radius) + obstacle.radius;
	const double radiusSquared = radiusSum * radiusSum;

	if (glm::dot(toCenter, toCenter) <= radiusSquared)
		return TryCommitCollisionRayHit(origin, -unitDirection, 0.0, outHitResult);

	const double projection = glm::dot(toCenter, unitDirection);
	if (projection < 0.0)
		return false;

	const glm::dvec3 perpendicular = toCenter - unitDirection * projection;
	const double perpendicularSquared = glm::dot(perpendicular, perpendicular);
	if (perpendicularSquared > radiusSquared)
		return false;

	const double halfChord = std::sqrt(glm::max(radiusSquared - perpendicularSquared, 0.0));
	const double hitDistance = projection - halfChord;
	if (!std::isfinite(hitDistance) || hitDistance < 0.0 || hitDistance > distance)
		return false;

	const glm::dvec3 movedCenter = origin + unitDirection * hitDistance;
	const glm::dvec3 separation = movedCenter - obstacleCenter;
	const double separationLength = glm::length(separation);
	const glm::dvec3 normal = separationLength > 0.0 ? separation / separationLength : -unitDirection;
	const glm::dvec3 point = obstacleCenter + normal * static_cast<double>(obstacle.radius);

	return TryCommitCollisionRayHit(point, normal, hitDistance, outHitResult);
}

bool Collision::Sweep(const BoundingSphere& sphere, const vec3& direction, f32 distance, const BoundingBox& obstacle, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec3 origin, unitDirection;
	if (!sphere.IsValid() || !obstacle.IsValid() ||
		!TryPrepareCollisionRay(Ray(sphere.center, direction), distance, origin, unitDirection))
		return false;

	double hitDistance = 0.0;
	if (!TryFindSphereBoxSweepDistance(origin, unitDirection, distance, sphere.radius, obstacle, hitDistance))
		return false;

	const glm::dvec3 movedCenter = origin + unitDirection * hitDistance;
	const glm::dvec3 point = glm::clamp(movedCenter, glm::dvec3(obstacle.min), glm::dvec3(obstacle.max));
	const glm::dvec3 separation = movedCenter - point;
	const double separationLength = glm::length(separation);

	glm::dvec3 normal = -unitDirection;
	if (hitDistance > 0.0 && separationLength > 0.0)
		normal = separation / separationLength;

	return TryCommitCollisionRayHit(point, normal, hitDistance, outHitResult);
}

bool Collision::Sweep(const BoundingBox& box, const vec3& direction, f32 distance, const BoundingSphere& obstacle, HitResult& outHitResult)
{
	outHitResult.Reset();

	glm::dvec3 origin, relativeDirection;
	if (!box.IsValid() || !obstacle.IsValid() ||
		!TryPrepareCollisionRay(Ray(obstacle.center, -direction), distance, origin, relativeDirection))
		return false;

	double hitDistance = 0.0;
	if (!TryFindSphereBoxSweepDistance(origin, relativeDirection, distance, obstacle.radius, box, hitDistance))
		return false;

	const glm::dvec3 relativeCenter = origin + relativeDirection * hitDistance;
	const glm::dvec3 relativePoint = glm::clamp(relativeCenter, glm::dvec3(box.min), glm::dvec3(box.max));
	const glm::dvec3 separation = relativeCenter - relativePoint;
	const double separationLength = glm::length(separation);

	glm::dvec3 relativeNormal = -relativeDirection;
	if (hitDistance > 0.0 && separationLength > 0.0)
		relativeNormal = separation / separationLength;

	const glm::dvec3 point = relativePoint - relativeDirection * hitDistance;
	return TryCommitCollisionRayHit(point, -relativeNormal, hitDistance, outHitResult);
}
bool Collision::Sweep(const Capsule& capsule, const vec3& direction, f32 distance, const BoundingSphere& obstacle, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!capsule.IsValid() || !obstacle.IsValid() || distance <= 0.0f)
		return false;

	const Capsule expandedCap(capsule.pointA, capsule.pointB, capsule.radius + obstacle.radius);
	const Ray ray(obstacle.center, -direction);
	HitResult rayHit{};
	if (!Raycast(ray, expandedCap, rayHit, distance))
		return false;

	outHitResult.distance = rayHit.distance;
	outHitResult.point = obstacle.center - direction * rayHit.distance - rayHit.normal * obstacle.radius;
	outHitResult.normal = -rayHit.normal;
	outHitResult.hasHit = true;
	return true;
}

bool Collision::Sweep(const Capsule& capsule, const vec3& direction, f32 distance, const BoundingBox& obstacle, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!capsule.IsValid() || !obstacle.IsValid() || distance <= 0.0f)
		return false;

	const vec3 unitDir = glm::normalize(direction);
	HitResult initialHit{};
	if (Intersects(capsule, obstacle, initialHit))
	{
		outHitResult = initialHit;
		outHitResult.distance = 0.0f;
		return true;
	}

	double left = 0.0;
	double right = distance;
	bool everHit = false;

	for (int iter = 0; iter < 12; ++iter)
	{
		const double mid = (left + right) * 0.5;
		const vec3 offset = unitDir * static_cast<f32>(mid);
		const Capsule moved(capsule.pointA + offset, capsule.pointB + offset, capsule.radius);
		HitResult temp{};
		if (Intersects(moved, obstacle, temp))
		{
			right = mid;
			everHit = true;
		}
		else
		{
			left = mid;
		}
	}

	if (!everHit)
		return false;

	const f32 hitDist = static_cast<f32>(right);
	const vec3 offset = unitDir * hitDist;
	const Capsule moved(capsule.pointA + offset, capsule.pointB + offset, capsule.radius);
	if (!Intersects(moved, obstacle, outHitResult))
		return false;

	outHitResult.distance = hitDist;
	return true;
}

bool Collision::Sweep(const Capsule& capsule, const vec3& direction, f32 distance, const BoundingBox& obstacle,
	const mat4& worldMatrixObstacle, HitResult& outHitResult)
{
	outHitResult.Reset();
	CapsuleBoxFrame frame;
	if (!capsule.IsValid() || !MakeCapsuleBoxFrame(obstacle, worldMatrixObstacle, frame) ||
		!Sweep(frame.ToLocal(capsule), glm::transpose(frame.Axes) * direction, distance, frame.Bounds, outHitResult))
		return false;

	outHitResult.point = frame.Origin + frame.Axes * outHitResult.point;
	outHitResult.normal = frame.Axes * outHitResult.normal;
	return true;
}

bool Collision::Sweep(const Capsule& capsule, const vec3& direction, f32 distance, const Capsule& obstacle, HitResult& outHitResult)
{
	outHitResult.Reset();
	if (!capsule.IsValid() || !obstacle.IsValid() || distance <= 0.0f)
		return false;

	const vec3 unitDir = glm::normalize(direction);
	HitResult initialHit{};
	if (Intersects3D(capsule, obstacle, initialHit))
	{
		outHitResult = initialHit;
		outHitResult.distance = 0.0f;
		outHitResult.normal = -unitDir;
		return true;
	}

	double left = 0.0;
	double right = distance;
	bool everHit = false;

	for (int iter = 0; iter < 12; ++iter)
	{
		const double mid = (left + right) * 0.5;
		const vec3 offset = unitDir * static_cast<f32>(mid);
		const Capsule moved(capsule.pointA + offset, capsule.pointB + offset, capsule.radius);
		HitResult temp{};
		if (Intersects3D(moved, obstacle, temp))
		{
			right = mid;
			everHit = true;
		}
		else
		{
			left = mid;
		}
	}

	if (!everHit)
		return false;

	const f32 hitDist = static_cast<f32>(right);
	const vec3 offset = unitDir * hitDist;
	const Capsule moved(capsule.pointA + offset, capsule.pointB + offset, capsule.radius);
	if (!Intersects3D(moved, obstacle, outHitResult))
		return false;

	outHitResult.distance = hitDist;
	return true;
}

#pragma endregion
