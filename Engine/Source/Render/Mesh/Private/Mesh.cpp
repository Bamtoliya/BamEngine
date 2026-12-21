#pragma once
#include "Mesh.h"
#include "Skeleton.h"
#include "Renderer.h"
#include "ResourceUpload.h"
#include "ResourceManager.h"
#include <archive/ArchiveInterface.h>

namespace
{
	struct LegacyVertexMaterial
	{
		glm::vec3 normal;
		glm::vec2 texCoord;
		glm::vec3 tangent;
		glm::vec3 binormal;
		glm::vec4 color;
	};
	static_assert(sizeof(VertexMaterial) > sizeof(LegacyVertexMaterial));

	bool ComputePositionBounds(const void* data, Engine::uint32 count, Engine::uint32 stride, Engine::vec3& outMin, Engine::vec3& outMax)
	{
		Engine::vec3 minBound(FLT_MAX);
		Engine::vec3 maxBound(-FLT_MAX);
		const Engine::uint8* rawPos = static_cast<const Engine::uint8*>(data);
		for (Engine::uint32 i = 0; i < count; ++i)
		{
			Engine::vec3 position{};
			std::memcpy(&position, rawPos + static_cast<Engine::sizet>(i) * stride, sizeof(Engine::vec3));
			if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
				return false;

			minBound = glm::min(minBound, position);
			maxBound = glm::max(maxBound, position);
		}
		outMin = minBound;
		outMax = maxBound;
		return true;
	}
}

