#pragma once

#include "Types.h"
#include <cmath>

namespace Engine
{
	[[nodiscard]] inline bool IsFinite(f32 v) noexcept
	{
		return std::isfinite(v);
	}

	[[nodiscard]] inline bool IsFinite(f64 v) noexcept
	{
		return std::isfinite(v);
	}

	template<glm::length_t L, typename T, glm::qualifier Q>
	[[nodiscard]] inline bool IsFinite(const glm::vec<L, T, Q>& v) noexcept
	{
		return !glm::any(glm::isnan(v)) && !glm::any(glm::isinf(v));
	}

	[[nodiscard]] inline bool IsFinite(const quat& q) noexcept
	{
		return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
	}

	[[nodiscard]] inline bool IsFinite(const mat3& m) noexcept
	{
		return IsFinite(m[0]) && IsFinite(m[1]) && IsFinite(m[2]);
	}

	[[nodiscard]] inline bool IsFinite(const mat4& m) noexcept
	{
		return IsFinite(m[0]) && IsFinite(m[1]) && IsFinite(m[2]) && IsFinite(m[3]);
	}

	// 월드 행렬에서 스케일 영향을 제거한 정규직교 기저(3x3 회전 축) 추출
	[[nodiscard]] inline mat3 ExtractOrthonormalBasis(const mat4& worldMatrix) noexcept
	{
		vec3 ax(worldMatrix[0]);
		vec3 ay(worldMatrix[1]);
		vec3 az(worldMatrix[2]);
		const f32 lx = glm::length(ax);
		const f32 ly = glm::length(ay);
		const f32 lz = glm::length(az);
		ax = (std::isfinite(lx) && lx > 1e-5f) ? (ax / lx) : vec3(1.0f, 0.0f, 0.0f);
		ay = (std::isfinite(ly) && ly > 1e-5f) ? (ay / ly) : vec3(0.0f, 1.0f, 0.0f);
		az = (std::isfinite(lz) && lz > 1e-5f) ? (az / lz) : vec3(0.0f, 0.0f, 1.0f);
		return mat3(ax, ay, az);
	}
}
