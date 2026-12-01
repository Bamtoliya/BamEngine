#include "MeshSurfaceSampler.h"
#include <array>
#include <cmath>
#include <iostream>

namespace
{
	using namespace Engine;

	int Fail(const char* message)
	{
		std::cerr << message << '\n';
		return 1;
	}

	// 같은 시드는 같은 수열을 내는 간단한 난수. 검사 결과가 실행마다 변하지 않게 한다.
	struct TestRandom
	{
		uint32 state = 12345u;
		f32 Next()
		{
			state = state * 1664525u + 1013904223u;
			return (f32)(state >> 8) / 16777216.0f; // [0, 1)
		}
	};

	// 정사각형 두 삼각형(면적 0.5씩), +Z 법선
	int CheckSquareDistribution()
	{
		const std::array<vec3, 4> positions{ vec3(0, 0, 0), vec3(1, 0, 0), vec3(1, 1, 0), vec3(0, 1, 0) };
		const std::array<uint32, 6> indices{ 0, 1, 2, 0, 2, 3 };
		MeshSurfaceSampler sampler;
		if (!sampler.Build(positions.data(), 4, nullptr, nullptr, indices.data(), 6))
			return Fail("Square build failed.");
		if (std::abs(sampler.GetTotalArea() - 1.0) > 1e-6)
			return Fail("Square area is wrong.");

		TestRandom rng;
		uint32 first = 0;
		const uint32 count = 20000;
		for (uint32 i = 0; i < count; ++i)
		{
			MeshSurfaceSample s;
			if (!sampler.Sample(rng.Next(), rng.Next(), rng.Next(), s))
				return Fail("Sample failed.");
			if (s.position.x < -1e-5f || s.position.x > 1.00001f || s.position.y < -1e-5f || s.position.y > 1.00001f || std::abs(s.position.z) > 1e-5f)
				return Fail("A sample left the surface.");
			if (s.u < 0.0f || s.v < 0.0f || s.u + s.v > 1.00001f)
				return Fail("Barycentric coordinates are out of range.");
			if (glm::length(s.normal - vec3(0, 0, 1)) > 1e-5f)
				return Fail("Face normal must be +Z for counter-clockwise triangles.");
			if (s.triangle == 0) ++first;
		}
		const f32 ratio = (f32)first / (f32)count;
		if (std::abs(ratio - 0.5f) > 0.02f)
			return Fail("Equal-area triangles must be picked about equally.");
		return 0;
	}

	// 면적 0.5와 2인 삼각형은 1:4로 뽑혀야 한다.
	int CheckAreaProportion()
	{
		const std::array<vec3, 6> positions{ vec3(0, 0, 0), vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 5), vec3(2, 0, 5), vec3(0, 2, 5) };
		const std::array<uint32, 6> indices{ 0, 1, 2, 3, 4, 5 };
		MeshSurfaceSampler sampler;
		if (!sampler.Build(positions.data(), 6, nullptr, nullptr, indices.data(), 6))
			return Fail("Two-triangle build failed.");