#pragma region Constructor&Destructor
EResult Mesh::Initialize(void* arg)
{
	if (IsFailure(Resource::Initialize(arg))) return EResult::Fail;
	CAST_DESC

	RHI* rhi = GetResourceUploadRHI();

	for (uint32 i = 0; i < static_cast<uint32>(EMeshStream::Max); ++i)
	{
		const auto& stream = desc->Streams[i];
		if (stream.Count == 0) continue;

		if (!stream.Data || stream.Stride == 0)
			return EResult::InvalidArgument;
		if (stream.Count > std::numeric_limits<uint32>::max() / stream.Stride)
			return EResult::InvalidArgument;
		if (i == static_cast<uint32>(EMeshStream::Position) && stream.Stride < sizeof(vec3))
			return EResult::InvalidArgument;
	}

	if (desc->IndexCount > 0)
	{
		if (!desc->IndexData ||
			(desc->IndexStride != sizeof(uint16) && desc->IndexStride != sizeof(uint32)))
			return EResult::InvalidArgument;
		if (desc->IndexCount > std::numeric_limits<uint32>::max() / desc->IndexStride)
			return EResult::InvalidArgument;
	}

	// 1. 모든 버텍스 스트림을 루프 하나로 처리
	for (uint32 i = 0; i < (uint32)EMeshStream::Max; ++i)
	{
		const auto& stream = desc->Streams[i];
		m_StreamCounts[i] = stream.Count;
		m_StreamStrides[i] = stream.Stride;

		if (stream.Data && stream.Count > 0 && stream.Stride > 0 && rhi)
		{
			uint32 totalSize = stream.Stride * stream.Count;
			const ERHIBufferType vbType = HasFlag(desc->Flags, EMeshFlag::Dynamic) ? ERHIBufferType::Upload : ERHIBufferType::Vertex;
			m_VertexBuffers[i] = rhi->CreateBuffer(stream.Data, totalSize, stream.Stride, vbType);
			if (!m_VertexBuffers[i]) return EResult::Fail;
		}
	}

	// 2. Index Buffer 생성
	m_IndexCount = desc->IndexCount;
	m_IndexStride = desc->IndexStride;
	if (desc->IndexData && m_IndexCount > 0 && rhi)
	{
		uint32 totalSize = desc->IndexStride * m_IndexCount;
		m_IndexBuffer = rhi->CreateBuffer(desc->IndexData, totalSize, desc->IndexStride, ERHIBufferType::Index);
		if (!m_IndexBuffer) return EResult::Fail;
	}

	// 3. Bounding Box & Flags
	m_BoundingBoxMin = desc->BoundingBoxMin;
	m_BoundingBoxMax = desc->BoundingBoxMax;
	const auto& posStream = desc->Streams[(uint32)EMeshStream::Position];
	if (m_BoundingBoxMin == vec3(0.0f) && m_BoundingBoxMax == vec3(0.0f) &&
		posStream.Data && posStream.Count > 0 && posStream.Stride >= sizeof(vec3))
	{
		vec3 minBound(FLT_MAX);
		vec3 maxBound(-FLT_MAX);
		const uint8* rawPos = static_cast<const uint8*>(posStream.Data);
		for (uint32 i = 0; i < posStream.Count; ++i)
		{
			vec3 pos{};
			memcpy(&pos, rawPos + static_cast<sizet>(i) * posStream.Stride, sizeof(vec3));
			minBound = glm::min(minBound, pos);
			maxBound = glm::max(maxBound, pos);
		}
		m_BoundingBoxMin = minBound;
		m_BoundingBoxMax = maxBound;
	}
	m_Flags = desc->Flags | EMeshFlag::KeepRawData;

	// 4. 원본 데이터 보존 (직렬화 및 재로드를 위해 보존)
	for (uint32 i = 0; i < (uint32)EMeshStream::Max; ++i)
	{
		const auto& stream = desc->Streams[i];
		if (stream.Data && stream.Count > 0 && stream.Stride > 0)
		{
			uint32 bytes = stream.Stride * stream.Count;
			m_RawData[i].resize(bytes);
			memcpy(m_RawData[i].data(), stream.Data, bytes);
		}
	}
	if (desc->IndexData && m_IndexCount > 0 && m_IndexStride > 0)
	{
		uint32 bytes = m_IndexStride * m_IndexCount;
		m_IndexRaw.resize(bytes);
		memcpy(m_IndexRaw.data(), desc->IndexData, bytes);
	}

	// 5. Bind용 캐싱 배열 구축 및 Morph Target 검증/저장
	const uint32 posCount = m_StreamCounts[static_cast<uint32>(EMeshStream::Position)];
	m_MorphTargets.clear();
	if (!desc->MorphTargets.empty())
	{
		m_MorphTargets.reserve(desc->MorphTargets.size());
		for (const auto& target : desc->MorphTargets)
		{
			for (const auto& delta : target.deltas)
			{
				if (delta.vertexIndex >= posCount ||
					!std::isfinite(delta.positionDelta.x) || !std::isfinite(delta.positionDelta.y) || !std::isfinite(delta.positionDelta.z) ||
					!std::isfinite(delta.normalDelta.x) || !std::isfinite(delta.normalDelta.y) || !std::isfinite(delta.normalDelta.z) ||
					!std::isfinite(delta.tangentDelta.x) || !std::isfinite(delta.tangentDelta.y) || !std::isfinite(delta.tangentDelta.z))
				{
					return EResult::InvalidArgument;
				}
			}
			m_MorphTargets.push_back(target);
		}
	}

	RebuildCachedBuffers();
	m_SkinBindingSignature = desc->SkinBindingSignature;
	return EResult::Success;
}

Mesh* Mesh::Create(void* arg)
{
	Mesh* instance = new Mesh();
	if (instance->Initialize(arg) != EResult::Success)
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}

void Mesh::Free()
{
	m_SkinBindingSignature = 0;
	++m_GeometryVersion;
	m_RaycastBVH = {};
	m_RaycastBVHVersion = 0;
	m_MeshletData.Clear();
	m_MeshletDataVersion = 0;
	for (auto& buffer : m_VertexBuffers)
	{
		Safe_Release(buffer);
	}
	Safe_Release(m_IndexBuffer);
	for (auto& raw : m_RawData)
	{
		raw.clear();
	}
	m_IndexRaw.clear();
	m_MorphTargets.clear();
	m_CachedInputLayouts.clear();
}
#pragma endregion

