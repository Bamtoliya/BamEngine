#pragma once

#include "RHIBuffer.h"
#include "Resource.h"
#include "Vertex.h"
#include "MorphTarget.h"
#include "MeshletBuilder.h"
#include <array>
#include <vector>

BEGIN(Engine)
class Skeleton;
ENUM()
enum class EMeshFlag : uint8
{
	None = 0,
	HasPosition = 1 << 0,
	HasNormal = 1 << 1,
	HasTexCoord = 1 << 2,
	HasTangent = 1 << 3,
	HasBinormal = 1 << 4,
	HasColor = 1 << 5,
	Dynamic = 1 << 6,
	KeepRawData = 1 << 7,
};

enum class EMeshStream : uint32
{
	Position = 0,
	Material = 1,
	SkinData = 2,
	Max = MAX_BUFFER_SLOTS // RHI.h에 정의된 4 사용
};

struct MeshStreamDesc
{
	void* Data = nullptr;
	uint32 Count = 0;
	uint32 Stride = 0;
};


ENABLE_BITMASK_OPERATORS(EMeshFlag);

struct MeshCreateDesc : public ResourceCreateDesc
{
	MeshStreamDesc Streams[(uint32)EMeshStream::Max] = {};

	void* IndexData = { nullptr };
	uint32 IndexCount = { 0 };
	uint32 IndexStride = { 0 };

	vec3 BoundingBoxMin = { 0.0f, 0.0f, 0.0f };
	vec3 BoundingBoxMax = { 0.0f, 0.0f, 0.0f };

	EMeshFlag Flags = { EMeshFlag::KeepRawData };

	uint64 SkinBindingSignature = 0;
	std::vector<MorphTargetData> MorphTargets;
};


struct MeshBinaryHeader
{
	uint32 StreamCounts[(uint32)EMeshStream::Max] = { 0 };
	uint32 StreamStrides[(uint32)EMeshStream::Max] = { 0 };

	uint32 IndexCount = { 0 };
	uint32 IndexStride = { 0 };

	vec3 BoundingBoxMin = { 0.0f, 0.0f, 0.0f };
	vec3 BoundingBoxMax = { 0.0f, 0.0f, 0.0f };

	EMeshFlag Flags = { EMeshFlag::None };
};

struct MeshRaycastTriangle
{
	uint32 Indices[3] = {};
	uint32 SourceIndex = 0;
};

struct MeshRaycastNode
{
	vec3 BoundsMin{ 0.0f };
	vec3 BoundsMax{ 0.0f };
	uint32 First = 0;
	uint32 Count = 0;
	uint32 Left = 0;
	uint32 Right = 0;
};

struct MeshRaycastBVH
{
	std::vector<MeshRaycastTriangle> Triangles;
	std::vector<MeshRaycastNode> Nodes;
};

CLASS()
class ENGINE_API Mesh : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(Mesh)
#pragma region Constructor&Destructor
protected:
	using DESC = MeshCreateDesc;
	Mesh() : Resource(EResourceType::Mesh) {}
	EResult Initialize(void* arg = nullptr) override;
public:
	virtual ~Mesh() = default;
public:
	static Mesh* Create(void* arg = nullptr);
	virtual void Free() override;
#pragma endregion

#pragma region Bind
public:
	EResult Bind(uint32 slot) override;
#pragma endregion


#pragma region Getter
public:
	// 자리만 등록한 메시는 내용을 먼저 읽는다. 화면 표시는 IsResident로 확인해 기다리지 않는다.
	RHIBuffer* GetStreamBuffer(EMeshStream stream) const { RequireResident(); return m_VertexBuffers[(uint32)stream]; }
	uint32 GetStreamCount(EMeshStream stream) const { RequireResident(); return m_StreamCounts[(uint32)stream]; }
	uint32 GetStreamStride(EMeshStream stream) const { RequireResident(); return m_StreamStrides[(uint32)stream]; }
	const std::vector<uint8>& GetRawStreamData(EMeshStream stream) const { RequireResident(); return m_RawData[(uint32)stream]; }
	const std::vector<uint8>& GetRawIndexData() const { RequireResident(); return m_IndexRaw; }
	uint32 GetIndexStride() const { RequireResident(); return m_IndexStride; }
	RHIBuffer* GetPositionBuffer() const { return GetStreamBuffer(EMeshStream::Position); }
	RHIBuffer* GetMaterialBuffer() const { return GetStreamBuffer(EMeshStream::Material); }
	RHIBuffer* GetSkinDataBuffer() const { return GetStreamBuffer(EMeshStream::SkinData); }
	RHIBuffer* GetIndexBuffer() const { RequireResident(); return m_IndexBuffer; }
	uint32 GetVertexCount() const { return GetStreamCount(EMeshStream::Position); }
	uint32 GetIndexCount() const { RequireResident(); return m_IndexCount; }
	uint32 GetActiveBufferCount() const { RequireResident(); return m_ActiveBufferCount; }
public:
	ETopology GetTopology() const { RequireResident(); return m_Topology; }
	uint64 GetGeometryVersion() const { return m_GeometryVersion; }
public:
	virtual const std::vector<InputLayoutDesc>& GetInputLayoutDescs() const;
	bool IsDynamic() const { RequireResident(); return HasFlag(m_Flags, EMeshFlag::Dynamic); }
	const MeshRaycastBVH& GetRaycastBVH() const;
	const MeshletData& GetMeshletData() const;
	// 로컬 길이 1에 해당하는 평균 UV 길이. UV가 없거나 계산할 수 없으면 0.
	f32 GetUVDensity() const;