		TestRandom rng;
		uint32 big = 0;
		const uint32 count = 20000;
		for (uint32 i = 0; i < count; ++i)
		{
			MeshSurfaceSample s;
			sampler.Sample(rng.Next(), rng.Next(), rng.Next(), s);
			if (s.triangle == 1) ++big;
		}
		const f32 ratio = (f32)big / (f32)count;
		if (std::abs(ratio - 0.8f) > 0.02f)
			return Fail("Triangle selection must be proportional to area.");
		return 0;
	}

	// 같은 입력은 같은 점을 내고, 위치는 보간식과 일치한다.
	int CheckDeterminismAndInterpolation()
	{
		const std::array<vec3, 3> positions{ vec3(0, 0, 0), vec3(2, 0, 0), vec3(0, 2, 0) };
		const std::array<vec3, 3> normals{ vec3(0, 0, 1), vec3(0, 0, 1), vec3(0, 0, 1) };
		const std::array<vec2, 3> uvs{ vec2(0, 0), vec2(1, 0), vec2(0, 1) };
		const std::array<uint32, 3> indices{ 0, 1, 2 };
		MeshSurfaceSampler a;
		MeshSurfaceSampler b;
		if (!a.Build(positions.data(), 3, normals.data(), uvs.data(), indices.data(), 3) ||
			!b.Build(positions.data(), 3, normals.data(), uvs.data(), indices.data(), 3))
			return Fail("Interpolation build failed.");

		MeshSurfaceSample x;
		MeshSurfaceSample y;
		a.Sample(0.3f, 0.6f, 0.25f, x);
		b.Sample(0.3f, 0.6f, 0.25f, y);
		if (glm::length(x.position - y.position) > 1e-7f || x.triangle != y.triangle)
			return Fail("The same input must give the same sample.");

		const vec3 expected = positions[0] * (1.0f - x.u - x.v) + positions[1] * x.u + positions[2] * x.v;
		if (glm::length(x.position - expected) > 1e-5f)
			return Fail("Position must match the barycentric interpolation.");
		// UV는 위치의 절반이다(0..2 -> 0..1).
		if (glm::length(x.uv - vec2(x.position.x, x.position.y) * 0.5f) > 1e-5f)
			return Fail("UV interpolation is wrong.");
		if (glm::length(x.normal - vec3(0, 0, 1)) > 1e-5f)
			return Fail("Vertex normal interpolation is wrong.");

		MeshSurfaceSample edge;
		if (!a.Sample(1.0f, 1.0f, 1.0f, edge))
			return Fail("Random value 1.0 must still sample (clamped).");
		return 0;
	}

	int CheckInvalidInput()
	{
		const std::array<vec3, 3> positions{ vec3(0, 0, 0), vec3(1, 0, 0), vec3(2, 0, 0) }; // 일직선: 면적 0
		const std::array<uint32, 3> degenerate{ 0, 1, 2 };
		const std::array<uint32, 3> outOfRange{ 0, 1, 7 };
		const std::array<uint32, 4> notTriple{ 0, 1, 2, 0 };
		MeshSurfaceSampler sampler;
		if (sampler.Build(positions.data(), 3, nullptr, nullptr, degenerate.data(), 3) || sampler.IsValid())
			return Fail("A zero-area mesh must fail.");
		if (sampler.Build(positions.data(), 3, nullptr, nullptr, outOfRange.data(), 3))
			return Fail("An out-of-range index must fail.");
		if (sampler.Build(positions.data(), 3, nullptr, nullptr, notTriple.data(), 4))
			return Fail("An index count that is not a multiple of 3 must fail.");
		MeshSurfaceSample s;
		if (sampler.Sample(0.5f, 0.5f, 0.5f, s))
			return Fail("An empty sampler must not sample.");
		return 0;
	}

	// 삼각형이 상한보다 많으면 건너뛰되, 남은 삼각형 번호는 원본 기준이어야 한다.
	int CheckTriangleBudget()
	{
		std::vector<vec3> positions;
		std::vector<uint32> indices;
		for (uint32 t = 0; t < 10; ++t)
		{
			const f32 z = (f32)t;
			positions.push_back(vec3(0, 0, z));
			positions.push_back(vec3(1, 0, z));
			positions.push_back(vec3(0, 1, z));
			indices.push_back(t * 3);
			indices.push_back(t * 3 + 1);
			indices.push_back(t * 3 + 2);
		}
		MeshSurfaceSampler sampler;
		if (!sampler.Build(positions.data(), (uint32)positions.size(), nullptr, nullptr, indices.data(), (uint32)indices.size(), 5))
			return Fail("Budgeted build failed.");
		if (sampler.GetTriangleCount() != 5)
			return Fail("Triangle budget was not applied.");
		MeshSurfaceSample s;
		sampler.Sample(0.99f, 0.5f, 0.5f, s);
		if (s.triangle != 8 || std::abs(s.position.z - 8.0f) > 1e-5f)
			return Fail("Skipped triangles must keep their source numbering.");
		return 0;
	}
}

int main()
{
	if (const int r = CheckSquareDistribution()) return r;
	if (const int r = CheckAreaProportion()) return r;
	if (const int r = CheckDeterminismAndInterpolation()) return r;
	if (const int r = CheckInvalidInput()) return r;
	if (const int r = CheckTriangleBudget()) return r;
	std::cout << "MeshSurfaceSamplerCheck passed\n";
	return 0;
}