#pragma region Bind
EResult Mesh::Bind(uint32 slot)
{
	RHI* rhi = Renderer::Get().GetRHI();
	if (!rhi) return EResult::Fail;
	RequireResident();

	// 캐싱된 배열을 그대로 던진다 → if문 0개, 루프 0개
	if (m_ActiveBufferCount > 0)
		rhi->BindVertexBuffers(0, m_VertexBuffers, m_ActiveBufferCount);

	if (m_IndexBuffer)
		rhi->BindIndexBuffer(m_IndexBuffer);

	return EResult::Success;
}
#pragma endregion

#pragma region Getter
static const InputLayoutDesc* s_StreamLayoutTable[] = {
	&VertexPosition::Layout,   // EMeshStream::Position = 0
	&VertexMaterial::Layout,   // EMeshStream::Material = 1
	&VertexSkinData::Layout,   // EMeshStream::SkinData = 2
	nullptr                    // 여분 슬롯 (아직 미정의)
};
const vector<InputLayoutDesc>& Mesh::GetInputLayoutDescs() const
{
	RequireResident();
	return m_CachedInputLayouts;
}
const MeshRaycastBVH& Mesh::GetRaycastBVH() const
{
	RequireResident();
	if (m_RaycastBVHVersion == m_GeometryVersion) return m_RaycastBVH;

	MeshRaycastBVH result;
	const auto publish = [&]() -> const MeshRaycastBVH&
		{
			m_RaycastBVH = std::move(result);
			m_RaycastBVHVersion = m_GeometryVersion;
			return m_RaycastBVH;
		};

	if (m_Topology != ETopology::TriangleList) return publish();

	const uint32 vertexCount = GetStreamCount(EMeshStream::Position);
	const uint32 vertexStride = GetStreamStride(EMeshStream::Position);
	const auto& positions = GetRawStreamData(EMeshStream::Position);
	if (vertexCount < 3 || vertexStride < sizeof(vec3) ||
		positions.size() < static_cast<uint64>(vertexCount) * vertexStride)
		return publish();

	const bool indexed = m_IndexCount > 0 || !m_IndexRaw.empty();
	if (indexed && (m_IndexCount < 3 ||
		(m_IndexStride != sizeof(uint16) && m_IndexStride != sizeof(uint32)) ||
		m_IndexRaw.size() < static_cast<uint64>(m_IndexCount) * m_IndexStride))
		return publish();

	const auto readPosition = [&](uint32 index) -> vec3
		{
			vec3 position{};
			std::memcpy(&position, positions.data() + static_cast<sizet>(index) * vertexStride, sizeof(vec3));
			return position;
		};
	const auto readIndex = [&](uint32 index) -> uint32
		{
			if (!indexed) return index;
			if (m_IndexStride == sizeof(uint32))
			{
				uint32 value = 0;
				std::memcpy(&value, m_IndexRaw.data() + static_cast<sizet>(index) * sizeof(uint32), sizeof(uint32));
				return value;
			}
			uint16 value = 0;
			std::memcpy(&value, m_IndexRaw.data() + static_cast<sizet>(index) * sizeof(uint16), sizeof(uint16));
			return value;
		};
	const auto finite = [](const vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		};

	struct Primitive
	{
		MeshRaycastTriangle Triangle;
		vec3 Min;
		vec3 Max;
		vec3 Center;
	};
	const uint32 triangleCount = (indexed ? m_IndexCount : vertexCount) / 3;
	vector<Primitive> primitives;
	primitives.reserve(triangleCount);

	for (uint32 triangle = 0; triangle < triangleCount; ++triangle)
	{
		const uint32 first = triangle * 3;
		const uint32 i0 = readIndex(first), i1 = readIndex(first + 1), i2 = readIndex(first + 2);
		if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) continue;

		const vec3 a = readPosition(i0), b = readPosition(i1), c = readPosition(i2);
		if (!finite(a) || !finite(b) || !finite(c)) continue;

		Primitive primitive;
		primitive.Triangle = { { i0, i1, i2 }, triangle };
		primitive.Min = glm::min(a, glm::min(b, c));
		primitive.Max = glm::max(a, glm::max(b, c));
		primitive.Center = vec3((glm::dvec3(a) + glm::dvec3(b) + glm::dvec3(c)) / 3.0);
		primitives.push_back(primitive);
	}
	if (primitives.empty()) return publish();

	result.Nodes.reserve(primitives.size() / 2 + 1);
	const auto build = [&](auto&& self, uint32 first, uint32 count) -> uint32
		{
			MeshRaycastNode node;
			node.BoundsMin = vec3(FLT_MAX);
			node.BoundsMax = vec3(-FLT_MAX);
			node.First = first;
			node.Count = count;
			for (uint32 i = first; i < first + count; ++i)
			{
				node.BoundsMin = glm::min(node.BoundsMin, primitives[i].Min);
				node.BoundsMax = glm::max(node.BoundsMax, primitives[i].Max);
			}

			const uint32 nodeIndex = static_cast<uint32>(result.Nodes.size());
			result.Nodes.push_back(node);
			if (count <= 8) return nodeIndex;

			const glm::dvec3 extent = glm::dvec3(node.BoundsMax) - glm::dvec3(node.BoundsMin);
			int axis = extent.y > extent.x ? 1 : 0;
			if (extent.z > extent[axis]) axis = 2;

			const uint32 leftCount = count / 2;
			const auto begin = primitives.begin() + first;
			std::nth_element(begin, begin + leftCount, begin + count,
				[axis](const Primitive& a, const Primitive& b)
				{
					if (a.Center[axis] != b.Center[axis]) return a.Center[axis] < b.Center[axis];
					return a.Triangle.SourceIndex < b.Triangle.SourceIndex;
				});

			const uint32 left = self(self, first, leftCount);
			const uint32 right = self(self, first + leftCount, count - leftCount);
			result.Nodes[nodeIndex].Left = left;
			result.Nodes[nodeIndex].Right = right;
			result.Nodes[nodeIndex].Count = 0;
			return nodeIndex;
		};

	build(build, 0, static_cast<uint32>(primitives.size()));
	result.Triangles.reserve(primitives.size());
	for (const auto& primitive : primitives)
		result.Triangles.push_back(primitive.Triangle);

	return publish();
}
const MeshletData& Mesh::GetMeshletData() const
{
	RequireResident();
	if (m_MeshletDataVersion == m_GeometryVersion) return m_MeshletData;

	m_MeshletData = MeshletBuilder::BuildFromMesh(*this);
	m_MeshletDataVersion = m_GeometryVersion;
	return m_MeshletData;
}
f32 Mesh::GetUVDensity() const
{
	RequireResident();
	if (m_UVDensity >= 0.0f) return m_UVDensity;
	m_UVDensity = 0.0f;

	const auto& positions = m_RawData[static_cast<uint32>(EMeshStream::Position)];
	const auto& materials = m_RawData[static_cast<uint32>(EMeshStream::Material)];
	const uint32 vertexCount = m_StreamCounts[static_cast<uint32>(EMeshStream::Position)];
	const uint32 positionStride = m_StreamStrides[static_cast<uint32>(EMeshStream::Position)];
	if (m_Topology != ETopology::TriangleList || vertexCount < 3 || positionStride < sizeof(vec3) ||
		positions.size() < static_cast<uint64>(vertexCount) * positionStride ||
		m_StreamStrides[static_cast<uint32>(EMeshStream::Material)] != sizeof(VertexMaterial) ||
		materials.size() < static_cast<uint64>(vertexCount) * sizeof(VertexMaterial)) return m_UVDensity;

	const bool indexed = m_IndexCount > 0;
	if (indexed && ((m_IndexStride != sizeof(uint16) && m_IndexStride != sizeof(uint32)) ||
		m_IndexRaw.size() < static_cast<uint64>(m_IndexCount) * m_IndexStride)) return m_UVDensity;

	const auto readIndex = [&](uint32 at) -> uint32
		{
			if (!indexed) return at;
			uint32 value = 0;
			std::memcpy(&value, m_IndexRaw.data() + static_cast<sizet>(at) * m_IndexStride, m_IndexStride);
			return value;
		};
	f64 worldArea = 0.0;
	f64 uvArea = 0.0;
	const uint32 triangleCount = (indexed ? m_IndexCount : vertexCount) / 3;
	for (uint32 triangle = 0; triangle < triangleCount; ++triangle)
	{
		vec3 p[3];
		vec2 uv[3];
		bool valid = true;
		for (uint32 corner = 0; corner < 3; ++corner)
		{
			const uint32 vertex = readIndex(triangle * 3 + corner);
			if (vertex >= vertexCount) { valid = false; break; }
			std::memcpy(&p[corner], positions.data() + static_cast<sizet>(vertex) * positionStride, sizeof(vec3));
			std::memcpy(&uv[corner], materials.data() + static_cast<sizet>(vertex) * sizeof(VertexMaterial) + offsetof(VertexMaterial, texCoord), sizeof(vec2));
		}
		if (!valid) continue;
		const f64 world = glm::length(glm::cross(p[1] - p[0], p[2] - p[0]));
		const vec2 a = uv[1] - uv[0];
		const vec2 b = uv[2] - uv[0];
		const f64 mapped = std::abs(a.x * b.y - a.y * b.x);
		if (!std::isfinite(world) || !std::isfinite(mapped)) continue;
		worldArea += world;
		uvArea += mapped;
	}
	if (worldArea > 0.0 && uvArea > 0.0) m_UVDensity = static_cast<f32>(std::sqrt(uvArea / worldArea));
	return m_UVDensity;
}
#pragma endregion

