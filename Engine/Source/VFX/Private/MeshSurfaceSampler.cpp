#include "MeshSurfaceSampler.h"
#include "Mesh.h"
#include <algorithm>
#include <cmath>
#include <cstring>

bool Engine::MeshSurfaceSampler::Build(const vec3* positions, uint32 vertexCount, const vec3* normals, const vec2* uvs, const uint32* indices, uint32 indexCount, uint32 maxTriangles)
{
	Clear();
	if (!positions || !indices || vertexCount == 0 || indexCount < 3 || indexCount % 3 != 0 || maxTriangles == 0)
		return false;

	const uint32 triangleCount = indexCount / 3;
	for (uint32 i = 0; i < indexCount; ++i)
	{
		if (indices[i] >= vertexCount)
			return false;
	}

	// 상한을 넘으면 일정 간격으로 건너뛴다. 간격이 정수라 어느 삼각형이 남는지는 입력만으로 정해진다.
	const uint32 step = triangleCount > maxTriangles ? (triangleCount + maxTriangles - 1) / maxTriangles : 1;
	m_Triangles.reserve(triangleCount / step + 1);
	m_CumulativeArea.reserve(triangleCount / step + 1);

	f64 total = 0.0;
	for (uint32 t = 0; t < triangleCount; t += step)
	{
		const uint32 i0 = indices[t * 3 + 0];
		const uint32 i1 = indices[t * 3 + 1];
		const uint32 i2 = indices[t * 3 + 2];

		const vec3 cross = glm::cross(positions[i1] - positions[i0], positions[i2] - positions[i0]);
		const f32 doubleArea = glm::length(cross);
		if (!(doubleArea > 1e-12f))
			continue; // 면적 0(또는 NaN)은 표본이 되지 않는다.

		Triangle tri;
		tri.p[0] = positions[i0];
		tri.p[1] = positions[i1];
		tri.p[2] = positions[i2];
		tri.faceNormal = cross / doubleArea;
		tri.sourceTriangle = t;
		tri.hasNormals = normals != nullptr;
		if (normals)
		{
			tri.n[0] = normals[i0];
			tri.n[1] = normals[i1];
			tri.n[2] = normals[i2];
		}
		if (uvs)
		{
			tri.uv[0] = uvs[i0];
			tri.uv[1] = uvs[i1];
			tri.uv[2] = uvs[i2];
		}

		total += 0.5 * (f64)doubleArea;
		m_Triangles.push_back(tri);
		m_CumulativeArea.push_back(total);
	}

	if (m_Triangles.empty())
	{
		Clear();
		return false;
	}
	return true;
}

bool Engine::MeshSurfaceSampler::BuildFromMesh(const Mesh& mesh, uint32 maxTriangles, const std::vector<mat4>* skinMatrices)
{
	Clear();
	// 자리만 등록된 메시는 읽으면 로드가 끝날 때까지 기다린다. 샘플러는 기다리지 않고 다음 프레임에 다시 시도하게 한다.
	if (!mesh.IsResident())
		return false;
	if (mesh.GetTopology() != ETopology::TriangleList)
		return false;

	const vector<uint8>& positionRaw = mesh.GetRawStreamData(EMeshStream::Position);
	const uint32 vertexCount = mesh.GetVertexCount();
	if (vertexCount == 0 || positionRaw.size() < (size_t)vertexCount * sizeof(VertexPosition))
		return false;

	std::vector<vec3> positions(vertexCount);
	for (uint32 i = 0; i < vertexCount; ++i)
		std::memcpy(&positions[i], positionRaw.data() + (size_t)i * sizeof(VertexPosition), sizeof(vec3));

	// Material 스트림이 있으면 법선·UV를 쓴다. 크기가 맞지 않으면 면 법선으로 대신한다.
	std::vector<vec3> normals;
	std::vector<vec2> uvs;
	const vector<uint8>& materialRaw = mesh.GetRawStreamData(EMeshStream::Material);
	if (materialRaw.size() >= (size_t)vertexCount * sizeof(VertexMaterial))
	{
		normals.resize(vertexCount);
		uvs.resize(vertexCount);
		for (uint32 i = 0; i < vertexCount; ++i)
		{
			VertexMaterial vertex;
			std::memcpy(&vertex, materialRaw.data() + (size_t)i * sizeof(VertexMaterial), sizeof(VertexMaterial));
			normals[i] = vertex.normal;
			uvs[i] = vertex.texCoord;
		}
	}

	// 스키닝(gbufferSkinningVS와 같음): 가중치 합이 0이면 항등, 본 번호가 행렬 수를 넘으면 그 본은 항등으로 본다.
	const vector<uint8>& skinRaw = mesh.GetRawStreamData(EMeshStream::SkinData);
	if (skinMatrices && !skinMatrices->empty() && skinRaw.size() >= (size_t)vertexCount * sizeof(VertexSkinData))
	{
		for (uint32 i = 0; i < vertexCount; ++i)
		{
			VertexSkinData skin;
			std::memcpy(&skin, skinRaw.data() + (size_t)i * sizeof(VertexSkinData), sizeof(VertexSkinData));
			const f32 weightSum = skin.weights.x + skin.weights.y + skin.weights.z + skin.weights.w;
			if (weightSum <= 0.0001f) continue;
			mat4 skinMatrix(0.0f);
			for (int k = 0; k < 4; ++k)
				skinMatrix += skin.weights[k] * (skin.boneIDs[k] < skinMatrices->size() ? (*skinMatrices)[skin.boneIDs[k]] : mat4(1.0f));
			positions[i] = vec3(skinMatrix * vec4(positions[i], 1.0f));
			if (!normals.empty()) normals[i] = mat3(skinMatrix) * normals[i];
		}
	}

	std::vector<uint32> indices;
	if (!ReadIndices(mesh, indices))
		return false;

	return Build(positions.data(), vertexCount, normals.empty() ? nullptr : normals.data(), uvs.empty() ? nullptr : uvs.data(),
		indices.data(), (uint32)indices.size(), maxTriangles);
}

