#pragma once

#include "Scene.h"
#include "SceneEntityIds.h"
#include "SceneEntityReference.h"
#include "EntityReferenceWalker.h"
#include "WorldComponents.h"
#include "SceneDomainHooks.h"
#include "NativeScriptComponent.h"
#include "NativeScriptSystem.h"
#include "Adapters/GlmArchiveAdapter.h"
#include <unordered_map>
#include <unordered_set>

#pragma region Constructor&Destructor
Scene::Scene()
	: m_SceneHandle(SceneHandleRegistry::RegisterScene(this))
{
}

Scene::~Scene()
{
	if (!m_SceneHandle.IsNull())
	{
		SceneHandleRegistry::UnregisterScene(m_SceneHandle);
		m_SceneHandle = {};
	}
}

EResult Scene::Initialize(void* arg)
{
	m_LocalRegistry.on_destroy<NativeScriptComponent>().connect<&NativeScriptSystem::OnComponentRemoved>();
	if (arg)
	{
		CAST_DESC
		m_Name = desc->name;
	}

	return EResult::Success;
}

Scene* Scene::Create(void* arg)
{
	Scene* instance = new Scene();
	
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void Scene::Free()
{
	if (const auto& navHooks = SceneDomainHooks::GetNavigationHooks(); navHooks.OnSceneDestroyed)
		navHooks.OnSceneDestroyed(this);
	ClearEntities();
	if (!m_SceneHandle.IsNull())
	{
		SceneHandleRegistry::UnregisterScene(m_SceneHandle);
		m_SceneHandle = {};
	}
}
#pragma endregion

#pragma region Loop
void Scene::FixedUpdate(f32 dt)
{
	if (!IsActive()) return;
}

void Scene::Update(f32 dt)
{
	if (!IsActive()) return;
	UpdateHierarchyFlags();
}

void Scene::LateUpdate(f32 dt)
{
	if (!IsActive()) return;
}
#pragma endregion

#pragma region Entity Management
namespace
{
	std::unordered_set<uint64> CollectOccupiedSceneIds(const entt::registry& world)
	{
		std::unordered_set<uint64> occupied;
		const auto view = world.view<const IDComponent>();
		occupied.reserve(view.size());
		for (auto [handle, idComponent] : view.each())
			occupied.insert(idComponent.id);
		return occupied;
	}
}

bool Scene::IsValidEntity(entt::entity handle) const noexcept
{
	return handle != entt::null && m_LocalRegistry.valid(handle) && m_LocalRegistry.all_of<IDComponent>(handle);
}

bool Scene::IsValidEntity(Entity entity) const noexcept
{
	return entity.GetSceneHandle() == m_SceneHandle && IsValidEntity(entity.GetEntityHandle());
}

Entity Scene::CreateEntity()
{
	if (!FindEntityById(m_NextEntityId))
		return CreateEntityWithId(m_NextEntityId);

	const auto occupied = CollectOccupiedSceneIds(m_LocalRegistry);
	return CreateEntityWithId(SceneEntityIds::FirstAvailable(m_NextEntityId, occupied));
}

Entity Scene::CreateEntityWithId(uint64 id)
{
	m_NextEntityId = SceneEntityIds::Next(id);

	const entt::entity entityHandle = m_LocalRegistry.create();
	m_LocalRegistry.emplace<IDComponent>(entityHandle, id);
	return Entity(entityHandle, m_SceneHandle);
}

std::vector<entt::entity> Scene::CreateEntities(std::size_t count)
{
	std::vector<entt::entity> created;
	if (count == 0) return created;
	created.reserve(count);

	auto occupiedIds = CollectOccupiedSceneIds(m_LocalRegistry);
	for (std::size_t i = 0; i < count; ++i)
	{
		const uint64 id = SceneEntityIds::FirstAvailable(m_NextEntityId, occupiedIds);
		occupiedIds.insert(id);
		created.push_back(CreateEntityWithId(id).GetEntityHandle());
	}

	return created;
}

Entity Scene::FindEntity(entt::entity handle) const
{
	if (!IsValidEntity(handle))
		return Entity::Null();

	return Entity(handle, m_SceneHandle);
}

namespace
{
	struct SceneRemoval
	{
		std::vector<entt::entity> Order;
		std::unordered_set<entt::entity> Handles;
		std::unordered_set<uint64> PersistentIds;
	};

	// 참조 조회와 삭제가 같은 소속·계층 검사를 거치도록 한다.
	bool CollectSceneSubtreeForRemoval(Scene& scene, Entity root, SceneRemoval& removal)
	{
		if (!scene.IsValidEntity(root)) return false;

		auto& world = scene.GetRegistry();
		std::vector<entt::entity> pending{ root.GetEntityHandle() };
		while (!pending.empty())
		{
			const auto current = pending.back();
			pending.pop_back();

			if (!scene.IsValidEntity(current) || !removal.Handles.insert(current).second) return false;
			removal.Order.push_back(current);

			if (const auto* link = world.try_get<HierarchyComponent>(current))
			{
				for (const auto child : link->children)
				{
					const auto* childLink = world.valid(child) ? world.try_get<HierarchyComponent>(child) : nullptr;
					if (!childLink || childLink->parent != current) return false;
					pending.push_back(child);
				}
			}
		}

		for (auto [other, link] : world.view<HierarchyComponent>().each())
		{
			if (removal.Handles.contains(other)) continue;
			if (removal.Handles.contains(link.parent)) return false;
		}

		if (ReflectionRegistry::IsCreated())
		{
			for (const auto handle : removal.Order)
			{
				if (const auto* id = world.try_get<IDComponent>(handle); id && id->id != 0)
					removal.PersistentIds.insert(id->id);
			}
		}
		return true;
	}

	struct ExternalReferenceCount
	{
		std::size_t Writable = 0;
		std::size_t ReadOnly = 0;
	};

	// 하위 트리 밖 컴포넌트의 리플렉션 엔티티 참조 중 하위 트리를 가리키는 것을 센다(중첩 구조체·vector 포함, EntityReferenceWalker).
	// clear가 true이면 쓸 수 있는 참조를 비운다. 읽기 전용 참조는 비울 수 없어 ReadOnly로만 센다.
	ExternalReferenceCount VisitExternalSceneEntityReferences(entt::registry& world, const SceneRemoval& removal, bool clear)
	{
		ExternalReferenceCount count;
		if (!ReflectionRegistry::IsCreated()) return count;

		const auto onMatch = [&](bool writable)
		{
			++(writable ? count.Writable : count.ReadOnly);
			return writable && clear;
		};
		const auto& registry = ReflectionRegistry::Get().GetRegistry();
		for (const auto& entry : ReflectionRegistry::Get().GetComponentEntries())
		{
			if (!entry.ReflectionType || !entry.MatchesStorage(world)) continue;
			for (auto [handle] : world.storage<entt::entity>().each())
			{
				if (!entry.Has(world, handle) || removal.Handles.contains(handle)) continue;
				ForEachEntityReference(registry, *entry.ReflectionType, entry.Edit(world, handle),
					[&](entt::entity& value, bool writable)
					{
						if (!removal.Handles.contains(value) || !onMatch(writable)) return false;
						value = entt::null;
						return true;
					},
					[&](SceneEntityReference& value, bool writable)
					{
						if (!removal.PersistentIds.contains(value.PersistentId) || !onMatch(writable)) return false;
						value = {};
						return true;
					});
			}
		}
		return count;
	}
}

std::optional<std::size_t> Scene::CountExternalEntityReferences(Entity root)
{
	SceneRemoval removal;
	if (!CollectSceneSubtreeForRemoval(*this, root, removal)) return std::nullopt;

	const auto count = VisitExternalSceneEntityReferences(m_LocalRegistry, removal, false);
	return count.Writable + count.ReadOnly;
}

bool Scene::DestroyEntity(Entity entity)
{
	SceneRemoval removal;
	if (!CollectSceneSubtreeForRemoval(*this, entity, removal)) return false;

	// 읽기 전용 참조는 비울 수 없으므로 삭제를 거부한다. 확인이 끝난 뒤에만 비운다.
	if (VisitExternalSceneEntityReferences(m_LocalRegistry, removal, false).ReadOnly != 0) return false;
	VisitExternalSceneEntityReferences(m_LocalRegistry, removal, true);

	for (auto [other, link] : m_LocalRegistry.view<HierarchyComponent>().each())
		std::erase_if(link.children, [&](auto child) { return removal.Handles.contains(child); });

	for (const auto handle : removal.Order)
		if (m_LocalRegistry.all_of<NativeScriptComponent>(handle))
			NativeScriptSystem::OnComponentRemoved(m_LocalRegistry, handle);

	for (const auto handle : removal.Order)
		m_LocalRegistry.destroy(handle);

	return true;
}

Entity Scene::FindEntityById(uint64 id) const
{
	if (id == 0) return Entity::Null();
	for (auto [handle, idComponent] : m_LocalRegistry.view<const IDComponent>().each())
	{
		if (idComponent.id == id)
			return Entity(handle, m_SceneHandle);
	}
	return Entity::Null();
}
bool Engine::Scene::MoveSiblingOrder(entt::entity entity, int direction)
{
	if (!m_LocalRegistry.valid(entity) || (direction != -1 && direction != 1)) return false;
	const auto* link = m_LocalRegistry.try_get<HierarchyComponent>(entity);
	if (!link || link->parent == entt::null) return false;

	auto* parentLink = m_LocalRegistry.try_get<HierarchyComponent>(link->parent);
	if (!parentLink) return false;

	auto& siblings = parentLink->children;
	auto it = std::find(siblings.begin(), siblings.end(), entity);
	if (it == siblings.end()) return false;

	const auto index = std::distance(siblings.begin(), it);
	const auto targetIndex = index + direction;
	if (targetIndex < 0 || targetIndex >= static_cast<std::ptrdiff_t>(siblings.size())) return false;

	std::swap(siblings[index], siblings[targetIndex]);
	return true;
}
void Scene::ClearEntities()
{
	NativeScriptSystem::StopScene(*this);
	m_LocalRegistry.clear();
	m_NextEntityId = 1;
}
#pragma endregion

#pragma region Flag Management
void Scene::UpdateHierarchyFlags()
{
	auto& world = m_LocalRegistry;
	const auto* entityStorage = std::as_const(world).storage<entt::entity>();
	if (!entityStorage || entityStorage->empty()) return;

	thread_local std::vector<std::uint8_t> visited;
	visited.assign(entityStorage->size(), 0);

	const auto propagate = [&](auto&& self, entt::entity entity, EEntityFlag parentEffective, bool hasParent) -> void
		{
			if (!entityStorage->contains(entity)) return;
			const auto idx = entityStorage->index(entity);
			if (visited[idx]) return;
			visited[idx] = 1;

			auto* flagComp = world.try_get<FlagComponent>(entity);
			EEntityFlag currentEffective = flagComp ? flagComp->flags : EEntityFlag::Default;

			if (hasParent)
			{
				const bool parentActive = HasFlag(parentEffective, EEntityFlag::Active);
				const bool parentVisible = HasFlag(parentEffective, EEntityFlag::Visible) && parentActive;
				const bool parentDead = HasFlag(parentEffective, EEntityFlag::Dead);

				if (!parentActive) RemoveFlag(currentEffective, EEntityFlag::Active);
				if (!parentVisible) RemoveFlag(currentEffective, EEntityFlag::Visible);
				if (parentDead) AddFlag(currentEffective, EEntityFlag::Dead);
			}

			if (flagComp) flagComp->effectiveFlags = currentEffective;

			if (const auto* link = world.try_get<HierarchyComponent>(entity))
				for (const auto child : link->children) self(self, child, currentEffective, true);
		};

	// FlagComponent 유무와 관계없이 모든 루트에서 전파합니다.
	for (auto [entity] : entityStorage->each())
	{
		const auto* link = world.try_get<HierarchyComponent>(entity);
		if (!link || link->parent == entt::null)
			propagate(propagate, entity, EEntityFlag::None, false);
	}
}
#pragma endregion