#pragma region Setter
EResult Mesh::SetStreamBuffer(EMeshStream stream, void* data, uint32 count, uint32 stride)
{
	RequireResident();
	const uint32 idx = static_cast<uint32>(stream);
	if (idx >= static_cast<uint32>(EMeshStream::Max) || !data || count == 0 || stride == 0)
		return EResult::InvalidArgument;
	if (count > std::numeric_limits<uint32>::max() / stride)
		return EResult::InvalidArgument;

	const bool positionStream = stream == EMeshStream::Position;
	if (positionStream && stride < sizeof(vec3))
		return EResult::InvalidArgument;

	const uint32 totalSize = stride * count;
	vector<uint8> raw(totalSize);
	std::memcpy(raw.data(), data, totalSize);

	vec3 minBound = m_BoundingBoxMin;
	vec3 maxBound = m_BoundingBoxMax;
	if (positionStream && !ComputePositionBounds(raw.data(), count, stride, minBound, maxBound))
		return EResult::InvalidArgument;

	RHIBuffer* buffer = nullptr;
	RHI* rhi = GetResourceUploadRHI();
	if (rhi)
	{
		const ERHIBufferType vbType = HasFlag(m_Flags, EMeshFlag::Dynamic) ? ERHIBufferType::Upload : ERHIBufferType::Vertex;
		buffer = rhi->CreateBuffer(raw.data(), totalSize, stride, vbType);
		if (!buffer) return EResult::Fail;
	}

	m_UVDensity = -1.0f;
	Safe_Release(m_VertexBuffers[idx]);
	m_VertexBuffers[idx] = buffer;
	m_RawData[idx] = std::move(raw);
	m_StreamCounts[idx] = count;
	m_StreamStrides[idx] = stride;
	if (stream == EMeshStream::SkinData)
		m_SkinBindingSignature = 0;

	if (positionStream)
	{
		m_BoundingBoxMin = minBound;
		m_BoundingBoxMax = maxBound;
		++m_GeometryVersion;
	}

	RebuildCachedBuffers();
	return EResult::Success;
}