bool Engine::MeshSurfaceSampler::ReadIndices(const Mesh& mesh, std::vector<uint32>& out)
{
	// 인덱스 버퍼가 없으면 정점 순서대로 삼각형을 이룬다.
	out.clear();
	const vector<uint8>& indexRaw = mesh.GetRawIndexData();
	const uint32 stride = mesh.GetIndexStride();
	if (indexRaw.empty())
	{
		const uint32 vertexCount = mesh.GetVertexCount();
		out.resize(vertexCount - vertexCount % 3);
		for (uint32 i = 0; i < out.size(); ++i)
			out[i] = i;
		return true;
	}
	if (stride != 2 && stride != 4)
		return false;
	const size_t count = indexRaw.size() / stride;
	out.resize(count);
	for (size_t i = 0; i < count; ++i)
	{
		if (stride == 2)
		{
			uint16 value = 0;
			std::memcpy(&value, indexRaw.data() + i * 2, 2);
			out[i] = value;
		}
		else
		{
			std::memcpy(&out[i], indexRaw.data() + i * 4, 4);
		}
	}
	return true;
}

void Engine::MeshSurfaceSampler::Clear()
{
	m_Triangles.clear();
	m_CumulativeArea.clear();
}

bool Engine::MeshSurfaceSampler::Sample(f32 triangleRandom, f32 a, f32 b, MeshSurfaceSample& out) const
{
	if (m_Triangles.empty())
		return false;

	const f64 pick = std::clamp((f64)triangleRandom, 0.0, 0.9999999) * m_CumulativeArea.back();
	size_t index = (size_t)(std::upper_bound(m_CumulativeArea.begin(), m_CumulativeArea.end(), pick) - m_CumulativeArea.begin());
	index = std::min(index, m_Triangles.size() - 1);
	const Triangle& tri = m_Triangles[index];

	// 제곱근 방식은 삼각형 안에서 면적에 대해 균일하다.
	const f32 root = std::sqrt(std::clamp(a, 0.0f, 1.0f));
	const f32 w1 = root * (1.0f - std::clamp(b, 0.0f, 1.0f));
	const f32 w2 = root * std::clamp(b, 0.0f, 1.0f);
	const f32 w0 = 1.0f - w1 - w2;

	out.triangle = tri.sourceTriangle;
	out.u = w1;
	out.v = w2;
	out.position = tri.p[0] * w0 + tri.p[1] * w1 + tri.p[2] * w2;
	out.uv = tri.uv[0] * w0 + tri.uv[1] * w1 + tri.uv[2] * w2;
	if (tri.hasNormals)
	{
		const vec3 blended = tri.n[0] * w0 + tri.n[1] * w1 + tri.n[2] * w2;
		out.normal = glm::dot(blended, blended) > 1e-12f ? glm::normalize(blended) : tri.faceNormal;
	}
	else
	{
		out.normal = tri.faceNormal;
	}
	return true;
}
