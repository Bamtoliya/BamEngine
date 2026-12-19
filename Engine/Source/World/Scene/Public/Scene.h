#pragma once

#include "Base.h"
#include "ReflectionMacro.h"
#include "Entity.h"
#include "EnumBit.h"
#include "TypeIdentityInterface.h"
#include "ReflectionRegistry.h"
#include "ResourceHandle.h"
#include <archive/ArchiveResult.h>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>

BEGIN(archive)
class IArchive;
END

BEGIN(Engine)
class Model;
class Mesh;
class MaterialInterface;

enum class EntityReparentResult { Success, Unchanged, InvalidEntity, InvalidHierarchy, Cycle, InvalidTransform, DepthLimit };

enum class SiblingReorderResult { Success, Unchanged, Invalid };

struct SceneCreateDesc
{
	wstring name = L"Scene";
};

enum class ESceneFlags : uint8
{
	None = 0,
	Paused = 1 << 0,
	Active = 1 << 1,
};

ENABLE_BITMASK_OPERATORS(ESceneFlags)

CLASS()
class ENGINE_API Scene : public Base, public ITypeIdentity
{
	REFLECT_CLASS()
#pragma region Constructor&Destructor
protected:
	using DESC = SceneCreateDesc;
	Scene();
	public: virtual ~Scene();
	virtual EResult Initialize(void* arg = nullptr);
public:
	static Scene* Create(void* arg = nullptr);
	virtual void Free() override;
#pragma endregion

#pragma region Loop
public:
	virtual void FixedUpdate(f32 dt);
	virtual void Update(f32 dt);
	virtual void LateUpdate(f32 dt);
#pragma endregion

#pragma region Scene Management
public:
	void SetName(const wstring& name) { m_Name = name; }
	const wstring& GetName() const { return m_Name; }
#pragma endregion

#pragma region Entity Management
public:
	[[nodiscard]] SceneHandle GetSceneHandle() const noexcept { return m_SceneHandle; }
	[[nodiscard]] bool IsValidEntity(entt::entity handle) const noexcept;
	[[nodiscard]] bool IsValidEntity(Entity entity) const noexcept;
	entt::registry& GetRegistry() { return m_LocalRegistry; }
	const entt::registry& GetRegistry() const { return m_LocalRegistry; }
	Entity CreateEntity();
	[[nodiscard]] bool DestroyEntity(Entity entity);
	// root 하위 트리 밖의 컴포넌트가 하위 트리 엔티티를 가리키는 참조 수(DestroyEntity가 비우거나 삭제를 막는 대상).
	// 하위 트리의 계층이 유효하지 않으면 nullopt를 반환한다.
	[[nodiscard]] std::optional<std::size_t> CountExternalEntityReferences(Entity root);
	[[nodiscard]] EntityReparentResult ReparentEntity(Entity child, Entity parent = Entity::Null());
	// Move selected roots together and preserve their world transforms. Selected descendants stay in their subtree.
	[[nodiscard]] EntityReparentResult ReparentEntities(std::span<const Entity> children, Entity parent = Entity::Null());
	Entity FindEntity(entt::entity handle) const;
	Entity FindEntityById(uint64 id) const;
	[[nodiscard]] bool MoveSiblingOrder(entt::entity entity, int direction); // -1: 위로, +1: 아래로
	// Insert siblings around a target under their existing parent in their original relative order.
	[[nodiscard]] SiblingReorderResult ReorderSiblings(std::span<const entt::entity> entities, entt::entity target, bool after);
	template<typename T, typename... Args>
	T& AddComponent(Entity entity, Args&&... args)
	{
		return m_LocalRegistry.emplace<T>(entity.GetEntityHandle(), std::forward<Args>(args)...);
	}
	template<typename T>
	T& GetComponent(Entity entity)
	{
		return m_LocalRegistry.get<T>(entity.GetEntityHandle());
	}
	template<typename T>
	const T& GetComponent(Entity entity) const
	{
		return m_LocalRegistry.get<T>(entity.GetEntityHandle());
	}
	template<typename T>
	T* TryGetComponent(Entity entity)
	{
		return m_LocalRegistry.try_get<T>(entity.GetEntityHandle());
	}
	template<typename T>
	const T* TryGetComponent(Entity entity) const
	{
		return m_LocalRegistry.try_get<T>(entity.GetEntityHandle());
	}
	template<typename T>
	bool HasComponent(Entity entity) const
	{
		return m_LocalRegistry.all_of<T>(entity.GetEntityHandle());
	}
	template<typename T>
	void RemoveComponent(Entity entity)
	{
		m_LocalRegistry.remove<T>(entity.GetEntityHandle());
	}
	void ClearEntities();
	[[nodiscard]] ComponentVisitResult ForEachReflectedComponent(Entity entity, const ComponentVisitor& visitor)
	{
		if (!IsValidEntity(entity))
			return ComponentVisitResult::InvalidEntity;
		if (!ReflectionRegistry::IsCreated())
			return ComponentVisitResult::NotInitialized;
		return ReflectionRegistry::Get().ForEachComponent(m_LocalRegistry, entity.GetEntityHandle(), visitor);
	}
	[[nodiscard]] ComponentVisitResult ForEachReflectedComponent(Entity entity, const ComponentVisitor& visitor) const
	{
		if (!IsValidEntity(entity))
			return ComponentVisitResult::InvalidEntity;
		if (!ReflectionRegistry::IsCreated())
			return ComponentVisitResult::NotInitialized;
		return ReflectionRegistry::Get().ForEachComponent(m_LocalRegistry, entity.GetEntityHandle(), visitor);
	}
	// 과도기 호환 래퍼: 신규 코드는 ModelInstance::* 자유 함수를 직접 사용한다.
	[[nodiscard]] EResult InstantiateModel(const Model& model, const ResourceHandle<MaterialInterface>& material, Entity& outRoot);
	[[nodiscard]] EResult InstantiateLinkedModel(const ResourceHandle<Model>& sourceModel, const ResourceHandle<MaterialInterface>& material, Entity& outRoot);
	[[nodiscard]] EResult RefreshLinkedModelParts(Entity root, bool& changed);
	[[nodiscard]] EResult RestoreLinkedModelPartMaterial(Entity part, bool& changed);
	[[nodiscard]] EResult RestoreLinkedModelPartMesh(Entity part, bool& changed);
	[[nodiscard]] EResult ReplaceLinkedSkinnedPartMesh(Entity part, const ResourceHandle<Mesh>& replacement);
private:
	enum class EModelPartRefresh { All, RestoreMaterial, RestoreMesh };
	std::vector<entt::entity> CreateEntities(std::size_t count);
	Entity CreateEntityWithId(uint64 id);
	EResult InstantiateModelInternal(const Model& model, const ResourceHandle<Model>& sourceModel, const ResourceHandle<MaterialInterface>& material, Entity& outRoot);
	EResult RestoreLinkedModelPart(Entity part, EModelPartRefresh mode, bool& changed);
	EResult RefreshLinkedModelPartsInternal(Entity root, entt::entity restorePart, EModelPartRefresh mode, bool& changed);
#pragma endregion

#pragma region Flag Mangement
public:
	bool IsActive() const { return HasFlag(m_Flags, ESceneFlags::Active); }
	void SetActive(bool active)
	{
		if (IsActive() == active) return;
		active ? AddFlag(m_Flags, ESceneFlags::Active) : RemoveFlag(m_Flags, ESceneFlags::Active);
		++m_ActivityRevision;
	}
	bool IsPaused() const { return HasFlag(m_Flags, ESceneFlags::Paused); }
	void SetPaused(bool paused)
	{
		if (IsPaused() == paused) return;
		paused ? AddFlag(m_Flags, ESceneFlags::Paused) : RemoveFlag(m_Flags, ESceneFlags::Paused);
		++m_ActivityRevision;
	}

