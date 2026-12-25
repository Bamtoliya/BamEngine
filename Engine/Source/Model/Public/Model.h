#pragma once

#include "Resource.h"
#include "ResourceHandle.h"

#include "Mesh.h"
#include "Material.h"
#include "Skeleton.h"
#include "Animation.h"
#include <string_view>
#include <vector>

BEGIN(Engine)

STRUCT()
struct ENGINE_API ModelNode
{
	REFLECT_BODY()

	PROPERTY()
	wstring Name;

	PROPERTY()
	int32 ParentIndex = -1;

	PROPERTY()
	mat4 LocalTransform = mat4(1.f);

	PROPERTY()
	std::vector<uint32> MeshIndices;

	PROPERTY(ALLOW_MISSING)
	wstring SourceNodeKey;

	PROPERTY(ALLOW_MISSING)
	std::vector<wstring> MeshAttachmentKeys;
};

STRUCT()
struct ENGINE_API ModelMeshLOD
{
	REFLECT_BODY()

	PROPERTY(ALLOW_MISSING)
	ResourceHandle<Mesh> LOD1Mesh;

	PROPERTY(ALLOW_MISSING)
	ResourceHandle<Mesh> LOD2Mesh;
};

struct ModelCreateDesc : public ResourceCreateDesc
{
	std::vector<ModelNode> Nodes;
	std::vector<ResourceHandle<Mesh>> Meshes;
	std::vector<ResourceHandle<MaterialInterface>> Materials;
	ResourceHandle<Skeleton> Skeleton;
	std::vector<ResourceHandle<Animation>> Animations;
	std::vector<uint32> MeshMaterialIndices;
	std::vector<ModelMeshLOD> MeshLODs;
	vec3 PlacementEulerDegrees{ 0.0f };
	wstring ImportSourceUri;
	bool UseMeshSubfolder = false;
	bool UseMaterialSubfolder = false;
	bool UseAnimationSubfolder = false;
	bool UseTextureSubfolder = false;
};

struct ModelRenderPart
{
	size_t NodeIndex = 0;
	uint32 MeshIndex = 0;
	ResourceHandle<Mesh> MeshHandle;
	ResourceHandle<MaterialInterface> MaterialHandle;
	ResourceHandle<Mesh> LOD1Mesh;
	ResourceHandle<Mesh> LOD2Mesh;
	mat4 ModelLocalTransform{ 1.f };
	// Only an unambiguous LOD2 attachment at the same transform supplies its own material.
	ResourceHandle<MaterialInterface> LOD2MaterialHandle;
	uint32 LOD2MaterialMeshIndex = UINT32_MAX;
	size_t AttachmentIndex = 0;
};

CLASS()
class ENGINE_API Model : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(Model)
	using DESC = ModelCreateDesc;
	friend class ResourceManager;
#pragma region Constrcutor&Destructor
private:
	Model() : Resource(EResourceType::Model) {}
	virtual ~Model() = default;
	EResult Initialize(void* arg = nullptr) override;
public:
	static Model* Create(void* arg = nullptr);
	virtual void Free() override;
protected:
	EResult OnPostLoad() override;
#pragma endregion

#pragma region Bind
public:
	EResult Bind(uint32 slot) override;
#pragma endregion