EResult Mesh::UpdateStreamBufferInPlace(EMeshStream stream, const void* data, uint32 count, uint32 stride)
{
	RequireResident();
	const uint32 idx = static_cast<uint32>(stream);
	if (idx >= static_cast<uint32>(EMeshStream::Max) || !data || count == 0 || stride == 0)
		return EResult::InvalidArgument;
	if (count > std::numeric_limits<uint32>::max() / stride)
		return EResult::InvalidArgument;

	const bool positionStream = stream == EMeshStream::Position;
	if (positionStream && stride < sizeof(vec3))
		return EResult::InvalidArgument;

	const uint32 totalSize = stride * count;
	RHIBuffer* buffer = m_VertexBuffers[idx];
	const bool canUpdateInPlace = buffer != nullptr &&
		m_StreamCounts[idx] == count &&
		m_StreamStrides[idx] == stride &&
		buffer->GetSize() == totalSize &&
		buffer->GetStride() == stride;
	if (!canUpdateInPlace)
		return SetStreamBuffer(stream, const_cast<void*>(data), count, stride);

	vec3 minBound = m_BoundingBoxMin;
	vec3 maxBound = m_BoundingBoxMax;
	if (positionStream && !ComputePositionBounds(data, count, stride, minBound, maxBound))
		return EResult::InvalidArgument;

	if (IsFailure(buffer->UpdateData(data, totalSize)))
		return SetStreamBuffer(stream, const_cast<void*>(data), count, stride);

	m_RawData[idx].resize(totalSize);
	std::memcpy(m_RawData[idx].data(), data, totalSize);
	m_UVDensity = -1.0f;
	if (stream == EMeshStream::SkinData)
		m_SkinBindingSignature = 0;

	if (positionStream)
	{
		m_BoundingBoxMin = minBound;
		m_BoundingBoxMax = maxBound;
		++m_GeometryVersion;
	}

	return EResult::Success;
}