	uint64 GetActivityRevision() const { return m_ActivityRevision; }
	void UpdateHierarchyFlags();
#pragma endregion

#pragma region Save&Load
public:
	[[nodiscard]] archive::ArchiveResult WriteArchive(archive::IArchive& ar) const;
	[[nodiscard]] static archive::ArchiveResult CreateFromArchive(const archive::IArchive& ar, Scene*& scene);
	const std::string& GetNavGridPath() const { return m_NavGridPath; }
	void SetNavGridPath(std::string path) { m_NavGridPath = std::move(path); }
	const std::string& GetNavMeshPath() const { return m_NavMeshPath; }
	void SetNavMeshPath(std::string path) { m_NavMeshPath = std::move(path); }
	[[nodiscard]] archive::ArchiveResult WritePrefabArchive(archive::IArchive& ar, Entity rootEntity) const;
	[[nodiscard]] archive::ArchiveResult InstantiatePrefabArchive(const archive::IArchive& ar, Entity& outRootEntity, Entity parent = Entity::Null());
#pragma endregion

#pragma region Variable
protected:
	entt::registry m_LocalRegistry;
	SceneHandle m_SceneHandle{};
	uint64 m_NextEntityId = 1;

	PROPERTY()
	ESceneFlags m_Flags = ESceneFlags::Active;
	uint64 m_ActivityRevision = 0;

	PROPERTY()
	wstring m_Name = { L"Scene" };

	std::string m_NavGridPath;
	std::string m_NavMeshPath;
#pragma endregion
};

#include "Entity.inl"
END