#pragma region Getter
public:
	std::vector<ResourceHandle<Mesh>> GetMeshes() const { return m_Meshes; }
	std::vector<ResourceHandle<MaterialInterface>> GetMaterials() const { return m_Materials; }
	const std::vector<ResourceHandle<Mesh>>& GetMeshHandles() const { return m_Meshes; }
	const std::vector<ResourceHandle<MaterialInterface>>& GetMaterialHandles() const { return m_Materials; }
	ResourceHandle<Skeleton> GetSkeleton() const { return m_Skeleton; }
	std::vector<ResourceHandle<Animation>> GetAnimations() const { return m_Animations; }
	const std::vector<ModelNode>& GetNodes() const { return m_Nodes; }
	const std::vector<uint32>& GetMeshMaterialIndices() const { return m_MeshMaterialIndices; }
	ResourceHandle<MaterialInterface> GetMeshMaterial(uint32 meshIndex) const;
	// Requires a resident model without a skeleton. On failure, outParts is unchanged.
	// Missing material mappings yield empty handles; placement rotation and per-mesh skin checks belong to the caller.
	// LOD meshes attached at the same model-local transform as their base part are represented by the LOD handles.
	[[nodiscard]] EResult BuildRenderParts(std::vector<ModelRenderPart>& outParts) const;
	// A non-empty root selects a subtree by source node key or unique node name and moves the root's model position to the origin.
	[[nodiscard]] EResult BuildRenderParts(std::vector<ModelRenderPart>& outParts, std::wstring_view root) const;
	[[nodiscard]] EResult BuildRenderParts(std::vector<ModelRenderPart>& outParts, std::wstring_view root, bool includeSkeleton) const;
	const std::vector<ModelMeshLOD>& GetMeshLODs() const { return m_MeshLODs; }
	ResourceHandle<Mesh> GetMeshLOD(uint32 meshIndex, uint32 lodLevel) const
	{
		if (lodLevel == 0 && meshIndex < m_Meshes.size()) return m_Meshes[meshIndex];
		if (meshIndex >= m_MeshLODs.size()) return {};
		if (lodLevel == 1) return m_MeshLODs[meshIndex].LOD1Mesh;
		if (lodLevel == 2) return m_MeshLODs[meshIndex].LOD2Mesh;
		return {};
	}
	bool HasLODs() const
	{
		for (const auto& lod : m_MeshLODs)
		{
			if (lod.LOD1Mesh.IsValid() || lod.LOD2Mesh.IsValid()) return true;
		}
		return false;
	}
	const vec3& GetPlacementEulerDegrees() const { return m_PlacementEulerDegrees; }
	const wstring& GetImportSourceUri() const { return m_ImportSourceUri; }
	bool PrepareFilePathRelocation(const std::vector<FilePathChange>& changes, std::vector<Utf8FilePathUpdate>&) override
	{
#if BAM_EDITOR
		return !PlatformPath::IsFilePathAffected(m_ImportSourceUri, changes);
#else
		(void)changes;
		return true;
#endif
	}
	bool UsesMeshSubfolder() const { return m_UseMeshSubfolder; }
	bool UsesMaterialSubfolder() const { return m_UseMaterialSubfolder; }
	bool UsesAnimationSubfolder() const { return m_UseAnimationSubfolder; }
	bool UsesTextureSubfolder() const { return m_UseTextureSubfolder; }
#pragma endregion

#pragma region Setter
public:
	EResult SetMaterial(uint32 slotIndex, const ResourceHandle<MaterialInterface>& material);
#pragma endregion


#pragma region Save&Load
public:
	[[nodiscard]] archive::ArchiveResult ReadArchive(const archive::IArchive& ar) override;
#pragma endregion

#pragma region Dependencies
public:
	bool CollectResourceDependencies(std::vector<Handle>& out) const override
	{
		const auto append = [&](const auto& handle)
			{
				if (handle.GetRawHandle().IsValid())
					out.push_back(handle.GetRawHandle());
			};

		for (const auto& mesh : m_Meshes)
			append(mesh);

		for (const auto& material : m_Materials)
			append(material);

		append(m_Skeleton);

		for (const auto& animation : m_Animations)
			append(animation);

		for (const auto& lod : m_MeshLODs)
		{
			append(lod.LOD1Mesh);
			append(lod.LOD2Mesh);
		}

		return true;
	}
#pragma endregion


#pragma region Member Variable
private:
	PROPERTY()
	std::vector<ModelNode> m_Nodes;
	PROPERTY()
	std::vector<ResourceHandle<Mesh>> m_Meshes;
	PROPERTY()
	std::vector<ResourceHandle<MaterialInterface>> m_Materials;
	PROPERTY()
	ResourceHandle<Skeleton> m_Skeleton;
	PROPERTY()
	std::vector<ResourceHandle<Animation>> m_Animations;
	PROPERTY()
	std::vector<uint32> m_MeshMaterialIndices;
	PROPERTY(ALLOW_MISSING)
	std::vector<ModelMeshLOD> m_MeshLODs;
	PROPERTY(ALLOW_MISSING)
	vec3 m_PlacementEulerDegrees{ 0.0f };
	PROPERTY(ALLOW_MISSING)
	wstring m_ImportSourceUri;
	PROPERTY(ALLOW_MISSING)
	bool m_UseMeshSubfolder = false;
	PROPERTY(ALLOW_MISSING)
	bool m_UseMaterialSubfolder = false;
	PROPERTY(ALLOW_MISSING)
	bool m_UseAnimationSubfolder = false;
	PROPERTY(ALLOW_MISSING)
	bool m_UseTextureSubfolder = false;
#pragma endregion
};
END