EResult Mesh::SetIndexBuffer(void* data, uint32 indexCount, uint32 stride)
{
	RequireResident();
	if (!data || indexCount == 0 || (stride != sizeof(uint16) && stride != sizeof(uint32)))
		return EResult::InvalidArgument;
	if (indexCount > std::numeric_limits<uint32>::max() / stride)
		return EResult::InvalidArgument;

	const uint32 totalSize = stride * indexCount;
	vector<uint8> raw(totalSize);
	std::memcpy(raw.data(), data, totalSize);

	RHIBuffer* buffer = nullptr;
	RHI* rhi = GetResourceUploadRHI();
	if (rhi)
	{
		buffer = rhi->CreateBuffer(raw.data(), totalSize, stride, ERHIBufferType::Index);
		if (!buffer) return EResult::Fail;
	}

	m_UVDensity = -1.0f;
	Safe_Release(m_IndexBuffer);
	m_IndexBuffer = buffer;
	m_IndexRaw = std::move(raw);
	m_IndexCount = indexCount;
	m_IndexStride = stride;
	++m_GeometryVersion;

	return EResult::Success;
}
#pragma endregion

#pragma region Save&Load
archive::ArchiveResult Mesh::WriteArchive(archive::IArchive& ar) const
{
	// 내용을 읽지 못한 메시로 파일이나 스냅샷을 덮어쓰지 않는다.
	if (!IsSuccess(const_cast<Mesh*>(this)->EnsureResident()))
		return { archive::ArchiveErrorCode::InvalidOperation, "Mesh.NotResident" };
	return Resource::WriteArchive(ar);
}

archive::ArchiveResult Mesh::ReadArchive(const archive::IArchive& ar)
{
	Mesh candidate(*this);
	candidate.MarkResident();
	candidate.m_SkinBindingSignature = 0;

	// 복사된 GPU 포인터의 소유권은 원본에 남긴다.
	for (auto& buffer : candidate.m_VertexBuffers) buffer = nullptr;
	candidate.m_IndexBuffer = nullptr;

	struct CandidateCleanup
	{
		Mesh& Value;
		~CandidateCleanup() { Value.Free(); }
	} cleanup{ candidate };

	const auto result = candidate.Resource::ReadArchive(ar);
	if (!result) return result;

	using std::swap;
	swap(m_Version, candidate.m_Version);
	swap(m_ResourceType, candidate.m_ResourceType);
	if (!IsManagerOwned())
	{
		swap(m_Key, candidate.m_Key);
		swap(m_Path, candidate.m_Path);
	}
	SwapContents(candidate);
	MarkResident();
	if (candidate.HasBundleReferences())
		MarkBundleReferences();
	return {};
}

