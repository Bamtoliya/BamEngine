#pragma once

#include "Base.h"
#include <vector>

BEGIN(Engine)

class Mesh;

// 표면 위 한 점. triangle은 입력 인덱스 목록 기준 삼각형 번호다. position = (1-u-v)·p0 + u·p1 + v·p2 이다.
// triangle과 (u, v)를 보존해 두면 나중에 같은 점을 다시 계산할 수 있다(스키닝 추종용).
struct MeshSurfaceSample
{
	uint32 triangle = 0;
	f32 u = 0.0f;
	f32 v = 0.0f;
	vec3 position = vec3(0.0f);
	vec3 normal = vec3(0.0f, 1.0f, 0.0f);
	vec2 uv = vec2(0.0f);
};

// 삼각형 면적에 비례해 표면 점을 고른다. 난수는 호출자가 [0, 1) 값으로 넘기므로 같은 입력은 같은 점을 낸다.
class ENGINE_API MeshSurfaceSampler
{
public:
	// 삼각형 목록(indices는 3개씩). normals/uvs는 없으면 nullptr(법선은 면 법선, UV는 0).
	// 면적이 0인 삼각형은 건너뛴다. 범위를 벗어난 인덱스, 3의 배수가 아닌 개수, 유효 삼각형 없음은 실패한다.
	// maxTriangles를 넘으면 일정 간격으로 건너뛰어 메모리·구성 비용을 제한한다.
	bool Build(const vec3* positions, uint32 vertexCount, const vec3* normals, const vec2* uvs, const uint32* indices, uint32 indexCount, uint32 maxTriangles = 200000);
	// 상주한 TriangleList 메시의 원본 스트림에서 만든다. 상주하지 않았거나 원본이 없으면 기다리지 않고 false.
	// skinMatrices가 있고 메시에 스킨 데이터가 있으면 위치·법선을 그 본 행렬(global × offset)로 스키닝한다. 렌더러 스키닝 셰이더와 같은 규칙이다.
	bool BuildFromMesh(const Mesh& mesh, uint32 maxTriangles = 200000, const std::vector<mat4>* skinMatrices = nullptr);
	// 상주한 메시의 인덱스를 32비트로 읽는다. 인덱스 버퍼가 없으면 정점 순서(0, 1, 2, ...)다. 인덱스 크기가 2·4바이트가 아니면 false.
	static bool ReadIndices(const Mesh& mesh, std::vector<uint32>& out);
	void Clear();

	bool IsValid() const { return !m_Triangles.empty(); }
	uint32 GetTriangleCount() const { return (uint32)m_Triangles.size(); }
	f64 GetTotalArea() const { return m_CumulativeArea.empty() ? 0.0 : m_CumulativeArea.back(); }

	// triangleRandom은 삼각형 선택, a·b는 삼각형 안의 위치. 모두 [0, 1).
	bool Sample(f32 triangleRandom, f32 a, f32 b, MeshSurfaceSample& out) const;

private:
	struct Triangle
	{
		vec3 p[3];
		vec3 n[3];
		vec2 uv[3];
		vec3 faceNormal;
		uint32 sourceTriangle = 0; // 입력 인덱스 목록에서의 삼각형 번호(건너뛴 삼각형이 있어도 원본 기준)
		bool hasNormals = false;
	};

	std::vector<Triangle> m_Triangles;
	std::vector<f64> m_CumulativeArea;
};

END