public:
	[[nodiscard]] bool IsSkinned() const { return GetStreamBuffer(EMeshStream::SkinData) != nullptr; }
	[[nodiscard]] bool IsSkinCompatibleWith(const Skeleton& skeleton) const;
    // Retained across mesh streaming eviction; safe to inspect without forcing residency.
    [[nodiscard]] uint64 GetSkinBindingSignature() const { return m_SkinBindingSignature; }
	[[nodiscard]] bool HasMorphTargets() const { RequireResident(); return !m_MorphTargets.empty(); }
	[[nodiscard]] uint32 GetMorphTargetCount() const { RequireResident(); return static_cast<uint32>(m_MorphTargets.size()); }
	[[nodiscard]] const std::vector<MorphTargetData>& GetMorphTargets() const { RequireResident(); return m_MorphTargets; }
	[[nodiscard]] int32 FindMorphTargetIndex(std::string_view name) const
	{
		RequireResident();
		for (std::size_t i = 0; i < m_MorphTargets.size(); ++i)
			if (m_MorphTargets[i].name == name) return static_cast<int32>(i);
		return -1;
	}
#pragma endregion

#pragma region Setter
public:
	EResult SetStreamBuffer(EMeshStream stream, void* data, uint32 count, uint32 stride);
	EResult UpdateStreamBufferInPlace(EMeshStream stream, const void* data, uint32 count, uint32 stride);
	EResult SetIndexBuffer(void* data, uint32 indexCount, uint32 stride);
public:
	void SetTopology(ETopology topology)
	{
		if (m_Topology == topology) return;
		++m_GeometryVersion;
		m_Topology = topology;
	}
#pragma endregion


#pragma region Bounds
public:
	vec3 GetMin() const { RequireResident(); return m_BoundingBoxMin; }
	vec3 GetMax() const { RequireResident(); return m_BoundingBoxMax; }
	vec3 GetCenter() const { return (GetMin() + GetMax()) * 0.5f; }
	vec3 GetExtents() const { return (GetMax() - GetMin()) * 0.5f; }
#pragma endregion

#pragma region Save&Load
public:
	[[nodiscard]] archive::ArchiveResult WriteArchive(archive::IArchive& ar) const override;
	[[nodiscard]] archive::ArchiveResult ReadArchive(const archive::IArchive& ar) override;
	EResult Reload(const std::filesystem::path& filePath = {}) override;
	EResult UploadToGPU() override;
	// 파일에서 다시 읽을 수 있는 내용을 CPU와 GPU에서 내리고 자리만 남긴다.
	void ReleaseContents();
	[[nodiscard]] size_t GetUploadByteSize() const override;
protected:
	EResult OnPostLoad() override;
	EResult AdoptPrepared(Resource& prepared) override;
#pragma endregion

private:
	// 캐싱된 버퍼 배열을 다시 구축하는 내부 헬퍼
	void RebuildCachedBuffers();
	// 키·경로와 버전을 뺀 내용 전체를 맞바꾼다.
	void SwapContents(Mesh& other);
	uint64 m_GeometryVersion = 1;
	mutable MeshRaycastBVH m_RaycastBVH;
	mutable uint64 m_RaycastBVHVersion = 0;
	mutable MeshletData m_MeshletData;
	mutable uint64 m_MeshletDataVersion = 0;
	mutable f32 m_UVDensity = -1.0f; // 음수면 아직 계산하지 않음

#pragma region Variable
protected:
	PROPERTY(READONLY)
	EMeshFlag m_Flags = { EMeshFlag::None };

	PROPERTY(CATEGORY("CATEGORY_INFORMATION"), READONLY)
	ETopology m_Topology = { ETopology::TriangleList };

	PROPERTY(READONLY)
	std::array<uint32, (uint32)EMeshStream::Max> m_StreamCounts = {};
	PROPERTY(READONLY)
	std::array<uint32, (uint32)EMeshStream::Max> m_StreamStrides = {};
	RHIBuffer* m_VertexBuffers[(uint32)EMeshStream::Max] = { nullptr };
	PROPERTY(READONLY)
	std::array<std::vector<uint8>, (uint32)EMeshStream::Max> m_RawData = {};

	RHIBuffer* m_IndexBuffer = { nullptr };
	PROPERTY(CATEGORY("CATEGORY_INFORMATION"), READONLY)
	uint32 m_IndexCount = { 0 };
	PROPERTY(READONLY)
	uint32 m_IndexStride = { 0 };
	PROPERTY(READONLY)
	std::vector<uint8> m_IndexRaw;

	PROPERTY(CATEGORY("CATEGORY_INFORMATION"), READONLY)
	vec3 m_BoundingBoxMin = { 0.0f, 0.0f, 0.0f };
	PROPERTY(CATEGORY("CATEGORY_INFORMATION"), READONLY)
	vec3 m_BoundingBoxMax = { 0.0f, 0.0f, 0.0f };

	PROPERTY(READONLY, ALLOW_MISSING)
	uint64 m_SkinBindingSignature = 0;

	PROPERTY(READONLY, ALLOW_MISSING)
	std::vector<MorphTargetData> m_MorphTargets;

	uint32 m_ActiveBufferCount = { 0 };
	std::vector<InputLayoutDesc> m_CachedInputLayouts;
#pragma endregion
};
END