void Mesh::ReleaseContents()
{
	const auto signature = m_SkinBindingSignature;
	Free();
	m_SkinBindingSignature = signature;
	m_StreamCounts = {};
	m_StreamStrides = {};
	m_IndexCount = 0;
	m_IndexStride = 0;
	m_ActiveBufferCount = 0;
	m_UVDensity = -1.0f;
	// vector::clear는 메모리를 돌려주지 않는다.
	for (auto& raw : m_RawData) raw.shrink_to_fit();
	m_IndexRaw.shrink_to_fit();
	m_MorphTargets.shrink_to_fit();
	MarkPending();
}

void Mesh::SwapContents(Mesh& candidate)
{
	using std::swap;
	swap(m_UVDensity, candidate.m_UVDensity);
	swap(m_Flags, candidate.m_Flags);
	swap(m_Topology, candidate.m_Topology);
	swap(m_StreamCounts, candidate.m_StreamCounts);
	swap(m_StreamStrides, candidate.m_StreamStrides);
	swap(m_RawData, candidate.m_RawData);
	swap(m_VertexBuffers, candidate.m_VertexBuffers);
	swap(m_IndexCount, candidate.m_IndexCount);
	swap(m_IndexStride, candidate.m_IndexStride);
	swap(m_IndexRaw, candidate.m_IndexRaw);
	swap(m_IndexBuffer, candidate.m_IndexBuffer);
	swap(m_BoundingBoxMin, candidate.m_BoundingBoxMin);
	swap(m_BoundingBoxMax, candidate.m_BoundingBoxMax);
	swap(m_ActiveBufferCount, candidate.m_ActiveBufferCount);
	swap(m_CachedInputLayouts, candidate.m_CachedInputLayouts);
	swap(m_SkinBindingSignature, candidate.m_SkinBindingSignature);
	swap(m_MorphTargets, candidate.m_MorphTargets);
	++m_GeometryVersion;
}

EResult Mesh::AdoptPrepared(Resource& prepared)
{
	auto& source = static_cast<Mesh&>(prepared);
	const EResult result = source.UploadToGPU();
	if (IsFailure(result)) return result;

	SwapContents(source);
	return EResult::Success;
}

EResult Mesh::Reload(const std::filesystem::path& filePath)
{
	return Resource::Reload(filePath);
}
EResult Mesh::OnPostLoad()
{
	for (uint32 i = 0; i < static_cast<uint32>(EMeshStream::Max); ++i)
	{
		const uint32 count = m_StreamCounts[i];
		const uint32 stride = m_StreamStrides[i];

		if (count > 0)
		{
			if (stride == 0)
				return EResult::Fail;
			if (i == static_cast<uint32>(EMeshStream::Position) && stride < sizeof(vec3))
				return EResult::Fail;
		}

		const uint64 expectedBytes = static_cast<uint64>(count) * stride;
		if (expectedBytes > std::numeric_limits<uint32>::max() || m_RawData[i].size() != expectedBytes)
			return EResult::Fail;
	}

	const uint32 materialSlot = static_cast<uint32>(EMeshStream::Material);
	const uint32 materialCount = m_StreamCounts[materialSlot];
	if (materialCount > 0 && m_StreamStrides[materialSlot] == sizeof(LegacyVertexMaterial))
	{
		if (materialCount > std::numeric_limits<uint32>::max() / sizeof(VertexMaterial))
			return EResult::Fail;
		vector<uint8> converted(static_cast<sizet>(materialCount) * sizeof(VertexMaterial));
		for (uint32 i = 0; i < materialCount; ++i)
		{
			LegacyVertexMaterial old{};
			std::memcpy(&old, m_RawData[materialSlot].data() + static_cast<sizet>(i) * sizeof(old), sizeof(old));
			VertexMaterial current(old.normal, old.texCoord, old.tangent, old.binormal, old.color);
			std::memcpy(converted.data() + static_cast<sizet>(i) * sizeof(current), &current, sizeof(current));
		}
		m_RawData[materialSlot] = std::move(converted);
		m_StreamStrides[materialSlot] = sizeof(VertexMaterial);
	}

	if (m_IndexCount > 0 && m_IndexStride != sizeof(uint16) && m_IndexStride != sizeof(uint32))
		return EResult::Fail;

	const uint64 expectedIndexBytes = static_cast<uint64>(m_IndexCount) * m_IndexStride;
	if (expectedIndexBytes > std::numeric_limits<uint32>::max() || m_IndexRaw.size() != expectedIndexBytes)
		return EResult::Fail;

	const uint32 posCount = m_StreamCounts[static_cast<uint32>(EMeshStream::Position)];
	for (const auto& target : m_MorphTargets)
	{
		for (const auto& delta : target.deltas)
		{
			if (delta.vertexIndex >= posCount ||
				!std::isfinite(delta.positionDelta.x) || !std::isfinite(delta.positionDelta.y) || !std::isfinite(delta.positionDelta.z) ||
				!std::isfinite(delta.normalDelta.x) || !std::isfinite(delta.normalDelta.y) || !std::isfinite(delta.normalDelta.z) ||
				!std::isfinite(delta.tangentDelta.x) || !std::isfinite(delta.tangentDelta.y) || !std::isfinite(delta.tangentDelta.z))
			{
				return EResult::Fail;
			}
		}
	}

	for (auto& buffer : m_VertexBuffers)
		Safe_Release(buffer);
	Safe_Release(m_IndexBuffer);

	m_Flags = m_Flags | EMeshFlag::KeepRawData;
	return UploadToGPU();
}

