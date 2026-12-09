#pragma once

#include "SelectionManager.h"
#include "ComponentEnable.h"
#include "Scene.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#include "WorldComponents.h"

namespace
{
	const TerrainComponent* GetValidFoliageOwner(Entity* entity, bool updateHierarchy = true)
	{
		if (!entity || !entity->GetScene() || !entity->GetScene()->IsActive()) return nullptr;
		auto& scene = *entity->GetScene();
		auto& world = scene.GetRegistry();
		const auto handle = entity->GetEntityHandle();
		if (!world.valid(handle) || scene.FindEntity(handle) != entity ||
			!IsComponentEnabled<TerrainComponent>(world, handle)) return nullptr;
		const auto* terrain = world.try_get<TerrainComponent>(handle);
		if (!terrain || terrain->IsFoliageDirty ||
			terrain->FoliageConfigHash != TerrainUtility::ComputeFoliageConfigHash(*terrain)) return nullptr;
		if (updateHierarchy) scene.UpdateHierarchyFlags();
		const auto* flag = world.try_get<FlagComponent>(handle);
		if (!flag || !flag->IsActiveInHierarchy() || !flag->IsVisibleInHierarchy() ||
			HasFlag(flag->effectiveFlags, EEntityFlag::Dead)) return nullptr;
		return terrain;
	}

	bool IsValidFoliageIndex(const TerrainComponent* terrain, uint32 index, uint64 generation)
	{
		if (!terrain || generation == 0u || terrain->FoliageGeneration != generation ||
			index >= terrain->FoliageInstances.size()) return false;
		const uint32 layer = terrain->FoliageInstances[index].LayerIndex;
		return layer < terrain->FoliageLayers.size() && terrain->FoliageLayers[layer].Enabled;
	}
}

IMPLEMENT_SINGLETON(SelectionManager)

#pragma region Constructor&Destructor
EResult SelectionManager::Initialize(void* arg)
{
	return EResult::Success;
}

void SelectionManager::Free()
{
	ClearSelection();
}
#pragma endregion

#pragma region Entity Selection
vector<Entity*> SelectionManager::GetSelectedEntities()
{
	vector<Entity*> selected;
	selected.reserve(m_SelectedEntities.size());

	for (const auto& ref : m_SelectedEntities)
		if (auto* entity = Entity::Resolve(ref)) selected.push_back(entity);

	return selected;
}

Entity* SelectionManager::GetPrimarySelectedEntity()
{
	for (auto it = m_SelectedEntities.rbegin(); it != m_SelectedEntities.rend(); ++it)
		if (auto* entity = Entity::Resolve(*it)) return entity;

	return nullptr;
}

void SelectionManager::ToggleSelection(Entity* entity)
{
	if (m_LockPrimarySeletion || !entity) return;

	std::erase_if(m_SelectedEntities, [](const auto& ref) { return !Entity::Resolve(ref); });
	const auto it = std::find_if(m_SelectedEntities.begin(), m_SelectedEntities.end(),
		[entity](const auto& ref) { return Entity::Resolve(ref) == entity; });

	if (it != m_SelectedEntities.end())
		m_SelectedEntities.erase(it);
	else
		m_SelectedEntities.push_back(entity->GetWeakRef());
}

void SelectionManager::SetSelectedEntity(Entity* entity)
{
	if (m_LockPrimarySeletion) return;

	ClearSelection();
	if (entity)
		m_SelectedEntities.push_back(entity->GetWeakRef());
}

bool SelectionManager::IsEntitySelected(Entity* entity) const
{
	if (!entity) return false;

	return std::any_of(m_SelectedEntities.begin(), m_SelectedEntities.end(),
		[entity](const auto& ref) { return Entity::Resolve(ref) == entity; });
}

void SelectionManager::AddToSelection(Entity* entity)
{
	if (!entity) return;

	std::erase_if(m_SelectedEntities, [](const auto& ref) { return !Entity::Resolve(ref); });
	if (!IsEntitySelected(entity))
		m_SelectedEntities.push_back(entity->GetWeakRef());
}

void SelectionManager::ClearSelection(bool force)
{
	if (!force && m_LockPrimarySeletion) return;
	m_SelectedEntities.clear();
	m_SelectedFoliage.clear();
}

bool SelectionManager::SelectFoliage(Entity* terrain, uint32 index, uint64 generation, bool additive)
{
	if (m_LockPrimarySeletion || !IsValidFoliageIndex(GetValidFoliageOwner(terrain), index, generation))
		return false;
	if (!additive) ClearSelection();
	GetSelectedFoliage();
	const auto found = std::find_if(m_SelectedFoliage.begin(), m_SelectedFoliage.end(),
		[&](const FoliageRef& ref)
		{
			return Entity::Resolve(ref.terrain) == terrain && ref.index == index && ref.generation == generation;
		});
	if (found == m_SelectedFoliage.end())
		m_SelectedFoliage.push_back({ terrain->GetWeakRef(), index, generation });
	return true;
}

vector<FoliageSelection> SelectionManager::GetSelectedFoliage()
{
	vector<FoliageSelection> selected;
	std::unordered_map<Entity*, const TerrainComponent*> owners;
	std::unordered_set<Scene*> updatedScenes;
	for (auto it = m_SelectedFoliage.begin(); it != m_SelectedFoliage.end();)
	{
		Entity* entity = Entity::Resolve(it->terrain);
		auto [owner, inserted] = owners.try_emplace(entity, nullptr);
		if (inserted)
		{
			Scene* scene = entity ? entity->GetScene() : nullptr;
			if (scene && scene->IsActive() && updatedScenes.insert(scene).second) scene->UpdateHierarchyFlags();
			owner->second = GetValidFoliageOwner(entity, false);
		}
		if (!IsValidFoliageIndex(owner->second, it->index, it->generation))
		{
			it = m_SelectedFoliage.erase(it);
			continue;
		}
		selected.push_back({ entity, it->index, it->generation });
		++it;
	}
	return selected;
}
#pragma endregion

#pragma region Asset Selection
void SelectionManager::SetSelectedAsset(const filesystem::path& assetPath)
{
	m_LastSelectedAssetPath.clear();
	m_LastSelectedAssetPath = assetPath;
}

filesystem::path SelectionManager::GetSelectedAssetPath() const
{
	return m_LastSelectedAssetPath;
}
void SelectionManager::SetSelectedResource(const filesystem::path& assetPath)
{
	m_LastSelectedResourcePath.clear();
	m_LastSelectedResourcePath = assetPath;
}
filesystem::path SelectionManager::GetSelectedAssetResource() const
{
	return m_LastSelectedResourcePath;
}
#pragma endregion