EResult Mesh::UploadToGPU()
{
	RHI* rhi = GetResourceUploadRHI();
	for (uint32 i = 0; i < (uint32)EMeshStream::Max; ++i)
	{
		if (rhi && !m_VertexBuffers[i] && !m_RawData[i].empty() && m_StreamStrides[i] > 0)
		{
			const ERHIBufferType vbType = HasFlag(m_Flags, EMeshFlag::Dynamic) ? ERHIBufferType::Upload : ERHIBufferType::Vertex;
			m_VertexBuffers[i] = rhi->CreateBuffer(
				m_RawData[i].data(), static_cast<uint32>(m_RawData[i].size()), m_StreamStrides[i], vbType);
			if (!m_VertexBuffers[i])
				return EResult::Fail;
		}
	}

	if (rhi && !m_IndexBuffer && !m_IndexRaw.empty() && m_IndexStride > 0)
	{
		m_IndexBuffer = rhi->CreateBuffer(
			m_IndexRaw.data(), static_cast<uint32>(m_IndexRaw.size()), m_IndexStride, ERHIBufferType::Index);
		if (!m_IndexBuffer)
			return EResult::Fail;
	}

	RebuildCachedBuffers();
	return EResult::Success;
}
#pragma endregion

size_t Mesh::GetUploadByteSize() const
{
	size_t bytes = m_IndexRaw.size();
	for (const auto& stream : m_RawData) bytes += stream.size();
	return bytes;
}

#pragma region Internal
void Mesh::RebuildCachedBuffers()
{
	m_ActiveBufferCount = 0;
	m_CachedInputLayouts.clear();
	for (uint32 i = 0; i < (uint32)EMeshStream::Max; ++i)
	{
		if (m_VertexBuffers[i])
		{
			m_ActiveBufferCount = i + 1;
			if (s_StreamLayoutTable[i])
				m_CachedInputLayouts.push_back(*s_StreamLayoutTable[i]);
		}
	}
}
#pragma endregion

bool Engine::Mesh::IsSkinCompatibleWith(const Skeleton& skeleton) const
{
	const auto skinCount = GetStreamCount(EMeshStream::SkinData);
	return m_SkinBindingSignature != 0 && skinCount != 0 && skinCount == GetVertexCount() &&
		GetStreamStride(EMeshStream::SkinData) == sizeof(VertexSkinData) &&
		m_SkinBindingSignature == skeleton.GetSkinBindingSignature();
}
